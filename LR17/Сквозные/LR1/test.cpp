// LR1. Весь набор примеров и ожидаемых ответов записан в input.txt.
#include "../../../Сборка/test_support.hpp"

using namespace std;
using namespace irtest;

struct Example {
    string title;
    string mode;
    string input;
    string output;
    string error;
    string manifest;
    string signature;
    string body;
    int exit_code = -1;
};

// Табуляция отделяет название поля от его значения. Табуляции внутри ответа сохраняются.
vector<Example> read_examples() {
    vector<Example> examples;
    istringstream input(lines(input_path()));
    string line;
    while (getline(input, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        size_t tab = line.find('\t');
        expect_true(tab != string::npos, "В строке нужна табуляция: " + line);
        string field = line.substr(0, tab);
        string value = line.substr(tab + 1);
        if (field == "пример") {
            examples.emplace_back();
            examples.back().title = value;
            continue;
        }
        expect_true(!examples.empty(), "Сначала укажите название примера");
        Example& item = examples.back();
        if (field == "режим") {
            item.mode = value;
        } else if (field == "код") {
            item.exit_code = parse_number<int>(value);
        } else if (field == "вход") {
            item.input += value + "\n";
        } else if (field == "вывод") {
            item.output += value + "\n";
        } else if (field == "ошибка") {
            item.error = value;
        } else if (field == "манифест") {
            item.manifest += value + "\n";
        } else if (field == "сигнатура пакета") {
            item.signature = value;
        } else if (field == "текст в пакете") {
            item.body = value;
        } else {
            throw runtime_error("Неизвестное поле: " + field);
        }
    }
    expect_true(!examples.empty(), "В input.txt нет примеров");
    return examples;
}

// Записываем только входные JSON-строки. Эталон остаётся у проверяющего.
void run_example(const Example& item, const fs::path& directory) {
    fs::create_directories(directory);
    const auto json = directory / "corpus.jsonl";
    write(json, item.input);
    cout << "Вход:\n" << (item.input.empty() ? "(пустой файл)\n" : item.input);

    vector<fs::path> arguments = {"-X", "utf8", "program.py"};
    const auto result_dir = directory / "result";
    if (item.mode == "подготовка") {
        // Штатный режим prepare принимает архив .gz. Упаковку выполняет стандартная утилита Python.
        checked(python(), {"-m", "gzip", json});
        arguments.insert(arguments.end(), {"prepare", directory / "corpus.jsonl.gz", result_dir});
    } else {
        expect_true(item.mode == "тексты" || item.mode == "статистика", "Неизвестный режим: " + item.mode);
        arguments.push_back(json);
        if (item.mode == "тексты") {
            arguments.push_back("--show-text");
        }
    }
    const Result actual = run(python(), arguments);
    cout << "Вывод program.py (код " << actual.status << "):\n" << actual.out << actual.err;
    expect_equal(actual.status, item.exit_code, "Код завершения");
    expect_equal(actual.out, item.output, "Вывод программы");
    if (!item.error.empty()) {
        expect_true(actual.err.find(item.error) != string::npos, "В сообщении ожидалось: " + item.error);
    }

    // В примере prepare сверяем также созданные программой файлы с input.txt.
    if (!item.manifest.empty()) {
        const string manifest = lines(result_dir / "manifest.tsv");
        cout << "Строка manifest.tsv:\n" << manifest;
        expect_equal(manifest, item.manifest, "Строка манифеста");
    }
    if (!item.signature.empty() || !item.body.empty()) {
        const string pack = read(result_dir / "corpus.pack");
        // Наш пример содержит одну статью: 8 байтов сигнатуры, 4 байта длины, дальше текст.
        expect_true(pack.size() >= 12, "Слишком короткий corpus.pack");
        expect_equal(item.signature.size(), size_t(7), "В эталоне нужны семь знаков сигнатуры");
        expect_true(pack.substr(0, 8) == item.signature + '\0',
                    "Ожидалась сигнатура " + item.signature + " с нулевым байтом в конце");
        // Длина хранится младшим байтом вперёд. Эталон длины — число байтов ожидаемого текста.
        uint32_t length = 0;
        for (unsigned i = 0; i < 4; ++i) {
            const auto byte = static_cast<unsigned char>(pack[8 + i]);
            length |= uint32_t(byte) << (8 * i);
        }
        cout << "Сигнатура corpus.pack: " << pack.substr(0, 7) << " + нулевой байт\n";
        cout << "Длина текста в заголовке: " << length << " байт\n";
        expect_equal(length, item.body.size(), "Число байтов текста в заголовке");
        const string text = pack.substr(12);
        cout << "Текст в corpus.pack: " << text << '\n';
        expect_equal(text, item.body, "Текст статьи в пакете");
    }
}

void check_all() {
    Batch batch;
    int number = 0;
    for (const Example& item : read_examples()) {
        ++number;
        batch.check(item.title, [&] {
            run_example(item, work_dir() / to_string(number));
        });
    }
    batch.finish();
}

int main() {
    return run_tests(check_all);
}
