// LR8. Булев поиск по бинарному индексу
// Начните с ir::appmain в разделе «Обработка запросов». wmain передаёт туда пути к прямому и обратному индексам.
// Index::load читает словарь, карточки и списки docID один раз. Для каждой строки Parser::parse
// разбирает операторы, а combine объединяет или пересекает списки найденных документов.
// В учебном примере у aircraft номера [1, 3], у radar — [1, 2]. Запрос aircraft && radar вернёт [1].
// Стемминг нужен, чтобы запрос к индексу основ обрабатывался по тем же правилам, что и корпус.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cstddef>
#include <climits>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace std;

namespace ir {
// Служебные операции — память, файлы и чтение строк
// Завершает программу с сообщением об ошибке в stderr.
inline void fail(const char* s) {
    fprintf(stderr, "ERROR: %s\n", s);
    exit(2);
}

// Выделяет память; при нехватке памяти выполнение прекращается.
inline void* alloc(size_t n) {
    void* p = malloc(n ? n : 1);
    if (!p) {
        fail("out of memory");
    }
    return p;
}

// Меняет размер буфера с сохранением его содержимого.
inline void* resize(void* p, size_t n) {
    void* q = realloc(p, n ? n : 1);
    if (!q) {
        fail("out of memory");
    }
    return q;
}

// Создаёт отдельную копию строки вместе с завершающим нулём.
inline char* copy(const char* s) {
    size_t n = strlen(s) + 1;
    char* p = (char*)alloc(n);
    memcpy(p, s, n);
    return p;
}

// В буфере size байтов текста, capacity байтов выделено. После текста хранится нулевой байт.
struct TextBuffer {
    char* data;
    size_t size, capacity;

    // Создаёт пустую строку без выделения памяти.
    void init() {
        data = nullptr;
        size = 0;
        capacity = 0;
    }

    // Увеличивает ёмкость до k байт, удваивая буфер при расширении.
    void reserve(size_t k) {
        if (k > capacity) {
            capacity = capacity ? capacity : 64;
            while (capacity < k) {
                capacity *= 2;
            }
            data = (char*)resize(data, capacity);
        }
    }

    // Дописывает байт и сохраняет нулевое завершение строки.
    void add(char c) {
        reserve(size + 2);
        data[size] = c;
        ++size;
        data[size] = 0;
    }

    // Очищает содержимое, оставляя выделенную память для повторного использования.
    void clear() {
        size = 0;
        if (data) {
            data[0] = 0;
        }
    }

    // Освобождает буфер и возвращает строку в пустое состояние.
    void release() {
        free(data);
        init();
    }
};

// Открывает файл по пути UTF-8; в Windows переводит путь в UTF-16.
inline FILE* open_file(const char* path, const char* mode) {
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
    if (!n) {
        fail("invalid UTF-8 path");
    }
    wchar_t* wp = (wchar_t*)alloc((size_t)n * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wp, n);
    wchar_t wm[16];
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, wm, 16);
    FILE* f = _wfopen(wp, wm);
    free(wp);
#else
    FILE* f = fopen(path, mode);
#endif
    if (!f) {
        fprintf(stderr, "Cannot open: %s\n", path);
        fail("file open failed");
    }
    return f;
}

// Читает одну строку без LF/CRLF; false означает конец файла без данных.
inline bool line(FILE* f, TextBuffer& s) {
    s.clear();
    int c;
#ifdef _WIN32
    // Каждый поток CLI читает один FILE* из единственного потока исполнения.
    while ((c = _fgetc_nolock(f)) != EOF && c != '\n')
#else
    while ((c = fgetc(f)) != EOF && c != '\n')
#endif
        s.add((char)c);
    if (ferror(f)) {
        fail("read error");
    }
    const size_t physical_bytes = s.size + (c == '\n');
    if (s.size && s.data[s.size - 1] == '\r') {
        s.data[--s.size] = 0;
    }
    return physical_bytes != 0;
}

