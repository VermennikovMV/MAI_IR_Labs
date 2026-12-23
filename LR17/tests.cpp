// Модульные тесты информационного поиска. Номер в TEST(LRN, ...) соответствует лабораторной.
// LR1 и LR2 — тесты Python в LR17/tests.py.
// При компиляции -DIR_TEST_LAB=N выбирает один раздел. По умолчанию запускается LR17.
// LR3 — токенизация, LR4 — стемминг, LR5 — частоты и закон Ципфа, LR7 — индекс,
// LR8 — булев поиск, LR11 — сжатие координат, LR13 — ранжирование, LR17 — совместная работа модулей.

#ifndef IR_TEST_LAB
#define IR_TEST_LAB 17
#endif

#if IR_TEST_LAB == 3
// LR3. Токенизация.

#include <gtest/gtest.h>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#define IR_UNIT_TEST
#include "../LR3/program.cpp"

namespace {
using std::string;

using Tokens = std::vector<string>;

// LR3 — собирает токены через ту же функцию next_token, которую вызывает программа.
Tokens tokenize_text(const char* text) {
    Tokens words;
    ir::TextBuffer token;
    token.init();
    while (ir::next_token(text, token)) {
        words.emplace_back(token.data);
    }
    token.release();
    return words;
}

// LR3 — печатает список токенов в кавычках, сохраняя границы слов.
void print_tokens(const Tokens& tokens) {
    std::cout << '[';
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (i > 0) std::cout << ", ";
        std::cout << std::quoted(tokens[i]);
    }
    std::cout << "]\n";
}

// LR3 — сравнивает количество и порядок токенов, показывая номер несовпавшего слова.
void assert_tokens(const Tokens& actual, const Tokens& expected) {
    std::cout << "Ожидалось: ";
    print_tokens(expected);
    std::cout << "Получено:  ";
    print_tokens(actual);
    ASSERT_EQ(actual.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(actual[i], expected[i]) << "Токен №" << i + 1;
    }
}

// LR3 — тест на токенизацию текста с дефисами, цифрами и Unicode.
TEST(LR3, TokenizesMixedText) {
    const char* text = "-Ё СУ‑57 A--B 3‐Д- z🚀q";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"е", "су-57", "a", "b", "3-д", "z", "q"});
}

// LR3 — тест на строку из одних знаков препинания.
TEST(LR3, SkipsPunctuation) {
    const char* text = "...—!";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {});
}

// LR3 — у пустого документа нет токенов.
TEST(LR3, EmptyText) {
    const char* text = "";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {});
}

// LR3 — пробелы, табуляция и переводы строк не образуют токенов.
TEST(LR3, OnlyWhitespace) {
    const char* text = " \t\r\n ";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {});
}

// LR3 — неразрывный и узкий неразрывный пробелы разделяют слова.
TEST(LR3, UnicodeWhitespace) {
    const char* text = "три вида пробелов";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"три", "вида", "пробелов"});
}

// LR3 — регистр и обе формы буквы ё нормализуются.
TEST(LR3, NormalizesCaseAndYo) {
    const char* text = "ЁЛКА ёлка AIRbus";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"елка", "елка", "airbus"});
}

// LR3 — соседние знаки препинания разделяют слова без пробелов.
TEST(LR3, PunctuationWithoutSpaces) {
    const char* text = "курс,взлёт;(рейс)/борт";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"курс", "взлет", "рейс", "борт"});
}

// LR3 — обычный дефис внутри слова сохраняется.
TEST(LR3, KeepsInternalHyphen) {
    const char* text = "e-mail Airbus-A320";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"e-mail", "airbus-a320"});
}

// LR3 — типографский и неразрывный дефисы приводятся к обычному.
TEST(LR3, NormalizesUnicodeHyphens) {
    const char* text = "Су‐35 Ту‑154";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"су-35", "ту-154"});
}

// LR3 — дефисы у краёв слова отбрасываются, в том числе в конце входа.
TEST(LR3, TrimsEdgeHyphens) {
    const char* text = "-рейс борт- -F-16-";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"рейс", "борт", "f-16"});
}

// LR3 — два и три дефиса подряд разделяют слова.
TEST(LR3, SplitsRepeatedHyphens) {
    const char* text = "east--west взлёт---посадка";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"east", "west", "взлет", "посадка"});
}

// LR3 — среднее и длинное тире служат разделителями.
TEST(LR3, SplitsOnLongDashes) {
    const char* text = "радар–ветер—курс";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"радар", "ветер", "курс"});
}

// LR3 — прямой и типографский апострофы разделяют части слова.
TEST(LR3, SeparatesApostrophes) {
    const char* text = "pilot’s can't";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"pilot", "s", "can", "t"});
}

// LR3 — точка и запятая разделяют цифровые группы.
TEST(LR3, SplitsDecimalNumbers) {
    const char* text = "30.5% 12,75";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"30", "5", "12", "75"});
}

// LR3 — цифры и буквы в обозначении образуют один токен.
TEST(LR3, KeepsLettersAndDigitsTogether) {
    const char* text = "A320 Як42 7Б";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"a320", "як42", "7б"});
}

// LR3 — плюс, решётка и точка в названиях технологий разделяют токены.
TEST(LR3, TreatsProgrammingSymbolsAsSeparators) {
    const char* text = "C++17 C# .NET";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"c", "17", "c", "net"});
}

// LR3 — раздельное написание и вариант с дефисом сохраняют разные границы.
TEST(LR3, NoAliasExpansion) {
    const char* text = "TF IDF TF-IDF tfidf";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"tf", "idf", "tf-idf", "tfidf"});
}

// LR3 — символы вне русского и английского алфавитов разделяют слова.
TEST(LR3, SplitsOnUnsupportedLetters) {
    const char* text = "AβB café";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"a", "b", "caf"});
}

// LR3 — частые слова и повторы остаются в исходном порядке.
TEST(LR3, PreservesStopWordsAndRepetitions) {
    const char* text = "И радар и РАДАР";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"и", "радар", "и", "радар"});
}

// LR3 — токенизация сохраняет окончания разных словоформ.
TEST(LR3, LeavesWordFormsForStemmer) {
    const char* text = "рейс рейсом рейсы";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"рейс", "рейсом", "рейсы"});
}

// LR3 — повреждённый байт UTF-8 разделяет слова, чтение продолжается со следующей буквы.
TEST(LR3, RecoversAfterInvalidUtf8Byte) {
    const char* text = "abc\xff" "123";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"abc", "123"});
}

// LR3 — оборванная многобайтовая буква в конце не теряет предыдущее слово.
TEST(LR3, HandlesTruncatedUtf8AtEnd) {
    const char* text = "radar\xe2\x82";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"radar"});
}

} // namespace

#elif IR_TEST_LAB == 4
// LR4. Стемминг.

#include <gtest/gtest.h>
#include <iomanip>
#include <iostream>
#include <string>

#ifndef IR_UNIT_TEST
#define IR_UNIT_TEST
#endif
#include "../LR4/program.cpp"

