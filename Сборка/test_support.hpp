// Общие инструменты запуска и сравнения. Сценарии заданы в input.txt каждой ЛР.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace irtest {
using namespace std;
namespace fs = filesystem;

// Сравнение фактического результата с эталоном. Сообщение попадёт в консоль при расхождении.
namespace detail {
template<class T>
auto describe(const T& value, int) -> decltype(ostringstream{} << value, string{}) {
    ostringstream out;
    out << value;
    return out.str();
}

template<class T>
string describe(const T&, long) {
    return "(см. входные данные теста)";
}

template<class T>
string describe(const vector<T>& values, int) {
    string text = "[";
    for (size_t i = 0; i < values.size(); ++i) {
        if (i != 0) {
            text += ", ";
        }
        text += describe(values[i], 0);
    }
    return text + "]";
}
} // namespace detail

template<class A, class B>
void expect_equal(const A& actual, const B& expected, const string& label = "") {
    bool equal;
    if constexpr (is_convertible_v<const A&, string_view> && is_convertible_v<const B&, string_view>) {
        equal = string_view(actual) == string_view(expected);
    } else {
        equal = actual == expected;
    }
    if (!equal) {
        throw runtime_error(label + "\nОжидалось: " + detail::describe(expected, 0) +
                            "\nПолучено: " + detail::describe(actual, 0));
    }
}

inline void expect_true(bool actual, const string& label) {
    if (!actual) {
        throw runtime_error(label);
    }
}

// Один запуск обходит все примеры из input.txt. Ошибка одного ожидания
// записывается здесь, чтобы остальные независимые примеры тоже дали результат.
class Batch {
    size_t total = 0;
    size_t passed = 0;

public:
    template<class Check>
    void check(const string& name, Check check_example) {
        ++total;
        cout << '\n' << '[' << total << "] " << name << '\n';
        try {
            check_example();
            ++passed;
            cout << "PASS\n";
        } catch (const exception& error) {
            cout << "FAIL: " << error.what() << '\n';
        }
    }

    void finish() const {
        cout << "\nПройдено: " << passed << "/" << total << '\n';
        if (total == 0) {
            throw runtime_error("В input.txt нет сценариев для запуска");
        }
        if (passed != total) {
            throw runtime_error("В пакете есть неуспешные проверки");
        }
    }
};

inline int run_tests(void (*tests)()) {
    try {
        tests();
        return 0;
    } catch (const exception& error) {
        cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}

// Для числового поля из input.txt проверяем и диапазон типа, и весь текст до конца.
template <class Number = uint32_t>
Number parse_number(const string& text) {
    Number value{};
    const char* end = text.data() + text.size();
    auto parsed = from_chars(text.data(), end, value);
    expect_true(parsed.ec == errc{} && parsed.ptr == end, "Некорректное число: " + text);
    return value;
}

// Пути к интерпретатору, собранной программе и рабочей папке передаёт Сборка/run.py.
inline fs::path environment(const wchar_t* key) {
    const wchar_t* value = _wgetenv(key);
    if (!value || !*value) {
        throw runtime_error("Для запуска откройте Проверить.cmd в папке лабораторной.");
    }
    return fs::path(value);
}

inline fs::path python() {
    return environment(L"IR_PYTHON");
}

inline fs::path build_dir() {
    return environment(L"IR_BUILD");
}

inline fs::path work_dir() {
    return environment(L"IR_WORK");
}

inline fs::path input_path() {
    int count = 0;
    wchar_t** args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) {
        throw runtime_error("Не удалось прочитать путь к input.txt из аргументов запуска");
    }
    const fs::path file = count >= 2 ? args[1] : L"input.txt";
    LocalFree(args);
    return fs::absolute(file);
}

inline fs::path executable_path() {
    wstring name(256, L'\0');
    for (;;) {
        DWORD length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
        if (length == 0) {
            throw runtime_error("Не удалось определить путь к тестовой программе");
        }
        if (length < name.size()) {
            name.resize(length);
            return fs::path(name);
        }
        name.resize(name.size() * 2);
    }
}

