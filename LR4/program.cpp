// LR4. Стемминг — приведение словоформ к общей основе.
//
// Начните с appmain: она читает токен, вызывает normalize_cached и печатает результат.
// При первом появлении слова normalize_term выбирает stem_ru или stem_en.
// Для «самолета» и «самолетами» русский алгоритм получает общую основу «самолет».
// В пакетном режиме номер документа сопровождает основу; --plain принимает только слова.
// Windows начинает с wmain, другие системы — с main. Обе функции ниже вызывают appmain.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cstddef>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace std;

namespace ir {
int appmain(int argc, char** argv);
inline void* allocate_bytes(size_t bytes);
} // namespace ir

#ifndef IR_UNIT_TEST
#ifdef _WIN32
// Пути Windows приходят в UTF-16. Дальше программа и файлы используют UTF-8.
int wmain(int argc, wchar_t** wide) {
    char** args = (char**)ir::allocate_bytes(argc * sizeof(char*));
    for (int i = 0; i < argc; ++i) {
        int bytes = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
        args[i] = (char*)ir::allocate_bytes(bytes);
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, args[i], bytes, nullptr, nullptr);
    }
    int result = ir::appmain(argc, args);
    for (int i = 0; i < argc; ++i) {
        free(args[i]);
    }
    free(args);
    return result;
}
#else
int main(int argc, char** argv) {
    return ir::appmain(argc, argv);
}
#endif
#endif

namespace ir {

// ── Служебные функции. Память, построчное чтение и обработка ошибок ──

// Завершает программу с сообщением об ошибке в stderr.
inline void fail(const char* s) {
    fprintf(stderr, "ERROR: %s\n", s);
    exit(2);
}

// Выделяет память; при нехватке памяти выполнение прекращается.
inline void* allocate_bytes(size_t bytes) {
    void* memory = malloc(bytes ? bytes : 1);
    if (!memory) {
        fail("out of memory");
    }
    return memory;
}

// Меняет размер буфера с сохранением его содержимого.
inline void* resize_buffer(void* memory, size_t bytes) {
    void* resized = realloc(memory, bytes ? bytes : 1);
    if (!resized) {
        fail("out of memory");
    }
    return resized;
}

// Динамический буфер UTF-8. size — количество занятых байтов без завершающего нуля.
struct TextBuffer {
    char* data;
    size_t size;
    size_t capacity;

    void init() {
        data = nullptr;
        size = 0;
        capacity = 0;
    }

    void reserve(size_t required) {
        if (required <= capacity) {
            return;
        }
        if (capacity == 0) {
            capacity = 64;
        }
        while (capacity < required) {
            capacity *= 2;
        }
        data = static_cast<char*>(resize_buffer(data, capacity));
    }

    void append_byte(char byte) {
        reserve(size + 2); // место для байта и завершающего нуля
        data[size] = byte;
        ++size;
        data[size] = '\0';
    }

    void clear() {
        size = 0;
        if (data) {
            data[0] = '\0';
        }
    }

