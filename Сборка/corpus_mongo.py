"""Импорт и проверка полного корпуса ИП в локальном MongoDB replica set."""
import argparse
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from contextlib import contextmanager
from datetime import datetime, timezone
import gzip
import hashlib
import json
import os
from pathlib import Path
from itertools import repeat
import tempfile
import time

from pymongo import MongoClient, ReadPreference, UpdateOne
from pymongo.errors import BulkWriteError
from pymongo.read_concern import ReadConcern
from pymongo.write_concern import WriteConcern

REPLICA_SET = "ir_lab2_rs"
HOSTS = [f"localhost:{port}" for port in (27121, 27122, 27123)]
URI = "mongodb://" + ",".join(host.replace("localhost", "127.0.0.1") for host in HOSTS) + "/?replicaSet=" + REPLICA_SET
DATABASE = "ir_corpus"
COLLECTION = "documents"
ARCHIVE = Path(__file__).resolve().parent.parent / "LR1/Корпус/corpus.jsonl.gz"
ARCHIVE_SHA256 = "cd6104448d8e346860c8ed193753d5c04a7e019db67cbb5e6b3073da6ee78992"
EXPECTED_COUNT = 100_000
EXTENDED_COUNT = 150_000
EXTENDED_COLLECTION = "documents_150k"
LEGACY_FIELDS_SHA256 = "074e0d0e2b8fb882425fdbe4f4e61026bd8a84cf7c3ce63b8e749bcc1dd57cce"
# Все три локальные копии принимают каждый пакет до перехода к следующему.
# Это удерживает даже самую медленную реплику в пределах её журнала операций на 128 МиБ.
IMPORT_WRITE = WriteConcern(w=3, j=True, wtimeout=90_000)
MAJORITY = WriteConcern(w="majority", j=True, wtimeout=90_000)
SOURCE_FIELDS = {"id", "source", "source_id", "title", "url", "text", "raw_bytes", "words", "sha256"}


class Totals:
    """Отпечатки всех полей и отдельно текстов. Порядок документов задан числовым id."""

    def __init__(self):
        self.documents = 0
        self.text_bytes = 0
        self.words = 0
        self.sources = Counter()
        self.all_hash = hashlib.sha256()
        self.text_hash = hashlib.sha256()

    def add(self, article):
        self.documents += 1
        if type(article.get("id")) is not int or article["id"] != self.documents:
            raise ValueError(f"Нарушена последовательность id у записи {self.documents}")
        if not SOURCE_FIELDS <= article.keys() or not article["text"] or not article["url"]:
            raise ValueError(f"Обязательное поле отсутствует у документа {self.documents}")
        body = article["text"].encode("utf-8")
        self.sources[article["source"]] += 1
        self.text_bytes += len(body)
        self.words += article["words"]
        # MongoDB может изменить порядок ключей объекта. Сортируем ключи рекурсивно.
        payload = json.dumps(article, ensure_ascii=False, sort_keys=True,
                             separators=(",", ":"), allow_nan=False).encode("utf-8")
        for digest, data in ((self.all_hash, payload), (self.text_hash, body)):
            digest.update(len(data).to_bytes(8, "big"))
            digest.update(data)

    def result(self):
        return dict(documents=self.documents, sources=dict(sorted(self.sources.items())),
                    text_utf8_bytes=self.text_bytes, words=self.words,
                    all_fields_sha256=self.all_hash.hexdigest(), texts_sha256=self.text_hash.hexdigest())


