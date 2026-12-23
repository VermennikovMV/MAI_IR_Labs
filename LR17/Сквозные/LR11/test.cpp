// LR11. Из строк DOC строим два индекса. Другие строки проверяют результат работы positions.exe.
// Все запросы FIND подаются одним списком на каждый индекс. Эталоны остаются в мосте.
#include "../../../Сборка/test_support.hpp"

using namespace std;
using namespace irtest;

struct IndexFiles {
    fs::path program = build_dir() / "positions.exe";
    fs::path manifest = work_dir() / "manifest.tsv";
    fs::path tokens = work_dir() / "tokens.tsv";
    fs::path plain = work_dir() / "plain.bin";
    fs::path vbyte = work_dir() / "vbyte.bin";
};

void test_scan(const IndexFiles& files, const string& group, uint32_t terms, uint64_t positions) {
    auto plain = checked(files.program, {"scan", files.plain, group});
    auto compressed = checked(files.program, {"scan", files.vbyte, group});
    cout << "plain: " << plain << "vbyte: " << compressed;
    const vector<string> keys = {"terms", "positions", "checksum"};
    const auto first = json_fields(plain, keys);
    const auto second = json_fields(compressed, keys);
    for (const auto& values : {first, second}) {
        expect_equal(values.at("terms"), to_string(terms), "Число термов в группе");
        expect_equal(values.at("positions"), to_string(positions), "Число позиций в группе");
    }
    expect_equal(first.at("checksum"), second.at("checksum"), "Координаты группы");
}

// Одна и та же фраза должна дать одинаковые документы и число вхождений в обоих форматах.
void check_find(const string& plain, const string& vbyte, const string& query, const string& documents, uint64_t occurrences) {
    cout << "plain: " << plain << "\nvbyte: " << vbyte << '\n';
    const auto page = expected_page(documents, ',');
    for (const auto& answer : {plain, vbyte}) {
        const auto values = json_fields(answer, {"query", "total", "occurrences", "results.id"});
        expect_equal(values.at("query"), query, "Текст фразы");
        expect_equal(values.at("total"), to_string(page.total), "Общее число документов");
        expect_equal(values.at("results.id"), page.ids, "Номера найденных документов");
        expect_equal(values.at("occurrences"), to_string(occurrences), "Число вхождений фразы");
    }
}

void test_web(const IndexFiles& files, const string& query, const string& expected_title) {
    auto web = fs::absolute(fs::path(L"../Сборка/web.py"));
    auto html = fetch_search_page({web, "11", "--exe", files.program, "--index", files.vbyte}, query);
    const auto at = html.find(expected_title);
    cout << "Фрагмент HTML: " << (at == string::npos ? "(не найден)" : html.substr(at, expected_title.size())) << '\n';
    expect_true(at != string::npos, "В HTML отсутствует ожидаемый заголовок");
}

void test_retry(const IndexFiles& files, const string& missing_input, int expected_status) {
    auto before = read(files.plain);
    auto retry = run(files.program, {"build", "plain", files.manifest, work_dir() / missing_input,
                                     files.plain});
    auto after = read(files.plain);
    cout << retry.err << "Код завершения " << retry.status << ", байт до/после: " << before.size()
         << '/' << after.size() << '\n';
    expect_equal(retry.status, expected_status, "Код завершения повторной сборки");
    expect_true(after == before, "Готовый индекс должен сохраниться целиком");
}

// Подготовка четырёх документов и двух вариантов одного индекса.

using Row = vector<string>;