namespace {

constexpr uint32_t no_stemming = 0;
constexpr uint32_t russian_only = 1;
constexpr uint32_t russian_and_english = 3;

// LR4 — вызывает стеммер этой лабораторной и сравнивает основу слова с ожидаемой.
void check_stem(std::string word, const std::string& expected, uint32_t flags = russian_and_english) {
    std::cout << "Слово:     " << std::quoted(word) << '\n';
    ir::normalize_term(word.data(), flags);
    const std::string actual(word.c_str());
    std::cout << "Ожидалось: " << std::quoted(expected) << '\n'
              << "Получено:  " << std::quoted(actual) << '\n';
    EXPECT_EQ(expected, actual);
}

// LR4 — тест на стемминг русского существительного.
TEST(LR4, StemsRussianNoun) {
    check_stem("домами", "дом");
}

// LR4 — тест на стемминг русского прилагательного.
TEST(LR4, StemsRussianAdjective) {
    check_stem("длиннейший", "длин");
}

// LR4 — тест на стемминг английского глагола.
TEST(LR4, StemsEnglishVerb) {
    check_stem("running", "run");
}

// LR4 — тест на сохранение буквенно-цифрового обозначения.
TEST(LR4, PreservesAircraftDesignation) {
    check_stem("як-40", "як-40");
}

// LR4 — две падежные формы дают общую основу.
TEST(LR4, GroupsRussianCaseForms) {
    check_stem("спутников", "спутник");
    check_stem("спутника", "спутник");
}

// LR4 — беглая гласная даёт разные основы у двух форм.
TEST(LR4, PreservesOInZamok) {
    check_stem("замок", "замок");
    check_stem("замка", "замк");
}

// LR4 — суффикс «ость» снимается только в области R2.
TEST(LR4, KeepsOstOutsideR2) {
    check_stem("новость", "новост");
    check_stem("плодовитость", "плодовит");
}

// LR4 — у возвратного глагола снимаются «ся» и глагольное окончание.
TEST(LR4, StemsReflexiveVerb) {
    check_stem("учился", "уч");
}

// LR4 — без гласных область удаления окончаний пуста.
TEST(LR4, PreservesRussianWordWithoutVowels) {
    check_stem("мгл", "мгл");
}

// LR4 — латинская буква внутри русского слова сохраняет токен целиком.
TEST(LR4, PreservesMixedAlphabet) {
    check_stem("доxами", "доxами");  // x — латинская буква.
}

// LR4 — пустой токен остаётся пустым.
TEST(LR4, PreservesEmptyToken) {
    check_stem("", "");
}

// LR4 — английское правило множественного числа действует с трёх букв.
TEST(LR4, EnglishMinimumLength) {
    check_stem("as", "as");
    check_stem("ads", "ad");
}

// LR4 — у окончания -sses снимается -es, а -ss сохраняется.
TEST(LR4, EnglishPluralEndings) {
    check_stem("classes", "class");
    check_stem("class", "class");
}

// LR4 — для удаления -ing нужна гласная перед окончанием.
TEST(LR4, EnglishIngRequiresVowel) {
    check_stem("sing", "sing");
    check_stem("reading", "read");
}

// LR4 — конечная y переходит в i при наличии гласной в основе.
TEST(LR4, EnglishFinalY) {
    check_stem("happy", "happi");
    check_stem("sky", "sky");
}

// LR4 — в русском режиме обрабатываются только русские слова.
TEST(LR4, RussianOnlyMode) {
    check_stem("домами", "дом", russian_only);
    check_stem("running", "running", russian_only);
}

// LR4 — выключенный стемминг сохраняет слова обоих языков.
TEST(LR4, DisabledMode) {
    check_stem("домами", "домами", no_stemming);
    check_stem("running", "running", no_stemming);
}

}  // namespace

#elif IR_TEST_LAB == 5
// LR5. Частоты и закон Ципфа.

#include <gtest/gtest.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#define IR_UNIT_TEST
#include "../LR5/program.cpp"

namespace {
using File = std::unique_ptr<FILE, decltype(&fclose)>;
using Frequencies = std::vector<std::pair<std::string, uint64_t>>;

// LR5 — передаёт строки из тела теста программе через временный поток.
File text_stream(const std::string& text) {
    File file(std::tmpfile(), &fclose);
    if (!file || fwrite(text.data(), 1, text.size(), file.get()) != text.size() ||
        fseek(file.get(), 0, SEEK_SET) != 0) {
        throw std::runtime_error("cannot prepare test stream");
    }
    return file;
}

// LR5 — читает результат рабочего подсчёта в порядке присвоенных рангов.
Frequencies frequencies(const char* tokens) {
    auto input = text_stream(tokens);
    ir::Dictionary dictionary;
    dictionary.init();
    count_and_rank(input.get(), dictionary);
    Frequencies result;
    for (size_t i = 0; i < dictionary.term_count; ++i) {
        const auto* term = dictionary.terms[i];
        result.emplace_back(term->word, term->occurrences);
    }
    dictionary.release();
    return result;
}

// LR5 — читает строки частот с тем же заголовком, который получает команда --plot.
void read_curve(const std::string& rows, plot::Curve& curve) {
    auto input = text_stream("rank\tterm\tfrequency\n" + rows);
    plot::read_table(input.get(), curve);
}

// LR5 — каждое вхождение учитывается, даже если слово повторилось в том же документе.
TEST(LR5, CountsOccurrencesWithinAndAcrossDocuments) {
    const auto actual = frequencies("1\tлуна\n1\tмир\n1\tлуна\n2\tлуна\n");
    const Frequencies expected = {{"луна", 3}, {"мир", 1}};
    EXPECT_EQ(actual, expected);
}

// LR5 — при равной частоте первые ранги получают лексикографически меньшие слова.
TEST(LR5, BreaksFrequencyTiesByWord) {
    const auto actual = frequencies("1\tz\n1\tab\n1\ta\n");
    const Frequencies expected = {{"a", 1}, {"ab", 1}, {"z", 1}};
    EXPECT_EQ(actual, expected);
}

// LR5 — у пустого потока нет ни одного ранга.
TEST(LR5, EmptyTokenStreamHasNoTerms) {
    EXPECT_TRUE(frequencies("").empty());
}

// LR5 — при частотах 6, 3, 1 сумма прогнозов по трём рангам равна 10.
TEST(LR5, NormalizesZipfToTokenCount) {
    plot::Curve curve;
    read_curve("1\tракета\t6\n2\tракеты\t3\n3\tорбита\t1\n", curve);
    EXPECT_EQ(curve.tokens, 10u);
    EXPECT_EQ(curve.terms, 3u);
    EXPECT_DOUBLE_EQ(curve.zipf_frequency(1), 60.0 / 11);
    EXPECT_DOUBLE_EQ(curve.zipf_frequency(2), 30.0 / 11);
    EXPECT_DOUBLE_EQ(curve.zipf_frequency(3), 20.0 / 11);
}

// LR5 — для единственного ранга модель предсказывает всю наблюдаемую частоту.
TEST(LR5, OneTermTakesTheWholeFrequency) {
    plot::Curve curve;
    read_curve("1\torbit\t7\n", curve);
    ASSERT_EQ(curve.count, 1u);
    EXPECT_EQ(curve.points[0].frequency, 7u);
    EXPECT_DOUBLE_EQ(curve.zipf_frequency(1), 7.0);
}

// LR5 — прореживание точек на графике сохраняет общий счёт и последний ранг.
TEST(LR5, SamplingKeepsTotalAndLastRank) {
    std::string rows;
    for (int rank = 1; rank <= 163; ++rank) {
        const std::string number = std::to_string(rank);
        rows += number + "\tword" + number + "\t1\n";
    }
    plot::Curve curve;
    read_curve(rows, curve);
    ASSERT_GT(curve.count, 0u);
    EXPECT_LT(curve.count, 163u);
    EXPECT_EQ(curve.tokens, 163u);
    EXPECT_EQ(curve.points[curve.count - 1].rank, 163u);
    EXPECT_EQ(curve.points[curve.count - 1].frequency, 1u);
}

// LR5 — десятикратное изменение даёт один и тот же шаг на обеих логарифмических осях.
TEST(LR5, LogAxesUseEqualStepsPerDecade) {
    const plot::Axes axes{3, 0, 3};
    EXPECT_DOUBLE_EQ(axes.x(100) - axes.x(10), axes.x(10) - axes.x(1));
    EXPECT_NEAR(axes.y(100) - axes.y(10), axes.y(10) - axes.y(1), 1e-12);
    EXPECT_LT(axes.y(100), axes.y(10)); // В SVG отсчёт по вертикали идёт сверху.
}

// LR5 — таблица с пропущенным вторым рангом отклоняется.
TEST(LR5, RejectsSkippedRank) {
    plot::Curve curve;
    EXPECT_EXIT(read_curve("1\ta\t3\n3\tb\t1\n", curve), ::testing::ExitedWithCode(2), "ERROR");
}

// LR5 — частота не может увеличиваться при переходе к следующему рангу.
TEST(LR5, RejectsIncreasingFrequency) {
    plot::Curve curve;
    EXPECT_EXIT(read_curve("1\ta\t1\n2\tb\t2\n", curve), ::testing::ExitedWithCode(2), "ERROR");
}

// LR5 — значение UINT64_MAX допустимо, но ещё одно вхождение переполнило бы сумму.
TEST(LR5, DetectsFrequencySumOverflow) {
    plot::Curve curve;
    read_curve("1\ta\t18446744073709551615\n", curve);
    EXPECT_EQ(curve.tokens, UINT64_MAX);
    plot::Curve overflow;
    EXPECT_EXIT(read_curve("1\ta\t18446744073709551615\n2\tb\t1\n", overflow),
                ::testing::ExitedWithCode(2), "frequency sum exceeds uint64");
}
} // namespace

