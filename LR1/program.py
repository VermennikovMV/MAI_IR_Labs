# LR1. Как прочитать программу
# Начните с main внизу файла. В режиме статистики она вызывает print_stats.
# Та просит measure прочитать документы по одному. Для HTML нужен ещё extract_html.
# Пример обработки текста: HTML → «Полёт начался.» → 26 байт UTF-8 и два слова.
# Второй режим, prepare, готовит те же тексты для LR7. Его можно разобрать отдельно.
"""Выделить текст и посчитать статистику JSONL-корпуса за один проход."""

import argparse
from collections import defaultdict
from contextlib import ExitStack
from dataclasses import dataclass
import gzip
import json
from pathlib import Path
import re
import struct
import sys

from bs4 import BeautifulSoup


# 1. Как выделить слова и основной текст статьи
# Слово начинается с буквы. Дефис или апостроф внутри слова соединяет его части:
# Flight-control считается одним словом. Числа и знаки пунктуации в счётчик не входят.
WORD = re.compile(r"[^\W\d_]+(?:['’\-][^\W\d_]+)*")


def extract_html(source, html):
    soup = BeautifulSoup(html, "html.parser")
    # Удаляем меню, скрипты и ссылки на сноски до извлечения видимого текста.
    unwanted = (
        "script, style, nav, noscript, .navbox, .references, .mw-editsection, sup.reference"
    )
    for tag in soup.select(unwanted):
        tag.decompose()
    if source == "wikipedia":
        node = soup.select_one("#mw-content-text .mw-parser-output") or soup.select_one(
            "#mw-content-text"
        )
    elif source == "airwar":
        # На старом Airwar основная статья находится в ячейке с наибольшим собственным текстом.
        # По идентификатору ячейки копим длину всех её собственных текстовых фрагментов.
        cell_lengths = {}
        cells = {}
        for fragment in soup.find_all(string=True):
            cell = fragment.find_parent("td")
            if cell and fragment.strip():
                cell_id = id(cell)
                cells[cell_id] = cell
                cell_lengths[cell_id] = cell_lengths.get(cell_id, 0) + len(fragment.strip())
        node = None
        if cells:
            longest_cell = max(cell_lengths, key=cell_lengths.get)
            node = cells[longest_cell]
    else:
        node = soup.select_one("article, main")
    node = node or soup.body or soup
    return " ".join(node.stripped_strings)


# 2. Счётчики по источникам и итоговая таблица


@dataclass
class SourceStats:
    documents: int = 0
    raw_bytes: int = 0
    text_bytes: int = 0
    words: int = 0


def measure(path, show_text):
    totals = defaultdict(SourceStats)
    # В JSONL каждая строка — самостоятельный JSON-объект. Gzip распаковывается по мере чтения.
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rt", encoding="utf-8") as stream:
        for index, line in enumerate(stream, 1):
            try:
                row = json.loads(line)
                source = row["source"]
                if not isinstance(source, str) or not source.strip():
                    raise ValueError("источник должен быть непустой строкой")
                if "html" in row:
                    text = extract_html(source, row["html"])
                    encoding = row.get("encoding", "utf-8")
                    raw_size = len(row["html"].encode(encoding))
                else:
                    # В полном корпусе уже выделен текст. Размер исходного документа записан отдельно.
                    text = row["text"]
                    raw_size = row["raw_bytes"]
                if (
                    not isinstance(text, str)
                    or not text.strip()
                    or type(raw_size) is not int
                    or raw_size < 0
                ):
                    raise ValueError("пустой текст или неверный размер")
            except (ValueError, LookupError, TypeError, AttributeError) as error:
                raise ValueError(f"строка {index}: {error}") from error

            source_stats = totals[source]
            source_stats.documents += 1
            source_stats.raw_bytes += raw_size
            source_stats.text_bytes += len(text.encode("utf-8"))
            source_stats.words += len(WORD.findall(text))
            if show_text:
                print(f"{index}\t{source}\t{text}")
    return totals


def print_stats(path, show_text):
    by_source = measure(path, show_text)
    total = SourceStats()
    for source_stats in by_source.values():
        total.documents += source_stats.documents
        total.raw_bytes += source_stats.raw_bytes
        total.text_bytes += source_stats.text_bytes
        total.words += source_stats.words

    # Средний размер по всему корпусу = суммарный объём / число всех документов.
    # Простое среднее по источникам дало бы сайту с 32 статьями тот же вес, что сайту с тысячами.
    rows = sorted(by_source.items())
    rows.append(("ИТОГО", total))
    print("источник\tдокументов\tсырых_байт\tбайт_текста\tслов\tсредний_вход_Б\tсредний_текст_Б")
    for name, stats in rows:
        average_raw = 0.0
        average_text = 0.0
        if stats.documents:
            average_raw = stats.raw_bytes / stats.documents
            average_text = stats.text_bytes / stats.documents
        print(
            f"{name}\t{stats.documents}\t{stats.raw_bytes}\t{stats.text_bytes}\t{stats.words}\t"
            f"{average_raw:.2f}\t{average_text:.2f}"
        )


