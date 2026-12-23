#include <gtest/gtest.h>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#define IR_UNIT_TEST
#include "program.cpp"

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