// Подготовка слова запроса — UTF-8, нижний регистр и токенизация
// Читает кодовую точку UTF-8 и сдвигает p; повреждённую последовательность заменяет U+FFFD.
inline uint32_t decode(const char*& p) {
    const unsigned char* a = (const unsigned char*)p;
    uint32_t c = *a++;
    int n = 0;
    uint32_t min = 0;
    if (c < 128) {
        p = (const char*)a;
        return c;
    }
    if (c >= 0xc2 && c <= 0xdf) {
        c &= 31;
        n = 1;
        min = 128;
    } else if (c >= 0xe0 && c <= 0xef) {
        c &= 15;
        n = 2;
        min = 2048;
    } else if (c >= 0xf0 && c <= 0xf4) {
        c &= 7;
        n = 3;
        min = 65536;
    } else {
        ++p;
        return 0xfffd;
    }
    for (int i = 0; i < n; i++) {
        if (!*a || (*a & 0xc0) != 0x80) {
            ++p;
            return 0xfffd;
        }
        c = (c << 6) | (*a++ & 63);
    }
    p = (const char*)a;
    if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) {
        return 0xfffd;
    }
    return c;
}

// Дописывает кодовую точку в строку в виде байтов UTF-8.
inline void encode(TextBuffer& s, uint32_t c) {
    if (c < 128) {
        s.add((char)c);
    } else if (c < 2048) {
        s.add((char)(0xc0 | (c >> 6)));
        s.add((char)(0x80 | (c & 63)));
    } else if (c < 65536) {
        s.add((char)(0xe0 | (c >> 12)));
        s.add((char)(0x80 | ((c >> 6) & 63)));
        s.add((char)(0x80 | (c & 63)));
    } else {
        s.add((char)(0xf0 | (c >> 18)));
        s.add((char)(0x80 | ((c >> 12) & 63)));
        s.add((char)(0x80 | ((c >> 6) & 63)));
        s.add((char)(0x80 | (c & 63)));
    }
}

// Понижает регистр русских и английских букв; обе формы ё заменяет на е.
inline uint32_t lower(uint32_t c) {
    if (c >= 'A' && c <= 'Z') {
        return c + 32;
    }
    if (c >= 0x410 && c <= 0x42f) {
        return c + 32;
    }
    if (c == 0x401 || c == 0x451) {
        return 0x435;
    }
    return c;
}

// Разрешает в токенах русские и английские строчные буквы и цифры.
inline bool alnum(uint32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c >= 0x430 && c <= 0x44f);
}

// Распознаёт обычный, типографский и неразрывный дефисы.
inline bool hyphen(uint32_t c) {
    return c == '-' || c == 0x2010 || c == 0x2011;
}

typedef void (*TokenFn)(const char*, void*);

// Выделяет нормализованные токены и передаёт их в fn вместе с ctx.
// Дефис добавляется только между буквами или цифрами, без крайних и двойных дефисов.
inline void tokenize(const char* text, TokenFn fn, void* ctx) {
    TextBuffer s;
    s.init();
    bool dash = false;
    while (*text) {
        uint32_t c = lower(decode(text));
        if (alnum(c)) {
            if (dash) {
                s.add('-');
                dash = false;
            }
            encode(s, c);
        } else if (hyphen(c) && s.size && !dash) {
            dash = true;
        } else {
            if (s.size) {
                fn(s.data, ctx);
            }
            s.clear();
            dash = false;
        }
    }
    if (s.size) {
        fn(s.data, ctx);
    }
    s.release();
}

// Читает десятичное число, проверяя наличие значения и диапазон uint32_t.
inline uint32_t number(const char* s) {
    if (!s || !*s) {
        fail("missing number");
    }
    char* e;
    unsigned long long n = strtoull(s, &e, 10);
    if (*e || n > UINT32_MAX) {
        fail("invalid number");
    }
    return (uint32_t)n;
}

// Номера найденных документов
// Собственный расширяемый массив номеров документов.
struct DocumentIds {
    uint32_t* data;
    uint32_t size, capacity;

    // Создаёт пустой массив.
    void init() {
        data = nullptr;
        size = 0;
        capacity = 0;
    }

    // Добавляет номер, при заполнении удваивает ёмкость массива.
    void push(uint32_t id) {
        if (size == capacity) {
            if (capacity > UINT32_MAX / 2) {
                fail("array too large");
            }
            capacity = capacity ? capacity * 2 : 8;
            data = (uint32_t*)resize(data, (size_t)capacity * 4);
        }
        data[size] = id;
        ++size;
    }

    // Освобождает память массива.
    void release() {
        free(data);
        init();
    }
};

