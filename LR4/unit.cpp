#include <gtest/gtest.h>
#include <iomanip>
#include <iostream>
#include <string>

#ifndef IR_UNIT_TEST
#define IR_UNIT_TEST
#endif
#include "program.cpp"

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
