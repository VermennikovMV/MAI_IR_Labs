# LR2. Как проследить один URL
# Начните с main в конце файла. При запуске «python program.py config.yaml» она вызывает crawl.
# Затем читайте worker → process → save_doc или enqueue. Это путь одной страницы через робота.
# Пример из теста: каталог catalog.html содержит два якоря на wing.html. После удаления #якоря
# оба ведут к одному URL. В queue остаётся одна задача, в documents — одна загруженная статья.
# Для показа очереди начните с show_queue. Управление тремя узлами собрано ниже, в разделе 7.
"""Поисковый робот LR2. Запуск обхода: python program.py config.yaml. Показ очереди: python program.py --demo."""

import argparse
from contextlib import contextmanager, ExitStack
from datetime import datetime, timezone
import hashlib
from html import escape
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import re
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time
from urllib import robotparser
from urllib.parse import (
    parse_qs,
    parse_qsl,
    quote,
    unquote,
    urlencode,
    urljoin,
    urlsplit,
    urlunsplit,
)
from uuid import uuid4
import webbrowser

from bs4 import BeautifulSoup
from pymongo import MongoClient, ReadPreference, UpdateOne
from pymongo.errors import AutoReconnect, OperationFailure, PyMongoError
from pymongo.read_concern import ReadConcern
from pymongo.write_concern import WriteConcern
import requests
import yaml


# 1. Настройки источников и адреса страниц
# config.yaml задаёт db (подключение и коллекции), logic (тайм-аут, задержка, срок перепроверки)
# и sources. У источника есть стартовые адреса, разрешённые хосты и правила для двух типов URL.
# hub — каталог, из которого узнаём следующие адреса. doc — документ, чей HTML надо сохранить.


PATH_SAFE = "/:@!$&'()*+,;=-._~"
QUERY_SAFE = ":/@!$'()*,;-._~"

# Потоки используют общий сигнал остановки. Правила robots.txt храним один раз на хост.
stop_event = threading.Event()
robots = {}
robots_lock = threading.Lock()

config = None
sources = []
hosts = {}
documents = None
queue = None


# Правила отбора из YAML компилируем один раз перед обходом.
def load_config(path):
    with open(path, encoding="utf-8") as config_file:
        settings = yaml.safe_load(config_file)
    for source in settings["sources"]:
        source["hub_re"] = [re.compile(expression) for expression in source.get("hub", [])]
        source["doc_re"] = [re.compile(expression) for expression in source.get("doc", [])]
        source["skip_re"] = [re.compile(expression) for expression in source.get("exclude", [])]
        source.setdefault("scheme", "https")
        source.setdefault("max_depth", 100)
        source.setdefault("limit", 0)
        source.setdefault("links_from", {})
    return settings


# Например, /wing.html#one и /wing.html#two дадут один и тот же URL.
def norm_url(link, base=None):
    try:
        full = urljoin(base, link.strip()) if base else link.strip()
        parts = urlsplit(full)
    except ValueError:
        return None, None
    scheme = parts.scheme.lower()
    if scheme not in ("http", "https"):
        return None, None
    netloc = parts.netloc.lower().split("@")[-1]
    if (scheme == "http" and netloc.endswith(":80")) or (
        scheme == "https" and netloc.endswith(":443")
    ):
        netloc = netloc.rsplit(":", 1)[0]
    source = hosts.get(netloc)
    if source is None:
        return None, None

    # Разные написания пути должны попасть в одну запись очереди. При сборке URL
    # отбрасываем фрагмент после #: он указывает на место внутри той же страницы.
    path = unquote(parts.path) or "/"
    path = re.sub(r"/{2,}", "/", path)
    while "/./" in path:
        path = path.replace("/./", "/")
    query_params = []
    if not source.get("drop_query"):
        query_params = parse_qsl(parts.query, keep_blank_values=True)
    if source.get("mediawiki") and path.endswith("/index.php"):
        for name, value in query_params:
            if name == "title":
                path = "/wiki/" + value.replace(" ", "_")
        query_params = [(name, value) for name, value in query_params if name != "title"]
    ignored_params = source.get("drop_params", [])
    query_params = sorted(
        (name, value) for name, value in query_params if name not in ignored_params
    )

    path = quote(path, safe=PATH_SAFE)
    query = urlencode(query_params, quote_via=quote, safe=QUERY_SAFE)
    normalized_url = urlunsplit((source["scheme"], source["hosts"][0], path, query, ""))
    return normalized_url, source


# Порядок важен: сначала исключения, затем каталоги, затем документы.
def classify(url, source):
    text = unquote(url)
    for pattern in source["skip_re"]:
        if pattern.search(text):
            return None
    for pattern in source["hub_re"]:
        if pattern.search(text):
            return "hub"
    for pattern in source["doc_re"]:
        if pattern.search(text):
            return "doc"
    return None