    void release() {
        free(data);
        init();
    }
};

// Читает одну строку без LF/CRLF; false означает конец файла без данных.
inline bool read_line(FILE* input, TextBuffer& buffer) {
    buffer.clear();
    int byte;
#ifdef _WIN32
    // Каждый поток CLI читает один FILE* из единственного потока исполнения.
    while ((byte = _fgetc_nolock(input)) != EOF && byte != '\n')
#else
    while ((byte = fgetc(input)) != EOF && byte != '\n')
#endif
        buffer.append_byte((char)byte);
    if (ferror(input)) {
        fail("read error");
    }
    const size_t physical_bytes = buffer.size + (byte == '\n');
    if (buffer.size && buffer.data[buffer.size - 1] == '\r') {
        buffer.data[--buffer.size] = 0;
    }
    return physical_bytes != 0;
}

// Запись потока LR3: положительный 32-битный docID, табуляция и один токен.
inline char* token_field(const TextBuffer& row) {
    const char* error = "expected docid TAB token";
    if (!row.size) {
        fail(error);
    }
    char* cursor = row.data;
    char* end = row.data + row.size;
    uint64_t document_id = 0;
    while (cursor < end && *cursor >= '0' && *cursor <= '9') {
        document_id = document_id * 10 + (*cursor - '0');
        ++cursor;
        if (document_id > UINT32_MAX) {
            fail(error);
        }
    }
    if (!document_id || end - cursor < 2 || *cursor != '\t') {
        fail(error);
    }
    char* word = cursor + 1;
    for (cursor = word; cursor < end; ++cursor) {
        if (static_cast<unsigned char>(*cursor) <= ' ') {
            fail(error);
        }
    }
    return word;
}

// Вычисляет FNV-1a по байтам строки для выбора корзины словаря.
inline uint64_t hash(const char* word) {
    uint64_t value = 14695981039346656037ull;
    while (*word) {
        value ^= static_cast<unsigned char>(*word);
        ++word;
        value *= 1099511628211ull;
    }
    return value;
}

// Возвращает время в секундах для измерения длительности обработки.
inline double time_seconds() {
#ifdef _WIN32
    LARGE_INTEGER count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    return (double)count.QuadPart / (double)frequency.QuadPart;
#else
    return (double)clock() / CLOCKS_PER_SEC;
#endif
}

} // namespace ir

// ── Русский язык. Где разрешено отсечь окончание ──

// Правила русского стемминга: https://snowballstem.org/algorithms/russian/stemmer.html

namespace ir_stem {

struct Ending {
    const char32_t* text;
    bool after_a_or_ya;
};

// Проверяет русскую гласную; ё уже должна быть заменена на е токенизатором.
inline bool vowel(char32_t c) {
    return c == U'а' || c == U'е' || c == U'и' || c == U'о' || c == U'у' || c == U'ы' ||
           c == U'э' || c == U'ю' || c == U'я';
}

// Считает длину окончания в кодовых точках UTF-32.
inline size_t length(const char32_t* s) {
    size_t word_length = 0;
    while (s[word_length]) {
        ++word_length;
    }
    return word_length;
}

// Находит границу после пары «гласная — согласная»: сначала R1, затем R2 внутри R1.
// Границы вычисляются до удаления суффиксов и дальше сохраняются.
inline size_t next_region(const char32_t* word, size_t word_length, size_t start) {
    for (size_t i = start; i + 1 < word_length; ++i) {
        if (vowel(word[i]) && !vowel(word[i + 1])) {
            return i + 2;
        }
    }
    return word_length;
}

// Проверяет совпадение окончания, целиком расположенного в разрешённой области region.
inline bool ends(const char32_t* word, size_t word_length, const char32_t* suffix,
                 size_t region_start) {
    const size_t suffix_length = length(suffix);
    if (suffix_length > word_length || word_length - suffix_length < region_start) {
        return false;
    }
    for (size_t i = 0; i < suffix_length; ++i) {
        if (word[word_length - suffix_length + i] != suffix[i]) {
            return false;
        }
    }
    return true;
}

// Выбирает самое длинное совпавшее окончание класса и проверяет условие его удаления.
// Для условных окончаний предшествующая а/я тоже должна находиться внутри RV.
template <size_t count>
inline bool remove_ending(char32_t* word, size_t& word_length, size_t region_start,
                          const Ending (&endings)[count]) {
    const Ending* longest_ending = nullptr;
    size_t best_length = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t suffix_length = length(endings[i].text);
        if (suffix_length > best_length && ends(word, word_length, endings[i].text, region_start)) {
            longest_ending = &endings[i];
            best_length = suffix_length;
        }
    }
    if (!longest_ending) {
        return false;
    }
    const size_t start = word_length - best_length;
    if (longest_ending->after_a_or_ya &&
        (start <= region_start || (word[start - 1] != U'а' && word[start - 1] != U'я'))) {
        return false;
    }
    word_length = start;
    word[word_length] = 0;
    return true;
}

