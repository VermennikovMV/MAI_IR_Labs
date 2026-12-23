// LR13. Строки DOC задают небольшую коллекцию. Строки QUERY уходят одним пакетом в rank.exe.
// Мост сравнивает порядок документов и баллы из ответа с последним полем строки.
#include "../../../Сборка/test_support.hpp"
#include <cmath>

using namespace std;
using namespace irtest;

struct IndexFiles {
    fs::path program = build_dir() / "rank.exe";
    fs::path tokens = work_dir() / "tokens.tsv";
    fs::path direct = work_dir() / "direct.bin";
    fs::path inverted = work_dir() / "inverted.bin";
    fs::path weights = work_dir() / "weights.bin";
};

// Правильные результаты читаем слева направо. docID сравнивается точно,
// а балл из ввода округлён до шести знаков, отсюда допуск 0,000001.
void check_hits(const map<string, string>& fields, const string& expected) {
    istringstream ids(fields.at("results.id"));
    istringstream scores(fields.at("results.score"));
    istringstream pairs(expected == "-" ? "" : expected);
    size_t total = 0;
    for (string pair; pairs >> pair;) {
        const auto separator = pair.find('=');
        expect_true(separator != string::npos, "В input.txt ожидается пара docID=балл");
        const auto expected_id = parse_number<unsigned>(pair.substr(0, separator));
        const auto expected_score = parse_number<double>(pair.substr(separator + 1));
        if (total < 50) {
            unsigned id;
            double score;
            expect_true(bool(ids >> id) && bool(scores >> score), "В выдаче не хватает документов");
            expect_equal(id, expected_id, "Место документа в выдаче");
            expect_true(abs(score - expected_score) <= 1e-6, "Косинусная близость документа");
        }
        ++total;
    }
    string extra;
    expect_true(!(ids >> extra), "Лишний документ в выдаче");
    expect_equal(fields.at("total"), to_string(total), "Число найденных документов");
}

void check_query(const string& actual, const string& query, const string& expected_mode,
                 const string& expected_hits) {
    cout << "Ответ rank.exe: " << actual << '\n';
    if (expected_mode == "error") {
        const auto fields = json_fields(actual, {"query", "error"});
        expect_equal(fields.at("query"), query, "Текст запроса");
        expect_equal(fields.at("error"), expected_hits, "Ошибка разбора запроса");
    } else {
        const auto fields = json_fields(actual, {"query", "mode", "total", "offset", "results.id", "results.score"});
        expect_equal(fields.at("query"), query, "Текст запроса");
        expect_equal(fields.at("mode"), expected_mode, "Режим обработки запроса");
        expect_equal(fields.at("offset"), string("0"), "Базовая выдача с первого документа");
        check_hits(fields, expected_hits);
    }
}

void test_page(const IndexFiles& files, const string& query, const string& offset,
               const string& expected_id, const string& expected_total) {
    const auto actual = checked(files.program,
                                {"search", files.direct, files.inverted, files.weights, "--limit", "1", "--offset", offset},
                                query + "\n");
    cout << actual;
    const auto fields = json_fields(actual, {"query", "offset", "total", "results.id"});
    expect_equal(fields.at("query"), query, "Текст запроса");
    expect_equal(fields.at("offset"), offset, "Смещение страницы");
    expect_equal(fields.at("total"), expected_total, "Число документов до ограничения выдачи");
    expect_equal(fields.at("results.id"), expected_id == "-" ? string() : expected_id, "Номера на странице");
}

void test_web(const IndexFiles& files, const string& query, const string& expected_title) {
    auto web = fs::absolute(fs::path(L"../Сборка/web.py"));
    auto html = fetch_search_page({web, "13", "--exe", files.program, "--direct-index", files.direct,
                                   "--index", files.inverted,
                                   "--weights", files.weights}, query);
    const auto at = html.find(expected_title);
    cout << "Фрагмент HTML: " << (at == string::npos ? "(не найден)" : html.substr(at, expected_title.size())) << '\n';
    expect_true(at != string::npos, "В HTML отсутствует ожидаемый заголовок");
}

using Row = vector<string>;

vector<Row> prepare_index(const IndexFiles& files) {
    vector<FixtureDoc> docs;
    vector<Row> cases;
    string token_rows;
    for (const auto& row : read_tab_rows(input_path())) {
        expect_true(row.size() >= 3, "Неполная строка в input.txt");
        if (row[0] != "DOC") {
            cases.push_back(row);
            continue;
        }
        string id = to_string(docs.size() + 1);
        docs.push_back({row[1], "https://example.org/" + id, {}});
        cout << "Документ " << id << " — " << row[1] << " | " << row[2] << '\n';
        if (row[2] == "-") {
            continue;
        }
        // Для частот сохраняем все повторы. Булев индекс хранит номер статьи один раз.
        istringstream words(row[2]);
        for (string word; words >> word;) {
            docs.back().terms.push_back(word);
            token_rows += id + "\t" + word + "\n";
        }
    }
    expect_true(!docs.empty() && !cases.empty(), "Пустой набор тестов");
    write(files.tokens, token_rows);
    write_bool_fixture(files.direct, files.inverted, docs);
    cout << "\nРазмер индекса LR7: " << fs::file_size(files.direct) + fs::file_size(files.inverted) << " Б\n";
    cout << "Частоты для ранжирования: "
         << checked(files.program, {"build", files.direct, files.inverted, files.tokens, files.weights});
    return cases;
}

void run_suite() {
    IndexFiles files;
    const auto cases = prepare_index(files);
    vector<string> queries;
    for (const auto& row : cases) {
        if (row[0] == "QUERY") {
            queries.push_back(row[1]);
        }
    }
    const auto answers = query_batch(files.program, {"search", files.direct, files.inverted, files.weights}, queries);

    Batch batch;
    size_t query_index = 0;
    for (const auto& row : cases) {
        const string& kind = row[0];
        batch.check(kind + " | " + row[1], [&] {
            cout << "Строка input.txt:";
            for (const auto& field : row) {
                cout << "  " << field;
            }
            cout << '\n';
            if (kind == "QUERY") {
                expect_equal(row.size(), 4u, "Поля QUERY: запрос, режим, ожидаемая выдача");
                check_query(answers.at(query_index), row[1], row[2], row[3]);
            } else if (kind == "PAGE") {
                expect_equal(row.size(), 5u, "Поля PAGE: запрос, смещение, документ на странице и всего найдено");
                test_page(files, row[1], row[2], row[3], row[4]);
            } else if (kind == "WEB") {
                expect_equal(row.size(), 3u, "Поля WEB: запрос и заголовок");
                test_web(files, row[1], row[2]);
            } else {
                throw runtime_error("Неизвестный тип проверки: " + kind);
            }
        });
        if (kind == "QUERY") {
            ++query_index;
        }
    }
    batch.finish();
}

int main() {
    return run_tests(run_suite);
}