# 2. Что разрешил сайт и как прочитать полученный HTML
# robots.txt содержит ограничения на URL и иногда минимальную задержку для робота.
# Перед запросом к странице эти правила ищет process. Блокировка защищает общий кэш от потоков.
def get_robots(url, session):
    parts = urlsplit(url)
    site_root = parts.scheme + "://" + parts.netloc
    with robots_lock:
        if site_root in robots:
            return robots[site_root]
    rules = robotparser.RobotFileParser()
    try:
        response = session.get(site_root + "/robots.txt", timeout=config["logic"]["timeout"])
        if response.status_code == 200:
            lines = []
            for line in response.text.splitlines():
                match = re.match(r"\s*(allow|disallow)\s*:\s*(.*)$", line, re.I)
                if match:
                    line = match.group(1) + ": " + unquote(match.group(2).strip())
                lines.append(line)
            rules.parse(lines)
        elif 400 <= response.status_code < 500:
            rules.allow_all = True
        else:
            return None
    except requests.RequestException:
        return None
    with robots_lock:
        robots[site_root] = rules
    return rules


# Кодировку ищем в HTTP-заголовке, затем в HTML-метатеге. В последнюю очередь берём настройку сайта.
def decode_html(response, fallback="utf-8"):
    response_bytes = response.content
    encoding = None
    match = re.search(r"charset=[\"']?([\w-]+)", response.headers.get("Content-Type", ""), re.I)
    if match:
        encoding = match.group(1)
    if not encoding:
        match = re.search(rb"<meta[^>]+charset=[\"']?([\w-]+)", response_bytes[:4096], re.I)
        if match:
            encoding = match.group(1).decode("ascii")
    if not encoding:
        encoding = fallback
    try:
        return response_bytes.decode(encoding, errors="replace"), encoding.lower()
    except LookupError:
        return response_bytes.decode("utf-8", errors="replace"), "utf-8"


# Обходим только HTML-блоки из настроек сайта, чтобы меню не привело к обходу посторонних разделов.
def extract_links(soup, base, source, kind):
    selector = source["links_from"].get(kind)
    if not selector:
        return []
    if selector == "*":
        anchors = soup.find_all("a", href=True)
    else:
        anchors = []
        for block in soup.select(selector):
            anchors.extend(block.find_all("a", href=True))
    skip = source.get("skip_class")
    found_links = []
    for anchor in anchors:
        if skip and (skip in (anchor.get("class") or []) or anchor.find_parent(class_=skip)):
            continue
        url, link_source = norm_url(anchor["href"], base)
        if url is None or link_source is not source:
            continue
        link_kind = classify(url, source)
        if link_kind:
            found_links.append((url, link_kind))
    return found_links


# 3. Как адрес попадает в очередь и как хранится статья
# В queue одна запись на нормализованный URL. Статус new означает «ожидает», work — «в работе»,
# done — «обработан». В отдельной коллекции documents храним HTML и метаданные самой статьи.
# У пагинации меняются параметры после ?, но путь остаётся прежним: глубина не растёт.
def enqueue(links, source, depth, page_url):
    page_path = urlsplit(page_url).path
    updates = []
    for url, kind in links:
        next_depth = depth
        if urlsplit(url).path != page_path:
            next_depth += 1
        if kind == "hub" and next_depth > source["max_depth"]:
            continue
        new_item = {
            "url": url,
            "source": source["name"],
            "kind": kind,
            "depth": next_depth,
            "status": "new",
            "tries": 0,
            "added_at": int(time.time()),
        }
        # upsert создаёт строку при первом обнаружении. $setOnInsert сохраняет её прежнюю
        # глубину и статус при повторной ссылке на этот URL.
        updates.append(UpdateOne({"url": url}, {"$setOnInsert": new_item}, upsert=True))
    if updates:
        queue.bulk_write(updates, ordered=False)


# Завершает обработку записи item указанным статусом и необязательным пояснением info.
def mark(item, status, info=None):
    update = {"$set": {"status": status, "done_at": int(time.time())}, "$unset": {"recrawl": ""}}
    if info is not None:
        update["$set"]["info"] = info
    queue.update_one({"_id": item["_id"]}, update)


# Возвращает item в очередь или фиксирует ошибку после исчерпания попыток.
def retry(item, info):
    if item.get("tries", 0) + 1 >= config["logic"]["max_tries"]:
        mark(item, "error", info)
        return "error"
    queue.update_one(
        {"_id": item["_id"]}, {"$set": {"status": "new", "info": info}, "$inc": {"tries": 1}}
    )
    return "retry"