#elif IR_TEST_LAB == 7
// LR7. Булев индекс.

#include <gtest/gtest.h>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#define IR_UNIT_TEST
#include "../LR7/program.cpp"

namespace {
using File = std::unique_ptr<FILE, decltype(&fclose)>;
using Bytes = std::vector<unsigned char>;

// LR7 — временный поток для строк токенов или для записи бинарного индекса.
File stream(const char* text = "") {
    File file(std::tmpfile(), &fclose);
    if (!file || fputs(text, file.get()) == EOF || fseek(file.get(), 0, SEEK_SET) != 0) {
        throw std::runtime_error("cannot prepare test stream");
    }
    return file;
}

struct IndexData {
    ir::Documents documents;
    ir::Dictionary dictionary;

    // LR7 — создаёт пустой словарь и массив карточек.
    IndexData() {
        documents.init();
        dictionary.init();
    }
    // LR7 — освобождает карточки, термы и списки docID.
    ~IndexData() {
        dictionary.release();
        documents.release();
    }

    // LR7 — передаёт поток docID и слов тому же обработчику, что и индексатор.
    uint64_t add_tokens(const char* rows) {
        auto input = stream(rows);
        return ir::read_tokens(input.get(), documents.size, dictionary);
    }
};

// LR7 — читает следующие байты индекса для проверки двоичного формата.
Bytes read_bytes(FILE* file, size_t count) {
    Bytes bytes(count);
    bytes.resize(fread(bytes.data(), 1, count, file));
    return bytes;
}

// LR7 — по слову находим номера документов в обратном индексе, затем их заголовки и URL в прямом.
TEST(LR7, InvertedAndDirectIndex) {
    // В этом корпусе три документа. Индексатор присваивает им номера 1, 2, 3.
    IndexData index;
    index.documents.add("Туполев Р-6",    "http://www.airwar.ru/enc/other1/r6.html");
    index.documents.add("Поликарпов Р-1", "http://www.airwar.ru/enc/other1/r1.html");
    index.documents.add("Поликарпов Р-5", "http://www.airwar.ru/enc/other1/r5.html");
    index.add_tokens("1\tпредкрылки\n1\tпредкрылки\n2\tрадиаторами\n3\tпредкрылки\n");

    const char* word = "предкрылки";
    const auto& ids = index.dictionary.get(word)->docs;
    ASSERT_EQ(ids.size, 2u);
    ASSERT_EQ(ids.data[0], 1u);
    ASSERT_EQ(ids.data[1], 3u);
    std::printf("Обратный индекс: %s → %u, %u\n", word, ids.data[0], ids.data[1]);

    // В массиве карточек docID 1 соответствует элементу 0.
    const auto& first = index.documents.data[ids.data[0] - 1];
    const auto& second = index.documents.data[ids.data[1] - 1];
    EXPECT_STREQ(first.title, "Туполев Р-6");
    EXPECT_STREQ(first.url, "http://www.airwar.ru/enc/other1/r6.html");
    EXPECT_STREQ(second.title, "Поликарпов Р-5");
    EXPECT_STREQ(second.url, "http://www.airwar.ru/enc/other1/r5.html");
    std::printf("Прямой индекс:\n  %u → %s → %s\n  %u → %s → %s\n",
                ids.data[0], first.title, first.url, ids.data[1], second.title, second.url);
}

// LR7 — повтор в одном документе даёт один docID, а в другом — второй.
TEST(LR7, StoresOnePostingPerDocument) {
    IndexData index;
    index.documents.add("Первый", "a");
    index.documents.add("Без слов", "b");
    index.documents.add("Третий", "c");
    EXPECT_EQ(index.add_tokens("1\torbit\n1\tmoon\n1\torbit\n3\torbit\n"), 4u);
    ASSERT_EQ(index.dictionary.term_count, 2u);
    const auto& ids = index.dictionary.get("orbit")->docs;
    ASSERT_EQ(ids.size, 2u);
    EXPECT_EQ(ids.data[0], 1u);
    EXPECT_EQ(ids.data[1], 3u);
}

// LR7 — общий префикс не объединяет ключи, порядок словаря определяется байтами UTF-8.
TEST(LR7, SortsWholeTermsIncludingPrefixes) {
    IndexData index;
    index.documents.add("A", "u");
    index.add_tokens("1\tракета\n1\torbit\n1\torb\n");
    ir::sort_terms(index.dictionary.terms, index.dictionary.term_count);
    ASSERT_EQ(index.dictionary.term_count, 3u);
    EXPECT_STREQ(index.dictionary.terms[0]->word, "orb");
    EXPECT_STREQ(index.dictionary.terms[1]->word, "orbit");
    EXPECT_STREQ(index.dictionary.terms[2]->word, "ракета");
}

// LR7 — у пустого корпуса в каждом файле остаётся только заголовок.
TEST(LR7, EmptyIndexHasOnlyHeader) {
    IndexData index;
    const auto layout = ir::measure_layout(index.dictionary);
    EXPECT_EQ(layout.postings_offset, 48u);
    EXPECT_EQ(layout.posting_count, 0u);
    auto direct = stream();
    auto inverted = stream();
    const auto fingerprint = index.documents.fingerprint();
    ir::write_direct(direct.get(), index.documents, fingerprint);
    ir::write_inverted(inverted.get(), 0, fingerprint, index.dictionary, layout, 0);
    EXPECT_EQ(ftell(direct.get()), 24);
    EXPECT_EQ(ftell(inverted.get()), 48);
}

// LR7 — смещения считаются в байтах UTF-8, средняя длина терма — в символах.
TEST(LR7, MeasuresUtf8BytesAndCharactersSeparately) {
    IndexData index;
    index.documents.add("Я", "u");
    index.add_tokens("1\tёж\n");
    auto direct = stream();
    ir::write_direct(direct.get(), index.documents, index.documents.fingerprint());
    EXPECT_EQ(ftell(direct.get()), 39);       // 24 + 12 + 2 байта заголовка «Я» + 1 байт URL.
    const auto layout = ir::measure_layout(index.dictionary);
    EXPECT_EQ(layout.term_characters, 2u);
    EXPECT_EQ(layout.postings_offset, 68u);   // 48 + 16 + 4 байта слова «ёж».
    EXPECT_EQ(layout.file_size, 72u);         // Один docID занимает 4 байта.
}

// LR7 — сверяем два файла побайтно. В обратном файле карточек нет.
TEST(LR7, WritesDocumentCardsAndInvertedLists) {
    IndexData index;
    index.documents.add("A", "u");
    index.documents.add("B", "v");
    index.add_tokens("1\tz\n1\ta\n2\tz\n");
    ir::sort_terms(index.dictionary.terms, index.dictionary.term_count);
    auto direct = stream();
    auto inverted = stream();
    const auto fingerprint = index.documents.fingerprint();
    ir::write_direct(direct.get(), index.documents, fingerprint);
    ir::write_inverted(inverted.get(), index.documents.size, fingerprint, index.dictionary,
                       ir::measure_layout(index.dictionary), 3);
    rewind(direct.get());
    rewind(inverted.get());

    const Bytes cards_id{173,62,182,99,65,163,62,116};
    EXPECT_EQ(read_bytes(direct.get(), 8), (Bytes{'I','R','D','O','C','S','1',0}));
    EXPECT_EQ(read_bytes(direct.get(), 8), (Bytes{1,0,0,0, 2,0,0,0}));
    EXPECT_EQ(read_bytes(direct.get(), 8), cards_id);
    EXPECT_EQ(read_bytes(direct.get(), 14), (Bytes{1,0,0,0, 1,0,0,0, 1,0,0,0, 'A','u'}));
    EXPECT_EQ(read_bytes(direct.get(), 14), (Bytes{2,0,0,0, 1,0,0,0, 1,0,0,0, 'B','v'}));
    EXPECT_EQ(fgetc(direct.get()), EOF);

    EXPECT_EQ(read_bytes(inverted.get(), 8), (Bytes{'I','R','B','O','O','L','2',0}));
    EXPECT_EQ(read_bytes(inverted.get(), 16), (Bytes{2,0,0,0, 3,0,0,0, 2,0,0,0, 2,0,0,0}));
    EXPECT_EQ(read_bytes(inverted.get(), 8), cards_id);
    // Две записи по 17 байт после заголовка. За ними три номера по 4 байта.
    EXPECT_EQ(read_bytes(inverted.get(), 16), (Bytes{82,0,0,0,0,0,0,0, 94,0,0,0,0,0,0,0}));
    EXPECT_EQ(read_bytes(inverted.get(), 17), (Bytes{1,0,0,0, 1,0,0,0, 0,0,0,0,0,0,0,0, 'a'}));
    EXPECT_EQ(read_bytes(inverted.get(), 17), (Bytes{1,0,0,0, 2,0,0,0, 4,0,0,0,0,0,0,0, 'z'}));
    EXPECT_EQ(read_bytes(inverted.get(), 12), (Bytes{1,0,0,0, 1,0,0,0, 2,0,0,0}));
    EXPECT_EQ(fgetc(inverted.get()), EOF);
}

// LR7 — у документа без слов остаётся карточка, а секция списков пуста.
TEST(LR7, KeepsDocumentWithoutTokens) {
    IndexData index;
    index.documents.add("Empty", "u");
    EXPECT_EQ(index.add_tokens(""), 0u);
    auto direct = stream();
    ir::write_direct(direct.get(), index.documents, index.documents.fingerprint());
    EXPECT_EQ(ftell(direct.get()), 42); // 24 + 12 + 5 + 1.
    const auto layout = ir::measure_layout(index.dictionary);
    EXPECT_EQ(layout.file_size, 48u);
    EXPECT_EQ(layout.posting_count, 0u);
}

// LR7 — номер за пределами манифеста отклоняется.
TEST(LR7, RejectsUnknownDocumentId) {
    IndexData index;
    index.documents.add("A", "u");
    EXPECT_EXIT(index.add_tokens("2\tx\n"), ::testing::ExitedWithCode(2), "in manifest");
}

// LR7 — возвращаться к предыдущему документу нельзя: нарушится порядок списков.
TEST(LR7, RejectsDecreasingDocumentIds) {
    IndexData index;
    index.documents.add("A", "u");
    index.documents.add("B", "v");
    EXPECT_EXIT(index.add_tokens("2\tx\n1\tx\n"), ::testing::ExitedWithCode(2), "must be ordered");
}

// LR7 — пустое поле слова не создаёт ключ в обратном индексе.
TEST(LR7, RejectsEmptyToken) {
    IndexData index;
    index.documents.add("A", "u");
    EXPECT_EXIT(index.add_tokens("1\t\n"), ::testing::ExitedWithCode(2), "invalid token record");
}

// LR7 — флаги 0, 1, 3 поддерживаются, значение 2 не задаёт допустимый режим.
TEST(LR7, ValidatesNormalizationFlags) {
    EXPECT_EQ(ir::normalization_flags("0"), 0u);
    EXPECT_EQ(ir::normalization_flags("1"), 1u);
    EXPECT_EQ(ir::normalization_flags("3"), 3u);
    EXPECT_EXIT(ir::normalization_flags("2"), ::testing::ExitedWithCode(2), "normalization flag");
}
} // namespace