// Файлы читаются как последовательности байтов, включая нулевые байты учебных индексов.
inline string read(const fs::path& file) {
    ifstream input(file, ios::binary);
    if (!input) {
        throw runtime_error("Не удалось открыть " + file.u8string());
    }
    return {istreambuf_iterator<char>(input), istreambuf_iterator<char>()};
}

inline void write(const fs::path& file, const string& data) {
    ofstream output(file, ios::binary);
    output.write(data.data(), data.size());
    output.close();
    if (!output) {
        throw runtime_error("Не удалось записать " + file.u8string());
    }
}

inline string lines(const fs::path& file) {
    string text = read(file);
    size_t kept = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
            continue;
        }
        text[kept++] = text[i];
    }
    text.resize(kept);
    return text;
}

// В TSV-файле колонки разделены табуляцией, а строки с # поясняют примеры.
inline vector<vector<string>> read_tab_rows(const fs::path& file) {
    istringstream input(lines(file));
    vector<vector<string>> rows;
    string line;
    bool first = true;
    while (getline(input, line)) {
        if (first && line.compare(0, 3, "\xef\xbb\xbf") == 0) {
            line.erase(0, 3);
        }
        first = false;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        vector<string> columns;
        // Пустой запрос между двумя табуляциями — поле. После последней табуляции эталон отсутствует.
        istringstream fields(line);
        string value;
        while (getline(fields, value, '\t')) {
            columns.push_back(value);
        }
        rows.push_back(move(columns));
    }
    return rows;
}

// Запуск обычной программы с перенаправлением stdin, stdout и stderr в Windows.
struct Result {
    int status;
    string out;
    string err;
};

// При показе результата сохраняем обычный и диагностический вывод отдельными строками.
inline void show_result(const Result& result) {
    cout << "Код завершения: " << result.status << "\nВывод:\n";
    if (result.out.empty()) {
        cout << "(пусто)\n";
    } else {
        cout << result.out;
        if (result.out.back() != '\n') {
            cout << '\n';
        }
    }
    if (!result.err.empty()) {
        cout << "Диагностика:\n" << result.err;
        if (result.err.back() != '\n') {
            cout << '\n';
        }
    }
}

namespace detail {
inline wstring quote_argument(const wstring& argument) {
    wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : argument) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        // Перед кавычкой удваиваем обратные слеши и экранируем саму кавычку.
        result.append(ch == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        result += ch;
        slashes = 0;
    }
    result.append(2 * slashes, L'\\');
    return result + L"\"";
}

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE value) : value(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
        }
    }
};
} // namespace detail

inline Result run(const fs::path& exe, const vector<fs::path>& args = {},
                  const string& stdin_text = "") {
    const auto dir = work_dir();
    const auto prefix = "_io_" + to_string(GetCurrentProcessId()) + "_" +
                        to_string(GetCurrentThreadId());
    const auto input_file = dir / (prefix + ".in");
    const auto output_file = dir / (prefix + ".out");
    const auto error_file = dir / (prefix + ".err");
    write(input_file, stdin_text);
    DWORD code;
    {
        SECURITY_ATTRIBUTES permissions{sizeof(permissions), nullptr, TRUE};
        detail::Handle input(CreateFileW(input_file.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                         &permissions, OPEN_EXISTING, 0, nullptr));
        detail::Handle output(CreateFileW(output_file.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                          &permissions, CREATE_ALWAYS, 0, nullptr));
        detail::Handle errors(CreateFileW(error_file.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                          &permissions, CREATE_ALWAYS, 0, nullptr));
        if (input.value == INVALID_HANDLE_VALUE || output.value == INVALID_HANDLE_VALUE ||
            errors.value == INVALID_HANDLE_VALUE) {
            throw runtime_error("Не удалось перенаправить потоки программы " + exe.u8string());
        }
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = input.value;
        start.hStdOutput = output.value;
        start.hStdError = errors.value;
        wstring command = detail::quote_argument(exe.wstring());
        for (const auto& arg : args) {
            command += L" " + detail::quote_argument(arg.wstring());
        }
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, 0, nullptr,
                            nullptr, &start, &process)) {
            throw runtime_error("Не удалось запустить " + exe.u8string() +
                                ", код Windows " + to_string(GetLastError()));
        }
        detail::Handle child(process.hProcess);
        detail::Handle thread(process.hThread);
        if (WaitForSingleObject(child.value, INFINITE) != WAIT_OBJECT_0 ||
            !GetExitCodeProcess(child.value, &code)) {
            throw runtime_error("Не удалось дождаться завершения " + exe.u8string());
        }
    }
    return {static_cast<int>(code), lines(output_file), lines(error_file)};
}