# Сравниваем всю сохраняемую HTML-страницу, включая заголовок, ссылки и атрибуты.
def save_doc(url, source, html, encoding, response):
    # checked_at — когда мы сверили версию. crawled_at — когда сохранили новый HTML.
    # Поэтому ответ «без изменений» сдвигает только первую метку.
    now = int(time.time())
    digest = hashlib.sha256(html.encode("utf-8")).hexdigest()
    meta = {
        "checked_at": now,
        "etag": response.headers.get("ETag"),
        "last_modified": response.headers.get("Last-Modified"),
        "html_sha256": digest,
    }
    previous = documents.find_one({"url": url}, {"html_sha256": 1})
    same = previous is not None and previous.get("html_sha256") == digest
    if previous and "html_sha256" not in previous:
        # У старых записей хеш относился к видимому тексту. Один раз сверяем сам HTML.
        same = documents.find_one({"_id": previous["_id"], "html": html}, {"_id": 1}) is not None
    if not same:
        meta.update(url=url, html=html, source=source["name"], crawled_at=now, encoding=encoding)
    documents.update_one({"url": url}, {"$set": meta, "$unset": {"hash": ""}}, upsert=True)
    if same:
        return "same"
    if previous:
        return "changed"
    return "new"


# 4. Обработка одного URL. Вход — запись из queue. Выход — статус для строки журнала.
# Проверяем правила, отправляем HTTP-запрос, разбираем ответ и только затем меняем базу.
def process(item, source, session):
    url = item["url"]
    if not item.get("recrawl") and classify(url, source) is None:
        mark(item, "skip", "exclude")
        return "skip"
    rules = get_robots(url, session)
    if rules is None:
        return retry(item, "robots.txt недоступен")
    if not rules.can_fetch(config["logic"]["user_agent"], url):
        mark(item, "robots")
        return "robots"

    # Если сервер поддерживает ETag или Last-Modified, он может вернуть 304 без тела.
    # При ответе 200 откроем HTML и сверим его SHA-256 с сохранённой версией.
    headers = {}
    if item["kind"] == "doc":
        old = documents.find_one({"url": url}, {"etag": 1, "last_modified": 1, "html_sha256": 1})
        # Старый ETag мог относиться к версии, чей HTML ещё не сохранился.
        if old and old.get("html_sha256"):
            if old.get("etag"):
                headers["If-None-Match"] = old["etag"]
            if old.get("last_modified"):
                headers["If-Modified-Since"] = old["last_modified"]
    try:
        response = session.get(
            url, headers=headers, timeout=config["logic"]["timeout"], allow_redirects=False
        )
    except requests.RequestException as e:
        return retry(item, type(e).__name__)

    if response.status_code in (301, 302, 303, 307, 308):
        target, target_source = norm_url(response.headers.get("Location", ""), url)
        kind = None
        if target and target_source is source:
            kind = classify(target, source)
        if kind is None or target == url:
            mark(item, "skip", "redirect " + str(response.headers.get("Location")))
            return "skip"
        queue.update_one(
            {"url": target},
            {
                "$setOnInsert": {
                    "url": target,
                    "source": source["name"],
                    "kind": kind,
                    "depth": item.get("depth", 0),
                    "status": "new",
                    "tries": 0,
                    "added_at": int(time.time()),
                }
            },
            upsert=True,
        )
        mark(item, "redirect", target)
        return "redirect"
    if response.status_code == 304:
        if not headers:
            return retry(item, "304 без условного запроса")
        documents.update_one({"url": url}, {"$set": {"checked_at": int(time.time())}})
        mark(item, "done", "304")
        return "304"
    if response.status_code == 429 or response.status_code >= 500:
        return retry(item, str(response.status_code))
    if response.status_code != 200:
        mark(item, "error", str(response.status_code))
        return str(response.status_code)
    if "html" not in response.headers.get("Content-Type", "html"):
        mark(item, "skip", response.headers.get("Content-Type"))
        return "skip"

    html, encoding = decode_html(response, source.get("fallback_encoding", "utf-8"))
    soup = BeautifulSoup(html, "lxml")

    final = url
    canon = soup.find("link", rel="canonical")
    if canon and canon.get("href"):
        canonical_url, canonical_source = norm_url(canon["href"], url)
        if canonical_url and canonical_source is source:
            final = canonical_url
    if final != url:
        if classify(final, source) is None:
            mark(item, "skip", "-> " + final)
            return "skip"
        if (
            item["kind"] == "doc"
            and not item.get("recrawl")
            and documents.count_documents({"url": final}, limit=1)
        ):
            mark(item, "dup", final)
            return "dup"
        queue.update_one(
            {"url": final},
            {
                "$set": {"status": "done"},
                "$setOnInsert": {
                    "source": source["name"],
                    "kind": item["kind"],
                    "depth": item.get("depth", 0),
                    "tries": 0,
                },
            },
            upsert=True,
        )

    result = "hub"
    if item["kind"] == "doc":
        result = save_doc(final, source, html, encoding, response)
        if result == "new":
            source["count"] += 1
    links = extract_links(soup, url, source, item["kind"])
    enqueue(links, source, item.get("depth", 0), final)
    details = result
    if final != url:
        details += " -> " + final
    mark(item, "done", details)
    return result