#elif IR_TEST_LAB == 8
// LR8. Булев поиск.

#include <gtest/gtest.h>
#include <string>
#include <vector>

#define IR_UNIT_TEST
#include "../LR8/program.cpp"

namespace {
using DocIds = std::vector<uint32_t>;

struct Answer {
    DocIds ids;
    std::string error;
};

// LR8 — запускает Parser::parse на пяти документах. Пятый документ пуст.
// jet встречается в № 1 и 3, radar — в № 2 и 3, run — в № 1 и 4.
Answer search(const std::string& query, uint32_t flags = 0) {
    char jet[] = "jet", radar[] = "radar", run[] = "run";
    uint32_t postings[] = {1, 3, 2, 3, 1, 4};
    ir::DiskTerm terms[] = {{jet, 2, 0}, {radar, 2, 8}, {run, 2, 16}};
    ir::Index index{};
    index.docs.size = 5;
    index.flags = flags;
    index.term = terms;
    index.count = 3;
    index.postings = postings;
    index.postings_n = 6;

    Parser parser;
    parser.init(&index, query.c_str());
    auto matches = parser.parse();
    Answer answer;
    if (parser.error) {
        answer.error = parser.error;
    } else if (matches.size) {
        answer.ids.assign(matches.data, matches.data + matches.size);
    }
    matches.release();
    parser.release();
    return answer;
}

// LR8 — отличает корректную пустую выдачу от ошибки в запросе.
void expect_hits(const std::string& query, const DocIds& expected, uint32_t flags = 0) {
    SCOPED_TRACE(query);
    const Answer actual = search(query, flags);
    ASSERT_TRUE(actual.error.empty()) << actual.error;
    EXPECT_EQ(actual.ids, expected);
}

// LR8 — табуляция и несколько пробелов дают то же пересечение, что и && без пробелов.
TEST(LR8, WhitespaceAndExplicitIntersection) {
    expect_hits("  JET\t  radar  ", {3});
    expect_hits("jet&&radar", {3});
}

// LR8 — без скобок И выполняется раньше ИЛИ. Скобки меняют выдачу.
TEST(LR8, ParenthesesChangeResult) {
    expect_hits("jet || radar && run", {1, 3});
    expect_hits("(jet || radar) && run", {1});
}

// LR8 — дополнение берётся по всему корпусу, включая пустой документ № 5.
TEST(LR8, ComplementIncludesEmptyDocument) {
    expect_hits("!(jet || radar)", {4, 5});
    expect_hits("run !jet", {4});
}

// LR8 — одинаковый терм слева и справа от ИЛИ не удваивает документы.
TEST(LR8, UnionOfRepeatedTerm) {
    expect_hits("radar || radar", {2, 3});
}

// LR8 — проверяет поиск первого и последнего слова словаря и промахи по обе стороны.
TEST(LR8, DictionaryEndpoints) {
    expect_hits("jet", {1, 3});
    expect_hits("run", {1, 4});
    expect_hits("air", {});
    expect_hits("wing", {});
}

// LR8 — на индексе словоформ running отсутствует, на индексе основ находится run.
TEST(LR8, QueryUsesIndexStemmingFlags) {
    expect_hits("RUNNING", {}, 0);
    expect_hits("RUNNING", {1, 4}, 3);
}

// LR8 — оператор требует два символа и правый операнд.
TEST(LR8, IncompleteOperators) {
    EXPECT_EQ(search("jet & radar").error, "Use && or ||");
    EXPECT_EQ(search("jet ||").error, "Expected a term, ! or (");
}

// LR8 — различает незакрытую скобку и лишнюю скобку после верного выражения.
TEST(LR8, UnbalancedParentheses) {
    EXPECT_EQ(search("(jet").error, "Missing closing parenthesis");
    EXPECT_EQ(search("jet)").error, "Unexpected token or parenthesis");
}

// LR8 — пробельная строка пуста, а radar/jet распадается на два токена в одном операнде.
TEST(LR8, InvalidOperands) {
    EXPECT_EQ(search(" \t ").error, "Empty query");
    EXPECT_EQ(search("radar/jet").error, "Each query operand must contain one token");
}

// LR8 — 127 отрицаний и слово занимают 128 уровней разбора. Следующее ! превышает предел.
TEST(LR8, NestingLimitCountsTheTerm) {
    expect_hits(std::string(127, '!') + "jet", {2, 4, 5});
    EXPECT_EQ(search(std::string(128, '!') + "jet").error, "Query nesting exceeds 128");
}
} // namespace

