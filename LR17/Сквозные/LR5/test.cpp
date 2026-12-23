// input.txt задаёт список токенов, правильную таблицу частот и сценарии запуска zipf.exe.
#include "../../../Сборка/test_support.hpp"
#include <cmath>

using namespace std;
using namespace irtest;

using Row = vector<string>;

// Основная программа принимает строки с полями через табуляцию.
string tsv_line(const Row& row, size_t start) {
    string line;
    for (size_t i = start; i < row.size(); ++i) {
        if (i > start) {
            line += '\t';
        }
        line += row[i];
    }
    return line + "\n";
}

struct Example {
    string tokens;
    string header;
    string frequencies;
};

void check_table(const Row& row, const Example& example, const fs::path& program) {
    expect_equal(row.size(), size_t{3}, "TABLE: число токенов и число разных слов");
    cout << "Вход zipf.exe (ID и токен):\n" << example.tokens;
    const Result actual = run(program, {}, example.tokens);
    show_result(actual);
    expect_equal(actual.status, 0, "Код завершения");
    expect_equal(actual.out, example.header + example.frequencies, "Ранги, слова и частоты");
    const string counters = "\"tokens\":" + row[1] + ",\"terms\":" + row[2] + ",";
    expect_true(actual.err.find(counters) != string::npos, "Ожидаемые счётчики: " + counters);
}

// Для одного ряда известны частоты (вход --plot) и точки X,Y на готовом графике.
struct PlotSeries {
    string table;
    string expected_points;
};

// Берём координаты именно из элемента с нужным id. У polyline они в points, у path — в d.
string svg_coordinates(const string& svg, const string& id, const string& attribute) {
    const size_t id_pos = svg.find(" id='" + id + "'");
    expect_true(id_pos != string::npos, "В SVG нужен элемент " + id);
    const size_t tag_start = svg.rfind('<', id_pos);
    const string tag = svg.substr(tag_start, svg.find('>', id_pos) - tag_start);
    const string key = " " + attribute + "='";
    const size_t name_pos = tag.find(key);
    expect_true(name_pos != string::npos, "У " + id + " нужны координаты " + attribute);
    const size_t start = name_pos + key.size();
    return tag.substr(start, tag.find('\'', start) - start);
}

vector<double> coordinates(string text) {
    // M и L в записи прямой Ципфа означают «из точки ... в точку ...».
    for (char& ch : text) {
        if (ch == ',' || ch == 'M' || ch == 'L') {
            ch = ' ';
        }
    }
    istringstream input(text);
    vector<double> values;
    double value;
    while (input >> value) {
        values.push_back(value);
    }
    expect_true(input.eof(), "Координаты SVG должны быть числами");
    return values;
}

void check_coordinates(const string& svg, const string& id, const string& attribute,
                       const string& expected) {
    const string found = svg_coordinates(svg, id, attribute);
    cout << id << ": " << found << '\n';
    const auto actual = coordinates(found);
    const auto wanted = coordinates(expected);
    expect_true(!wanted.empty(), "В input.txt нужны ожидаемые точки " + id);
    expect_equal(actual.size(), wanted.size(), "Число координат " + id);
    for (size_t i = 0; i < wanted.size(); ++i) {
        expect_true(abs(actual[i] - wanted[i]) <= 0.02,
                    id + ": ожидались точки " + expected);
    }
}

void check_plot(const Row& scenario, const vector<Row>& rows,
                const Example& example, const fs::path& program) {
    PlotSeries raw{example.header, ""};
    PlotSeries stem{example.header, ""};
    for (const Row& row : rows) {
        if (row[0] != "RAW" && row[0] != "STEM") {
            continue;
        }
        expect_equal(row.size(), size_t{5}, "RAW/STEM: ранг, слово, частота и точка SVG");
        PlotSeries& series = row[0] == "RAW" ? raw : stem;
        series.table += row[1] + "\t" + row[2] + "\t" + row[3] + "\n";
        series.expected_points += row[4] + " ";
    }
    const fs::path raw_file = work_dir() / "raw.tsv";
    const fs::path stem_file = work_dir() / "stem.tsv";
    const fs::path svg = work_dir() / "zipf.svg";
    if (scenario[0] == "BAD_PLOT") {
        expect_equal(scenario.size(), size_t{6}, "BAD_PLOT: код, сообщение, ранг, слово и частота");
        raw.table = example.header + tsv_line(scenario, 3);
    }
    cout << "Таблица до стемминга:\n" << raw.table << "Таблица после стемминга:\n" << stem.table;
    write(raw_file, raw.table);
    write(stem_file, stem.table);
    fs::remove(svg);  // Проверяем файл, созданный именно этим запуском.
    const Result actual = run(program, {"--plot", raw_file, stem_file, svg});
    show_result(actual);
    if (scenario[0] == "BAD_PLOT") {
        expect_equal(actual.status, parse_number<int>(scenario[1]), "Код ошибки");
        expect_true(actual.err.find(scenario[2]) != string::npos, "Ожидаемая ошибка: " + scenario[2]);
        return;
    }
    expect_equal(actual.status, 0, "Код завершения");
    expect_true(scenario.size() >= 2, "PLOT: нужны координаты прямой Ципфа");
    const string image = read(svg);
    check_coordinates(image, "raw", "points", raw.expected_points);
    check_coordinates(image, "stem", "points", stem.expected_points);
    check_coordinates(image, "zipf", "d", scenario[1]);
    for (size_t i = 2; i < scenario.size(); ++i) {
        expect_true(image.find(scenario[i]) != string::npos, "В SVG ожидается " + scenario[i]);
    }
}

void check_all() {
    const auto rows = read_tab_rows(input_path());
    const fs::path program = build_dir() / "zipf.exe";
    Example example;
    for (const Row& row : rows) {
        if (row[0] == "TOKEN") {
            example.tokens += tsv_line(row, 1);
        } else if (row[0] == "HEADER") {
            example.header += tsv_line(row, 1);
        } else if (row[0] == "FREQ") {
            example.frequencies += tsv_line(row, 1);
        }
    }

    Batch batch;
    for (const Row& row : rows) {
        if (row[0] == "TOKEN" || row[0] == "HEADER" || row[0] == "FREQ" ||
            row[0] == "RAW" || row[0] == "STEM") {
            continue;  // Данные для запуска. Далее идут сами проверки.
        }
        batch.check(row[0], [&] {
            if (row[0] == "TABLE") {
                check_table(row, example, program);
            } else if (row[0] == "PLOT" || row[0] == "BAD_PLOT") {
                check_plot(row, rows, example, program);
            } else if (row[0] == "EMPTY") {
                cout << "Вход: пустой поток токенов\n";
                const Result actual = run(program);
                show_result(actual);
                expect_equal(actual.status, 0, "Код завершения");
                expect_equal(actual.out, example.header, "Ожидается только заголовок таблицы");
            } else if (row[0] == "ERROR") {
                expect_true(row.size() >= 4, "ERROR: код, сообщение и входная строка");
                const string input = tsv_line(row, 3);
                cout << "Вход zipf.exe:\n" << input;
                const Result actual = run(program, {}, input);
                show_result(actual);
                expect_equal(actual.status, parse_number<int>(row[1]), "Код ошибки");
                expect_true(actual.err.find(row[2]) != string::npos, "Ожидаемая ошибка: " + row[2]);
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