def archive_records(archive_stream, expected_count, target=None):
    """Первая загрузка и возобновление используют _id из корпуса. Повторный запуск сохраняет записи."""
    totals = Totals()
    pending, batch_bytes = [], 0
    with gzip.GzipFile(fileobj=archive_stream, mode="rb") as stream:
        for line in stream:
            article = json.loads(line.decode("utf-8"))
            if "_id" in article:
                raise ValueError("Исходный архив уже содержит зарезервированное поле MongoDB _id.")
            totals.add(article)
            if totals.documents > expected_count:
                raise ValueError(f"В архиве больше {expected_count} документов")
            if totals.documents == EXPECTED_COUNT and totals.all_hash.hexdigest() != LEGACY_FIELDS_SHA256:
                raise ValueError("Первые 100 000 документов расходятся с исходным корпусом")
            if target is not None:
                pending.append(UpdateOne({"_id": article["id"]}, {"$setOnInsert": article}, upsert=True))
                batch_bytes += len(line)
                if batch_bytes >= 6 * 1024**2 or len(pending) >= 300:
                    write_batch(target, pending)
                    pending, batch_bytes = [], 0
            if totals.documents % 10000 == 0:
                print(f"Архив: обработано {totals.documents}/{expected_count}", flush=True)
    if pending:
        write_batch(target, pending)
    if totals.documents != expected_count:
        raise ValueError(f"В архиве {totals.documents} документов вместо {expected_count}")
    return totals.result()


def write_batch(target, pending):
    try:
        target.bulk_write(pending, ordered=False)
    except BulkWriteError as error:
        # Не печатаем в консоль исходные многомегабайтные тексты из failed operation.
        codes = [item["code"] for item in error.details.get("writeErrors", [])]
        raise RuntimeError(f"Ошибка записи пакета, коды MongoDB {codes}") from None


def read_collection(collection):
    totals = Totals()
    with collection.find({}, sort=[("_id", 1)], hint="_id_", batch_size=80) as rows:
        for article in rows:
            key = article.pop("_id")
            if key != article.get("id"):
                raise ValueError(f"Ключ MongoDB отличается от исходного id: {key}")
            totals.add(article)
    return totals.result()