// Удаляет конкретное окончание в разрешённой области и обновляет длину слова.
inline bool remove_literal(char32_t* word, size_t& word_length, size_t region_start,
                           const char32_t* suffix) {
    if (!ends(word, word_length, suffix, region_start)) {
        return false;
    }
    word_length -= length(suffix);
    word[word_length] = 0;
    return true;
}

// Границы — номера первых букв областей, в которых алгоритм разрешает удаление.
// Для «самолетами» RV начинается после первого «а» (молетами), R1 — после «ам»
// (олетами), R2 — после следующей пары «ол» (етами). Поэтому «ами» целиком
// попадает в RV и удаляется. Границы вычисляются по исходному слову.
inline void rules(char32_t* word, size_t& word_length) {
    size_t rv_start = word_length;
    for (size_t i = 0; i < word_length; ++i) {
        if (vowel(word[i])) {
            rv_start = i + 1;
            break;
        }
    }
    const size_t r1_start = next_region(word, word_length, 0);
    const size_t r2_start = next_region(word, word_length, r1_start);

    // Флаг true у окончания означает, что перед ним должна стоять «а» или «я» внутри RV.
    static const Ending gerund[] = {{U"в", true},   {U"вши", true},   {U"вшись", true},
                                    {U"ив", false}, {U"ивши", false}, {U"ившись", false},
                                    {U"ыв", false}, {U"ывши", false}, {U"ывшись", false}};
    static const Ending reflexive[] = {{U"ся", false}, {U"сь", false}};
    static const Ending adjective[] = {
        {U"ее", false},  {U"ие", false},  {U"ые", false},  {U"ое", false}, {U"ими", false},
        {U"ыми", false}, {U"ей", false},  {U"ий", false},  {U"ый", false}, {U"ой", false},
        {U"ем", false},  {U"им", false},  {U"ым", false},  {U"ом", false}, {U"его", false},
        {U"ого", false}, {U"ему", false}, {U"ому", false}, {U"их", false}, {U"ых", false},
        {U"ую", false},  {U"юю", false},  {U"ая", false},  {U"яя", false}, {U"ою", false},
        {U"ею", false}};
    static const Ending participle[] = {{U"ем", true},   {U"нн", true},  {U"вш", true},
                                        {U"ющ", true},   {U"щ", true},   {U"ивш", false},
                                        {U"ывш", false}, {U"ующ", false}};
    static const Ending verb[] = {
        {U"ла", true},    {U"на", true},    {U"ете", true},  {U"йте", true},  {U"ли", true},
        {U"й", true},     {U"л", true},     {U"ем", true},   {U"н", true},    {U"ло", true},
        {U"но", true},    {U"ет", true},    {U"ют", true},   {U"ны", true},   {U"ть", true},
        {U"ешь", true},   {U"нно", true},   {U"ила", false}, {U"ыла", false}, {U"ена", false},
        {U"ейте", false}, {U"уйте", false}, {U"ите", false}, {U"или", false}, {U"ыли", false},
        {U"ей", false},   {U"уй", false},   {U"ил", false},  {U"ыл", false},  {U"им", false},
        {U"ым", false},   {U"ен", false},   {U"ило", false}, {U"ыло", false}, {U"ено", false},
        {U"ят", false},   {U"ует", false},  {U"уют", false}, {U"ит", false},  {U"ыт", false},
        {U"ены", false},  {U"ить", false},  {U"ыть", false}, {U"ишь", false}, {U"ую", false},
        {U"ю", false}};
    static const Ending noun[] = {
        {U"а", false},  {U"ев", false},   {U"ов", false},  {U"ие", false},  {U"ье", false},
        {U"е", false},  {U"иями", false}, {U"ями", false}, {U"ами", false}, {U"еи", false},
        {U"ии", false}, {U"и", false},    {U"ией", false}, {U"ей", false},  {U"ой", false},
        {U"ий", false}, {U"й", false},    {U"иям", false}, {U"ям", false},  {U"ием", false},
        {U"ем", false}, {U"ам", false},   {U"ом", false},  {U"о", false},   {U"у", false},
        {U"ах", false}, {U"иях", false},  {U"ях", false},  {U"ы", false},   {U"ь", false},
        {U"ию", false}, {U"ью", false},   {U"ю", false},   {U"ия", false},  {U"ья", false},
        {U"я", false}};
    static const Ending derivational[] = {{U"ост", false}, {U"ость", false}};
    static const Ending superlative[] = {{U"ейш", false}, {U"ейше", false}};

    // На первом шаге выбирается одна грамматическая группа. Если удалили «ившись»,
    // этот же фрагмент слова уже нельзя повторно обработать как окончание глагола.
    if (!remove_ending(word, word_length, rv_start, gerund)) {
        remove_ending(word, word_length, rv_start, reflexive);
        if (remove_ending(word, word_length, rv_start, adjective)) {
            remove_ending(word, word_length, rv_start, participle);
        } else if (!remove_ending(word, word_length, rv_start, verb)) {
            remove_ending(word, word_length, rv_start, noun);
        }
    }
    // Удаляем конечную и в RV и производное ост/ость только в R2.
    remove_literal(word, word_length, rv_start, U"и");
    remove_ending(word, word_length, r2_start, derivational);
    // Завершаем обработку нн, превосходной степени или ь внутри RV.
    if (ends(word, word_length, U"нн", rv_start)) {
        --word_length;
        word[word_length] = 0;
    } else if (remove_ending(word, word_length, rv_start, superlative)) {
        if (ends(word, word_length, U"нн", rv_start)) {
            --word_length;
            word[word_length] = 0;
        }
    } else {
        remove_literal(word, word_length, rv_start, U"ь");
    }
}

} // namespace ir_stem