# 3. Подготовка документов для индекса
# corpus.pack начинается с сигнатуры из восьми байтов: семь знаков IRTEXT1 и нулевой байт.
# Далее повторяются длина текста (4 байта, младший первым) и ровно столько байтов UTF-8.
# В manifest.tsv строка содержит ID, @pack:смещение, заголовок и URL через табуляцию.


def index_fields(article, row_number):
    # Номер строки становится внутренним ID. Он связывает одну статью с одним заголовком и телом.
    article_id = article.get("id", row_number)
    if type(article_id) is not int or article_id != row_number:
        raise ValueError(f"Документ {row_number}: нарушена последовательность ID")
    for field in ("title", "url", "text"):
        value = article.get(field)
        if not isinstance(value, str) or not value.strip() or "\0" in value:
            raise ValueError(f"Документ {row_number}: неверное поле {field}")
    title = " ".join(article["title"].split())
    url = article["url"]
    if any(ch.isspace() for ch in url):
        raise ValueError(f"Документ {row_number}: пробел в URL")
    body = article["text"].encode("utf-8")
    if len(body) > 256 * 1024 * 1024:
        raise ValueError(f"Документ {row_number}: размер превышает 256 МиБ")
    return title, url, body


def prepare(archive, directory):
    directory.mkdir(parents=True, exist_ok=True)
    if any(directory.iterdir()):
        raise ValueError(f"Для вывода нужна пустая папка: {directory}")
    binary = directory / "corpus.pack"
    table = directory / "manifest.tsv"
    count = 0

    # Пишем по одной статье. Если чтение или запись прервётся, убираем неполную пару.
    with gzip.open(archive, "rt", encoding="utf-8") as source, ExitStack() as cleanup:
        with binary.open("xb") as packed:
            # Пока сборка не завершена, ExitStack удалит созданные здесь файлы при ошибке.
            cleanup.callback(binary.unlink)
            with table.open("x", encoding="utf-8", newline="\n") as manifest:
                cleanup.callback(table.unlink)
                packed.write(b"IRTEXT1\0")
                for count, line in enumerate(source, 1):
                    article = json.loads(line)
                    title, url, body = index_fields(article, count)
                    # Смещение указывает на uint32 размера, за которым лежит текст UTF-8.
                    offset = packed.tell()
                    manifest.write(f"{count}\t@pack:{offset}\t{title}\t{url}\n")
                    packed.write(struct.pack("<I", len(body)))
                    packed.write(body)
                if count == 0:
                    raise ValueError("Архив не содержит документов")
        # Оба файла целиком заполнены и закрыты. Отменяем их удаление.
        cleanup.pop_all()
    print(
        f"Документов {count}; corpus.pack {binary.stat().st_size} байт; manifest.tsv {table.stat().st_size} байт"
    )


# 4. Точка входа. Выбираем действие по аргументам команды.


def main():
    if sys.argv[1:2] == ["prepare"]:
        parser = argparse.ArgumentParser(
            prog="program.py prepare",
            description="Подготовить пакет текстов и манифест для индекса.",
        )
        parser.add_argument("archive", type=Path, help="corpus.jsonl.gz")
        parser.add_argument("output", type=Path, help="пустая папка для результатов")
        args = parser.parse_args(sys.argv[2:])
        prepare(args.archive, args.output)
        return

    parser = argparse.ArgumentParser(
        description=__doc__, epilog="Подготовка индекса: python program.py prepare INPUT OUTPUT"
    )
    parser.add_argument(
        "corpus",
        type=Path,
        nargs="?",
        default=Path(__file__).parent / "Корпус/corpus.jsonl.gz",
        help="UTF-8 JSONL, можно в gzip; по умолчанию — Корпус/corpus.jsonl.gz",
    )
    parser.add_argument("--show-text", action="store_true", help="показать тексты примеров")
    args = parser.parse_args()
    print_stats(args.corpus, args.show_text)


if __name__ == "__main__":
    try:
        main()
    except (OSError, EOFError, ValueError) as error:
        sys.exit(str(error))
