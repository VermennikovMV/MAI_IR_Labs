// LR8. [queries] идут строками в search.exe. [web] открываются как запросы браузера.
// Для каждой строки input.txt мост сравнивает ответ программы с указанным рядом эталоном.
#include "../../../Сборка/test_support.hpp"

using namespace std;
using namespace irtest;

struct QueryCase {
    string query;
    string expected;
};

vector<string> split_words(const string& text);

// CLI печатает по строке JSON на запрос. Сверяем сообщение об ошибке или номера и число документов.
void check_cli_answer(const QueryCase& example, const string& answer) {
    cout << "Вход: " << example.query
         << "\nОжидание: " << example.expected << "\nВыход: " << answer << '\n';
    if (example.expected.rfind("ERROR ", 0) == 0) {
        const auto fields = json_fields(answer, {"query", "error"});
        expect_equal(fields.at("query"), example.query, "Текст запроса");
        expect_equal(fields.at("error"), example.expected.substr(6), "Ошибка разбора запроса");
    } else {
        const auto fields = json_fields(answer, {"query", "total", "offset", "results.id"});
        const auto page = expected_page(example.expected, ' ');
        expect_equal(fields.at("query"), example.query, "Текст запроса");
        expect_equal(fields.at("total"), to_string(page.total), "Общее число документов");
        expect_equal(fields.at("offset"), string("0"), "Базовая выдача с первого документа");
        expect_equal(fields.at("results.id"), page.ids, "Номера документов и их порядок");
    }
}

// За один запуск search.exe обрабатывает все строки для выбранного индекса.
void test_queries(Batch& batch, const string& mode, const vector<QueryCase>& queries, const fs::path& dir) {
    QueryAnswers answers;
    if (mode == "raw" || mode == "stem") {
        vector<string> requests;
        for (const auto& example : queries) {
            requests.push_back(example.query);
        }
        answers = query_batch(build_dir() / "search.exe", {dir / "direct.bin", dir / (mode + ".bin")}, requests);
    } else {
        answers.group_error = "Неизвестный режим " + mode + ". В input.txt ожидается raw или stem.";
    }

    for (size_t i = 0; i < queries.size(); ++i) {
        const auto& example = queries[i];
        batch.check(mode + " | " + example.query, [&] {
            check_cli_answer(example, answers.at(i));
        });
    }
}

struct PageCase {
    string query;
    string offset;
    int expected_rows;
    string expected_text;
};

// Проверяется страница, которую отдаёт настоящий локальный сервер, включая ссылки на соседние страницы.
void test_page(const PageCase& example, const fs::path& dir) {
    string html = fetch_search_page({fs::u8path("../Сборка/web.py"), "8", "--exe",
                                    build_dir() / "search.exe", "--direct-index", dir / "direct.bin",
                                    "--index", dir / "raw.bin",
                                    "--stem-index", dir / "stem.bin"}, example.query, example.offset);
    int count = 0;
    for (size_t pos = html.find("<li>"); pos != string::npos; pos = html.find("<li>", pos + 4)) {
        ++count;
    }
    bool has_text = html.find(example.expected_text) != string::npos;
    cout << "\n[ТЕСТ HTTP] q=" << example.query << " offset=" << example.offset
         << "\nОжидание: " << example.expected_rows << " строк и фрагмент " << example.expected_text
         << "\nВыход: документов на странице " << count;
    if (has_text) {
        cout << " | " << example.expected_text;
    }
    cout << '\n';
    expect_equal(count, example.expected_rows, "Число документов на странице");
    expect_true(has_text, "На странице ожидался текст: " + example.expected_text);
}

// Подготовка данных. В учебном наборе заранее известны слова каждого документа.

vector<string> split_words(const string& text) {
    istringstream stream(text);
    vector<string> words;
    string word;
    while (stream >> word) {
        words.push_back(word);
    }
    return words;
}

struct DocumentCase {
    int copies;
    string title;
    string raw;
    string stem;
};

struct TestPlan {
    vector<DocumentCase> documents;
    map<string, vector<QueryCase>> query_groups;
    vector<PageCase> pages;
};

TestPlan read_examples() {
    TestPlan plan;
    string section;
    for (const auto& fields : read_tab_rows(input_path())) {
        if (fields.size() == 1 && fields[0].rfind("[", 0) == 0) {
            section = fields[0];
        } else if (section == "[documents]") {
            expect_equal(fields.size(), size_t(4), "Четыре поля в [documents]");
            int copies = parse_number<int>(fields[0]);
            expect_true(copies > 0, "Число копий должно быть положительным");
            plan.documents.push_back({copies, fields[1], fields[2], fields[3]});
        } else if (section == "[queries]") {
            expect_equal(fields.size(), size_t(3), "Три поля в [queries]");
            plan.query_groups[fields[0]].push_back({fields[1], fields[2]});
        } else if (section == "[web]") {
            expect_equal(fields.size(), size_t(4), "Четыре поля в [web]");
            // Сервер получает смещение в точности как при вводе в адресную строку.
            plan.pages.push_back({fields[0], fields[1], parse_number<int>(fields[2]), fields[3]});
        } else {
            throw runtime_error("Неизвестная секция");
        }
    }
    expect_true(!plan.documents.empty() && (!plan.query_groups.empty() || !plan.pages.empty()), "Нет документов или проверок");
    return plan;
}

void build_test_indexes(const vector<DocumentCase>& documents, const fs::path& dir) {
    vector<FixtureDoc> raw, stem;
    for (const auto& doc : documents) {
        auto words = split_words(doc.raw);
        auto stems = split_words(doc.stem);
        expect_equal(words.size(), stems.size(), "Число исходных слов и основ");
        for (int i = 0; i < doc.copies; ++i) {
            string id = to_string(raw.size() + 1);
            string url = "https://example.org/" + id;
            string title = doc.title;
            if (doc.copies > 1) {
                title += " " + id;
            }
            raw.push_back({title, url, words});
            stem.push_back({title, url, stems});
        }
        cout << "Документы: " << doc.title << " × " << doc.copies << " | " << doc.raw << '\n';
    }
    write_bool_fixture(dir / "direct.bin", dir / "raw.bin", raw, 0);
    write_bool_fixture(dir / "direct.bin", dir / "stem.bin", stem, 3);
}

void run_examples() {
    const auto plan = read_examples();
    const auto dir = work_dir();
    build_test_indexes(plan.documents, dir);

    Batch batch;
    for (const auto& [mode, queries] : plan.query_groups) {
        test_queries(batch, mode, queries, dir);
    }
    for (const auto& page : plan.pages) {
        batch.check("HTTP | " + page.query + " | offset=" + page.offset, [&] {
            test_page(page, dir);
        });
    }
    batch.finish();
}

int main() {
    return run_tests(run_examples);
}