#elif IR_TEST_LAB == 11
// LR11. Сжатие координат.

#include <gtest/gtest.h>
#include <memory>
#include <utility>
#include <vector>

#define IR_UNIT_TEST
#include "../LR11/program.cpp"

namespace {
using Bytes = std::vector<unsigned char>;
using Positions = std::vector<std::pair<uint32_t, uint32_t>>;

// LR11 — возвращает байты одного числа из настоящего кодировщика.
Bytes encode(uint32_t value, bool packed) {
    ir::ByteBuffer buffer{};
    position::encode_number(buffer, value, packed);
    const auto* begin = reinterpret_cast<const unsigned char*>(buffer.data);
    Bytes bytes(begin, begin + buffer.size);
    buffer.release();
    return bytes;
}

// LR11 — после 127 и 16 383 требуется ещё одна семибитная группа.
TEST(LR11, VariableByteWidthBoundaries) {
    EXPECT_EQ(encode(0, true), (Bytes{0x00}));
    EXPECT_EQ(encode(127, true), (Bytes{0x7f}));
    EXPECT_EQ(encode(128, true), (Bytes{0x80, 0x01}));
    EXPECT_EQ(encode(16383, true), (Bytes{0xff, 0x7f}));
    EXPECT_EQ(encode(16384, true), (Bytes{0x80, 0x80, 0x01}));
    EXPECT_EQ(encode(UINT32_MAX, true), (Bytes{0xff, 0xff, 0xff, 0xff, 0x0f}));
}

// LR11 — пример отчёта AC 02 даёт 300. Следующий байт начинает отдельное число.
TEST(LR11, DecoderStopsAtEndOfNumber) {
    const unsigned char bytes[] = {0xac, 0x02, 0x07};
    const auto* next = bytes;
    const auto* end = bytes + sizeof(bytes);
    EXPECT_EQ(position::decode_number(next, end, true), 300u);
    ASSERT_EQ(next, bytes + 2);
    EXPECT_EQ(position::decode_number(next, end, true), 7u);
    EXPECT_EQ(next, end);
}

// LR11 — несжатое значение занимает четыре байта в порядке от младшего к старшему.
TEST(LR11, PlainUsesLittleEndian) {
    const unsigned char bytes[] = {0x78, 0x56, 0x34, 0x12};
    const auto* next = bytes;
    EXPECT_EQ(encode(0x12345678, false), Bytes(bytes, bytes + 4));
    EXPECT_EQ(position::decode_number(next, bytes + 4, false), 0x12345678u);
    EXPECT_EQ(next, bytes + 4);
}

// LR11 — бит продолжения без следующего байта означает обрыв числа.
TEST(LR11, RejectsTruncatedVariableByte) {
    const unsigned char bytes[] = {0x80};
    const auto* next = bytes;
    EXPECT_EXIT(position::decode_number(next, bytes + 1, true),
                ::testing::ExitedWithCode(2), "truncated Variable Byte number");
}

// LR11 — 0F в пятом байте даёт UINT32_MAX, а 10 уже выходит за предел uint32.
TEST(LR11, FifthByteFitsFourBits) {
    const unsigned char maximum[] = {0xff, 0xff, 0xff, 0xff, 0x0f};
    const auto* valid = maximum;
    EXPECT_EQ(position::decode_number(valid, maximum + 5, true), UINT32_MAX);
    EXPECT_EQ(valid, maximum + 5);

    const unsigned char bytes[] = {0xff, 0xff, 0xff, 0xff, 0x10};
    const auto* next = bytes;
    EXPECT_EXIT(position::decode_number(next, bytes + 5, true),
                ::testing::ExitedWithCode(2), "Variable Byte overflow");
}

// LR11 — лишний старший ноль делает двухбайтовую запись единицы недопустимой.
TEST(LR11, RejectsRedundantHighGroup) {
    const unsigned char bytes[] = {0x81, 0x00};
    const auto* next = bytes;
    EXPECT_EXIT(position::decode_number(next, bytes + 2, true),
                ::testing::ExitedWithCode(2), "noncanonical Variable Byte number");
}

// LR11 — декодирует блок одного терма в пары (документ, позиция).
Positions read_positions(ir::ByteBuffer& block, bool packed, uint64_t count, uint32_t docs) {
    position::Cursor cursor;
    cursor.init(block, count, docs, packed);
    Positions result;
    while (cursor.next()) {
        result.emplace_back(cursor.document_id, cursor.position_in_document);
    }
    return result;
}

// LR11 — обе записи дают позиции 127 и 255 в документе 2, затем позицию 1 в документе 5.
TEST(LR11, CoordinatesRestartInEachDocument) {
    char gaps[] = {2, 2, 127, char(0x80), 1, 3, 1, 1};
    ir::ByteBuffer packed{gaps, sizeof(gaps), sizeof(gaps)};
    ir::ByteBuffer plain{};
    for (uint32_t value : {2, 2, 127, 255, 5, 1, 1}) {
        position::encode_number(plain, value, false);
    }
    const Positions expected = {{2, 127}, {2, 255}, {5, 1}};
    EXPECT_EQ(read_positions(packed, true, 3, 5), expected);
    EXPECT_EQ(read_positions(plain, false, 3, 5), expected);
    plain.release();
}

// LR11 — разность положительна, а сумма с предыдущей позицией помещается в uint32.
TEST(LR11, GapMustAdvanceWithoutOverflow) {
    EXPECT_EQ(position::absolute(2, UINT32_MAX - 2, true), UINT32_MAX);
    EXPECT_EXIT(position::absolute(3, UINT32_MAX - 2, true),
                ::testing::ExitedWithCode(2), "invalid coordinate gap");
    EXPECT_EXIT(position::absolute(0, 7, true),
                ::testing::ExitedWithCode(2), "invalid coordinate gap");
}

// LR11 — TF одного документа не может превышать число оставшихся позиций терма.
TEST(LR11, RejectsFrequencyLargerThanBlockCount) {
    char bytes[] = {1, 2, 1, 1}; // Документ 1, TF=2, в заголовке блока CF=1.
    ir::ByteBuffer block{bytes, sizeof(bytes), sizeof(bytes)};
    EXPECT_EXIT(read_positions(block, true, 1, 1),
                ::testing::ExitedWithCode(2), "invalid document id or term frequency");
}

// LR11 — после последней заявленной позиции в блоке не должно остаться байтов.
TEST(LR11, RejectsExtraByteAfterLastPosition) {
    char bytes[] = {1, 1, 1, 42};
    ir::ByteBuffer block{bytes, sizeof(bytes), sizeof(bytes)};
    EXPECT_EXIT(read_positions(block, true, 1, 1),
                ::testing::ExitedWithCode(2), "trailing bytes or inconsistent frequency");
}

// LR11 — границы CF в таблице обхода: 5 относится к редким, 100 — к средним термам.
TEST(LR11, FrequencyGroupsDoNotOverlap) {
    for (uint64_t cf : {5, 6, 100, 101}) {
        SCOPED_TRACE(cf);
        EXPECT_EQ(in_group(cf, "rare"), cf == 5);
        EXPECT_EQ(in_group(cf, "medium"), cf == 6 || cf == 100);
        EXPECT_EQ(in_group(cf, "high"), cf == 101);
    }
}

// LR11 — в документе 1 слово echo на позициях 2, 3, 4 даёт две пересекающиеся фразы.
// LR11 — позиция 5 в следующем документе и позиции 1, 3 через слово новых фраз не дают.
TEST(LR11, PhraseCountsOverlapsWithinOneDocument) {
    const unsigned char gaps[] = {1, 3, 2, 1, 1,  1, 1, 5,  1, 2, 1, 2};
    std::unique_ptr<FILE, decltype(&fclose)> file(std::tmpfile(), &fclose);
    ASSERT_NE(file.get(), nullptr);
    ASSERT_EQ(fwrite(gaps, 1, sizeof(gaps), file.get()), sizeof(gaps));
    rewind(file.get());

    char word[] = "echo";
    position::Entry dictionary[] = {{word, 6, 0}, {nullptr, 0, sizeof(gaps)}};
    position::Reader index{};
    index.file = file.get();
    index.docs.size = 3;
    index.terms = dictionary;
    index.count = 1;
    index.packed = true;

    Phrase phrase{};
    phrase.index = &index;
    ir::tokenize("echo echo", Phrase::append, &phrase);
    ir::UInt32List documents{};
    uint64_t occurrences = 0;
    phrase.match(documents, occurrences);
    EXPECT_EQ(occurrences, 2u);
    EXPECT_EQ(documents.size, 1u);
    if (documents.size == 1) {
        EXPECT_EQ(documents.data[0], 1u);
    }
    documents.release();
}
} // namespace

