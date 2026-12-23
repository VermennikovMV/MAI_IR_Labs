"""LR7. Выгрузить полные документы и обратные списки в текстовые таблицы."""
import argparse
import csv
import gzip
import json
import mmap
import os
import shutil
import struct
import sys
import tempfile
from pathlib import Path

LAB = Path(__file__).resolve().parent
sys.path.insert(0, str(LAB.parent))
from LR1.program import index_fields

DIRECT_HEADER = struct.Struct("<8sIIQ")
INVERTED_HEADER = struct.Struct("<8sIIIIQQQ")
CARD = struct.Struct("<III")
TERM = struct.Struct("<IIQ")
UTF8_BOM = b"\xef\xbb\xbf"
DIRECT = "Прямой индекс.txt"
INVERTED_RAW = "Обратный индекс — словоформы.txt"
INVERTED_STEM = "Обратный индекс — основы.txt"


def inverted_header(data, expected_flags, doc_count, fingerprint):
    magic, version, flags, docs, terms, cards_id, lists_at, end = INVERTED_HEADER.unpack_from(data)
    if (magic, version, flags) != (b"IRBOOL2\0", 2, expected_flags):
        raise ValueError("Неверный формат или режим нормализации обратного индекса")
    if (docs, cards_id) != (doc_count, fingerprint):
        raise ValueError("Прямой и обратный индексы относятся к разным наборам документов")
    if not INVERTED_HEADER.size <= lists_at <= end == len(data):
        raise ValueError("Смещения секций выходят за границы файла")
    return terms, lists_at


def write_full_documents(data, doc_count, corpus, output):
    # Четвёртое поле записи — текст документа целиком.
    # csv.writer сохраняет кавычки, табуляцию и переводы строк внутри поля.
    table = csv.writer(output, delimiter="\t", lineterminator="\r\n")
    table.writerow(("docID", "Заголовок", "URL", "Полный текст"))
    at = DIRECT_HEADER.size
    opener = gzip.open if corpus.suffix == ".gz" else open
    with opener(corpus, "rb") as source:
        for doc_id in range(1, doc_count + 1):
            number, title_size, url_size = CARD.unpack_from(data, at)
            at += CARD.size
            split = at + title_size
            end = split + url_size
            if number != doc_id or end > len(data):
                raise ValueError(f"Повреждена карточка документа {doc_id}")
            line = source.readline()
            if not line:
                raise ValueError(f"В корпусе отсутствует документ {doc_id}")
            article = json.loads(line)
            title, url, _ = index_fields(article, doc_id)
            if data[at:split] != title.encode("utf-8") or data[split:end] != url.encode("utf-8"):
                raise ValueError(f"У документа {doc_id} в индексе и корпусе разные заголовки или URL")
            table.writerow((doc_id, title, url, article["text"]))
            at = end
        if at != len(data) or source.read(1):
            raise ValueError("Число документов в прямом индексе расходится с корпусом")


def write_lists(data, term_count, lists_at, column, output):
    output.write(UTF8_BOM + (column + "\tНомера документов (docID)\n").encode())
    at = INVERTED_HEADER.size
    list_start = lists_at
    for _ in range(term_count):
        word_size, count, offset = TERM.unpack_from(data, at)
        at += TERM.size
        word_end = at + word_size
        list_end = list_start + 4 * count
        if not word_size or word_end > lists_at or offset != list_start - lists_at or list_end > len(data):
            raise ValueError("Повреждена запись обратного индекса")
        ids = struct.unpack_from(f"<{count}I", data, list_start)
        output.write(data[at:word_end] + b"\t" + " ".join(map(str, ids)).encode("ascii") + b"\n")
        at = word_end
        list_start = list_end
    if at != lists_at or list_start != len(data):
        raise ValueError("Число записей не совпало с длиной секции")


