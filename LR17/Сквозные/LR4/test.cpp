// Каждый RUN отправляет stem.exe все слова WORD одним потоком.
// Каждая заведомо ошибочная строка ERROR запускается отдельно: программа останавливается на ошибке.
#include "../../../Сборка/test_support.hpp"

using namespace std;
using namespace irtest;

using Row = vector<string>;

// Поля WORD: номер документа, слово, ожидаемая основа в каждом из двух режимов.
void check_words(const Row& scenario, const vector<Row>& rows, const fs::path& program) {
    expect_equal(scenario.size(), size_t{4}, "Поля RUN");
    const string& mode = scenario[1];
    expect_true(mode == "--ru-en" || mode == "--plain", "Неизвестный режим: " + mode);
    string input;
    string expected;
    for (const Row& row : rows) {
        if (row[0] != "WORD") {
            continue;
        }
        expect_equal(row.size(), size_t{5}, "Поля WORD");
        if (mode == "--ru-en") {
            input += row[1] + "\t" + row[2] + "\n";
            expected += row[1] + "\t" + row[3] + "\n";
        } else {
            input += row[2] + "\n";
            expected += row[4] + "\n";
        }
    }

    expect_true(!input.empty(), "Нужны строки WORD");
    cout << "Вход stem.exe " << mode << ":\n" << input;
    const Result actual = run(program, {mode}, input);
    show_result(actual);
    expect_equal(actual.status, 0, "Код завершения");
    expect_equal(actual.out, expected, "Все слова после стемминга в режиме " + mode);
    const string counters = "\"changed_ru\":" + scenario[2] + ",\"changed_en\":" + scenario[3] + ",";
    expect_true(actual.err.find(counters) != string::npos, "Ожидаемые счётчики: " + counters);
}

void check_error(const Row& row, const fs::path& program) {
    expect_true(row.size() >= 4, "ERROR: код, сообщение и входная строка");
    // Собираем исходную строку, сохраняя пустые поля и табуляцию между ними.
    string input = row[3];
    for (size_t i = 4; i < row.size(); ++i) {
        input += "\t" + row[i];
    }
    cout << "Вход stem.exe --ru-en:\n" << input << '\n';
    const Result actual = run(program, {"--ru-en"}, input + "\n");
    show_result(actual);
    expect_equal(actual.status, parse_number<int>(row[1]), "Код ошибки");
    expect_true(actual.err.find(row[2]) != string::npos, "Ожидаемая ошибка: " + row[2]);
}

void check_all() {
    const auto rows = read_tab_rows(input_path());
    const fs::path program = build_dir() / "stem.exe";
    Batch batch;
    for (const Row& row : rows) {
        if (row[0] == "WORD") {
            continue;  // Данные для обоих запусков RUN.
        }
        batch.check(row[0], [&] {
            if (row[0] == "RUN") {
                check_words(row, rows, program);
            } else if (row[0] == "ERROR") {
                check_error(row, program);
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