#elif IR_TEST_LAB == 13
// LR13. Ранжирование TF-IDF.

#include <gtest/gtest.h>
#include <initializer_list>
#include <string>

#define IR_UNIT_TEST
#include "../LR13/program.cpp"

namespace {

// LR13 — документы: №1 «a», №2 «b», №3 «a a b», №4 «a c», №5 пуст.
struct Corpus {
    char a[2] = "a", b[2] = "b", c[2] = "c";
    ir::DiskTerm terms[3] = {{a, 3, 0}, {b, 2, 12}, {c, 1, 20}};
    uint32_t postings[6] = {1, 3, 4,  2, 3,  4};  // списки для a, b и c
    uint32_t frequencies[6] = {1, 2, 1,  1, 1,  1};
    ir::Index index{{nullptr, 5, 0}, terms, 3, 0, postings, 6};

    // IDF: A = 1 + ln(6/4), B = 1 + ln(6/3), C = 1 + ln(6/2).
    // Нормы: A, B, sqrt(((1 + ln 2)A)² + B²), sqrt(A² + C²), 0.
    // Ячейка 0 пропущена: docID начинаются с 1.
    double norms[6] = {0, 1.405465108108, 1.693147180560, 2.920535171596, 2.525768340181, 0};
    ranker::Weights weights{frequencies, norms, 0, 0};