// Сокращает на месте чисто русское слово в нижнем регистре UTF-8 с ё→е.
// Латиница, смешанные обозначения и повреждённые строки остаются без изменений.
inline void stem_ru(char* word) {
    if (!word || !*word) {
        return;
    }
    const size_t bytes = strlen(word);
    // В принятом русском диапазоне каждая буква занимает ровно два байта UTF-8.
    if (bytes % 2 != 0) {
        return;
    }
    for (size_t i = 0; i < bytes; i += 2) {
        const unsigned char first_byte = (unsigned char)word[i];
        const unsigned char second_byte = (unsigned char)word[i + 1];
        const bool letter_a_to_p = first_byte == 0xd0 && second_byte >= 0xb0 && second_byte <= 0xbf;
        const bool letter_r_to_ya =
            first_byte == 0xd1 && second_byte >= 0x80 && second_byte <= 0x8f;
        if (!letter_a_to_p && !letter_r_to_ya) {
            return;
        }
    }
    size_t letter_count = bytes / 2;
    char32_t* letters = (char32_t*)malloc((letter_count + 1) * sizeof(char32_t));
    if (!letters) {
        return;
    }
    for (size_t i = 0; i < letter_count; ++i) {
        const unsigned char first_byte = (unsigned char)word[2 * i];
        const unsigned char second_byte = (unsigned char)word[2 * i + 1];
        letters[i] = (char32_t)(((first_byte & 0x1f) << 6) | (second_byte & 0x3f));
    }
    letters[letter_count] = 0;
    ir_stem::rules(letters, letter_count);
    // Правила удаляют только суффиксы: результат остаётся префиксом исходного слова.
    word[2 * letter_count] = '\0';
    free(letters);
}

// ── Английский язык. Последовательность правил Портера ──

// Собственная реализация правил Porter (1980), шаги 1a–5b.
// Описание алгоритма: https://snowballstem.org/algorithms/porter/stemmer.html

namespace ir_english {

// Размеры литералов вычисляет компилятор. Длиннейшее совпадение имеет приоритет.
struct Rule {
    const char *suffix, *replacement;
    size_t suffix_size, replacement_size;