inline string checked(const fs::path& exe, const vector<fs::path>& args = {},
                      const string& stdin_text = "") {
    Result result = run(exe, args, stdin_text);
    if (result.status != 0) {
        throw runtime_error(exe.u8string() + ", код " + to_string(result.status) + "\n" +
                            result.err + result.out);
    }
    return result.out;
}

// Поисковые программы возвращают JSON. Стандартный json разбирает весь ответ,
// а тест на C++ запрашивает нужные поля, например total или номера из results.id.
inline map<string, string> json_fields(const string& response, const vector<string>& fields) {
    const char* extract = R"PY(
import json, math, sys

def checked_text(key, value):
    if key in ("error", "mode", "query"):
        valid = isinstance(value, str) and "\0" not in value
    elif key == "score":
        valid = type(value) in (int, float) and math.isfinite(value)
    else:
        valid = type(value) is int and value >= 0
    if not valid:
        raise ValueError(f"{key}: неверный тип или значение")
    return str(value)

def reject_constant(value):
    raise ValueError(f"{value}: ожидается конечное число JSON")

try:
    obj = json.load(sys.stdin, parse_constant=reject_constant)
    for field in sys.argv[1:]:
        if field.startswith("results."):
            key = field.split(".")[1]
            rows = obj["results"]
            if not isinstance(rows, list):
                raise ValueError("results: ожидается массив")
            value = " ".join(checked_text(key, row[key]) for row in rows)
        else:
            value = checked_text(field, obj[field])
        sys.stdout.buffer.write(value.encode("utf-8") + b"\0")
except (ValueError, KeyError, TypeError) as error:
    sys.exit(f"Некорректный ответ JSON: {error}")
)PY";
    vector<fs::path> args = {"-X", "utf8", "-c", fs::u8path(extract)};
    args.insert(args.end(), fields.begin(), fields.end());
    istringstream values(checked(python(), args, response));
    map<string, string> result;
    for (const string& field : fields) {
        expect_true(bool(getline(values, result[field], '\0')), "Нет поля " + field);
    }
    return result;
}

// Обычный поиск показывает первые 50 совпадений, но total считает все.
// В input.txt ожидаемые номера перечислены полностью.
struct ExpectedPage {
    size_t total = 0;
    string ids;
};

inline ExpectedPage expected_page(const string& id_list, char separator) {
    ExpectedPage page;
    istringstream input(id_list == "-" ? "" : id_list);
    for (string id; getline(input, id, separator);) {
        const unsigned document = parse_number<unsigned>(id);
        if (page.total < 50) {
            if (!page.ids.empty()) {
                page.ids += ' ';
            }
            page.ids += to_string(document);
        }
        ++page.total;
    }
    return page;
}

// Поисковые программы выдают по одному ответу на каждую строку stdin.
struct QueryAnswers {
    vector<string> lines;
    string group_error;

    const string& at(size_t index) const {
        // При сбое общего процесса каждый его запрос получает FAIL в своей проверке.
        if (!group_error.empty()) {
            throw runtime_error(group_error);
        }
        return lines.at(index);
    }
};

inline QueryAnswers query_batch(const fs::path& exe, const vector<fs::path>& args,
                                const vector<string>& queries) {
    QueryAnswers answers;
    if (queries.empty()) {
        return answers;
    }
    string input;
    for (const string& query : queries) {
        input += query;
        input += '\n';
    }
    try {
        istringstream output(checked(exe, args, input));
        string answer;
        while (getline(output, answer)) {
            answers.lines.push_back(answer);
        }
        expect_equal(answers.lines.size(), queries.size(), "Число строк в ответе программы");
    } catch (const exception& error) {
        // Другие процессы и веб-страницы проверяются независимо от этой группы.
        answers.group_error = error.what();
    }
    return answers;
}