    // LR13 — запускает тот же расчёт, что и консольный поиск, на пяти документах.
    ranker::RankedQuery search(const char* query) const {
        return ranker::RankedQuery(index, weights, query);
    }
};

// LR13 — сверяет каждую позицию выдачи с парой {docID, косинус}.
void expect_hits(const ranker::RankedQuery& result, std::initializer_list<ranker::Hit> expected) {
    ASSERT_EQ(result.error, nullptr) << (result.error ? result.error : "");
    ASSERT_EQ(result.count, expected.size());
    unsigned position = 0;
    for (const auto& hit : expected) {
        SCOPED_TRACE(position + 1);
        EXPECT_EQ(result.hits[position].document_id, hit.document_id);
        EXPECT_NEAR(result.hits[position].score, hit.score, 1e-10);
        ++position;
    }
}

// LR13 — первое вхождение имеет вес 1, второе даёт прибавку ln(2).
TEST(LR13, LogarithmicTermFrequency) {
    EXPECT_DOUBLE_EQ(ranker::local_weight(1), 1.0);
    EXPECT_NEAR(ranker::local_weight(2), 1.693147180560, 1e-10);
}

// LR13 — у общего для всех слова IDF равен 1, у слова в одном из пяти документов — 1 + ln(3).
TEST(LR13, SmoothedInverseDocumentFrequency) {
    EXPECT_DOUBLE_EQ(ranker::inverse_frequency(5, 5), 1.0);
    EXPECT_NEAR(ranker::inverse_frequency(5, 1), 2.098612288668, 1e-10);
}

// LR13 — норма учитывает все слова документа, в том числе повторы. У пустого документа она нулевая.
TEST(LR13, DocumentNorms) {
    Corpus corpus;
    double* actual = ranker::document_norms(corpus.index, corpus.frequencies);
    for (unsigned id = 1; id <= 5; ++id) {
        EXPECT_NEAR(actual[id], corpus.norms[id], 1e-10) << "docID=" << id;
    }
    std::free(actual);
}

// LR13 — по «a b» подходят и неполные совпадения. Документ с обоими словами выходит первым.
TEST(LR13, FreeQueryRanksPartialMatches) {
    Corpus corpus;
    const auto result = corpus.search("a b");
    // Для №2 косинус равен B / sqrt(A² + B²); для №1 в числителе A.
    expect_hits(result, {{3, 0.966501183100}, {2, 0.769447072973},
                         {1, 0.638710577565}, {4, 0.355410833475}});
}

// LR13 — явное И оставляет только документ с обоими словами и сохраняет его балл.
TEST(LR13, BooleanAndRequiresBothTerms) {
    Corpus corpus;
    expect_hits(corpus.search("a && b"), {{3, 0.966501183100}});
}

// LR13 — явное ИЛИ упорядочивает все четыре совпадения по косинусу.
TEST(LR13, BooleanOrRanksByCosine) {
    Corpus corpus;
    expect_hits(corpus.search("a || b"), {{3, 0.966501183100}, {2, 0.769447072973},
                                          {1, 0.638710577565}, {4, 0.355410833475}});
}

// LR13 — повтор «a» меняет вектор запроса. Для точного совпадения с №3 косинус равен 1.
TEST(LR13, RepeatedQueryTermChangesWeights) {
    Corpus corpus;
    expect_hits(corpus.search("a a b"), {{3, 1.0}, {1, 0.814802474667},
                                         {2, 0.579738671538}, {4, 0.453397261311}});
}

// LR13 — в запросе «a || !b» вес даёт только a, пустой документ проходит фильтр с баллом 0.
TEST(LR13, NegativeOperandHasNoWeight) {
    Corpus corpus;
    expect_hits(corpus.search("a || !b"), {{1, 1.0}, {3, 0.814802474667},
                                           {4, 0.556450520719}, {5, 0.0}});
}

// LR13 — при одном отрицании оба подходящих документа получают 0, включая пустой документ.
TEST(LR13, PureNegationHasZeroScores) {
    Corpus corpus;
    expect_hits(corpus.search("!a"), {{2, 0.0}, {5, 0.0}});
}

// LR13 — сортировка разрывает ничью по возрастанию docID даже при обратном входном порядке.
TEST(LR13, EqualScoresUseAscendingDocumentId) {
    ranker::Hit hits[] = {{4, 0.5}, {3, 1.0}, {1, 0.5}};
    ranker::sort_hits(hits, 3);
    EXPECT_EQ(hits[0].document_id, 3u);
    EXPECT_EQ(hits[1].document_id, 1u);
    EXPECT_EQ(hits[2].document_id, 4u);
}

// LR13 — неизвестное слово даёт корректную пустую выдачу.
TEST(LR13, UnknownTermHasNoMatches) {
    Corpus corpus;
    expect_hits(corpus.search("missing"), {});
}

// LR13 — строка без термов даёт диагностическое сообщение.
TEST(LR13, EmptyQueryReportsError) {
    Corpus corpus;
    EXPECT_STREQ(corpus.search("").error, "Empty query");
}

// LR13 — запрос в 65 536 байт допустим, ещё один байт превышает лимит.
TEST(LR13, QueryLengthBoundary) {
    Corpus corpus;
    std::string query(65535, ' ');
    query += 'c';
    expect_hits(corpus.search(query.c_str()), {{4, 0.830880748358}});
    query += ' ';
    EXPECT_STREQ(corpus.search(query.c_str()).error, "Query exceeds 65536 bytes");
}

}  // namespace

#else /* LR17 */
// Межмодульные тесты LR17. Имена наборов LR3, LR4, LR7 и LR8 сохраняют фильтры GoogleTest.
#if IR_TEST_LAB != 17
#error "IR_TEST_LAB must be 3, 4, 5, 7, 8, 11, 13 or 17"
#endif

#include <gtest/gtest.h>
#include <algorithm>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#define IR_UNIT_TEST
#include "../LR8/program.cpp"
#include "../Сборка/dictionary.hpp"

namespace {
using std::string;
using std::to_string;

using Tokens = std::vector<string>;

// LR17 / LR3 — добавляет в список очередное слово, выделенное токенизатором.
void append_token(const char* token, void* context) {
    static_cast<Tokens*>(context)->emplace_back(token);
}

// LR17 / LR3 — собирает слова, выделенные из текста функцией ir::tokenize.
Tokens tokenize_text(const char* text) {
    Tokens words;
    ir::tokenize(text, append_token, &words);
    return words;
}

// LR17 / LR3 — печатает список токенов в кавычках, сохраняя границы слов.
void print_tokens(const Tokens& tokens) {
    std::cout << '[';
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (i > 0) std::cout << ", ";
        std::cout << std::quoted(tokens[i]);
    }
    std::cout << "]\n";
}

// LR17 / LR3 — сравнивает количество и порядок токенов, показывая номер несовпавшего слова.
void assert_tokens(const Tokens& actual, const Tokens& expected) {
    std::cout << "Ожидалось: ";
    print_tokens(expected);
    std::cout << "Получено:  ";
    print_tokens(actual);
    ASSERT_EQ(actual.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(actual[i], expected[i]) << "Токен №" << i + 1;
    }
}

// LR17 / LR8 — записывает номера найденных документов в строку для сравнения с эталоном.
string format_documents(const ir::DocumentIds& documents) {
    string result;
    for (unsigned i = 0; i < documents.size; ++i) {
        if (i > 0) {
            result += ' ';
        }
        result += to_string(documents.data[i]);
    }
    return result.empty() ? "-" : result;
}

// LR17 / LR7 и LR8 — собирает списки docID в словаре и выполняет запрос по ним.
string search_documents(std::initializer_list<const char*> texts, const string& query,
                        uint32_t flags = 0) {
    ir::Dictionary dictionary;
    dictionary.init();
    uint32_t doc_id = 0;
    for (const char* text : texts) {
        ++doc_id;
        for (auto& word : tokenize_text(text)) {
            ir::normalize_term(word.data(), flags);
            auto& ids = dictionary.get(word.c_str())->docs;
            if (ids.size == 0 || ids.data[ids.size - 1] != doc_id) {
                ids.push(doc_id);
            }
        }
    }

    // Парсер ищет терм двоичным поиском. Смещение списка в DiskTerm задано в байтах.
    std::vector<ir::DiskTerm> terms;
    std::vector<uint32_t> postings;
    for (size_t i = 0; i < dictionary.term_count; ++i) {
        const auto& term = *dictionary.terms[i];
        terms.push_back({term.word, term.docs.size, postings.size() * sizeof(uint32_t)});
        postings.insert(postings.end(), term.docs.data, term.docs.data + term.docs.size);
    }
    std::sort(terms.begin(), terms.end(), [](const auto& a, const auto& b) {
        return std::strcmp(a.word, b.word) < 0;
    });

    ir::Index index{};
    index.docs.size = doc_id;
    index.flags = flags;
    index.term = terms.data();
    index.count = static_cast<uint32_t>(terms.size());
    index.postings = postings.data();
    index.postings_n = postings.size();

    Parser parser;
    parser.init(&index, query.c_str());
    auto documents = parser.parse();
    string answer = parser.error ? parser.error : format_documents(documents);
    documents.release();
    parser.release();
    dictionary.release();
    return answer;
}

// LR17 / LR8 — выполняет запрос по четырём документам. Последний документ пуст.
string search(const string& query) {
    return search_documents({"a", "b c", "a b", ""}, query);
}

// LR17 / LR3 — слова с дефисами из текста должны находиться теми же операндами запроса.
TEST(LR3, TokenizesMixedText) {
    const char* text = "-Ё СУ‑57 A--B 3‐Д- z🚀q";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {"е", "су-57", "a", "b", "3-д", "z", "q"});
    EXPECT_EQ(search_documents({text, "z"}, "СУ‑57 && 3‐Д && q"), "1");
}