    template <size_t F, size_t T>
    constexpr Rule(const char (&suffix)[F], const char (&replacement)[T])
        : suffix(suffix), replacement(replacement), suffix_size(F - 1), replacement_size(T - 1) {
    }
};

template <size_t N>
inline bool ends(const char* word, size_t word_length, const char (&suffix)[N]) {
    return word_length >= N - 1 && memcmp(word + word_length - (N - 1), suffix, N - 1) == 0;
}

inline bool is_vowel(char c, bool previous_vowel, size_t index) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' ||
           (c == 'y' && index > 0 && !previous_vowel);
}

struct Regions {
    size_t first_vowel, r1, r2;
};

// R1 и R2 начинаются после первой и второй пары V→C. В этой точке
// мера Портера впервые становится равна 1 и 2 соответственно.
inline Regions regions(const char* word, size_t word_length) {
    Regions result{word_length, word_length + 1, word_length + 1};
    bool previous_vowel = false;
    for (size_t i = 0; i < word_length; ++i) {
        bool current = is_vowel(word[i], previous_vowel, i);
        if (current && result.first_vowel == word_length) {
            result.first_vowel = i;
        }
        if (!current && previous_vowel) {
            if (result.r1 > word_length) {
                result.r1 = i + 1;
            } else {
                result.r2 = i + 1;
                break;
            }
        }
        previous_vowel = current;
    }
    return result;
}

// В правиле CVC завершающая согласная должна отличаться от w, x и y.
// Только y требует контекста слева. Серия y после согласной чередует V и C.
inline bool vowel_at(const char* word, size_t index) {
    if (word[index] != 'y') {
        return is_vowel(word[index], false, index);
    }
    size_t start = index;
    while (start && word[start - 1] == 'y') {
        --start;
    }
    const bool first_y_vowel = start && !is_vowel(word[start - 1], false, start - 1);
    return (index - start) % 2 ? !first_y_vowel : first_y_vowel;
}

inline bool ends_cvc(const char* word, size_t word_length) {
    if (word_length < 3) {
        return false;
    }
    char last = word[word_length - 1];
    return last != 'w' && last != 'x' && last != 'y' && !vowel_at(word, word_length - 1) &&
           vowel_at(word, word_length - 2) && !vowel_at(word, word_length - 3);
}

template <size_t N>
inline void replace_suffix(char* word, size_t& word_length, const Rule (&rules)[N], size_t region,
                           bool check_ion = false) {
    // Таблицы располагают перекрывающиеся суффиксы в порядке убывания длины.
    for (const Rule& rule : rules) {
        if (word_length < rule.suffix_size ||
            word[word_length - 1] != rule.suffix[rule.suffix_size - 1]) {
            continue;
        }
        const size_t prefix_length = word_length - rule.suffix_size;
        if (memcmp(word + prefix_length, rule.suffix, rule.suffix_size)) {
            continue;
        }
        if (prefix_length < region) {
            return;
        }
        if (check_ion && rule.suffix[0] == 'i' && strcmp(rule.suffix, "ion") == 0 &&
            (!prefix_length ||
             (word[prefix_length - 1] != 's' && word[prefix_length - 1] != 't'))) {
            return;
        }
        memcpy(word + prefix_length, rule.replacement, rule.replacement_size);
        word_length = prefix_length + rule.replacement_size;
        return;
    }
}

