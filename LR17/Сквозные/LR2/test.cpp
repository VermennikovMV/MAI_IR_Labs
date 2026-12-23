// LR2. input.txt задаёт сайт, действия робота и ожидаемые результаты.
// test_services.py запускает отдельные временные HTTP-сервер и MongoDB для этого показа.
#include "../../../Сборка/test_support.hpp"
#include <ctime>
#include <set>

using namespace std;
using namespace irtest;

struct Example {
    string action;
    string title;
    string filename;
    string new_article;
    vector<pair<string, string>> checks;
};

const fs::path services = fs::u8path("../Сборка/test_services.py");

vector<Example> read_examples() {
    vector<Example> examples;
    set<string> pages;
    for (const auto& row : read_tab_rows(input_path())) {
        const string& field = row.at(0);
        if (field == "источник" || field == "обход") {
            // Обвязка уже перенесла эти строки из input.txt в test.yaml.
            cout << field << ": " << row.at(1) << '\n';
        } else if (field == "файл") {
            expect_equal(row.size(), size_t(3), "файл: имя и содержимое");
            pages.insert(row[1]);
            cout << row[1] << ":\n" << row[2] << '\n';
        } else if (field == "пример") {
            expect_equal(row.size(), size_t(3), "пример: действие и название");
            examples.push_back({row[1], row[2], {}, {}, {}});
        } else {
            expect_true(!examples.empty(), "Перед проверкой укажите пример");
            if (field == "опубликовать") {
                expect_equal(row.size(), size_t(3), "опубликовать: имя и новая версия страницы");
                expect_true(pages.count(row[1]) != 0, "Такая страница не описана в input.txt: " + row[1]);
                examples.back().filename = row[1];
                examples.back().new_article = row[2];
            } else {
                expect_equal(row.size(), size_t(2), "Нужно одно значение для поля " + field);
                examples.back().checks.emplace_back(field, row[1]);
            }
        }
    }
    expect_true(!examples.empty(), "В input.txt нет примеров");
    return examples;
}

// Возвращаем реальный вывод команды. Робот всегда работает через program.py и test.yaml.
string command(const vector<fs::path>& arguments) {
    const Result actual = run(python(), arguments);
    cout << actual.out << actual.err;
    expect_equal(actual.status, 0, "Код завершения команды");
    return actual.out;
}

string site_action(const string& action) {
    return command({"-X", "utf8", services, action});
}

string document_line(const string& snapshot) {
    istringstream rows(snapshot);
    string line;
    while (getline(rows, line)) {
        if (line.compare(0, 4, "DOC\t") == 0) {
            return line;
        }
    }
    throw runtime_error("В тестовой MongoDB нет сохранённой статьи");
}

void contains(const string& actual, const string& expected) {
    expect_true(actual.find(expected) != string::npos, "Не найдена строка: " + expected);
}

// Показываем тег страницы, внутри которого встретился ожидаемый фрагмент.
void check_page(const string& html, const string& expected) {
    const auto position = html.find(expected);
    if (position == string::npos) {
        cout << "Фактически: совпадений 0, получено " << html.size() << " байт HTML\n";
        throw runtime_error("В созданной странице отсутствует фрагмент: " + expected);
    }
    auto begin = html.rfind('<', position);
    auto end = html.find('>', position + expected.size());
    if (begin == string::npos || end == string::npos) {
        cout << "Фрагмент HTML: " << html.substr(position, expected.size()) << '\n';
    } else {
        cout << "Фрагмент HTML: " << html.substr(begin, end - begin + 1) << '\n';
    }
}

void run_example(const Example& item) {
    // Здесь все шаги относятся к одному сайту: повторный обход видит прежнюю версию статьи.
    const auto config = work_dir() / "test.yaml";
    const auto page = work_dir() / "queue.html";
    if (!item.filename.empty()) {
        write(work_dir() / "site" / fs::u8path(item.filename), item.new_article);
        cout << "Новая версия " << item.filename << ":\n" << item.new_article << '\n';
    }
    string output;
    string previous;
    if (item.action == "прервать") {
        output = site_action("interrupt");
    } else if (item.action == "панель") {
        output = command({"-X", "utf8", "program.py", "--queue", config, "--save", page});
    } else {
        expect_true(item.action == "обход" || item.action == "переобход", "Неизвестное действие: " + item.action);
        if (item.action == "переобход") {
            previous = document_line(site_action("inspect"));
            // Переносим дату последней проверки в прошлое. Роботу не приходится ждать сутки.
            output = site_action("expire");
        }
        output += command({"-X", "utf8", "program.py", config});
    }

    // Ожидания бывают о выводе робота, сохранённой веб-панели и фактическом состоянии базы.
    string snapshot;
    expect_true(!item.checks.empty(), "У примера нет ожидаемых результатов");
    for (const auto& [where, expected] : item.checks) {
        cout << "Проверка — " << where << ": " << expected << '\n';
        if (where == "вывод") {
            contains(output, expected);
        } else if (where == "панель") {
            check_page(lines(page), expected);
        } else {
            if (snapshot.empty()) {
                snapshot = site_action("inspect");
            }
            if (where == "в базе") {
                contains(snapshot, expected);
            } else if (where == "нет в базе") {
                expect_true(snapshot.find(expected) == string::npos, "Найдена лишняя строка: " + expected);
            } else if (where == "дата статьи" || where == "источник статьи") {
                // DOC, путь, источник, время и HTML разделены табуляцией.
                istringstream fields(document_line(snapshot));
                string marker, path, source, stamp;
                getline(fields, marker, '\t');
                getline(fields, path, '\t');
                getline(fields, source, '\t');
                getline(fields, stamp, '\t');
                if (where == "источник статьи") {
                    expect_equal(source, expected, "Источник сохранённого HTML");
                    continue;
                }
                expect_equal(path, expected, "Адрес статьи с датой");
                const auto date = parse_number<long long>(stamp);
                expect_true(date > 0 && date <= time(nullptr), "Дата вне интервала от 1 до текущего времени");
            } else if (where == "сравнить запись") {
                const bool unchanged = document_line(snapshot) == previous;
                expect_equal(unchanged ? "без изменений" : "изменилась", expected, "Статья до и после обхода");
            } else {
                throw runtime_error("Неизвестное ожидание: " + where);
            }
        }
    }
}

void check_all() {
    Batch batch;
    for (const Example& item : read_examples()) {
        batch.check(item.title, [&] {
            run_example(item);
        });
    }
    batch.finish();
}

// При первом запуске обвязка готовит службы. Затем вызывает этот же мост с --local-site.
int main(int argc, char** argv) {
    if (argc == 3 && string(argv[2]) == "--local-site") {
        return run_tests(check_all);
    }
    const Result site = run(python(), {"-X", "utf8", services, "start", executable_path(), input_path()});
    cout << site.out << site.err;
    return site.status;
}