# 5. Цикл обхода, остановка и повторная проверка
# На каждый источник приходится один поток. Он забирает следующий URL, выдерживает задержку
# этого сайта и вызывает process. При включённом forever планировщик возвращает старые статьи в очередь.
def source_delay(source, session):
    delay = source.get("delay", config["logic"]["delay"])
    rules = robots.get(source["scheme"] + "://" + source["hosts"][0])
    if rules is not None:
        robots_delay = rules.crawl_delay(config["logic"]["user_agent"])
        if robots_delay:
            delay = max(delay, float(robots_delay))
    return delay


# Обрабатывает очередь источника src с учётом задержек и сигнала остановки.
def worker(source):
    session = requests.Session()
    session.headers["User-Agent"] = config["logic"]["user_agent"]
    get_robots(source["scheme"] + "://" + source["hosts"][0] + "/", session)
    last_request_time = time.time()
    while not stop_event.is_set():
        queue_filter = {"status": "new", "source": source["name"]}
        if 0 < source["limit"] <= source["count"]:
            queue_filter["recrawl"] = True
        # Поиск и отметка work — одна операция MongoDB. При аварийной остановке эта метка
        # останется в очереди; следующий запуск crawl вернёт незавершённое задание в new.
        item = queue.find_one_and_update(
            queue_filter, {"$set": {"status": "work"}}, sort=[("_id", 1)]
        )
        if item is None:
            if config["logic"].get("forever"):
                stop_event.wait(5)
                continue
            break
        seconds_to_wait = last_request_time + source_delay(source, session) - time.time()
        if seconds_to_wait > 0 and stop_event.wait(seconds_to_wait):
            queue.update_one({"_id": item["_id"]}, {"$set": {"status": "new"}})
            break
        last_request_time = time.time()
        try:
            result = process(item, source, session)
        except Exception as e:
            mark(item, "error", repr(e)[:200])
            result = "error"
        print(
            time.strftime("%H:%M:%S"),
            source["name"],
            source["count"],
            result,
            item["url"],
            flush=True,
        )
        if result == "retry":
            last_request_time += source_delay(source, session) * 5


# Возвращает устаревшие документы в очередь на проверку и сообщает их количество.
def schedule_recrawl():
    max_age = config["logic"].get("recrawl_after", 0)
    if max_age <= 0:
        return 0
    oldest_allowed = int(time.time()) - max_age
    updates = []
    # Индекс по checked_at помогает найти статьи, которые пора проверить ещё раз.
    for article in documents.find(
        {"checked_at": {"$lt": oldest_allowed}}, {"url": 1, "source": 1}
    ):
        url = article["url"]
        pending = {"status": "new", "recrawl": True, "kind": "doc", "source": article["source"], "tries": 0}
        # Задание в работе и уже назначенная перепроверка сохраняют статус и число попыток.
        available = {"url": url, "status": {"$ne": "work"}, "recrawl": {"$ne": True}}
        updates.append(UpdateOne(available, {"$set": pending}))
        # Если записи ещё нет, добавляем её. Существующую второй раз не меняем.
        updates.append(UpdateOne({"url": url}, {"$setOnInsert": {**pending, "depth": 0}}, upsert=True))
    if not updates:
        return 0
    result = queue.bulk_write(updates, ordered=True)
    return result.upserted_count + result.modified_count


