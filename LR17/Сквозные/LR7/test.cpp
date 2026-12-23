// LR7. Каждый блок input.txt задаёт вход для index.exe и ожидаемый результат.
// Мост запускает индексатор отдельно для каждого набора и читает оба записанных файла.
#include "../../../Сборка/test_support.hpp"

using namespace std;
using namespace irtest;

struct IndexCase {
    string name;
    string manifest;
    string tokens;
    string postings;
    string error;
};

void check_saved_indexes(const string& direct, const string& inverted, const IndexCase& example);

void check_case(const IndexCase& example, const fs::path& dir) {
    const auto manifest = dir / "manifest.tsv";
    const auto tokens = dir / "tokens.tsv";
    const auto direct = dir / "direct.bin";
    const auto inverted = dir / "inverted.bin";
    fs::remove(direct);
    fs::remove(inverted);
    write(manifest, example.manifest);
    write(tokens, example.tokens);

    cout << "Вход (манифест и токены):\n"
         << example.manifest << example.tokens;
    cout << "Ожидается: " << (example.error.empty() ? "\n" + example.postings : example.error) << '\n';
    const auto reply = run(build_dir() / "index.exe", {manifest, tokens, direct, inverted, "0"});
    show_result(reply);
    if (example.error.empty()) {
        expect_equal(reply.status, 0, "Индекс должен построиться");
        check_saved_indexes(read(direct), read(inverted), example);
    } else {
        expect_equal(reply.status, 2, "Код ошибки при неверных данных");
        expect_true(reply.err.find(example.error) != string::npos, "Ожидалось: " + example.error);
    }
}

// Чтение результата. Индексатор и тест читают формат независимо друг от друга.

struct BinaryReader {
    const string& bytes;
    size_t pos;

    uint64_t number(unsigned width) {
        uint64_t value = 0;
        for (unsigned i = 0; i < width; ++i) {
            const auto byte = static_cast<unsigned char>(bytes.at(pos++));
            value |= uint64_t(byte) << (8 * i);
        }
        return value;
    }

    string text(size_t length) {
        expect_true(pos <= bytes.size() && length <= bytes.size() - pos, "Обрезан индекс");
        string result = bytes.substr(pos, length);
        pos += length;
        return result;
    }
};

// Словарь содержит слово и адрес его списка. Из списка читаем номера документов.
string read_postings(const string& bytes, size_t term_start, size_t list_start, size_t terms) {
    BinaryReader dictionary{bytes, term_start};
    BinaryReader ids{bytes, list_start};
    ostringstream result;
    for (size_t i = 0; i < terms; ++i) {
        const auto length = dictionary.number(4);
        const auto count = dictionary.number(4);
        expect_equal(dictionary.number(8), ids.pos - list_start, "Смещение списка документов");
        result << dictionary.text(length) << '\t';
        for (size_t j = 0; j < count; ++j) {
            if (j > 0) {
                result << ' ';
            }
            result << ids.number(4);
        }
        result << '\n';
    }
    expect_equal(dictionary.pos, list_start, "Граница словаря и списков");
    expect_equal(ids.pos, bytes.size(), "Граница обратного индекса");
    return result.str();
}

// У каждого документа должны сохраниться номер, заголовок и ссылка, даже если его текст пуст.
void check_saved_indexes(const string& direct, const string& inverted, const IndexCase& example) {
    BinaryReader records{direct, 0};
    expect_equal(records.text(8), string("IRDOCS1\0", 8), "Формат прямого индекса");
    expect_equal(records.number(4), 1u, "Версия прямого индекса");
    const auto documents = records.number(4);
    const auto fingerprint = records.number(8);

    BinaryReader header{inverted, 0};
    expect_equal(header.text(8), string("IRBOOL2\0", 8), "Формат обратного индекса");
    expect_equal(header.number(4), 2u, "Версия обратного индекса");
    expect_equal(header.number(4), 0u, "Режим без стемминга");
    expect_equal(header.number(4), documents, "Число документов в обоих индексах");
    const auto terms = header.number(4);
    expect_equal(header.number(8), fingerprint, "Совпадение отпечатков индексов");
    const auto list_start = header.number(8);
    expect_equal(header.number(8), inverted.size(), "Длина обратного индекса");

    const string actual = read_postings(inverted, header.pos, list_start, terms);
    cout << "Обратный индекс (терм → номера документов):\n" << actual;
    expect_equal(actual, example.postings, "Списки документов из [postings]");

    istringstream manifest(example.manifest);
    uint64_t expected_fingerprint = fingerprint_seed;
    size_t count = 0;
    string row;
    while (getline(manifest, row)) {
        istringstream fields(row);
        string id, path, title, url;
        getline(fields, id, '\t');
        getline(fields, path, '\t');
        getline(fields, title, '\t');
        getline(fields, url);
        hash_card(expected_fingerprint, title, url);
        const auto doc_id = records.number(4);
        const auto title_size = records.number(4);
        const auto url_size = records.number(4);
        const string saved_title = records.text(title_size);
        const string saved_url = records.text(url_size);
        cout << "Документ " << doc_id << ": " << saved_title << " | " << saved_url << '\n';
        ++count;
        expect_equal(doc_id, count, "Порядковый номер документа " + id);
        expect_equal(saved_title, title, "Заголовок документа " + id);
        expect_equal(saved_url, url, "Адрес документа " + id);
    }
    expect_equal(count, documents, "Число карточек");
    expect_equal(records.pos, direct.size(), "Граница прямого индекса");
    expect_equal(fingerprint, expected_fingerprint, "Отпечаток карточек манифеста");
}

void finish_case(vector<IndexCase>& cases, const IndexCase& example, const string& section) {
    if (example.name.empty()) {
        return;
    }
    bool complete = section == "[postings]" || (section == "[error]" && !example.error.empty());
    expect_true(complete, "Не задан ожидаемый результат: " + example.name);
    cases.push_back(example);
}

vector<IndexCase> read_examples() {
    vector<IndexCase> cases;
    IndexCase example;
    string section, row;
    istringstream input(read(input_path()));
    while (getline(input, row)) {
        if (!row.empty() && row.back() == '\r') {
            row.pop_back();
        }
        if (row.empty()) {
            continue;
        }
        if (row.rfind("# ", 0) == 0) {
            finish_case(cases, example, section);
            example = {};
            example.name = row.substr(2);
            expect_true(!example.name.empty(), "Пропущено название теста");
            section.clear();
        } else if (row.front() == '[') {
            bool follows = (section.empty() && row == "[manifest]") ||
                           (section == "[manifest]" && row == "[tokens]") ||
                           (section == "[tokens]" && (row == "[postings]" || row == "[error]"));
            expect_true(!example.name.empty() && follows, "Неожиданная секция: " + row);
            section = row;
        } else if (section == "[manifest]") {
            example.manifest += row + '\n';
        } else if (section == "[tokens]") {
            example.tokens += row + '\n';
        } else if (section == "[postings]") {
            example.postings += row + '\n';
        } else if (section == "[error]") {
            example.error = row;
        } else {
            throw runtime_error("Неизвестная секция");
        }
    }
    finish_case(cases, example, section);
    expect_true(!cases.empty(), "Файл тестов пуст");
    return cases;
}

void run_examples() {
    Batch batch;
    for (const auto& example : read_examples()) {
        batch.check(example.name, [&] { check_case(example, work_dir()); });
    }
    batch.finish();
}

int main() {
    return run_tests(run_examples);
}
