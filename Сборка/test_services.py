"""Временные HTTP и MongoDB для сквозных тестов поискового робота LR2."""

from hashlib import sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
from threading import Thread
import time
from urllib.parse import unquote, urlsplit

from pymongo import MongoClient
from pymongo.errors import PyMongoError
import yaml


# Часть 1. В input.txt описаны параметры обхода и все страницы учебного сайта.
def read_site(input_file, site_dir):
    site_dir.mkdir()
    pages = {}
    settings = {"источник": [], "обход": []}
    for line in Path(input_file).read_text(encoding="utf-8-sig").splitlines():
        field, _, value = line.partition("\t")
        if field in settings:
            settings[field].append(value)
        elif field == "файл":
            name, content = value.split("\t", 1)
            path = (site_dir / name).resolve()
            if site_dir not in path.parents or path in pages.values():
                raise ValueError(f"Недопустимый или повторный путь страницы: {name}")
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content.replace("\\n", "\n").encode("utf-8"))
            pages["/" + name] = path

    source = yaml.safe_load("\n".join(settings["источник"]))
    logic = yaml.safe_load("\n".join(settings["обход"]))
    return pages, source, logic


def make_http_server(pages):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            path = pages.get(unquote(urlsplit(self.path).path))
            if path is None:
                self.send_error(404)
                return
            body = path.read_bytes()
            # ETag вычисляем из всех байтов файла. При прежней версии отправим 304 без HTML.
            etag = '"' + sha256(body).hexdigest() + '"'
            if self.headers.get("If-None-Match") == etag:
                self.send_response(304)
                self.end_headers()
                return
            self.send_response(200)
            content_type = "text/html; charset=utf-8"
            if path.suffix.lower() == ".txt":
                content_type = "text/plain"
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("ETag", etag)
            self.end_headers()
            self.wfile.write(body)

    return ThreadingHTTPServer(("127.0.0.1", 0), Handler)


# Часть 2. Подготовка окружения для одного прогона.
# Система сама выдаёт свободные порты. Тестовый YAML указывает только на локальные службы.
def write_test_config(work_dir, mongo_uri, http_port, source, logic):
    host = f"127.0.0.1:{http_port}"
    # К стартовым путям из input.txt добавляем адрес временного HTTP-сервера.
    seeds = [f"http://{host}/{path.lstrip('/')}" for path in source["seeds"]]
    config = {
        "db": {"uri": mongo_uri, "name": "crawler_test"},
        "logic": logic,
        "sources": [dict(source, hosts=[host], scheme="http", seeds=seeds)],
    }
    (work_dir / "test.yaml").write_text(yaml.safe_dump(config), encoding="utf-8")


def wait_for_mongo(process, mongo_uri, log_path):
    with MongoClient(mongo_uri, serverSelectionTimeoutMS=500) as client:
        for attempt in range(50):
            if process.poll() is not None:
                last_messages = log_path.read_text()[-1500:]
                raise RuntimeError("mongod завершился до запуска: " + last_messages)
            try:
                client.admin.command("ping")
                return
            except PyMongoError:
                time.sleep(0.1)
    raise TimeoutError("MongoDB не запустилась")


def run_with_services(executable, input_file):
    mongod = os.getenv("IR_MONGOD") or shutil.which("mongod")
    if not mongod:
        raise FileNotFoundError("Укажите путь к mongod.exe в IR_MONGOD или PATH.")
    with tempfile.TemporaryDirectory(dir=os.environ["IR_WORK"]) as directory:
        work_dir = Path(directory)
        mongo_data = work_dir / "mongo"
        mongo_data.mkdir()

        with socket.socket() as available_port:
            available_port.bind(("127.0.0.1", 0))
            mongo_port = available_port.getsockname()[1]
        mongo_uri = f"mongodb://127.0.0.1:{mongo_port}"
        log_path = work_dir / "mongo.log"
        pages, source, logic = read_site(input_file, work_dir.resolve() / "site")
        with make_http_server(pages) as site, log_path.open("wb") as log:
            write_test_config(work_dir, mongo_uri, site.server_port, source, logic)
            mongo_command = [
                mongod,
                "--dbpath",
                str(mongo_data),
                "--port",
                str(mongo_port),
                "--bind_ip",
                "127.0.0.1",
                "--wiredTigerCacheSizeGB",
                "0.25",
                "--setParameter",
                "diagnosticDataCollectionEnabled=false",
            ]
            mongo_process = subprocess.Popen(
                mongo_command,
                stdout=log,
                stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NO_WINDOW,
            )
            # Сначала база принимает ping. Затем запускаем сайт и проверяющий процесс C++.
            # При выходе по любой причине останавливаем обе службы до удаления их файлов.
            try:
                wait_for_mongo(mongo_process, mongo_uri, log_path)
                http_thread = Thread(target=site.serve_forever, daemon=True)
                http_thread.start()
                try:
                    env = dict(os.environ, IR_WORK=str(work_dir), IR_TEST_URI=mongo_uri)
                    command = [executable, input_file, "--local-site"]
                    completed = subprocess.run(command, env=env, timeout=100)
                    return completed.returncode
                finally:
                    site.shutdown()
                    http_thread.join()
            finally:
                mongo_process.terminate()
                mongo_process.wait(timeout=15)


# Часть 3. C++-проверки просят прервать процесс, состарить запись или прочитать базу.
# Сначала сверяем путь к файлам MongoDB с временной папкой текущего запуска.
def inspect(command):
    work = Path(os.environ["IR_WORK"])
    with MongoClient(os.environ["IR_TEST_URI"], serverSelectionTimeoutMS=1500) as client:
        storage = client.admin.command("getCmdLineOpts")["parsed"]["storage"]["dbPath"]
        if Path(storage).resolve() != (work / "mongo").resolve():
            raise RuntimeError("Эта MongoDB не принадлежит временному тестовому каталогу.")
        db = client["crawler_test"]
        if command == "interrupt":
            cmd = [sys.executable, "-X", "utf8", "program.py", str(work / "test.yaml")]
            proc = subprocess.Popen(
                cmd, stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW
            )
            try:
                deadline = time.monotonic() + 10
                # Для проверки восстановления останавливаем робота именно после перехода new → work.
                while time.monotonic() < deadline:
                    item = db.queue.find_one({"status": "work"})
                    if item:
                        proc.kill()
                        proc.wait(timeout=5)
                        item = db.queue.find_one({"_id": item["_id"]})
                        print("after kill:", urlsplit(item["url"]).path, item["status"])
                        return
                    time.sleep(0.01)
                raise TimeoutError("робот не взял страницу из очереди")
            finally:
                if proc.poll() is None:
                    proc.kill()
                proc.wait(timeout=5)
        elif command == "expire":
            # Переносим время последней проверки в прошлое вместо ожидания суток.
            result = db.documents.update_many({}, {"$set": {"checked_at": 1}})
            print("expired:", result.modified_count)
        elif command == "inspect":
            for row in db.queue.find().sort("url"):
                print(
                    "QUEUE", urlsplit(row["url"]).path, row["depth"], row["kind"], row["status"]
                )
            for row in db.documents.find().sort("url"):
                print(
                    "DOC",
                    urlsplit(row["url"]).path,
                    row["source"],
                    row["crawled_at"],
                    row["html"],
                    sep="\t",
                )
        else:
            raise ValueError(command)


if __name__ == "__main__":
    if sys.argv[1] == "start":
        raise SystemExit(run_with_services(*sys.argv[2:]))
    inspect(sys.argv[1])
