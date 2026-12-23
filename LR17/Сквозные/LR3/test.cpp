// Мост LR3. DOC отправляется в stdin tokenize.exe. PACK отправляет все DOC одним файлом.
// Программа сама выделяет токены; мост сравнивает напечатанные строки с эталоном.
#include "../../../Сборка/test_support.hpp"

using namespace std;
using namespace irtest;
using Row = vector<string>;

string tokens_as_lines(const string& words, const string& prefix = "") {
    string result;
    if (words != "∅") {
        istringstream input(words);
        for (string word; input >> word;) {
            result += prefix + word + "\n";
        }
    }
    return result;
}

void check_document(const Row& row, const fs::path& program) {
    // Поля DOC / CRLF: режим, исходный текст, ожидаемые токены.
    expect_equal(row.size(), size_t{3}, "Нужны текст и ожидаемые слова");
    string input = row[1];
    if (input == "∅") {
        input.clear();
    }
    if (row[0] == "CRLF") {
        input += "\r\n";
    }
    cout << "Вход: " << row[1] << "\nОжидаемые токены: " << row[2] << '\n';
    const Result actual = run(program, {}, input);
    show_result(actual);
    expect_equal(actual.status, 0, "Код завершения");
    expect_equal(actual.out, tokens_as_lines(row[2]), "Токены");
    const string bytes = "\"scanned_bytes_approx\":" + to_string(input.size()) + "}";
    expect_true(actual.err.find(bytes) != string::npos, "Число прочитанных байтов");
}

struct Corpus {
    string bytes = string("IRTEXT1\0", 8);
    string expected_output;
    size_t documents = 0;
};

// Формат входного пакета LR3: длина текста в четырёх байтах, затем сам текст.
Corpus pack_documents(const vector<Row>& rows) {
    Corpus corpus;
    for (const Row& row : rows) {
        if (row[0] != "DOC") {
            continue;
        }
        expect_equal(row.size(), size_t{3}, "Поля DOC");
        string text = row[1];
        if (text == "∅") {
            text.clear();
        }
        for (unsigned shift = 0; shift < 32; shift += 8) {
            corpus.bytes.push_back(static_cast<char>((text.size() >> shift) & 255));
        }
        corpus.bytes += text;
        ++corpus.documents;
        corpus.expected_output += tokens_as_lines(row[2], to_string(corpus.documents) + "\t");
    }
    expect_true(corpus.documents != 0, "В пакете должны быть документы DOC");
    return corpus;
}

void check_packet(const Row& row, const fs::path& program, const vector<Row>& rows) {
    auto corpus = pack_documents(rows);
    const fs::path file = work_dir() / "corpus.pack";
    if (row[0] == "TRUNCATE") {
        expect_equal(row.size(), size_t{4}, "Поля TRUNCATE");
        size_t remove = parse_number<size_t>(row[1]);
        expect_true(remove <= corpus.bytes.size(), "Число удаляемых байтов больше пакета");
        corpus.bytes.resize(corpus.bytes.size() - remove);
        cout << "Вход: пакет без последних " << remove << " байт\n";
    } else {
        expect_equal(row.size(), size_t{5}, "Поля PACK");
        cout << "Вход: все DOC из input.txt (" << corpus.documents << " документов)\n";
    }
    write(file, corpus.bytes);
    const Result actual = run(program, {"--packed", file});
    show_result(actual);
    if (row[0] == "TRUNCATE") {
        expect_equal(actual.status, parse_number<int>(row[2]), "Код ошибки");
        expect_true(actual.err.find(row[3]) != string::npos, "Ожидаемая ошибка: " + row[3]);
        return;
    }
    expect_equal(actual.status, 0, "Код завершения");
    expect_equal(actual.out, corpus.expected_output, "Пары «номер документа, токен»");
    const string statistics = "\"documents\":" + row[1] + ",\"tokens\":" + row[2] +
                              ",\"characters\":" + row[3] + ",\"mean_length\":" + row[4] + ",";
    expect_true(actual.err.find(statistics) != string::npos, "Ожидаемая статистика: " + statistics);
}

void check_zero_byte(const Row& row, const fs::path& program) {
    expect_equal(row.size(), size_t{5}, "Поля NUL");
    cout << "Вход: " << row[1] << " [нулевой байт] " << row[2] << '\n';
    const Result actual = run(program, {}, row[1] + '\0' + row[2]);
    show_result(actual);
    expect_equal(actual.status, parse_number<int>(row[3]), "Код ошибки");
    expect_true(actual.err.find(row[4]) != string::npos, "Ожидаемая ошибка: " + row[4]);
}

void check_all() {
    const auto rows = read_tab_rows(input_path());
    const fs::path program = build_dir() / "tokenize.exe";
    Batch batch;
    for (const Row& row : rows) {
        batch.check(row[0], [&] {
            if (row[0] == "DOC" || row[0] == "CRLF") {
                check_document(row, program);
            } else if (row[0] == "PACK" || row[0] == "TRUNCATE") {
                check_packet(row, program, rows);
            } else if (row[0] == "NUL") {
                check_zero_byte(row, program);
            } else {
                throw runtime_error("Неизвестный сценарий: " + row[0]);
            }
        });
    }
    batch.finish();
}

int main() {
    return run_tests(check_all);
}
