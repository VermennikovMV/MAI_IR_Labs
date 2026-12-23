"""Общая форма поиска для LR8, LR11 и LR13.

Один запрос проходит путь от Handler.do_GET через search до программы на C++.
Программа возвращает JSON. Функции results и page превращают его в страницу браузера.
"""
import argparse
from html import escape
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import subprocess
from urllib.parse import parse_qs, urlencode, urlsplit
import webbrowser


# Размер страницы и подсказки для трёх видов поиска

PAGE = 50
TITLES = {
    8: "Булев поиск",
    11: "Поиск точной фразы",
    13: "Ранжированный поиск по корпусу",
}
HINTS = {
    8: "Пробел или && — И, || — ИЛИ, ! — НЕ. Пример: (aircraft || airplane) engine.",
    11: "Укажите слова в том порядке, в котором они встречаются в документе.",
    13: "Введите слова через пробел или используйте &&, ||, ! и скобки для строгого отбора.",
}
PORTS = {8: 8088, 11: 8111, 13: 8093}


# Результат поиска. Из найденных документов формируем список ссылок и переходы по страницам.

def results(lab, reply, query, stem, offset):
    if reply is None:
        return ""
    if "error" in reply:
        return f'<p role="alert">{escape(reply["error"])}</p>'

    total = reply["total"]
    summary = f"Найдено документов: {total}"
    if lab == 11:
        summary += f", вхождений фразы: {reply['occurrences']}"
    elif lab == 13:
        mode = "булев" if reply["mode"] == "boolean" else "свободный"
        summary += f". Режим {mode}. Порядок по TF–IDF."

    parts = [f'<p>{summary}</p><ol start="{offset + 1}">']
    for doc in reply["results"]:
        # Текст заголовка может содержать, например, знаки < и >.
        # escape позволяет браузеру показать их как обычный текст.
        title = escape(doc["title"])
        link = "#"
        try:
            if urlsplit(doc["url"]).scheme in {"http", "https"}:
                link = doc["url"]
        except ValueError:
            pass
        link = escape(link, quote=True)
        score = ""
        if lab == 13:
            score = f'<small>Документ {doc["id"]} · вес {doc["score"]:.6f}</small>'
        parts.append(f'<li><a href="{link}">{title}</a>{score}</li>')
    parts.append("</ol>")

    # offset — сколько документов пропустить. Каждая кнопка сдвигает его на одну страницу.
    for step, label in ((-PAGE, "Предыдущие 50"), (PAGE, "Следующие 50")):
        target = offset + step
        if 0 <= target < total:
            params = {"q": query, "offset": target}
            if lab == 8:
                params["stem"] = stem
            url = escape(urlencode(params), quote=True)
            parts.append(f'<a href="?{url}">{label}</a> ')
    return "\n".join(parts)


# Форма запроса. В LR8 можно переключаться между индексами словоформ и основ.

def page(lab, query, stem, body):
    selector = ""
    if lab == 8:
        select_stems = "selected" if stem else ""
        select_raw = "" if stem else "selected"
        selector = f"""
            <label>Индекс
                <select name="stem">
                    <option value="1" {select_stems}>Основы слов</option>
                    <option value="0" {select_raw}>Точные формы</option>
                </select>
            </label>"""

    return f"""<!doctype html>
<html lang="ru">
<head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>{TITLES[lab]} · LR{lab}</title>
    <style>
        body {{
            font: 18px/1.5 system-ui;
            max-width: 60rem;
            margin: 3rem auto;
            padding: 0 1rem;
        }}
        input, select, button {{
            font: inherit;
            padding: .3rem;
        }}
        li {{ margin: .45rem 0; }}
        a {{ color: #184d81; }}
        small {{ display: block; }}
    </style>
</head>
<body>
    <h1>{TITLES[lab]}</h1>
    <form action="/" method="get">
        <label>Запрос <input type="search" name="q" value="{escape(query, quote=True)}" size="35"></label>
        {selector}
        <button>Найти</button>
    </form>
    <p>{escape(HINTS[lab])}</p>
    {body}
</body>
</html>""".encode()


# Запуск сервера. Получаем пути из run.py и соединяем браузер с поиском на C++.

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("lab", type=int, choices=TITLES)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--index", required=True, type=Path)
    parser.add_argument("--direct-index", type=Path)
    parser.add_argument("--stem-index", type=Path)
    parser.add_argument("--weights", type=Path)
    parser.add_argument("--port", type=int)
    parser.add_argument("--open", action="store_true")
    args = parser.parse_args()
    if args.lab in (8, 13) and not args.direct_index:
        parser.error(f"LR{args.lab} требует --direct-index")
    if args.lab == 8 and not args.stem_index:
        parser.error("LR8 требует --stem-index")
    if args.lab == 13 and not args.weights:
        parser.error("LR13 требует --weights")
    for path in (args.exe, args.direct_index, args.index, args.stem_index, args.weights):
        if path and not path.is_file():
            parser.error(f"Файл не найден: {path}")

    # LR13 держит веса корпуса в памяти между запросами. Процесс ниже получит их один раз.
    rank_process = None

    def search(query, stem, offset):
        if args.lab == 13:
            # Протокол движка LR13: пропуск, табуляция, текст запроса, перевод строки.
            rank_process.stdin.write(f"{offset}\t{query}\n")
            rank_process.stdin.flush()
            return json.loads(rank_process.stdout.readline())

        if args.lab == 8:
            index = args.stem_index if stem else args.index
            command = [args.exe, args.direct_index, index]
        else:
            command = [args.exe, "search", args.index]
        command.extend(["--limit", str(PAGE), "--offset", str(offset)])
        process = subprocess.run(
            command,
            input=query + "\n",
            encoding="utf-8",
            capture_output=True,
            check=True,
            timeout=60,
        )
        return json.loads(process.stdout)

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            # Читаем поля формы из адреса, например /?q=aircraft&offset=50.
            url = urlsplit(self.path)
            if url.path != "/":
                self.send_error(404)
                return
            params = parse_qs(url.query)
            query = params.get("q", [""])[0]
            stem = int(params.get("stem", ["1"])[0] == "1")
            try:
                offset = int(params.get("offset", ["0"])[0])
            except ValueError:
                self.send_error(400)
                return
            # Движок принимает один запрос на строку, а смещение хранит в 32 битах.
            invalid_offset = not 0 <= offset <= 0xffffffff
            too_long = len(query.encode()) > 65536
            has_separator = any(char in query for char in "\r\n\0")
            if invalid_offset or too_long or has_separator:
                self.send_error(400)
                return

            try:
                answer = search(query, stem, offset) if query else None
                body = results(args.lab, answer, query, stem, offset)
                data = page(args.lab, query, stem, body)
            except (OSError, ValueError, subprocess.SubprocessError):
                self.send_error(503, "Search engine unavailable")
                return

            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    port = args.port if args.port is not None else PORTS[args.lab]
    with HTTPServer(("127.0.0.1", port), Handler) as server:
        try:
            if args.lab == 13:
                command = [args.exe, "search", args.direct_index, args.index, args.weights, "--paged-stdin"]
                rank_process = subprocess.Popen(
                    command,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    encoding="utf-8",
                    bufsize=1,
                )
            address = f"http://127.0.0.1:{server.server_port}/"
            print(address, flush=True)
            if args.open:
                webbrowser.open(address)
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            if rank_process:
                # Закрывая ввод, сообщаем программе, что новых запросов больше нет.
                rank_process.stdin.close()
                rank_process.wait()
                rank_process.stdout.close()


if __name__ == "__main__":
    main()