@contextmanager
def import_lock():
    """ОС освободит блокировку импорта и при аварийном завершении процесса."""
    lock_path = Path(tempfile.gettempdir()) / "MAI_IR_corpus_documents_import.lock"
    with lock_path.open("a+b") as lockfile:
        if lockfile.seek(0, 2) == 0:
            lockfile.write(b"L")
            lockfile.flush()
        lockfile.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(lockfile.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lockfile.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


def validate_cluster(client):
    status = client.admin.command("replSetGetStatus")
    members = {member["name"]: member["stateStr"] for member in status["members"] if member["health"] == 1}
    if (status["set"] != REPLICA_SET or set(members) != set(HOSTS)
            or sorted(members.values()) != ["PRIMARY", "SECONDARY", "SECONDARY"]):
        raise RuntimeError(f"Нужны три исправных узла {REPLICA_SET}, сейчас {members}")
    return members


def scan_member(host, name, expected_count):
    """Читаем все документы напрямую с конкретного mongod в порядке _id."""
    with MongoClient("mongodb://" + host, directConnection=True,
                     read_preference=ReadPreference.SECONDARY_PREFERRED,
                     serverSelectionTimeoutMS=15_000) as node:
        db = node[DATABASE]
        collection = db.get_collection(name, read_concern=ReadConcern("majority"))
        deadline = time.monotonic() + 180
        while collection.find_one({"_id": expected_count}, {"_id": 1}) is None:
            if time.monotonic() >= deadline:
                raise RuntimeError(f"Последний документ ещё не доступен на {host}")
            time.sleep(1)
        result = read_collection(collection)
        hello = node.admin.command("hello")
        stats = db.command("collStats", name, read_preference=ReadPreference.SECONDARY_PREFERRED)
        indexes = collection.index_information()
        if not (indexes.get("_id_", {}).get("key") == [("_id", 1)]
                and indexes.get("source_1", {}).get("key") == [("source", 1)]
                and indexes.get("url_1", {}).get("key") == [("url", 1)]
                and indexes["url_1"].get("unique")):
            raise RuntimeError(f"Отсутствуют обязательные индексы: {host}, {name}")
        uuid = next(db.list_collections(filter={"name": name}))["info"]["uuid"].hex()
        return dict(host=host, state="PRIMARY" if hello["isWritablePrimary"] else "SECONDARY",
                    collection_uuid=uuid,
                    storage_bytes=stats["storageSize"], data_bson_bytes=stats["size"],
                    index_bytes=stats["totalIndexSize"], **result)


def import_or_verify(mode, archive, report_path, expected_count, expected_sha256):
    started = datetime.now(timezone.utc).isoformat()
    if report_path and report_path.resolve() == archive.resolve():
        raise ValueError("Пути исходного архива и отчёта должны различаться")
    with archive.open("rb") as stream, MongoClient(URI, serverSelectionTimeoutMS=15_000) as client:
        initial = os.fstat(stream.fileno())
        value = hashlib.file_digest(stream, "sha256").hexdigest()
        if expected_sha256 and value != expected_sha256.lower():
            raise ValueError(f"Контрольная сумма архива расходится с ожидаемой: {value}")
        stream.seek(0)
        if expected_count is None:
            expected_count = EXPECTED_COUNT if value == ARCHIVE_SHA256 else EXTENDED_COUNT
        if (value == ARCHIVE_SHA256) != (expected_count == EXPECTED_COUNT):
            raise ValueError("Контрольная сумма старого архива и запрошенная версия не согласованы")
        name = COLLECTION if expected_count == EXPECTED_COUNT else EXTENDED_COLLECTION
        roles = validate_cluster(client)
        version = client.server_info()["version"]
        db = client.get_database(DATABASE, write_concern=MAJORITY, read_concern=ReadConcern("majority"))
        legacy = next(db.list_collections(filter={"name": COLLECTION}), None)
        exists = name in db.list_collection_names()
        if mode == "verify" and not exists:
            raise RuntimeError(f"Сначала запустите импорт в {DATABASE}.{name}")
        read_name = name
        if mode == "import" and not exists:
            read_name = "loading_" + (value[:16] if expected_count == EXPECTED_COUNT else value)
            stage = db.get_collection(read_name, write_concern=IMPORT_WRITE)
            print(f"Загрузка на {roles} в {DATABASE}.{read_name}, w=3, journal=true", flush=True)
            expected = archive_records(stream, expected_count, stage)
            stage.create_index("source")
            stage.create_index("url", unique=True)
        else:
            print(f"Чтение архива и сверка существующей {DATABASE}.{name}", flush=True)
            expected = archive_records(stream, expected_count)
        final = os.fstat(stream.fileno())
        stream.close()
        if (initial.st_size, initial.st_mtime_ns) != (final.st_size, final.st_mtime_ns):
            raise RuntimeError("Архив изменился во время чтения")
        print("Проверка всех полей на каждом из трёх узлов", flush=True)
        with ProcessPoolExecutor(max_workers=3) as pool:
            checked = list(pool.map(scan_member, HOSTS, repeat(read_name), repeat(expected_count)))
        for member in checked:
            if any(member[key] != expected[key] for key in expected):
                raise RuntimeError(f"Содержимое {member['host']} расходится с архивом.")
        if len({member["collection_uuid"] for member in checked}) != 1:
            raise RuntimeError("UUID прочитанных коллекций различается на репликах")
        if read_name != name:
            stage.rename(name, dropTarget=False)
        # rename сохраняет UUID; связываем проверенную коллекцию с конечным именем на каждом узле.
        for member in checked:
            with MongoClient("mongodb://" + member["host"], directConnection=True,
                             read_preference=ReadPreference.SECONDARY_PREFERRED,
                             serverSelectionTimeoutMS=15_000) as node:
                local_db = node[DATABASE]
                info = next(local_db.list_collections(filter={"name": name}), None)
                if not info or info["info"]["uuid"].hex() != member["collection_uuid"]:
                    raise RuntimeError(f"Имя {name} ещё не видно на {member['host']}. Повторите verify")
                if name == EXTENDED_COLLECTION:
                    old = next(local_db.list_collections(filter={"name": COLLECTION}), None)
                    if legacy and (not old or old["info"]["uuid"] != legacy["info"]["uuid"]):
                        raise RuntimeError(f"UUID исходной коллекции изменился на {member['host']}")
                    if old:
                        member["legacy_uuid"] = old["info"]["uuid"].hex()
                        member["legacy_documents"] = local_db[COLLECTION].count_documents({}, hint="_id_")
                    else:
                        member["legacy_documents"] = 0
        validate_cluster(client)
        indexes = db[name].index_information()
        report = dict(started_utc=started, verified_utc=datetime.now(timezone.utc).isoformat(),
                      mongodb=version, replica_set=REPLICA_SET, uri=URI, namespace=f"{DATABASE}.{name}",
                      source_file=archive.name, source_path=str(archive.resolve()), archive_bytes=initial.st_size, archive_sha256=value,
                      first_100k_all_fields_sha256=LEGACY_FIELDS_SHA256,
                      write_concern={"w": 3, "j": True}, indexes=list(indexes),
                      source=expected, members=checked)
        if report_path:
            path = report_path.resolve()
            with tempfile.NamedTemporaryFile("w", dir=path.parent, encoding="utf-8",
                                             suffix=".tmp", delete=False) as out:
                json.dump(report, out, ensure_ascii=False, indent=2)
                out.write("\n")
            os.replace(out.name, path)
        print(json.dumps(report, ensure_ascii=False, indent=2))


def show(doc_id, expected_count=None):
    with MongoClient(URI, serverSelectionTimeoutMS=15_000) as client:
        name = COLLECTION
        if expected_count == EXTENDED_COUNT or (expected_count is None and EXTENDED_COLLECTION in client[DATABASE].list_collection_names()):
            name = EXTENDED_COLLECTION
        print("MongoDB", client.server_info()["version"], "| replica set", REPLICA_SET)
        for host, role in validate_cluster(client).items():
            # Прямое соединение гарантирует, что число получено от указанного mongod.
            with MongoClient("mongodb://" + host, directConnection=True,
                             read_preference=ReadPreference.SECONDARY_PREFERRED,
                             serverSelectionTimeoutMS=15_000) as node:
                local = node[DATABASE].get_collection(name, read_concern=ReadConcern("majority"))
                count = local.count_documents({}, hint="_id_")
                print(f"  {host}  {role}  {count} документов")
        collection = client[DATABASE][name]
        print(f"{collection.full_name}: {collection.count_documents({}, hint='_id_')} документов")
        for row in collection.aggregate([{"$group": {"_id": "$source", "count": {"$sum": 1}}}, {"$sort": {"_id": 1}}], hint="source_1"):
            print(row["_id"], row["count"])
        article = collection.find_one({"_id": doc_id})
        if article is None:
            raise ValueError(f"Документ {doc_id} отсутствует")
        body = article.pop("text")
        print("Пример документа")
        for field in ("id", "source", "source_id", "title", "url", "words"):
            print(f"  {field}: {article[field]}")
        print(f"Текст: {len(body.encode('utf-8'))} байт UTF-8. Начало:", " ".join(body[:380].split()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("import", "verify", "show"))
    parser.add_argument("--archive", type=Path, default=ARCHIVE)
    parser.add_argument("--count", type=int, choices=(EXPECTED_COUNT, EXTENDED_COUNT),
                        help="версия корпуса; show по умолчанию показывает последнюю опубликованную")
    parser.add_argument("--archive-sha256", help="проверить SHA-256 архива до загрузки")
    parser.add_argument("--id", type=int, default=55646)
    parser.add_argument("--report", type=Path, help="Сохранить полный результат сравнения в JSON")
    args = parser.parse_args()
    if args.mode == "show":
        show(args.id, args.count)
    elif args.mode == "import":
        with import_lock():
            import_or_verify(args.mode, args.archive, args.report, args.count, args.archive_sha256)
    else:
        import_or_verify(args.mode, args.archive, args.report, args.count, args.archive_sha256)