vector<Row> prepare_indexes(const IndexFiles& files) {
    string catalogue;
    string token_rows;
    vector<Row> cases;
    unsigned documents = 0;
    for (const auto& row : read_tab_rows(input_path())) {
        expect_true(row.size() >= 3, "Неполная строка в input.txt");
        if (row[0] != "DOC") {
            cases.push_back(row);
            continue;
        }
        string id = to_string(++documents);
        catalogue += id + "\tunused\t" + row[1] + "\thttps://example.org/" + id + "\n";
        cout << "Документ " << id << " — " << row[1] << " | " << row[2] << '\n';
        istringstream words(row[2]);
        for (string word; words >> word;) {
            // Для теста многобайтовых чисел запись pulse*130 разворачивается в 130 строк.
            auto asterisk = word.find('*');
            unsigned count = asterisk == string::npos ? 1 : parse_number(word.substr(asterisk + 1));
            for (unsigned i = 0; i < count; ++i) {
                token_rows += id + "\t" + word.substr(0, asterisk) + "\n";
            }
        }
    }
    expect_true(documents && !cases.empty(), "Пустой набор тестов");
    write(files.manifest, catalogue);
    write(files.tokens, token_rows);
    cout << "\nПостроение plain: "
         << checked(files.program, {"build", "plain", files.manifest, files.tokens, files.plain});
    cout << "Построение vbyte: "
         << checked(files.program, {"build", "vbyte", files.manifest, files.tokens, files.vbyte});
    return cases;
}

void run_suite() {
    IndexFiles files;
    const auto cases = prepare_indexes(files);
    vector<string> phrases;
    for (const auto& row : cases) {
        if (row[0] == "FIND") {
            phrases.push_back(row[1]);
        }
    }
    const auto plain_answers = query_batch(files.program, {"search", files.plain}, phrases);
    const auto vbyte_answers = query_batch(files.program, {"search", files.vbyte}, phrases);

    Batch batch;
    size_t phrase_index = 0;
    for (const auto& row : cases) {
        const string& kind = row[0];
        batch.check(kind + " | " + row[1], [&] {
            cout << "Строка input.txt:";
            for (const auto& field : row) {
                cout << "  " << field;
            }
            cout << '\n';
            if (kind == "FIND") {
                expect_equal(row.size(), 4u, "Поля FIND: фраза, документы, вхождения");
                check_find(plain_answers.at(phrase_index), vbyte_answers.at(phrase_index),
                           row[1], row[2], parse_number<uint64_t>(row[3]));
            } else if (kind == "SCAN") {
                expect_equal(row.size(), 4u, "Поля SCAN: группа, термы, позиции");
                test_scan(files, row[1], parse_number(row[2]), parse_number<uint64_t>(row[3]));
            } else if (kind == "VERIFY") {
                expect_equal(row.size(), 3u, "Поля VERIFY: документы, позиции");
                const auto answer = checked(files.program, {"verify", files.plain, files.vbyte});
                cout << answer;
                const auto values = json_fields(answer, {"documents", "positions"});
                expect_equal(values.at("documents"), row[1], "Число документов");
                expect_equal(values.at("positions"), row[2], "Число позиций");
            } else if (kind == "SIZE") {
                expect_equal(row.size(), 3u, "Поля SIZE: байты plain и vbyte");
                const auto plain = fs::file_size(files.plain);
                const auto vbyte = fs::file_size(files.vbyte);
                cout << "plain.bin: " << plain << " Б, vbyte.bin: " << vbyte << " Б\n";
                expect_equal(plain, parse_number(row[1]), "Размер plain.bin");
                expect_equal(vbyte, parse_number(row[2]), "Размер vbyte.bin");
            } else if (kind == "WEB") {
                expect_equal(row.size(), 3u, "Поля WEB: запрос и заголовок");
                test_web(files, row[1], row[2]);
            } else if (kind == "RETRY") {
                expect_equal(row.size(), 3u, "Поля RETRY: имя файла и код ошибки");
                test_retry(files, row[1], parse_number<int>(row[2]));
            } else {
                throw runtime_error("Неизвестный тип проверки: " + kind);
            }
        });
        if (kind == "FIND") {
            ++phrase_index;
        }
    }
    batch.finish();
}

int main() {
    return run_tests(run_suite);
}