# Здесь начинается основной режим: читаем YAML, подключаем коллекции MongoDB и запускаем потоки.
def crawl(config_path):
    global config, documents, queue
    config = load_config(config_path)
    config["logic"].setdefault("timeout", 30)
    config["logic"].setdefault("max_tries", 3)

    db_settings = config["db"]
    client = MongoClient(db_settings["uri"], serverSelectionTimeoutMS=5000)
    db = client[db_settings["name"]]
    documents = db[db_settings.get("documents", "documents")]
    queue = db[db_settings.get("queue", "queue")]
    documents.create_index("url", unique=True)
    documents.create_index("checked_at")
    queue.create_index("url", unique=True)
    queue.create_index([("status", 1), ("source", 1), ("_id", 1)])

    for source in config["sources"]:
        sources.append(source)
        for host in source["hosts"]:
            hosts[host.lower()] = source

    # После прерывания завершённые адреса уже помечены done. Перезапускаем только бывшие work.
    queue.update_many({"status": "work"}, {"$set": {"status": "new"}})
    for source in sources:
        source["count"] = documents.count_documents({"source": source["name"]})
        updates = []
        for seed in source["seeds"]:
            url, seed_source = norm_url(seed)
            if not url or seed_source is not source:
                continue
            new_item = {
                "url": url,
                "source": source["name"],
                "kind": classify(url, source) or "hub",
                "depth": 0,
                "status": "new",
                "tries": 0,
                "added_at": int(time.time()),
            }
            updates.append(UpdateOne({"url": url}, {"$setOnInsert": new_item}, upsert=True))
        if updates:
            queue.bulk_write(updates, ordered=False)
    print("на переобкачку поставлено:", schedule_recrawl(), flush=True)

    def request_stop(signal_number, frame):
        stop_event.set()

    signal.signal(signal.SIGINT, request_stop)
    if hasattr(signal, "SIGBREAK"):
        signal.signal(signal.SIGBREAK, request_stop)
    threads = []
    for source in sources:
        thread = threading.Thread(target=worker, args=(source,))
        threads.append(thread)
    for thread in threads:
        thread.start()
    next_check = time.time() + config["logic"].get("recrawl_check", 3600)
    while any(thread.is_alive() for thread in threads):
        time.sleep(0.5)
        if config["logic"].get("forever") and time.time() > next_check:
            print("на переобкачку поставлено:", schedule_recrawl(), flush=True)
            next_check = time.time() + config["logic"].get("recrawl_check", 3600)

    for source in sources:
        print(
            source["name"], "документов:", documents.count_documents({"source": source["name"]})
        )
    print("остановлен" if stop_event.is_set() else "очередь пуста")


# 6. Показ очереди в консоли и в браузере
# show_queue открывает коллекции только для чтения. page переводит выбранные пользователем
# фильтры в запрос MongoDB и строит HTML со счётчиками и страницей из 100 URL.


def counts(queue, field):
    # Для field="status" каждый адрес прибавляет единицу к своей группе new/work/done.
    pipeline = [
        {"$group": {"_id": "$" + field, "n": {"$sum": 1}}},
        {"$sort": {"_id": 1}},
    ]
    totals = {}
    for group in queue.aggregate(pipeline):
        totals[str(group["_id"])] = group["n"]
    return totals


def summary(queue, documents):
    return (
        f"Документов: {documents.count_documents({})}; URL в очереди: {queue.count_documents({})}"
    )