def write_examples(full, directory, doc_count):
    # Берём полные списки трёх слов из выгрузки. У каждого есть документы,
    # общие с другим словом, поэтому один docID можно найти в обоих файлах.
    preferred = ("предкрылки", "радиаторами", "четырехлопастным")
    selected = {}
    fallback = {}
    with (full / INVERTED_RAW).open(encoding="utf-8-sig") as source:
        next(source)
        for line in source:
            word, ids = line.rstrip("\n").split("\t", 1)
            if word in preferred and len(ids.split()) <= 5:
                selected[word] = ids.split()
                if len(selected) == len(preferred):
                    break
            elif len(fallback) < len(preferred) and len(ids) <= 32:
                fallback[word] = ids.split()
    # На другом корпусе подбираем короткие списки из его собственного словаря.
    for word, ids in fallback.items():
        if len(selected) < len(preferred):
            selected[word] = ids

    wanted = {number for ids in selected.values() for number in ids}
    # Сначала в примере видны все номера, названия и ссылки; ниже — тексты этих же записей.
    csv.field_size_limit(256 * 1024 * 1024)
    with (full / DIRECT).open(encoding="utf-8-sig", newline="") as source, \
            (directory / DIRECT).open("w", encoding="utf-8-sig", newline="") as out, \
            tempfile.TemporaryFile(mode="w+", encoding="utf-8", newline="", dir=directory) as bodies:
        rows = csv.reader(source, delimiter="\t")
        next(rows)
        print("Прямой индекс", "Номер документа → заголовок, URL и полный текст", sep="\n", file=out)
        print(f"Всего документов в корпусе: {doc_count:,}.".replace(",", " "), file=out)
        for number, title, url, body in rows:
            if number in wanted:
                print(f"\n{number}   {title}\n      {url}", file=out)
                bodies.write(f"Документ {number}. {title}\n{body}\n\n")
                wanted.remove(number)
                if not wanted:
                    break
        if wanted:
            raise ValueError("В списках встретился номер документа без карточки")
        print("\nПолные тексты документов\n", file=out)
        bodies.seek(0)
        shutil.copyfileobj(bodies, out)
    with (directory / "Обратный индекс.txt").open("w", encoding="utf-8-sig") as out:
        print("Обратный индекс", "Словоформа → номера документов", sep="\n", file=out)
        print("Для каждого слова приведены все совпадения в корпусе.\n", file=out)
        for word, ids in sorted(selected.items()):
            print(f"{word} → {', '.join(ids)}", file=out)


def export(source, destination, corpus):
    full = destination / "Полные индексы"
    full.mkdir(parents=True, exist_ok=True)
    with (
        (source / DIRECT).with_suffix(".bin").open("rb") as direct_file,
        (source / INVERTED_RAW).with_suffix(".bin").open("rb") as raw_file,
        (source / INVERTED_STEM).with_suffix(".bin").open("rb") as stem_file,
        mmap.mmap(direct_file.fileno(), 0, access=mmap.ACCESS_READ) as direct,
        mmap.mmap(raw_file.fileno(), 0, access=mmap.ACCESS_READ) as raw,
        mmap.mmap(stem_file.fileno(), 0, access=mmap.ACCESS_READ) as stem,
    ):
        magic, version, docs, fingerprint = DIRECT_HEADER.unpack_from(direct)
        if (magic, version) != (b"IRDOCS1\0", 1):
            raise ValueError("Неверный формат прямого индекса")
        raw_terms, raw_lists = inverted_header(raw, 0, docs, fingerprint)
        stem_terms, stem_lists = inverted_header(stem, 3, docs, fingerprint)
        with tempfile.TemporaryDirectory(dir=destination) as folder:
            staging = Path(folder)
            tables = staging / full.name
            tables.mkdir()
            with (tables / DIRECT).open("w", encoding="utf-8-sig", newline="") as out:
                write_full_documents(direct, docs, corpus, out)
            with (tables / INVERTED_RAW).open("wb") as out:
                write_lists(raw, raw_terms, raw_lists, "Словоформа", out)
            with (tables / INVERTED_STEM).open("wb") as out:
                write_lists(stem, stem_terms, stem_lists, "Основа", out)
            write_examples(tables, staging, docs)
            names = [Path(full.name) / n for n in (DIRECT, INVERTED_RAW, INVERTED_STEM)]
            names.extend([Path(DIRECT), Path("Обратный индекс.txt")])
            # Сначала пишем все строки. Если целевой файл открыт в редакторе и Windows
            # запрещает замену, восстанавливаем уже заменённые файлы этой операции.
            replaced = []
            try:
                for name in names:
                    target = destination / name
                    backup = (staging / name).with_suffix(".bak")
                    if target.exists():
                        os.link(target, backup)
                    os.replace(staging / name, target)
                    replaced.append(name)
            except OSError:
                for name in reversed(replaced):
                    backup = (staging / name).with_suffix(".bak")
                    if backup.exists():
                        os.replace(backup, destination / name)
                    else:
                        (destination / name).unlink()
                raise
    print(f"{destination}: {docs} полных документов, {raw_terms} словоформ, {stem_terms} основ.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=LAB / "Булевы индексы")
    parser.add_argument("--output", type=Path, default=LAB, help="папка лабораторной для записи двух примеров и полных таблиц")
    parser.add_argument("--corpus", type=Path, default=LAB.parent / "LR1/Корпус/corpus.jsonl.gz",
                        help="корпус JSONL или JSONL.GZ в порядке docID")
    args = parser.parse_args()
    export(args.source, args.output, args.corpus)