// Возвращает время в секундах для измерения длительности обработки.
inline double seconds() {
#ifdef _WIN32
    LARGE_INTEGER count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    return (double)count.QuadPart / (double)frequency.QuadPart;
#else
    return (double)clock() / CLOCKS_PER_SEC;
#endif
}

// Выводит строку JSON, экранируя кавычки, обратную косую черту и управляющие байты.
inline void json(const char* s) {
    putchar('"');
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        if (*p == '"' || *p == '\\') {
            putchar('\\');
            putchar(*p);
        } else if (*p < 32) {
            printf("\\u%04x", *p);
        } else {
            putchar(*p);
        }
    }
    putchar('"');
}

} // namespace ir

#include "../Сборка/index_reader.hpp"

// Правила русского стемминга: https://snowballstem.org/algorithms/russian/stemmer.html

// Русские основы — поиск окончания в разрешённой части слова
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
    size_t n = 0;
    while (s[n]) {
        ++n;
    }
    return n;
}

// Находит границу после пары «гласная — согласная»: сначала R1, затем R2 внутри R1.
// Границы вычисляются до удаления суффиксов и дальше сохраняются.
inline size_t next_region(const char32_t* w, size_t n, size_t start) {
    for (size_t i = start; i + 1 < n; ++i) {
        if (vowel(w[i]) && !vowel(w[i + 1])) {
            return i + 2;
        }
    }
    return n;
}

// Проверяет совпадение окончания, целиком расположенного в разрешённой области region.
inline bool ends(const char32_t* w, size_t n, const char32_t* suffix, size_t region) {
    const size_t m = length(suffix);
    if (m > n || n - m < region) {
        return false;
    }
    for (size_t i = 0; i < m; ++i) {
        if (w[n - m + i] != suffix[i]) {
            return false;
        }
    }
    return true;
}

// Выбирает самое длинное совпавшее окончание класса и проверяет условие его удаления.
// Для условных окончаний предшествующая а/я тоже должна находиться внутри RV.
inline bool remove_ending(char32_t* w, size_t& n, size_t region, const Ending* endings,
                          size_t count) {
    const Ending* best = NULL;
    size_t best_len = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t m = length(endings[i].text);
        if (m > best_len && ends(w, n, endings[i].text, region)) {
            best = &endings[i];
            best_len = m;
        }
    }
    if (!best) {
        return false;
    }
    const size_t start = n - best_len;
    if (best->after_a_or_ya &&
        (start <= region || (w[start - 1] != U'а' && w[start - 1] != U'я'))) {
        return false;
    }
    n = start;
    w[n] = 0;
    return true;
}

// Удаляет конкретное окончание в разрешённой области и обновляет длину слова.
inline bool remove_literal(char32_t* w, size_t& n, size_t region, const char32_t* suffix) {
    if (!ends(w, n, suffix, region)) {
        return false;
    }
    n -= length(suffix);
    w[n] = 0;
    return true;
}