def page(queue, documents, query, stop_token=None):
    groups = {}
    for field in ("source", "status", "depth"):
        groups[field] = counts(queue, field)
    args = {}
    for field, selected_values in parse_qs(query).items():
        if selected_values:
            args[field] = selected_values[0]
    queue_filter = {}
    for field, available_values in groups.items():
        if args.get(field) in available_values:
            queue_filter[field] = args[field]
    if "depth" in queue_filter:
        queue_filter["depth"] = int(queue_filter["depth"])
    per_page = 100
    total = queue.count_documents(queue_filter)
    requested_page = int(args.get("page", 1))
    page_count = max(1, (total + per_page - 1) // per_page)
    number = min(max(1, requested_page), page_count)
    html = [
        "<!doctype html><meta charset=utf-8><title>Очередь MongoDB</title>",
        "<meta http-equiv=refresh content=10><style>body{font:16px system-ui;margin:2em} "
        "th,td{text-align:left;padding:.35em;border-bottom:1px solid #ccc;overflow-wrap:anywhere} "
        "fieldset{display:inline-block;vertical-align:top} select{margin:.5em}</style>",
        "<h1>Очередь MongoDB</h1>",
        "<p>" + summary(queue, documents) + "</p>",
    ]
    if stop_token:
        html.append(
            f'<form method="post" action="/stop/{stop_token}"><button>Завершить показ</button></form>'
        )
    labels = {"source": "Источник", "status": "Статус", "depth": "Глубина"}
    for field, values in groups.items():
        html.append("<fieldset><legend>" + labels[field] + "</legend>")
        for name, count in values.items():
            html.append(
                f"<div>{escape(name)} <meter min=0 max={max(values.values())} value={count}></meter> {count}</div>"
            )
        html.append("</fieldset>")
    # Выпадающие списки показывают те же значения, по которым затем фильтруем MongoDB.
    html.append("<form>")
    for field, values in groups.items():
        html.append(f'<label>{labels[field]}<select name="{field}"><option value="">Все</option>')
        for name in values:
            selected = " selected" if name == args.get(field) else ""
            html.append(f"<option{selected}>{escape(name)}</option>")
        html.append("</select></label>")
    html.append("<button>Показать</button></form>")
    html.append(f"<p>Найдено: {total}. Страница {number}.</p>")
    html.append("<table><tr><th>Источник<th>Тип<th>Глубина<th>Статус<th>URL")
    fields = ("source", "kind", "depth", "status", "url")
    # Для второй страницы пропускаем первые 100 адресов и возвращаем следующие 100.
    first_row = (number - 1) * per_page
    page_rows = queue.find(queue_filter).sort("_id", 1).skip(first_row).limit(per_page)
    for row in page_rows:
        html.append("<tr>")
        for field in fields:
            value = escape(str(row.get(field, "")))
            html.append("<td>" + value)
    html.append("</table>")
    for target, label in ((number - 1, "Назад"), (number + 1, "Далее")):
        if target >= 1 and (target - 1) * per_page < total:
            href = escape(urlencode(dict(queue_filter, page=target)))
            html.append(f'<a href="?{href}">{label}</a> ')
    return "".join(html).encode("utf-8")


def serve_queue(queue, documents):
    # Фильтры и номер страницы приходят в GET. POST с меткой этой сессии завершает показ.
    token = secrets.token_urlsafe(24)

    class Handler(BaseHTTPRequestHandler):
        def do_POST(self):
            if self.path != "/stop/" + token:
                self.send_error(404)
                return
            body = (
                "<meta charset=utf-8><p>Показ завершён. Эту вкладку можно закрыть.</p>".encode()
            )
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.end_headers()
            self.wfile.write(body)
            self.server.shutdown()

        def do_GET(self):
            url = urlsplit(self.path)
            if url.path != "/":
                self.send_error(404)
                return
            try:
                body = page(queue, documents, url.query, token)
            except ValueError:
                self.send_error(400)
                return
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    with ThreadingHTTPServer(("127.0.0.1", 8762), Handler) as server:
        webbrowser.open("http://127.0.0.1:8762/")
        server.serve_forever()


def show_queue(config_path, open_browser, save, demo):
    config = yaml.safe_load(config_path.read_text(encoding="utf-8"))["db"]
    with ExitStack() as stack:
        if demo:
            stack.enter_context(temporary_nodes())
        client = stack.enter_context(MongoClient(config["uri"], serverSelectionTimeoutMS=5000))
        db = client[config["name"]]
        queue, documents = (
            db[config.get("queue", "queue")],
            db[config.get("documents", "documents")],
        )
        print(summary(queue, documents))
        for field in ("source", "depth", "status"):
            print(field, counts(queue, field))
        if save:
            save.write_bytes(page(queue, documents, ""))
        if open_browser:
            serve_queue(queue, documents)


# 7. Демонстрация репликации на трёх локальных узлах MongoDB
# PRIMARY принимает запись. SECONDARY копируют её из журнала. Режим verify записывает
# случайную метку с подтверждением большинства и проверяет её отдельно на каждом SECONDARY.
# В режиме --demo программа запускает только отсутствующие учебные узлы и запоминает их процессы.

SET_NAME = "ir_lab2_rs"
PORTS = (27121, 27122, 27123)
HOST = "127.0.0.1"
MEMBERS = [f"localhost:{port}" for port in PORTS]
ROOT = Path(__file__).resolve().parent / "mongodb" / SET_NAME
MONGOD = Path(os.environ.get("IR_MONGOD") or shutil.which("mongod") or "mongod.exe")


def node_dir(port):
    return ROOT / f"node{PORTS.index(port) + 1}"


def listening(port):
    try:
        with socket.create_connection((HOST, port), timeout=0.25):
            return True
    except OSError:
        return False


def member(port):
    return MongoClient(
        HOST,
        port,
        directConnection=True,
        serverSelectionTimeoutMS=1200,
        connectTimeoutMS=1000,
        socketTimeoutMS=10000,
    )


def verify_identity(port):
    # Перед управлением сервером проверяем его каталог данных, имя набора и локальный адрес.
    with member(port) as client:
        options = client.admin.command("getCmdLineOpts")["parsed"]
    storage = Path(options["storage"]["dbPath"]).resolve()
    repl = options.get("replication", {})
    if (
        storage != node_dir(port).resolve()
        or repl.get("replSet", repl.get("replSetName")) != SET_NAME
        or options["net"].get("bindIp") != HOST
    ):
        raise RuntimeError(f"Порт {port} занят другим экземпляром MongoDB ({storage}).")


def claim_storage(port, verified_running):
    directory = node_dir(port)
    if directory.resolve() != ROOT.resolve() / directory.name:
        raise RuntimeError(f"Каталог узла {port} перенаправлен: {directory}")
    directory.mkdir(parents=True, exist_ok=True)
    marker = directory / "ir_lab2.member"
    identity = f"{SET_NAME} {port}"
    if marker.exists():
        if marker.read_text(encoding="ascii").strip() != identity:
            raise RuntimeError(f"Каталог {directory} принадлежит другому узлу.")
    else:
        if not verified_running and any(directory.iterdir()):
            raise RuntimeError(f"В каталоге {directory} уже есть данные неизвестного экземпляра.")
        with marker.open("x", encoding="ascii") as stream:
            stream.write(identity + "\n")


@contextmanager
def management_lock():
    import msvcrt

    # Только один процесс запускает или останавливает набор в данный момент.
    # Windows удерживает блокировку на первом байте файла до выхода из блока with.
    ROOT.mkdir(parents=True, exist_ok=True)
    with (ROOT / "management.lock").open("a+b") as stream:
        if stream.seek(0, 2) == 0:
            stream.write(b"0")
            stream.flush()
        deadline = time.monotonic() + 90
        while True:
            stream.seek(0)
            try:
                msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise RuntimeError(
                        "Другая команда управления кластером занята более 90 секунд."
                    )
                time.sleep(0.25)
        try:
            yield
        finally:
            stream.seek(0)
            msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)