// LR17 / LR3 — пунктуация не даёт токенов документа и не образует операнд запроса.
TEST(LR3, SkipsPunctuation) {
    const char* text = "...—!";
    const auto tokens = tokenize_text(text);
    assert_tokens(tokens, {});
    EXPECT_EQ(search_documents({text}, text), "Each query operand must contain one token");
}

// LR17 / LR4 и LR8 — показывает ожидаемую и полученную строку перед сравнением.
void assert_text(const string& actual, const string& expected) {
    std::cout << "Ожидалось: " << std::quoted(expected) << '\n'
              << "Получено:  " << std::quoted(actual) << '\n';
    EXPECT_EQ(actual, expected);
}

// LR17 / LR4 — вызывает стеммер поиска в режиме обработки русского и английского языков.
string stem(string word) {
    constexpr unsigned russian_and_english = 3;
    ir::normalize_term(word.data(), russian_and_english);
    return string(word.c_str());
}

// LR17 / LR4 — проверяет стемминг русского существительного и поиск документа по исходной форме.
TEST(LR4, StemsRussianNoun) {
    const char* word = "домами";
    const auto actual = stem(word);
    assert_text(actual, "дом");
    EXPECT_EQ(search_documents({"дом", "радар"}, word, 3), "1");
}

// LR17 / LR4 — проверяет стемминг русского прилагательного и поиск документа по исходной форме.
TEST(LR4, StemsRussianAdjective) {
    const char* word = "длиннейший";
    const auto actual = stem(word);
    assert_text(actual, "длин");
    EXPECT_EQ(search_documents({"длин", "радар"}, word, 3), "1");
}

// LR17 / LR4 — проверяет стемминг английского глагола и поиск документа по исходной форме.
TEST(LR4, StemsEnglishVerb) {
    const char* word = "running";
    const auto actual = stem(word);
    assert_text(actual, "run");
    EXPECT_EQ(search_documents({"run", "радар"}, word, 3), "1");
}

// LR17 / LR4 — проверяет сохранение буквенно-цифрового обозначения и поиск документа по исходной форме.
TEST(LR4, PreservesAircraftDesignation) {
    const char* word = "як-40";
    const auto actual = stem(word);
    assert_text(actual, "як-40");
    EXPECT_EQ(search_documents({"як-40", "радар"}, word, 3), "1");
}

// LR17 / LR7 — тест на рост словаря и сохранение docID у каждого из 4097 ключей.
TEST(LR7, DictionaryKeepsDocumentIdsAfterGrowth) {
    constexpr unsigned count = 4097;
    ir::Dictionary dictionary;
    dictionary.init();
    const auto original_buckets = dictionary.bucket_count;
    for (unsigned i = 0; i < count; ++i) {
        dictionary.get(to_string(i).c_str())->docs.push(i + 1);
    }

    EXPECT_GT(dictionary.bucket_count, original_buckets);
    for (unsigned i = 0; i < count; ++i) {
        SCOPED_TRACE(i);
        const auto& docs = dictionary.get(to_string(i).c_str())->docs;
        EXPECT_EQ(docs.size, 1u);
        if (docs.size == 1) {
            EXPECT_EQ(docs.data[0], i + 1);
        }
    }
    std::cout << "Ожидалось ключей: " << count << "\nПолучено ключей:  " << dictionary.term_count << '\n';
    EXPECT_EQ(dictionary.term_count, count);
    dictionary.release();
}

// LR17 / LR8 — строит список документов по битовой маске: 101₂ соответствует [1, 3].
ir::DocumentIds documents_from_mask(unsigned mask) {
    ir::DocumentIds documents;
    documents.init();
    for (unsigned id = 1; mask > 0; ++id) {
        if (mask & 1u) {
            documents.push(id);
        }
        mask >>= 1;
    }
    return documents;
}

// LR17 / LR8 — тест на пересечение и объединение всех пар подмножеств пяти документов.
TEST(LR8, IntersectsAndUnitesDocumentLists) {
    constexpr unsigned count = 5;
    unsigned lists = 1u << count;
    unsigned comparisons = 0;

    // Перебираем 32 левых списка × 32 правых × две операции.
    for (unsigned left = 0; left < lists; ++left) {
        for (unsigned right = 0; right < lists; ++right) {
            for (bool use_union : {false, true}) {
                auto left_list = documents_from_mask(left);
                auto right_list = documents_from_mask(right);
                auto found = combine(left_list, right_list, use_union);

                // Эталон вычисляем по битам, независимо от слияния списков в combine.
                unsigned mask = use_union ? (left | right) : (left & right);
                auto reference = documents_from_mask(mask);
                string actual = format_documents(found);
                string expected = format_documents(reference);
                found.release();
                reference.release();

                EXPECT_EQ(actual, expected) << "left=" << left << ", right=" << right
                                            << ", union=" << use_union;
                ++comparisons;
            }
        }
    }
    std::cout << "Ожидалось сравнений: 2048\nПолучено сравнений:  " << comparisons << '\n';
    EXPECT_EQ(comparisons, 2048u);
}

// LR17 / LR8 — тест на приоритет И перед ИЛИ.
TEST(LR8, AndPrecedesOr) {
    const char* query = "A || b && c";
    const auto actual = search(query);
    assert_text(actual, "1 2 3");
}

// LR17 / LR8 — тест на группировку скобками.
TEST(LR8, ParenthesesOverridePrecedence) {
    const char* query = "(a || b) && c";
    const auto actual = search(query);
    assert_text(actual, "2");
}

// LR17 / LR8 — тест на неявное И с отрицанием.
TEST(LR8, ImplicitAndWithNot) {
    const char* query = "a !b";
    const auto actual = search(query);
    assert_text(actual, "1");
}

// LR17 / LR8 — тест на отрицание отсутствующего терма.
TEST(LR8, NegatesMissingTerm) {
    const char* query = "!missing";
    const auto actual = search(query);
    assert_text(actual, "1 2 3 4");
}

// LR17 / LR8 — тест на двойное отрицание.
TEST(LR8, DoubleNegation) {
    const char* query = "!!a";
    const auto actual = search(query);
    assert_text(actual, "1 3");
}

// LR17 / LR8 — тест на выбор пустого документа при двух отрицаниях.
TEST(LR8, IncludesEmptyDocument) {
    const char* query = "!a !b";
    const auto actual = search(query);
    assert_text(actual, "4");
}

// LR17 / LR8 — тест на неявное И перед скобкой.
TEST(LR8, ImplicitAndBeforeParentheses) {
    const char* query = "a(b || c)";
    const auto actual = search(query);
    assert_text(actual, "3");
}

// LR17 / LR8 — тест на пустую выдачу для неизвестного терма.
TEST(LR8, MissingTermReturnsNoDocuments) {
    const char* query = "unknown";
    const auto actual = search(query);
    assert_text(actual, "-");
}

// LR17 / LR8 — тест на ошибку при одиночном символе ИЛИ.
TEST(LR8, RejectsSinglePipe) {
    const char* query = "a | b";
    const auto actual = search(query);
    assert_text(actual, "Use && or ||");
}

// LR17 / LR8 — тест на ошибку при пропущенном операнде.
TEST(LR8, RejectsMissingOperand) {
    const char* query = "a &&";
    const auto actual = search(query);
    assert_text(actual, "Expected a term, ! or (");
}

// LR17 / LR8 — тест на ошибку при пустых скобках.
TEST(LR8, RejectsEmptyParentheses) {
    const char* query = "()";
    const auto actual = search(query);
    assert_text(actual, "Expected a term, ! or (");
}

}  // namespace

#endif  // IR_TEST_LAB
