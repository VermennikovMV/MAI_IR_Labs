"""Тесты LR1 и LR2. Из папки LR17: python tests.py 1, python tests.py 2 или python tests.py для обеих групп."""

import gzip
import hashlib
import io
import json
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import Mock, patch

# Папки LR1 и LR2 находятся рядом с LR17 в проекте и в архивах лабораторных.
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))


class CorpusTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from LR1 import program
        cls.corpus = program

    def setUp(self):
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)

    def write_rows(self, *rows, compressed=False):
        path = self.folder / ("documents.jsonl.gz" if compressed else "documents.jsonl")
        opener = gzip.open if compressed else open
        with opener(path, "wt", encoding="utf-8") as file:
            for row in rows:
                print(json.dumps(row, ensure_ascii=False), file=file)
        return path

    # LR1 — у статьи Википедии остаётся основной текст без меню и ссылки на сноску.
    def test_wikipedia_article(self):
        html = ('<nav>Меню</nav><div id="mw-content-text">Вне статьи'
                '<div class="mw-parser-output"><p>Первый полёт</p>'
                '<sup class="reference">[1]</sup></div></div>')
        self.assertEqual(self.corpus.extract_html("wikipedia", html), "Первый полёт")

    # LR1 — у Airwar текст статьи лежит во вложенной ячейке таблицы.
    def test_airwar_nested_cells(self):
        html = "<table><tr><td>Меню<table><tr><td>Испытания самолёта</td></tr></table></td></tr></table>"
        self.assertEqual(self.corpus.extract_html("airwar", html), "Испытания самолёта")

    # LR1 — размер исходного HTML считается в его кодировке, текст — в UTF-8.
    def test_html_input_encoding(self):
        path = self.write_rows({"source": "site", "html": "<p>Як</p>", "encoding": "cp1251"})
        self.assertEqual(self.corpus.measure(path, False)["site"], self.corpus.SourceStats(1, 9, 4, 1))

    # LR1 — два документа одного источника складываются; дефис и апостроф внутри слова сохраняются.
    def test_gzip_totals_by_source(self):
        path = self.write_rows(
            {"source": "A", "text": "flight-control isn't 42", "raw_bytes": 30},
            {"source": "B", "text": "Ёж", "raw_bytes": 5},
            {"source": "A", "text": "тест", "raw_bytes": 10}, compressed=True)
        self.assertEqual(dict(self.corpus.measure(path, False)), {
            "A": self.corpus.SourceStats(2, 40, 31, 3),
            "B": self.corpus.SourceStats(1, 5, 4, 1),
        })

    # LR1 — общий средний размер учитывает число документов каждого источника.
    def test_weighted_average(self):
        path = self.write_rows({"source": "A", "text": "a", "raw_bytes": 3},
                               {"source": "A", "text": "b", "raw_bytes": 3},
                               {"source": "B", "text": "cccc", "raw_bytes": 12})
        with redirect_stdout(io.StringIO()) as output:
            self.corpus.print_stats(path, False)
        self.assertEqual(output.getvalue().splitlines()[-1], "ИТОГО\t3\t18\t6\t3\t6.00\t2.00")

    # LR1 — пустой корпус даёт нулевые итоги и средние.
    def test_empty_statistics(self):
        with redirect_stdout(io.StringIO()) as output:
            self.corpus.print_stats(self.write_rows(), False)
        self.assertEqual(output.getvalue().splitlines()[-1], "ИТОГО\t0\t0\t0\t0\t0.00\t0.00")

    # LR1 — в сообщении об оборванном JSON виден номер испорченной строки.
    def test_broken_second_row(self):
        path = self.write_rows({"source": "A", "text": "test", "raw_bytes": 4})
        with path.open("a", encoding="utf-8") as file:
            file.write('{"source":')
        with self.assertRaisesRegex(ValueError, "строка 2"):
            self.corpus.measure(path, False)

    # LR1 — ложные размеры и отсутствующие данные не должны попасть в таблицу.
    def test_invalid_statistics_fields(self):
        for field, value in (("raw_bytes", True), ("raw_bytes", -1), ("source", " "),
                             ("source", ["A"]), ("text", " ")):
            with self.subTest(field=field, value=value):
                row = {"source": "A", "text": "test", "raw_bytes": 4}
                row[field] = value
                with self.assertRaisesRegex(ValueError, "строка 1"):
                    self.corpus.measure(self.write_rows(row), False)

    # LR1 — неизвестная кодировка в HTML-записи указывает на строку входного файла.
    def test_unknown_html_encoding(self):
        path = self.write_rows({"source": "site", "html": "<p>Як</p>", "encoding": "unknown-codec"})
        with self.assertRaisesRegex(ValueError, "строка 1"):
            self.corpus.measure(path, False)

    # LR1 — смещение второго текста учитывает число байтов первого текста в UTF-8.
    def test_prepare_two_documents(self):
        path = self.write_rows({"title": " Як   40 ", "url": "https://a/1", "text": "Як"},
                               {"title": "Wing", "url": "https://a/2", "text": "wing"}, compressed=True)
        output = self.folder / "index"
        with redirect_stdout(io.StringIO()):
            self.corpus.prepare(path, output)
        self.assertEqual((output / "manifest.tsv").read_text(encoding="utf-8").splitlines(),
                         ["1\t@pack:8\tЯк 40\thttps://a/1", "2\t@pack:16\tWing\thttps://a/2"])
        self.assertEqual((output / "corpus.pack").read_bytes(),
                         b"IRTEXT1\0" + b"\x04\0\0\0" + "Як".encode() + b"\x04\0\0\0wing")

    # LR1 — после ошибки во втором документе неполные пакет и манифест удаляются.
    def test_prepare_rolls_back_invalid_id(self):
        row = {"title": "Wing", "url": "https://a/1", "text": "wing"}
        path = self.write_rows(row, dict(row, id=3), compressed=True)
        output = self.folder / "index"
        with self.assertRaisesRegex(ValueError, "Документ 2: нарушена последовательность ID"):
            self.corpus.prepare(path, output)
        self.assertEqual(list(output.iterdir()), [])

    # LR1 — в манифест нельзя записать URL с пробелом или заголовок с нулевым байтом.
    def test_invalid_manifest_fields(self):
        for field, value in (("url", "https://a/a b"), ("title", "A\0B")):
            with self.subTest(field=field):
                row = {"title": "Wing", "url": "https://a/1", "text": "wing"}
                row[field] = value
                with self.assertRaisesRegex(ValueError, "Документ 1"):
                    self.corpus.index_fields(row, 1)


class CrawlerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from LR2 import program
        cls.crawler = program

    def setUp(self):
        from requests import Session

        config = self.crawler.load_config(Path(self.crawler.__file__).with_name("config.yaml"))
        sources = {source["name"]: source for source in config["sources"]}
        self.wiki = sources["wikipedia"]
        self.airwar = sources["airwar"]
        self.url = "https://ru.wikipedia.org/wiki/Wing"
        self.item = {"_id": 7, "url": self.url, "kind": "doc"}
        self.documents = Mock()
        self.queue = Mock()
        self.session = Mock(spec=Session)
        hosts = {host: source for source in sources.values() for host in source["hosts"]}
        self.enterContext(patch.multiple(self.crawler, config=config, hosts=hosts, robots={},
                                         documents=self.documents, queue=self.queue))

    def response(self, status, body=b"", **headers):
        from requests import Response

        response = Response()
        response.status_code = status
        response._content = body
        response.headers.update(headers)
        return response

    def allow_page(self, response):
        self.session.get.side_effect = [
            self.response(200, b"User-agent: *\nAllow: /"), response,
        ]

    # LR2 — мобильный домен, стандартный порт и якорь дают адрес одной статьи.
    def test_normalize_wiki_url(self):
        url, source = self.crawler.norm_url("https://RU.M.WIKIPEDIA.ORG:443/wiki/Wing#History")
        self.assertEqual(url, self.url)
        self.assertIs(source, self.wiki)

    # LR2 — неизвестный хост и почтовая ссылка исключаются из обхода.
    def test_reject_foreign_links(self):
        for link in ("https://example.org/wiki/Wing", "mailto:pilot@example.org"):
            with self.subTest(link=link):
                self.assertEqual(self.crawler.norm_url(link, self.url), (None, None))

    # LR2 — правила YAML различают каталог, статью и исключённую страницу Википедии.
    def test_classify_wiki_pages(self):
        for page, expected in (("Категория:Авиация", "hub"), ("Wing", "doc"), ("Файл:Wing", None)):
            with self.subTest(page=page):
                self.assertEqual(self.crawler.classify("https://ru.wikipedia.org/wiki/" + page, self.wiki), expected)

    # LR2 — со страницы категории берём ссылку из списка статей, пропускаем меню и чужие сайты.
    def test_extract_category_links(self):
        from bs4 import BeautifulSoup

        html = ('<nav><a href="/wiki/Menu">Меню</a></nav><div id="mw-pages">'
                '<a href="/wiki/Wing#top">Крыло</a><a href="https://example.org">Другой сайт</a></div>')
        soup = BeautifulSoup(html, "html.parser")
        self.assertEqual(self.crawler.extract_links(soup, self.url, self.wiki, "hub"), [(self.url, "doc")])

    # LR2 — Airwar использует Windows-1251, когда страница не указывает кодировку.
    def test_decode_airwar_fallback(self):
        response = self.response(200, "Полёт".encode("cp1251"))
        self.assertEqual(self.crawler.decode_html(response, self.airwar["fallback_encoding"]), ("Полёт", "cp1251"))

    # LR2 — робот выдерживает большую из задержек сайта и robots.txt.
    def test_request_delay(self):
        self.assertEqual(self.crawler.source_delay(self.wiki, self.session), 0.3)
        self.session.get.return_value = self.response(200, b"User-agent: *\nCrawl-delay: 2\nAllow: /")
        self.crawler.get_robots(self.url, self.session)
        self.assertEqual(self.crawler.source_delay(self.wiki, self.session), 2)

    # LR2 — при HTTP 200 в базу передаются URL, полный HTML, источник и Unix-время.
    def test_store_new_page(self):
        html = "<title>Wing</title><p>Крыло</p>"
        self.documents.find_one.return_value = None
        self.wiki["count"] = 0
        self.allow_page(self.response(200, html.encode(), **{"Content-Type": "text/html", "ETag": '"v1"'}))
        with patch.object(self.crawler.time, "time", return_value=1700000000):
            self.assertEqual(self.crawler.process(self.item, self.wiki, self.session), "new")
        (key, update), options = self.documents.update_one.call_args
        saved = update["$set"]
        self.assertEqual(key, {"url": self.url})
        self.assertTrue(options["upsert"])
        self.assertEqual((saved["url"], saved["html"], saved["source"], saved["crawled_at"]),
                         (self.url, html, "wikipedia", 1700000000))
        self.assertEqual(saved["html_sha256"], hashlib.sha256(html.encode()).hexdigest())

    # LR2 — ответ 200 с прежним HTML обновляет проверку, сохраняя тело и дату загрузки.
    def test_identical_html_keeps_download_time(self):
        html = "<title>Wing</title>"
        self.documents.find_one.return_value = {"html_sha256": hashlib.sha256(html.encode()).hexdigest()}
        result = self.crawler.save_doc(self.url, self.wiki, html, "utf-8", self.response(200))
        self.assertEqual(result, "same")
        fields = self.documents.update_one.call_args.args[1]["$set"]
        self.assertIn("checked_at", fields)
        self.assertNotIn("crawled_at", fields)
        self.assertNotIn("html", fields)

    # LR2 — замена только заголовка изменяет сохранённый HTML.
    def test_title_change_replaces_html(self):
        old = "<title>A</title><p>Wing</p>"
        new = "<title>B</title><p>Wing</p>"
        self.documents.find_one.return_value = {"html_sha256": hashlib.sha256(old.encode()).hexdigest()}
        result = self.crawler.save_doc(self.url, self.wiki, new, "utf-8", self.response(200))
        self.assertEqual(result, "changed")
        self.assertEqual(self.documents.update_one.call_args.args[1]["$set"]["html"], new)

    # LR2 — условный запрос передаёт ETag, ответ 304 меняет только время проверки.
    def test_conditional_304(self):
        self.documents.find_one.return_value = {"html_sha256": "old-hash", "etag": '"v1"'}
        self.allow_page(self.response(304))
        with patch.object(self.crawler.time, "time", return_value=1700000042):
            self.assertEqual(self.crawler.process(self.item, self.wiki, self.session), "304")
        self.assertEqual(self.session.get.call_args.kwargs["headers"], {"If-None-Match": '"v1"'})
        self.documents.update_one.assert_called_once_with({"url": self.url}, {"$set": {"checked_at": 1700000042}})

    # LR2 — ответ 304 на первую загрузку не подтверждает наличие сохранённой страницы.
    def test_unconditional_304_retries(self):
        self.documents.find_one.return_value = None
        self.allow_page(self.response(304))
        self.assertEqual(self.crawler.process(self.item, self.wiki, self.session), "retry")
        self.documents.update_one.assert_not_called()
        self.assertEqual(self.queue.update_one.call_args.args[1]["$set"]["status"], "new")

    # LR2 — при запрете robots.txt робот не запрашивает статью.
    def test_robots_disallows_article(self):
        self.session.get.return_value = self.response(200, b"User-agent: *\nDisallow: /wiki/")
        self.assertEqual(self.crawler.process(self.item, self.wiki, self.session), "robots")
        self.assertEqual([call.args[0] for call in self.session.get.call_args_list],
                         ["https://ru.wikipedia.org/robots.txt"])
        self.documents.update_one.assert_not_called()

    # LR2 — ошибка 503 на третьей попытке завершает задачу со статусом error.
    def test_last_attempt_is_an_error(self):
        self.documents.find_one.return_value = None
        self.allow_page(self.response(503))
        self.assertEqual(self.crawler.process(dict(self.item, tries=2), self.wiki, self.session), "error")
        status = self.queue.update_one.call_args.args[1]["$set"]
        self.assertEqual((status["status"], status["info"]), ("error", "503"))

    # LR2 — начало нового обхода возвращает в очередь прерванные задачи со статусом work.
    def test_resume_interrupted_work(self):
        config = {"db": {"uri": "mongodb://unused", "name": "local"}, "logic": {}, "sources": []}
        with patch.object(self.crawler, "load_config", return_value=config), patch.object(self.crawler, "MongoClient") as client, \
                patch.object(self.crawler.signal, "signal"), patch.object(self.crawler, "sources", []), redirect_stdout(io.StringIO()):
            self.crawler.crawl("local.yaml")
        queue = client.return_value["local"]["queue"]
        queue.update_many.assert_called_once_with({"status": "work"}, {"$set": {"status": "new"}})

    # LR2 — просроченный URL планируется заново без сброса уже выполняющейся задачи.
    def test_recrawl_preserves_active_work(self):
        from pymongo import UpdateOne

        self.documents.find.return_value = [{"url": self.url, "source": "wikipedia"}]
        self.queue.bulk_write.return_value.modified_count = 0
        self.queue.bulk_write.return_value.upserted_count = 0
        with patch.object(self.crawler.time, "time", return_value=1000000):
            self.assertEqual(self.crawler.schedule_recrawl(), 0)
        self.documents.find.assert_called_once_with({"checked_at": {"$lt": 395200}}, {"url": 1, "source": 1})
        operations = self.queue.bulk_write.call_args.args[0]
        fields = {"status": "new", "recrawl": True, "kind": "doc", "source": "wikipedia", "tries": 0}
        self.assertEqual(operations, [
            UpdateOne({"url": self.url, "status": {"$ne": "work"}, "recrawl": {"$ne": True}},
                      {"$set": fields}),
            UpdateOne({"url": self.url}, {"$setOnInsert": {**fields, "depth": 0}}, upsert=True),
        ])
        self.assertTrue(self.queue.bulk_write.call_args.kwargs["ordered"])


if __name__ == "__main__":
    groups = {"1": "CorpusTests", "2": "CrawlerTests"}
    if len(sys.argv) > 1 and sys.argv[1] in groups:
        sys.argv[1] = groups[sys.argv[1]]
    unittest.main(verbosity=2)