def start_node(port):
    directory = node_dir(port)
    log = ROOT / f"node{PORTS.index(port) + 1}.log"
    return subprocess.Popen(
        [
            str(MONGOD),
            "--replSet",
            SET_NAME,
            "--port",
            str(port),
            "--bind_ip",
            HOST,
            "--dbpath",
            str(directory),
            "--logpath",
            str(log),
            "--logappend",
            "--oplogSize",
            "128",
            "--wiredTigerCacheSizeGB",
            "0.25",
        ],
        cwd=ROOT,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP,
    )


def wait_for_port(port, proc):
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(
                f"mongod на порту {port} завершился с кодом {proc.returncode}. Журналы в {ROOT}"
            )
        if listening(port):
            verify_identity(port)
            return
        time.sleep(0.2)
    raise TimeoutError(f"mongod на порту {port} не готов. Журналы в {ROOT}")


def initialize():
    config = {
        "_id": SET_NAME,
        "members": [{"_id": i, "host": host} for i, host in enumerate(MEMBERS)],
    }
    with member(PORTS[0]) as client:
        try:
            existing = client.admin.command("replSetGetConfig")["config"]
        except OperationFailure as error:
            if error.code != 94:  # NotYetInitialized
                raise
            client.admin.command("replSetInitiate", config)
            return
        data_members = {m["host"] for m in existing["members"] if not m.get("arbiterOnly")}
        if (
            existing["_id"] != SET_NAME
            or data_members != set(MEMBERS)
            or len(existing["members"]) != len(PORTS)
        ):
            raise RuntimeError("Конфигурация существующего набора отличается от трёх узлов LR2.")


def members_status():
    with member(PORTS[0]) as client:
        return client.admin.command("replSetGetStatus")["members"]


def ready_members(wait):
    # После запуска TCP-порт уже может отвечать, пока база ещё выбирает основной узел.
    deadline = time.monotonic() + wait
    state_summary = "ожидание конфигурации"
    while True:
        try:
            rows = members_status()
            roles = sorted(replica["stateStr"] for replica in rows)
            names = {replica["name"] for replica in rows}
            roles_ready = roles == ["PRIMARY", "SECONDARY", "SECONDARY"]
            all_healthy = all(replica["health"] == 1 for replica in rows)
            if names == set(MEMBERS) and roles_ready and all_healthy:
                return rows
            state_summary = ", ".join(
                f"{replica['name']}={replica['stateStr']}" for replica in rows
            )
        except PyMongoError as error:
            state_summary = str(error)
        if time.monotonic() >= deadline:
            raise RuntimeError(f"Кворум {SET_NAME} не готов: {state_summary}")
        time.sleep(0.5)


def shutdown_node(port):
    # Просим MongoDB завершиться и ждём выхода именно её процесса по PID.
    import ctypes
    from ctypes import wintypes

    with member(port) as client:
        pid = client.admin.command("serverStatus")["pid"]
        api = ctypes.WinDLL("kernel32", use_last_error=True)
        api.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        api.OpenProcess.restype = wintypes.HANDLE
        api.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        api.WaitForSingleObject.restype = wintypes.DWORD
        api.CloseHandle.argtypes = [wintypes.HANDLE]
        handle = api.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
        if not handle:
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            try:
                client.admin.command("shutdown", force=True, timeoutSecs=0)
            except AutoReconnect:
                pass  # При остановке сервер сам разрывает соединение с клиентом.
            if api.WaitForSingleObject(handle, 45000) != 0:
                raise TimeoutError(f"Узел {port} не завершил работу.")
        finally:
            api.CloseHandle(handle)