inline bool process(char* word, size_t word_length) {
    const size_t original_length = word_length;
    const Regions bounds = regions(word, word_length);
    // 1a. Окончания множественного числа.
    if (ends(word, word_length, "sses") || ends(word, word_length, "ies")) {
        word_length -= 2;
    } else if (word[word_length - 1] == 's' && !ends(word, word_length, "ss")) {
        --word_length;
    }

    // 1b. Отдельное условие для -eed, затем глагольные формы -ed и -ing.
    if (ends(word, word_length, "eed")) {
        if (word_length - 3 >= bounds.r1) {
            --word_length;
        }
    } else {
        size_t suffix = 0;
        if (ends(word, word_length, "ed")) {
            suffix = 2;
        } else if (ends(word, word_length, "ing")) {
            suffix = 3;
        }
        if (suffix && bounds.first_vowel < word_length - suffix) {
            word_length -= suffix;
            if (ends(word, word_length, "at") || ends(word, word_length, "bl") ||
                ends(word, word_length, "iz")) {
                word[word_length] = 'e';
                ++word_length;
            } else if (word_length >= 2 && word[word_length - 1] == word[word_length - 2] &&
                       !vowel_at(word, word_length - 1)) {
                if (word[word_length - 1] != 'l' && word[word_length - 1] != 's' &&
                    word[word_length - 1] != 'z') {
                    --word_length;
                }
            } else if (word_length == bounds.r1 && ends_cvc(word, word_length)) {
                word[word_length] = 'e';
                ++word_length;
            }
        }
    }

    // Замена y→i может сохранить длину строки и всё же изменить её.
    const bool replaced_y = word[word_length - 1] == 'y' && bounds.first_vowel < word_length - 1;
    if (replaced_y) {
        word[word_length - 1] = 'i';
    }

    // Шаги 2 и 3 заменяют длинные суффиксы внутри R1. Шаг 4 снимает суффикс
    // только внутри R2: условие строже, чтобы у коротких слов сохранить основу.
    static constexpr Rule step2[] = {
        {"ational", "ate"}, {"tional", "tion"}, {"ization", "ize"}, {"ation", "ate"},
        {"iveness", "ive"}, {"fulness", "ful"}, {"ousness", "ous"}, {"biliti", "ble"},
        {"iviti", "ive"},   {"aliti", "al"},    {"entli", "ent"},   {"ousli", "ous"},
        {"enci", "ence"},   {"anci", "ance"},   {"izer", "ize"},    {"abli", "able"},
        {"alli", "al"},     {"eli", "e"},       {"ator", "ate"},    {"alism", "al"}};
    static constexpr Rule step3[] = {{"icate", "ic"}, {"ative", ""},  {"alize", "al"},
                                     {"iciti", "ic"}, {"ical", "ic"}, {"ful", ""},
                                     {"ness", ""}};
    static constexpr Rule step4[] = {{"ement", ""}, {"ment", ""}, {"ent", ""},  {"ance", ""},
                                     {"ence", ""},  {"able", ""}, {"ible", ""}, {"ant", ""},
                                     {"ion", ""},   {"ism", ""},  {"ate", ""},  {"iti", ""},
                                     {"ous", ""},   {"ive", ""},  {"ize", ""},  {"al", ""},
                                     {"er", ""},    {"ic", ""},   {"ou", ""}};
    if (word_length >= 5 && bounds.r1 < word_length) {
        replace_suffix(word, word_length, step2, bounds.r1);
    }
    if (word_length >= 5 && bounds.r1 < word_length) {
        replace_suffix(word, word_length, step3, bounds.r1);
    }
    if (word_length >= 6 && bounds.r2 < word_length) {
        replace_suffix(word, word_length, step4, bounds.r2, true);
    }

    // 5a–5b. Финальное e и удвоенное l.
    if (word_length && word[word_length - 1] == 'e') {
        size_t prefix_length = word_length - 1;
        if (prefix_length >= bounds.r2 ||
            (prefix_length >= bounds.r1 && !ends_cvc(word, prefix_length))) {
            --word_length;
        }
    }
    if (word_length > bounds.r2 && ends(word, word_length, "ll")) {
        --word_length;
    }
    word[word_length] = '\0';
    return word_length != original_length || replaced_y;
}
} // namespace ir_english

// Вход уже нормализован токенизатором. Идентификаторы B737, F-16, смешанные,
// короткие и нелатинские токены сохраняются. Все замены умещаются в исходном буфере.
inline bool stem_en(char* word) {
    if (!word) {
        return false;
    }
    size_t word_length = 0;
    for (; word[word_length]; ++word_length) {
        if (word[word_length] < 'a' || word[word_length] > 'z') {
            return false;
        }
    }
    if (word_length < 3) {
        return false;
    }
    return ir_english::process(word, word_length);
}