// Вычисляет RV после первой гласной, R1/R2 и выполняет этапы удаления суффиксов.
inline void rules(char32_t* w, size_t& n) {
    size_t rv = n;
    for (size_t i = 0; i < n; ++i) {
        if (vowel(w[i])) {
            rv = i + 1;
            break;
        }
    }
    const size_t r1 = next_region(w, n, 0);
    const size_t r2 = next_region(w, n, r1);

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

    // Сначала деепричастие; иначе возвратность и прилагательное/причастие, глагол или существительное.
    if (!remove_ending(w, n, rv, gerund, sizeof gerund / sizeof gerund[0])) {
        remove_ending(w, n, rv, reflexive, sizeof reflexive / sizeof reflexive[0]);
        if (remove_ending(w, n, rv, adjective, sizeof adjective / sizeof adjective[0])) {
            remove_ending(w, n, rv, participle, sizeof participle / sizeof participle[0]);
        } else if (!remove_ending(w, n, rv, verb, sizeof verb / sizeof verb[0])) {
            remove_ending(w, n, rv, noun, sizeof noun / sizeof noun[0]);
        }
    }
    // Удаляем конечную и в RV и производное ост/ость только в R2.
    remove_literal(w, n, rv, U"и");
    remove_ending(w, n, r2, derivational, sizeof derivational / sizeof derivational[0]);
    // Завершаем обработку нн, превосходной степени или ь внутри RV.
    if (ends(w, n, U"нн", rv)) {
        --n;
        w[n] = 0;
    } else if (remove_ending(w, n, rv, superlative, sizeof superlative / sizeof superlative[0])) {
        if (ends(w, n, U"нн", rv)) {
            --n;
            w[n] = 0;
        }
    } else {
        remove_literal(w, n, rv, U"ь");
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
    if (bytes & 1) {
        return;
    }
    for (size_t i = 0; i < bytes; i += 2) {
        const unsigned char a = (unsigned char)word[i];
        const unsigned char b = (unsigned char)word[i + 1];
        if (!((a == 0xd0 && b >= 0xb0 && b <= 0xbf) || (a == 0xd1 && b >= 0x80 && b <= 0x8f))) {
            return;
        }
    }
    size_t n = bytes / 2;
    char32_t* w = (char32_t*)malloc((n + 1) * sizeof(char32_t));
    if (!w) {
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        const unsigned char a = (unsigned char)word[2 * i];
        const unsigned char b = (unsigned char)word[2 * i + 1];
        w[i] = (char32_t)(((a & 0x1f) << 6) | (b & 0x3f));
    }
    w[n] = 0;
    ir_stem::rules(w, n);
    // Правила удаляют только суффиксы: результат остаётся префиксом исходного слова.
    word[2 * n] = '\0';
    free(w);
}

// Собственная реализация правил Porter (1980), шаги 1a–5b.
// Описание алгоритма: https://snowballstem.org/algorithms/porter/stemmer.html

// Английские основы — последовательные шаги алгоритма Портера
namespace ir_english {

// Размеры литералов вычисляет компилятор. Длиннейшее совпадение имеет приоритет.
struct Rule {
    const char *from, *to;
    size_t from_size, to_size;

    template <size_t F, size_t T>
    constexpr Rule(const char (&suffix)[F], const char (&replacement)[T])
        : from(suffix), to(replacement), from_size(F - 1), to_size(T - 1) {
    }
};

template <size_t N> inline bool ends(const char* word, size_t n, const char (&suffix)[N]) {
    return n >= N - 1 && memcmp(word + n - (N - 1), suffix, N - 1) == 0;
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
inline Regions regions(const char* word, size_t n) {
    Regions result{n, n + 1, n + 1};
    bool previous_vowel = false;
    for (size_t i = 0; i < n; ++i) {
        bool current = is_vowel(word[i], previous_vowel, i);
        if (current && result.first_vowel == n) {
            result.first_vowel = i;
        }
        if (!current && previous_vowel) {
            if (result.r1 > n) {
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

inline bool ends_cvc(const char* word, size_t n) {
    if (n < 3) {
        return false;
    }
    char last = word[n - 1];
    return last != 'w' && last != 'x' && last != 'y' && !vowel_at(word, n - 1) &&
           vowel_at(word, n - 2) && !vowel_at(word, n - 3);
}

template <size_t N>
inline void replace_suffix(char* w, size_t& n, const Rule (&rules)[N], size_t region,
                           bool check_ion = false) {
    // Таблицы располагают перекрывающиеся суффиксы в порядке убывания длины.
    for (const Rule& r : rules) {
        if (n < r.from_size || w[n - 1] != r.from[r.from_size - 1]) {
            continue;
        }
        const size_t prefix = n - r.from_size;
        if (memcmp(w + prefix, r.from, r.from_size)) {
            continue;
        }
        if (prefix < region) {
            return;
        }
        if (check_ion && r.from[0] == 'i' && strcmp(r.from, "ion") == 0 &&
            (!prefix || (w[prefix - 1] != 's' && w[prefix - 1] != 't'))) {
            return;
        }
        memcpy(w + prefix, r.to, r.to_size);
        n = prefix + r.to_size;
        return;
    }
}

inline bool process(char* w, size_t n) {
    const size_t original = n;
    const Regions bounds = regions(w, n);
    // 1a. Окончания множественного числа.
    if (ends(w, n, "sses") || ends(w, n, "ies")) {
        n -= 2;
    } else if (w[n - 1] == 's' && !ends(w, n, "ss")) {
        --n;
    }

    // 1b. Отдельное условие для -eed, затем глагольные формы -ed и -ing.
    if (ends(w, n, "eed")) {
        if (n - 3 >= bounds.r1) {
            --n;
        }
    } else {
        size_t suffix = 0;
        if (ends(w, n, "ed")) {
            suffix = 2;
        } else if (ends(w, n, "ing")) {
            suffix = 3;
        }
        if (suffix && bounds.first_vowel < n - suffix) {
            n -= suffix;
            if (ends(w, n, "at") || ends(w, n, "bl") || ends(w, n, "iz")) {
                w[n++] = 'e';
            } else if (n >= 2 && w[n - 1] == w[n - 2] && !vowel_at(w, n - 1)) {
                if (w[n - 1] != 'l' && w[n - 1] != 's' && w[n - 1] != 'z') {
                    --n;
                }
            } else if (n == bounds.r1 && ends_cvc(w, n)) {
                w[n++] = 'e';
            }
        }
    }

    // Замена y→i может сохранить длину строки и всё же изменить её.
    const bool replaced_y = w[n - 1] == 'y' && bounds.first_vowel < n - 1;
    if (replaced_y) {
        w[n - 1] = 'i';
    }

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
    if (n >= 5 && bounds.r1 < n) {
        replace_suffix(w, n, step2, bounds.r1);
    }
    if (n >= 5 && bounds.r1 < n) {
        replace_suffix(w, n, step3, bounds.r1);
    }
    if (n >= 6 && bounds.r2 < n) {
        replace_suffix(w, n, step4, bounds.r2, true);
    }

    // 5a–5b. Финальное e и удвоенное l.
    if (n && w[n - 1] == 'e') {
        size_t prefix = n - 1;
        if (prefix >= bounds.r2 || (prefix >= bounds.r1 && !ends_cvc(w, prefix))) {
            --n;
        }
    }
    if (n > bounds.r2 && ends(w, n, "ll")) {
        --n;
    }
    w[n] = '\0';
    return n != original || replaced_y;
}
} // namespace ir_english

// Вход уже нормализован токенизатором. Идентификаторы B737, F-16, смешанные,
// короткие и нелатинские токены сохраняются. Все замены умещаются в исходном буфере.
inline bool stem_en(char* word) {
    if (!word) {
        return false;
    }
    size_t n = 0;
    for (; word[n]; ++n) {
        if (word[n] < 'a' || word[n] > 'z') {
            return false;
        }
    }
    return n >= 3 && ir_english::process(word, n);
}

namespace ir {
// Флаги IRBOOL2: 0 — токены, 1 — русский стемминг, 3 — русский и английский.
// Результат нужен для раздельного подсчёта изменений при подготовке документов.
inline unsigned normalize_term(char* word, uint32_t flags) {
    if (!word || !*word || !(flags & 1)) {
        return 0;
    }
    if ((unsigned char)*word < 0x80) {
        return (flags & 2) && stem_en(word) ? 2u : 0u;
    }
    const size_t original_size = strlen(word);
    stem_ru(word);
    return strlen(word) != original_size ? 1u : 0u;
}
} // namespace ir

namespace {
// Выполнение булевых операций над списками
// Сливает два возрастающих списка: is_or выбирает объединение, иначе пересечение.
// Входные массивы после построения результата освобождаются.
ir::DocumentIds combine(ir::DocumentIds left, ir::DocumentIds right, bool is_or) {
    ir::DocumentIds result;
    result.init();
    uint32_t left_pos = 0;
    uint32_t right_pos = 0;
    while (left_pos < left.size && right_pos < right.size) {
        uint32_t left_id = left.data[left_pos];
        uint32_t right_id = right.data[right_pos];
        if (left_id == right_id) {
            // Номер есть в обоих списках. Он подходит и для И, и для ИЛИ.
            result.push(left_id);
            ++left_pos;
            ++right_pos;
        } else if (left_id < right_id) {
            // Списки возрастают: этот левый номер уже не встретится справа.
            if (is_or) {
                result.push(left_id);
            }
            ++left_pos;
        } else {
            if (is_or) {
                result.push(right_id);
            }
            ++right_pos;
        }
    }
    // Для И совпадений больше нет. Для ИЛИ забираем остаток более длинного списка.
    if (is_or) {
        while (left_pos < left.size) {
            result.push(left.data[left_pos]);
            ++left_pos;
        }
        while (right_pos < right.size) {
            result.push(right.data[right_pos]);
            ++right_pos;
        }
    }
    left.release();
    right.release();
    return result;
}

struct Capture {
    ir::TextBuffer token;
    int count;
};

// Принимает токен операнда запроса и считает токены для проверки его однозначности.
void capture(const char* word, void* context) {
    Capture* captured = (Capture*)context;
    captured->count++;
    captured->token.clear();
    for (; *word; word++) {
        captured->token.add(*word);
    }
}

// Разбор строки запроса — слова, операторы, скобки и их приоритет
enum TokenKind { END, WORD, AND, OR, NOT, OPEN_PAREN, CLOSE_PAREN, INVALID };

struct Parser {
    const ir::Index* index;
    const char* cursor;
    TokenKind current_token;
    ir::TextBuffer word;
    const char* error;
    int depth;

    // Привязывает парсер к индексу и строке запроса, затем читает первый элемент.
    void init(const ir::Index* loaded_index, const char* text) {
        index = loaded_index;
        cursor = text;
        word.init();
        error = nullptr;
        depth = 0;
        current_token = END;
        next();
    }

    // Читает слово, оператор или скобку; слово нормализует тем же токенизатором, что и корпус.
    void next() {
        while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r' || *cursor == '\n') {
            cursor++;
        }
        word.clear();
        char c = *cursor;
        if (!c) {
            current_token = END;
            return;
        }
        if (c == '(') {
            cursor++;
            current_token = OPEN_PAREN;
            return;
        }
        if (c == ')') {
            cursor++;
            current_token = CLOSE_PAREN;
            return;
        }
        if (c == '!') {
            cursor++;
            current_token = NOT;
            return;
        }
        if (c == '&' || c == '|') {
            cursor++;
            if (*cursor != c) {
                current_token = INVALID;
                error = "Use && or ||";
                return;
            }
            cursor++;
            if (c == '&') {
                current_token = AND;
            } else {
                current_token = OR;
            }
            return;
        }
        ir::TextBuffer operand;
        operand.init();
        while (*cursor && *cursor != ' ' && *cursor != '\t' && *cursor != '\r' && *cursor != '\n' &&
               *cursor != '(' && *cursor != ')' && *cursor != '!' && *cursor != '&' &&
               *cursor != '|') {
            operand.add(*cursor);
            ++cursor;
        }
        Capture captured;
        captured.token.init();
        captured.count = 0;
        ir::tokenize(operand.data ? operand.data : "", capture, &captured);
        operand.release();
        if (captured.count != 1) {
            current_token = INVALID;
            error = "Each query operand must contain one token";
            captured.token.release();
            return;
        }
        word.release();
        word = captured.token;
        current_token = WORD;
    }

    // Создаёт пустой список, в том числе для безопасного возврата при ошибке запроса.
    ir::DocumentIds empty() {
        ir::DocumentIds matches;
        matches.init();
        return matches;
    }

    // Разбирает слово, НЕ или выражение в скобках; НЕ дополняет список до всех документов.
    // Ограничение глубины защищает от чрезмерной вложенности запроса.
    // Для !radar идём по всем docID и пропускаем номера из списка radar.
    ir::DocumentIds unary() {
        ++depth;
        if (depth > 128) {
            error = "Query nesting exceeds 128";
            depth--;
            return empty();
        }
        ir::DocumentIds matches;
        matches.init();
        if (current_token == NOT) {
            next();
            ir::DocumentIds excluded = unary();
            if (!error) {
                uint32_t excluded_pos = 0;
                for (uint32_t id = 1; id <= index->docs.size; id++) {
                    if (excluded_pos < excluded.size && excluded.data[excluded_pos] == id) {
                        excluded_pos++;
                    } else {
                        matches.push(id);
                    }
                }
            }
            excluded.release();
        } else if (current_token == OPEN_PAREN) {
            next();
            matches = expression();
            if (!error) {
                if (current_token != CLOSE_PAREN) {
                    error = "Missing closing parenthesis";
                } else {
                    next();
                }
            }
        } else if (current_token == WORD) {
            ir::normalize_term(word.data, index->flags);
            matches = index->lookup(word.data);
            next();
        } else {
            if (!error) {
                error = "Expected a term, ! or (";
            }
        }
        depth--;
        return matches;
    }

    // Выполняет явное && и неявное И между соседними операндами пересечением списков.
    // Следующее слово сразу после операнда означает пробел-И: radar engine равно radar && engine.
    ir::DocumentIds conjunction() {
        ir::DocumentIds matches = unary();
        while (!error && (current_token == AND || current_token == WORD ||
                          current_token == OPEN_PAREN || current_token == NOT)) {
            if (current_token == AND) {
                next();
            }
            ir::DocumentIds right_matches = unary();
            matches = combine(matches, right_matches, false);
        }
        return matches;
    }

    // Разбирает ИЛИ с меньшим приоритетом, объединяя уже вычисленные конъюнкции.
    // В a || b && c вызов conjunction целиком вычислит b && c, затем прибавим документы a.
    ir::DocumentIds expression() {
        ir::DocumentIds matches = conjunction();
        while (!error && current_token == OR) {
            next();
            ir::DocumentIds right_matches = conjunction();
            matches = combine(matches, right_matches, true);
        }
        return matches;
    }

    // Разбирает весь запрос и отклоняет пустую строку или оставшиеся лишние элементы.
    ir::DocumentIds parse() {
        if (current_token == END) {
            error = "Empty query";
            return empty();
        }
        ir::DocumentIds matches = expression();
        if (!error && current_token != END) {
            error = "Unexpected token or parenthesis";
        }
        return matches;
    }

    // Освобождает буфер текущего слова запроса.
    void release() {
        word.release();
    }
};
} // namespace
#ifndef IR_UNIT_TEST
// Загружает индекс и обрабатывает строки stdin, выдавая JSON-ответ или ошибку на каждую строку.
namespace ir {
// Обработка запросов — одна строка входа и один JSON-ответ
int appmain(int argc, char** argv) {
    if (argc != 3 && argc != 7) {
        fail("usage: search direct.bin inverted.bin [--limit N --offset N]");
    }
    uint32_t limit = 50, offset = 0;
    if (argc == 7) {
        if (strcmp(argv[3], "--limit") || strcmp(argv[5], "--offset")) {
            fail("invalid options");
        }
        limit = number(argv[4]);
        offset = number(argv[6]);
    }
    Index index;
    index.load(argv[1], argv[2]);
    TextBuffer query_line;
    query_line.init();
    while (line(stdin, query_line)) {
        double start = seconds();
        Parser parser;
        const char* query = query_line.data ? query_line.data : "";
        parser.init(&index, query);
        DocumentIds matches;
        if (query_line.size > 65536) {
            matches.init();
            parser.error = "Query exceeds 65536 bytes";
        } else {
            matches = parser.parse();
        }
        printf("{\"query\":");
        json(query);
        if (parser.error) {
            printf(",\"error\":");
            json(parser.error);
            printf("}\n");
        } else {
            printf(",\"total\":%u,\"elapsed_ms\":%.6f,\"offset\":%u,\"results\":[", matches.size,
                   (seconds() - start) * 1000, offset);
            // Общее число найденного сохраняется, даже когда печатаем только текущую страницу.
            uint64_t end = (uint64_t)offset + limit;
            if (end > matches.size) {
                end = matches.size;
            }
            for (uint64_t i = offset; i < end; i++) {
                if (i != offset) {
                    putchar(',');
                }
                uint32_t id = matches.data[i];
                Document& document = index.docs.data[id - 1];
                printf("{\"id\":%u,\"title\":", id);
                json(document.title);
                printf(",\"url\":");
                json(document.url);
                putchar('}');
            }
            printf("]}\n");
        }
        matches.release();
        parser.release();
    }
    if (fflush(stdout) || ferror(stdout)) {
        fail("output write failed");
    }
    query_line.release();
    index.release();
    return 0;
}
} // namespace ir

// Точка входа — передача аргументов в appmain
#ifdef _WIN32
// Командная строка Windows передаёт пути UTF-16. Внутри программы используется UTF-8.
int wmain(int argc, wchar_t** wide) {
    char** args = static_cast<char**>(ir::alloc(argc * sizeof(char*)));
    for (int i = 0; i < argc; ++i) {
        int length = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
        args[i] = static_cast<char*>(ir::alloc(length));
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, args[i], length, nullptr, nullptr);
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