def start():
    if not MONGOD.is_file():
        raise FileNotFoundError(MONGOD)
    running = {port for port in PORTS if listening(port)}
    for port in running:
        verify_identity(port)
    for port in PORTS:
        claim_storage(port, verified_running=port in running)
    started = {}
    try:
        for port in PORTS:
            if port not in running:
                started[port] = start_node(port)
        for port, proc in started.items():
            wait_for_port(port, proc)
        initialize()
        return ready_members(75), started
    except BaseException:
        for port, proc in started.items():
            if proc.poll() is None:
                try:
                    if listening(port):
                        verify_identity(port)
                        shutdown_node(port)
                finally:
                    if proc.poll() is None:
                        proc.terminate()
                        proc.wait(15)
        raise


@contextmanager
def temporary_nodes():
    """Панель закрывает только процессы, которые сама запустила."""
    with management_lock():
        _, owned = start()
        try:
            yield
        finally:
            for port, process in reversed(owned.items()):
                if process.poll() is None:
                    verify_identity(port)
                    shutdown_node(port)


def print_members(rows):
    print(f"Replica set {SET_NAME}:")
    for row in rows:
        port = int(row["name"].rsplit(":", 1)[1])
        print(f"  {row['stateStr']:9} {row['name']:16} dbPath={node_dir(port)}")


def verify_replication(rows):
    uri = "mongodb://" + ",".join(MEMBERS)
    token = uuid4().hex
    with MongoClient(uri, replicaSet=SET_NAME, serverSelectionTimeoutMS=5000) as client:
        collection = client["ir_lab2_diagnostics"].get_collection(
            "replication_checks", write_concern=WriteConcern(w="majority", wtimeout=10000)
        )
        collection.replace_one(
            {"_id": "last_probe"},
            {"_id": "last_probe", "token": token, "written_at": datetime.now(timezone.utc)},
            upsert=True,
        )
    print(f"PRIMARY подтвердил запись с w=majority, метка {token}")
    # Запись уже принята большинством, но последняя реплика может ещё догонять основной узел.
    # Проверяем каждую SECONDARY отдельным соединением, пока она не вернёт ту же метку.
    for row in rows:
        if row["stateStr"] != "SECONDARY":
            continue
        port = int(row["name"].rsplit(":", 1)[1])
        with member(port) as client:
            collection = client["ir_lab2_diagnostics"].get_collection(
                "replication_checks",
                read_preference=ReadPreference.SECONDARY,
                read_concern=ReadConcern("majority"),
            )
            deadline = time.monotonic() + 15
            while not collection.find_one({"_id": "last_probe", "token": token}):
                if time.monotonic() >= deadline:
                    raise TimeoutError(
                        f"На {row['name']} отсутствует подтверждённая запись {token}."
                    )
                time.sleep(0.15)
            if not client.admin.command("hello").get("secondary"):
                raise RuntimeError(f"Во время чтения роль {row['name']} изменилась.")
        print(f"  Получена та же метка с SECONDARY {row['name']}: {token}")


def manage_cluster(action):
    with management_lock():
        if action == "stop":
            running = [port for port in PORTS if listening(port)]
            for port in running:
                verify_identity(port)
            for port in reversed(running):
                shutdown_node(port)
                print(f"Узел {port} остановлен.")
            if not running:
                print("Все три узла уже остановлены.")
        elif action == "status":
            for port in PORTS:
                verify_identity(port)
            print_members(ready_members(0))
        else:
            rows, _ = start()
            print_members(rows)
            if action == "verify":
                verify_replication(ready_members(10))


# 8. Точка входа. Для обхода передайте один путь к YAML, для показа очереди — --demo.


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "config", type=Path, nargs="?", help="YAML с настройками обхода и базы данных"
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--demo", action="store_true", help="запустить учебные узлы и открыть панель очереди"
    )
    mode.add_argument(
        "--queue", action="store_true", help="показать сводку по очереди работающей базы"
    )
    mode.add_argument(
        "--open", action="store_true", help="открыть очередь работающей базы в браузере"
    )
    mode.add_argument(
        "--cluster",
        choices=("start", "status", "verify", "stop"),
        help="управление учебным кластером",
    )
    parser.add_argument("--save", type=Path, help="сохранить текущую страницу очереди в HTML")
    args = parser.parse_args()
    default_config = Path(__file__).with_name("config.yaml")
    if args.cluster:
        if args.config or args.save:
            parser.error("команде --cluster нужен только вид операции")
        manage_cluster(args.cluster)
    elif args.demo or args.queue or args.open or args.save:
        if args.demo and args.config and args.config.resolve() != default_config.resolve():
            parser.error("--demo использует локальный config.yaml")
        show_queue(args.config or default_config, args.open or args.demo, args.save, args.demo)
    elif args.config:
        crawl(args.config)
    else:
        parser.error("укажите путь к YAML или --demo для показа очереди")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, PyMongoError) as error:
        sys.exit(str(error))