// ── Выбор языка и повторное использование готовой основы ──

namespace ir {
// Флаги IRBOOL2: 0 — токены, 1 — русский стемминг, 3 — русский и английский.
// Возвращаем язык, для которого изменили слово: счётчики в отчёте раздельные.
enum class Change { unchanged, russian, english };

inline Change normalize_term(char* word, uint32_t flags) {
    if (!word || !*word || !(flags & 1)) {
        return Change::unchanged;
    }
    if ((unsigned char)*word < 0x80) {
        bool english_enabled = (flags & 2) != 0;
        if (english_enabled && stem_en(word)) {
            return Change::english;
        }
        return Change::unchanged;
    }
    const size_t original_size = strlen(word);
    stem_ru(word);
    if (strlen(word) < original_size) {
        return Change::russian;
    }
    return Change::unchanged;
}
} // namespace ir

// На больших корпусах частые словоформы повторяются миллионы раз.
// Совпадение ключа проверяем полностью, коллизия вытесняет предыдущую запись.
struct CacheEntry {
    char original[64];
    char normalized[64];
    ir::Change changed;
};

static ir::Change normalize_cached(char* word, CacheEntry* entries, uint32_t flags) {
    const size_t len = strlen(word);
    if (!entries || !len || len >= sizeof(CacheEntry::original)) {
        return ir::normalize_term(word, flags);
    }
    CacheEntry& entry = entries[ir::hash(word) & 65535u];
    if (!strcmp(entry.original, word)) {
        strcpy(word, entry.normalized);
        return entry.changed;
    }
    memcpy(entry.original, word, len + 1);
    entry.changed = ir::normalize_term(word, flags);
    strcpy(entry.normalized, word);
    return entry.changed;
}

// ── Запуск программы и вывод статистики ──

// Применяет стеммер к словам или строкам docID TAB токен, сохраняя номера документов.
int ir::appmain(int argc, char** argv) {
    bool plain = false;
    bool bilingual = false;
    for (int i = 1; i < argc; ++i) {
        if (!plain && !strcmp(argv[i], "--plain")) {
            plain = true;
        } else if (!bilingual && !strcmp(argv[i], "--ru-en")) {
            bilingual = true;
        } else {
            fail("usage: stem [--plain] [--ru-en]");
        }
    }
    CacheEntry* cache = nullptr;
    uint32_t flags = 1; // обычный режим: русский язык
    if (bilingual) {
        cache = static_cast<CacheEntry*>(calloc(65536, sizeof(CacheEntry)));
        flags = 3; // русский и английский
    }
    TextBuffer input_row;
    input_row.init();
    uint64_t token_count = 0;
    uint64_t changed_ru = 0;
    uint64_t changed_en = 0;
    double start = time_seconds();
    while (read_line(stdin, input_row)) {
        if (!input_row.size && plain) {
            puts("");
            continue;
        }
        char* word = plain ? input_row.data : token_field(input_row);
        const Change change = normalize_cached(word, cache, flags);
        if (change == Change::russian) {
            ++changed_ru;
        }
        if (change == Change::english) {
            ++changed_en;
        }
        puts(input_row.data);
        token_count++;
    }
    if (fflush(stdout) || ferror(stdout)) {
        fail("output write failed");
    }
    fprintf(stderr,
            "{\"tokens\":%llu,\"changed\":%llu,\"changed_ru\":%llu,"
            "\"changed_en\":%llu,\"flags\":%u,\"seconds_internal\":%.6f}\n",
            (unsigned long long)token_count, (unsigned long long)(changed_ru + changed_en),
            (unsigned long long)changed_ru, (unsigned long long)changed_en, flags,
            time_seconds() - start);
    free(cache);
    input_row.release();
    return 0;
}