// Учебный корпус для поиска в LR8 и LR13.
struct FixtureDoc {
    string title, url;
    vector<string> terms;
};

// В отпечаток FNV-1a входят заголовок и URL каждой карточки с нулём после каждого поля.
constexpr uint64_t fingerprint_seed = 14695981039346656037ull;

inline void hash_card(uint64_t& fingerprint, const string& title, const string& url) {
    for (unsigned char byte : title + '\0' + url + '\0') {
        fingerprint = (fingerprint ^ byte) * 1099511628211ull;
    }
}

inline void write_bool_fixture(const fs::path& direct, const fs::path& inverted,
                               const vector<FixtureDoc>& docs, unsigned flags = 0) {
    map<string, vector<uint32_t>> postings;
    for (size_t i = 0; i < docs.size(); ++i) {
        auto id = static_cast<uint32_t>(i + 1);
        for (const auto& word : docs[i].terms) {
            auto& ids = postings[word];
            if (ids.empty() || ids.back() != id) {
                ids.push_back(id);
            }
        }
    }

    auto put = [](string& bytes, uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i) {
            bytes.push_back(static_cast<char>(value & 255));
            value >>= 8;
        }
    };
    uint64_t fingerprint = fingerprint_seed;
    string records, dictionary, lists;
    for (size_t i = 0; i < docs.size(); ++i) {
        const auto& doc = docs[i];
        hash_card(fingerprint, doc.title, doc.url);
        put(records, i + 1, 4);
        put(records, doc.title.size(), 4);
        put(records, doc.url.size(), 4);
        records += doc.title;
        records += doc.url;
    }
    for (const auto& [word, ids] : postings) {
        put(dictionary, word.size(), 4);
        put(dictionary, ids.size(), 4);
        put(dictionary, lists.size(), 8);
        dictionary += word;
        for (auto id : ids) {
            put(lists, id, 4);
        }
    }

    string cards("IRDOCS1\0", 8);
    put(cards, 1, 4);
    put(cards, docs.size(), 4);
    put(cards, fingerprint, 8);
    write(direct, cards + records);

    const uint64_t lists_offset = 48 + dictionary.size();
    string header("IRBOOL2\0", 8);
    put(header, 2, 4);
    put(header, flags, 4);
    put(header, docs.size(), 4);
    put(header, postings.size(), 4);
    put(header, fingerprint, 8);
    put(header, lists_offset, 8);
    put(header, lists_offset + lists.size(), 8);
    write(inverted, header + dictionary + lists);
}

// Запустить web.py на свободном порту и получить страницу, которую увидит браузер.
// Параметры запроса передаются отдельными аргументами, включая пробелы, кавычки и кириллицу.
inline string fetch_search_page(const vector<fs::path>& server_arguments, const string& query,
                                const string& offset = "0") {
    const char* request = R"PY(
import subprocess, sys
from urllib.parse import urlencode
from urllib.request import urlopen

query, offset, web, lab, *options = sys.argv[1:]
command = [sys.executable, "-B", "-X", "utf8", web, lab, *options, "--port", "0"]
with subprocess.Popen(command, stdout=subprocess.PIPE, encoding="utf-8") as server:
    try:
        address = server.stdout.readline().strip().rstrip("/")
        params = {"q": query, "offset": offset}
        if lab == "8":
            params["stem"] = 0
        with urlopen(address + "/?" + urlencode(params), timeout=30) as reply:
            sys.stdout.buffer.write(reply.read())
    finally:
        server.terminate()
)PY";
    vector<fs::path> args = {"-B", "-X", "utf8", "-c", request, fs::u8path(query), fs::u8path(offset)};
    args.insert(args.end(), server_arguments.begin(), server_arguments.end());
    return checked(python(), args);
}
} // namespace irtest
