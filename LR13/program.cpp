// LR13. Ранжирование документов по TF–IDF
//
// Как читать программу на примере запроса «star orbit»
// 1. В конце файла wmain (Windows) или main передаёт управление в ir::run. Команда build
//    вызывает ranker::build, чтобы посчитать частоты слов. Команда search загружает их один раз.
// 2. local_weight и inverse_frequency ниже задают формулу веса. Weights::load вычисляет длины
//    векторов документов по всем словам: они понадобятся при сравнении с коротким запросом.
// 3. RankedQuery собирает кандидатов, вычисляет косинус и передаёт результаты в sort_hits.
//    «star orbit» допускает любое из двух слов, «star && orbit» требует оба.
// 4. Команда probe дополнительно показывает место заранее известной статьи до и после сортировки.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <climits>
#include <cmath>
#include <cstddef>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
#endif

using namespace std;

// ─── Вес одного слова ───
// TF — сколько раз слово встретилось в одном документе. При TF = 1 множитель равен 1,
// при TF = 2 — примерно 1,693. Повтор добавляет вес, но вклад второго вхождения уже меньше.
// DF — в скольких документах есть слово. Если из четырёх документов слово есть в двух,
// его IDF равен 1 + ln(5/3) ≈ 1,511. У слова, которое есть во всех четырёх, IDF равен 1.
namespace ranker {
inline double local_weight(uint32_t frequency) {
    return 1.0 + log(static_cast<double>(frequency));
}

inline double inverse_frequency(uint32_t documents, uint32_t document_frequency) {
    return 1.0 + log((documents + 1.0) / (document_frequency + 1.0));
}

} // namespace ranker

// ─── Служебные буферы и чтение строк ───
namespace ir {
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

// Буфер хранит байты UTF-8 или строки из потока термов. size — занятые байты, capacity — выделенные.
struct ByteBuffer {
    char* data;
    size_t size, capacity;

    // Создаёт пустую строку без выделения памяти.
    void init() {
        data = nullptr;
        size = capacity = 0;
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
        data[size++] = c;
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
#ifdef _WIN32
// Используется при чтении исходных файлов и при замене построенного индекса.
wchar_t* wide_path(const char* path) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
    if (!n) {
        fail("invalid UTF-8 path");
    }
    auto* wp = static_cast<wchar_t*>(alloc(size_t(n) * sizeof(wchar_t)));
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, n);
    return wp;
}
#endif
inline FILE* open_file(const char* path, const char* mode) {
#ifdef _WIN32
    wchar_t* wp = wide_path(path);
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
inline bool line(FILE* f, ByteBuffer& s) {
    s.clear();
    int c;
#ifdef _WIN32
    // Каждый поток CLI читает один FILE* из единственного потока исполнения.
    while ((c = _fgetc_nolock(f)) != EOF && c != '\n')
#else
    while ((c = fgetc(f)) != EOF && c != '\n')
#endif
    {
        s.add(static_cast<char>(c));
    }
    if (ferror(f)) {
        fail("read error");
    }
    const bool got_line = s.size || c == '\n';
    if (s.size && s.data[s.size - 1] == '\r') {
        s.data[--s.size] = 0;
    }
    return got_line;
}

// ─── Текст запроса и правила выделения токенов ───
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
inline void encode(ByteBuffer& s, uint32_t c) {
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

typedef void (*TokenConsumer)(const char*, void*);

// Выделяет нормализованные токены и передаёт их в fn вместе с ctx.
// Дефис добавляется только между буквами или цифрами, без крайних и двойных дефисов.
inline void tokenize(const char* text, TokenConsumer fn, void* context) {
    ByteBuffer s;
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
                fn(s.data, context);
            }
            s.clear();
            dash = false;
        }
    }
    if (s.size) {
        fn(s.data, context);
    }
    s.release();
}

// Отделяет следующее поле TSV на месте и сдвигает p к следующему полю.
inline char* field(char*& p) {
    if (!p) {
        return nullptr;
    }
    char* r = p;
    char* t = strchr(p, '\t');
    if (t) {
        *t = 0;
        p = t + 1;
    } else {
        p = nullptr;
    }
    return r;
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
    return static_cast<uint32_t>(n);
}

// ─── Массивы чисел и словарь термов ───
// Массив хранит целые числа. В индексе ими обозначены номера документов и позиции слов.
struct UInt32List {
    uint32_t* data;
    uint32_t size, capacity;

    // Создаёт пустой массив.
    void init() {
        data = nullptr;
        size = capacity = 0;
    }

    // Добавляет номер, при заполнении удваивает ёмкость массива.
    void push(uint32_t x) {
        if (size == capacity) {
            if (capacity > UINT32_MAX / 2) {
                fail("array too large");
            }
            capacity = capacity ? capacity * 2 : 8;
            data = (uint32_t*)resize(data, (size_t)capacity * 4);
        }
        data[size++] = x;
    }

    // Освобождает память массива.
    void release() {
        free(data);
        init();
    }
};

// Вычисляет FNV-1a по байтам строки для выбора корзины словаря.
inline uint64_t hash_word(const char* s) {
    uint64_t h = 14695981039346656037ull;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 1099511628211ull;
    }
    return h;
}

struct Term {
    char* word;
    uint64_t occurrences_in_query;
    Term* next;
};

// Хеш-таблица считает повторы. В entries хранится одна запись на каждое различное слово запроса.
struct Dictionary {
    Term** bucket;
    size_t bucket_count;
    Term** entries;
    size_t size, entry_capacity;

    // Создаёт пустую хеш-таблицу с 1024 корзинами.
    void init() {
        bucket_count = 1024;
        size = entry_capacity = 0;
        entries = nullptr;
        bucket = (Term**)calloc(bucket_count, sizeof(Term*));
        if (!bucket) {
            fail("out of memory");
        }
    }

    // Удваивает число корзин и перестраивает цепочки без копирования самих термов.
    void rehash() {
        size_t new_bucket_count = bucket_count * 2;
        Term** b = (Term**)calloc(new_bucket_count, sizeof(Term*));
        if (!b) {
            fail("out of memory");
        }
        for (size_t i = 0; i < size; i++) {
            Term* t = entries[i];
            size_t bucket_index = hash_word(t->word) & (new_bucket_count - 1);
            t->next = b[bucket_index];
            b[bucket_index] = t;
        }
        free(bucket);
        bucket = b;
        bucket_count = new_bucket_count;
    }

    // Находит терм или создаёт его; при заполнении 75% расширяет таблицу.
    Term* get(const char* word) {
        size_t bucket_index = hash_word(word) & (bucket_count - 1);
        for (Term* t = bucket[bucket_index]; t; t = t->next) {
            if (!strcmp(t->word, word)) {
                return t;
            }
        }
        if (size * 4 >= bucket_count * 3) {
            rehash();
            bucket_index = hash_word(word) & (bucket_count - 1);
        }
        Term* t = (Term*)alloc(sizeof(Term));
        t->word = ir::copy(word);
        t->occurrences_in_query = 0;
        t->next = bucket[bucket_index];
        bucket[bucket_index] = t;
        if (size == entry_capacity) {
            entry_capacity = entry_capacity ? entry_capacity * 2 : 1024;
            entries = (Term**)resize(entries, entry_capacity * sizeof(Term*));
        }
        entries[size++] = t;
        return t;
    }

    // Освобождает слова и массивы хеш-таблицы.
    void release() {
        for (size_t i = 0; i < size; i++) {
            free(entries[i]->word);
            free(entries[i]);
        }
        free(entries);
        free(bucket);
    }
};

// Возвращает время в секундах для измерения длительности обработки.
inline double clock_seconds() {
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
inline void print_json_string(const char* s) {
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

using DocumentIds = UInt32List;
} // namespace ir

#include "../Сборка/index_reader.hpp"

// ─── Приведение слов запроса к тем же основам, что в индексном словаре ───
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

// ─── Отбор кандидатов по операторам И, ИЛИ, НЕ и скобкам ───
namespace {
// Сливает два возрастающих списка: is_or выбирает объединение, иначе пересечение.
// Входные массивы после построения результата освобождаются.
ir::UInt32List combine(ir::UInt32List a, ir::UInt32List b, bool is_or) {
    ir::UInt32List r;
    r.init();
    uint32_t i = 0, j = 0;
    while (i < a.size && j < b.size) {
        if (a.data[i] == b.data[j]) {
            r.push(a.data[i]);
            i++;
            j++;
        } else if (a.data[i] < b.data[j]) {
            if (is_or) {
                r.push(a.data[i]);
            }
            i++;
        } else {
            if (is_or) {
                r.push(b.data[j]);
            }
            j++;
        }
    }
    if (is_or) {
        while (i < a.size) {
            r.push(a.data[i++]);
        }
        while (j < b.size) {
            r.push(b.data[j++]);
        }
    }
    a.release();
    b.release();
    return r;
}

struct Capture {
    ir::ByteBuffer s;
    int count;
};

// Принимает токен операнда запроса и считает токены для проверки его однозначности.
void capture(const char* w, void* p) {
    Capture* c = (Capture*)p;
    c->count++;
    c->s.clear();
    for (; *w; w++) {
        c->s.add(*w);
    }
}

enum Kind { END, WORD, AND, OR, NOT, LP, RP, BAD };

struct Parser {
    const ir::Index* index;
    ir::TokenConsumer add_positive_term;
    void* term_context;
    const char* input_cursor;
    Kind token_kind;
    ir::ByteBuffer word;
    const char* error;
    int depth;

    // Привязывает парсер к индексу и строке запроса, затем читает первый элемент.
    void init(const ir::Index* base_index, const char* text, ir::TokenConsumer add, void* context) {
        index = base_index;
        add_positive_term = add;
        term_context = context;
        input_cursor = text;
        word.init();
        error = nullptr;
        depth = 0;
        token_kind = END;
        next();
    }

    // Читает слово, оператор или скобку; слово нормализует тем же токенизатором, что и корпус.
    void next() {
        while (*input_cursor == ' ' || *input_cursor == '\t' || *input_cursor == '\r' ||
               *input_cursor == '\n') {
            input_cursor++;
        }
        word.clear();
        char character = *input_cursor;
        if (!character) {
            token_kind = END;
            return;
        }
        if (character == '(') {
            input_cursor++;
            token_kind = LP;
            return;
        }
        if (character == ')') {
            input_cursor++;
            token_kind = RP;
            return;
        }
        if (character == '!') {
            input_cursor++;
            token_kind = NOT;
            return;
        }
        if (character == '&' || character == '|') {
            input_cursor++;
            if (*input_cursor != character) {
                token_kind = BAD;
                error = "Use && or ||";
                return;
            }
            input_cursor++;
            token_kind = character == '&' ? AND : OR;
            return;
        }
        ir::ByteBuffer raw;
        raw.init();
        while (*input_cursor && *input_cursor != ' ' && *input_cursor != '\t' &&
               *input_cursor != '\r' && *input_cursor != '\n' && *input_cursor != '(' &&
               *input_cursor != ')' && *input_cursor != '!' && *input_cursor != '&' &&
               *input_cursor != '|') {
            raw.add(*input_cursor++);
        }
        Capture captured;
        captured.s.init();
        captured.count = 0;
        ir::tokenize(raw.data ? raw.data : "", capture, &captured);
        raw.release();
        if (captured.count != 1) {
            token_kind = BAD;
            error = "Each query operand must contain one token";
            captured.s.release();
            return;
        }
        word.release();
        word = captured.s;
        token_kind = WORD;
    }

    // Создаёт пустой список, в том числе для безопасного возврата при ошибке запроса.
    ir::UInt32List empty() {
        ir::UInt32List result;
        result.init();
        return result;
    }

    // Разбирает слово, НЕ или выражение в скобках; НЕ дополняет список до всех документов.
    // Ограничение глубины защищает от чрезмерной вложенности запроса.
    ir::UInt32List unary(bool negated) {
        if (++depth > 128) {
            error = "Query nesting exceeds 128";
            depth--;
            return empty();
        }
        ir::UInt32List result;
        result.init();
        if (token_kind == NOT) {
            next();
            ir::UInt32List operand_documents = unary(!negated);
            if (!error) {
                uint32_t offset_in_list = 0;
                for (uint32_t id = 1; id <= index->docs.size; id++) {
                    if (offset_in_list < operand_documents.size &&
                        operand_documents.data[offset_in_list] == id) {
                        offset_in_list++;
                    } else {
                        result.push(id);
                    }
                }
            }
            operand_documents.release();
        } else if (token_kind == LP) {
            next();
            result = expression(negated);
            if (!error) {
                if (token_kind != RP) {
                    error = "Missing closing parenthesis";
                } else {
                    next();
                }
            }
        } else if (token_kind == WORD) {
            ir::normalize_term(word.data, index->flags);
            // Под нечётным числом отрицаний слово фильтрует документы и не получает вес.
            if (!negated) {
                add_positive_term(word.data, term_context);
            }
            result = index->lookup(word.data);
            next();
        } else {
            error = error ? error : "Expected a term, ! or (";
        }
        depth--;
        return result;
    }

    // Выполняет явное && и неявное И между соседними операндами пересечением списков.
    ir::UInt32List conjunction(bool negated) {
        ir::UInt32List result = unary(negated);
        while (!error &&
               (token_kind == AND || token_kind == WORD || token_kind == LP || token_kind == NOT)) {
            if (token_kind == AND) {
                next();
            }
            ir::UInt32List right_documents = unary(negated);
            result = combine(result, right_documents, false);
        }
        return result;
    }

    // Разбирает ИЛИ с меньшим приоритетом, объединяя уже вычисленные конъюнкции.
    ir::UInt32List expression(bool negated) {
        ir::UInt32List result = conjunction(negated);
        while (!error && token_kind == OR) {
            next();
            ir::UInt32List right_documents = conjunction(negated);
            result = combine(result, right_documents, true);
        }
        return result;
    }

    // Разбирает весь запрос и отклоняет пустую строку или оставшиеся лишние элементы.
    ir::UInt32List parse() {
        if (token_kind == END) {
            error = "Empty query";
            return empty();
        }
        ir::UInt32List result = expression(false);
        if (!error && token_kind != END) {
            error = "Unexpected token or parenthesis";
        }
        return result;
    }

    // Освобождает буфер текущего слова запроса.
    void release() {
        word.release();
    }
};
} // namespace

// ─── Файл частот IRTFIDF1 и длины векторов документов ───
namespace ranker {
using namespace ir;

// Отпечаток связывает частоты со словарём, списками документов и режимом стемминга.
inline uint64_t mix(uint64_t h, uint64_t value) {
    return (h ^ value) * UINT64_C(1099511628211);
}

inline uint64_t identity(const Index& index) {
    uint64_t h = mix(UINT64_C(14695981039346656037), index.flags);
    h = mix(mix(h, index.docs.size), index.count);
    for (uint32_t d = 0; d < index.docs.size; ++d) {
        h = mix(mix(h, hash_word(index.docs.data[d].title)), hash_word(index.docs.data[d].url));
    }
    for (uint32_t t = 0; t < index.count; ++t) {
        h = mix(mix(h, hash_word(index.term[t].word)), index.term[t].document_frequency);
    }
    for (uint64_t i = 0; i < index.postings_n; ++i) {
        h = mix(h, index.postings[i]);
    }
    return h;
}

inline uint64_t checksum(const uint32_t* term_frequencies, uint64_t n) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < n; ++i) {
        h = mix(h, term_frequencies[i]);
    }
    return h;
}

void write_counts(FILE* f, const uint32_t* term_frequencies, uint64_t count) {
    if (count > SIZE_MAX / sizeof(*term_frequencies)) {
        fail("frequency file too large");
    }
    if (native_little_endian()) {
        ir::write(f, term_frequencies, static_cast<size_t>(count) * sizeof(*term_frequencies));
    } else {
        for (uint64_t i = 0; i < count; ++i) {
            put32(f, term_frequencies[i]);
        }
    }
}

// Частоты расположены в том же порядке, что и docID в списках индекса.
double* document_norms(const Index& index, const uint32_t* term_frequencies) {
    auto* norms =
        static_cast<double*>(calloc(static_cast<size_t>(index.docs.size) + 1, sizeof(double)));
    if (!norms) {
        fail("out of memory");
    }
    for (uint32_t term_index = 0; term_index < index.count; ++term_index) {
        const DiskTerm& term = index.term[term_index];
        double idf = inverse_frequency(index.docs.size, term.document_frequency);
        // Смещение в индексе дано в байтах. Каждый номер документа занимает четыре байта.
        uint64_t first_posting = term.offset / sizeof(uint32_t);
        uint64_t after_last_posting = first_posting + term.document_frequency;
        for (uint64_t posting_index = first_posting; posting_index < after_last_posting;
             ++posting_index) {
            if (!term_frequencies[posting_index]) {
                fail("zero term frequency in posting");
            }
            const double term_weight = local_weight(term_frequencies[posting_index]) * idf;
            uint32_t document_id = index.postings[posting_index];
            // Сначала складываем квадраты весов ВСЕХ слов документа. Корень берём один раз.
            norms[document_id] += term_weight * term_weight;
        }
    }
    for (uint32_t document_id = 1; document_id <= index.docs.size; ++document_id) {
        norms[document_id] = sqrt(norms[document_id]);
    }
    return norms;
}

struct Weights {
    uint32_t* term_frequencies;
    double* document_norm; // docID → евклидова длина вектора документа
    uint64_t index_fingerprint, frequency_fingerprint;

    void load(const Index& index, const char* path) {
        FILE* f = ir::open_file(path, "rb");
        char magic[8];
        ir::read(f, magic, 8);
        index_fingerprint = identity(index);
        if (memcmp(magic, "IRTFIDF1", 8) || get64(f) != index_fingerprint ||
            get64(f) != index.postings_n) {
            fail("incompatible TF file or base index");
        }
        frequency_fingerprint = get64(f);
        term_frequencies = static_cast<uint32_t*>(alloc(index.postings_n * 4));
        read_postings(f, term_frequencies, index.postings_n);
        if (fgetc(f) != EOF || ferror(f) ||
            checksum(term_frequencies, index.postings_n) != frequency_fingerprint) {
            fail("invalid TF payload");
        }
        fclose(f);
        document_norm = document_norms(index, term_frequencies);
    }

    void release() {
        free(term_frequencies);
        free(document_norm);
    }
};

// Читаем TSV блоками, чтобы не вызывать функцию ввода для каждого байта.
struct Records {
    FILE* file;
    char buffer[1 << 16];
    size_t pos, end;

    bool next(ByteBuffer& row) {
        row.clear();
        while (true) {
            if (pos == end) {
                end = fread(buffer, 1, sizeof(buffer), file);
                pos = 0;
                if (!end) {
                    if (ferror(file)) {
                        fail("cannot read token stream");
                    }
                    if (!row.size) {
                        return false;
                    }
                    break;
                }
            }
            char* lf = static_cast<char*>(memchr(buffer + pos, '\n', end - pos));
            size_t length = lf ? static_cast<size_t>(lf - buffer) - pos : end - pos;
            row.reserve(row.size + length + 1);
            memcpy(row.data + row.size, buffer + pos, length);
            row.size += length;
            pos += length;
            if (lf) {
                ++pos;
                break;
            }
        }
        if (row.size && row.data[row.size - 1] == '\r') {
            --row.size;
        }
        row.data[row.size] = 0;
        return true;
    }
};

// По слову находим номер терма в словаре. Курсор терма движется по возрастающим docID.
struct TermMap {
    const Index& index;
    uint32_t* slot;
    size_t mask;

    explicit TermMap(const Index& index) : index(index) {
        size_t capacity = 1;
        while (capacity < static_cast<size_t>(index.count) * 2) {
            capacity *= 2;
        }
        mask = capacity - 1;
        slot = static_cast<uint32_t*>(calloc(capacity, sizeof(uint32_t)));
        if (!slot) {
            fail("out of memory");
        }
        for (uint32_t i = 0; i < index.count; ++i) {
            size_t p = hash_word(index.term[i].word) & mask;
            while (slot[p]) {
                p = (p + 1) & mask;
            }
            slot[p] = i + 1;
        }
    }

    uint32_t find(const char* word) const {
        size_t p = hash_word(word) & mask;
        while (slot[p]) {
            uint32_t i = slot[p] - 1;
            if (!strcmp(index.term[i].word, word)) {
                return i;
            }
            p = (p + 1) & mask;
        }
        fail("token absent from base index");
        return 0;
    }

    ~TermMap() {
        free(slot);
    }
};

inline void save(const char* path, const Index& index, uint32_t* term_frequencies) {
    char* tmp = static_cast<char*>(alloc(strlen(path) + 40));
#ifdef _WIN32
    const long pid = _getpid();
#else
    const long pid = getpid();
#endif
    sprintf(tmp, "%s.partial.%ld", path, pid);
    FILE* f = ir::open_file(tmp, "wb");
    ir::write(f, "IRTFIDF1", 8);
    put64(f, identity(index));
    put64(f, index.postings_n);
    put64(f, checksum(term_frequencies, index.postings_n));
    write_counts(f, term_frequencies, index.postings_n);
    if (fclose(f)) {
        fail("incomplete TF file");
    }
#ifdef _WIN32
    wchar_t* source = wide_path(tmp);
    wchar_t* dest = wide_path(path);
    if (!MoveFileExW(source, dest, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(source);
        fail("cannot install TF file");
    }
    free(source);
    free(dest);
#else
    if (rename(tmp, path)) {
        remove(tmp);
        fail("cannot install TF file");
    }
#endif
    free(tmp);
}

inline void build(const Index& index, const char* tokens, const char* dest) {
    TermMap terms(index);
    auto* term_frequencies =
        static_cast<uint32_t*>(calloc(index.postings_n ? index.postings_n : 1, 4));
    auto* next_posting = static_cast<uint32_t*>(calloc(index.count ? index.count : 1, 4));
    if (!term_frequencies || !next_posting) {
        fail("out of memory");
    }
    // В потоке «1 star, 1 star, 1 orbit» обе строки star увеличат одну и ту же ячейку.
    // Булев индекс уже содержит одну запись для каждой пары (слово, документ).
    Records rows{ir::open_file(tokens, "rb"), {}, 0, 0};
    ByteBuffer row{};
    uint32_t previous_document_id = 0;
    uint64_t tokens_read = 0;
    while (rows.next(row)) {
        char* rest = row.data;
        char* id_text = field(rest);
        char* word = field(rest);
        if (!word || !*word || rest) {
            fail("expected docID TAB term");
        }
        uint32_t document_id = number(id_text);
        if (!document_id || document_id > index.docs.size || document_id < previous_document_id) {
            fail("invalid or unordered token docID");
        }
        previous_document_id = document_id;
        uint32_t term_index = terms.find(word);
        const DiskTerm& term = index.term[term_index];
        uint64_t first_posting = term.offset / 4;
        uint32_t& posting_in_list = next_posting[term_index];
        while (posting_in_list < term.document_frequency &&
               index.postings[first_posting + posting_in_list] < document_id) {
            ++posting_in_list;
        }
        if (posting_in_list == term.document_frequency ||
            index.postings[first_posting + posting_in_list] != document_id) {
            fail("token disagrees with base postings");
        }
        if (term_frequencies[first_posting + posting_in_list] == UINT32_MAX) {
            fail("term frequency overflow");
        }
        ++term_frequencies[first_posting + posting_in_list];
        ++tokens_read;
    }
    fclose(rows.file);
    row.release();
    for (uint64_t posting_index = 0; posting_index < index.postings_n; ++posting_index) {
        if (!term_frequencies[posting_index]) {
            fail("token stream misses a base posting");
        }
    }
    save(dest, index, term_frequencies);
    printf(
        "{\"documents\":%u,\"terms\":%u,\"normalization_flags\":%u,\"postings\":%llu,\"tokens\":%llu,\"weight_bytes\":%llu}\n",
        index.docs.size, index.count, index.flags, (unsigned long long)index.postings_n,
        (unsigned long long)tokens_read, (unsigned long long)(32 + index.postings_n * 4));
    free(term_frequencies);
    free(next_posting);
}
} // namespace ranker

// ─── Оценка сходства запроса с документами и сортировка выдачи ───
namespace ranker {
struct Hit {
    uint32_t document_id;
    double score;
};

inline bool before(const Hit& first, const Hit& second) {
    if (first.score == second.score) {
        return first.document_id < second.document_id;
    }
    return first.score > second.score;
}

// Если баллы равны, сохраняем воспроизводимый порядок по номеру документа.
// Слияние объединяет соседние отсортированные участки длиной 1, затем 2, 4 и т. д.
void sort_hits(Hit* hits, size_t count) {
    Hit* buffer = static_cast<Hit*>(alloc(count * sizeof(Hit)));
    Hit* source = hits;
    Hit* destination = buffer;
    for (size_t width = 1; width < count; width *= 2) {
        for (size_t begin = 0; begin < count; begin += 2 * width) {
            size_t middle = begin + width;
            size_t end = middle + width;
            if (middle > count) {
                middle = count;
            }
            if (end > count) {
                end = count;
            }

            size_t left = begin;
            size_t right = middle;
            for (size_t output = begin; output < end; ++output) {
                if (left < middle && (right == end || before(source[left], source[right]))) {
                    destination[output] = source[left];
                    ++left;
                } else {
                    destination[output] = source[right];
                    ++right;
                }
            }
        }
        Hit* previous_source = source;
        source = destination;
        destination = previous_source;
    }
    if (source != hits) {
        memcpy(hits, source, count * sizeof(Hit));
    }
    free(buffer);
}

struct QueryTerms {
    uint32_t flags;
    Dictionary counts;

    void count_normalized(const char* normalized_word) {
        Term* entry = counts.get(normalized_word);
        ++entry->occurrences_in_query;
    }
};

// Вызывается парсером для положительного операнда, например star в «star && !wind».
// Парсер уже привёл слово к основе, поэтому остаётся увеличить его счётчик.
void count_positive_term(const char* normalized_word, void* context) {
    auto* terms = static_cast<QueryTerms*>(context);
    terms->count_normalized(normalized_word);
}

// Токенизатор свободного запроса передаёт словоформу. Применяем режим стемминга
// индекса перед подсчётом, чтобы формы одного слова попали в общую запись.
void normalize_and_count_term(const char* word, void* context) {
    auto* terms = static_cast<QueryTerms*>(context);
    if (terms->flags == 0) {
        terms->count_normalized(word);
        return;
    }
    char* stem = ir::copy(word);
    ir::normalize_term(stem, terms->flags);
    terms->count_normalized(stem);
    free(stem);
}

// Результат одного запроса до разбиения выдачи на страницы.
struct RankedQuery {
    bool boolean_mode;
    const char* error = nullptr;
    Hit* hits = nullptr;
    uint32_t count = 0;

    RankedQuery(const Index& index, const Weights& weights, const char* query);
    RankedQuery(const RankedQuery&) = delete;
    RankedQuery& operator=(const RankedQuery&) = delete;
    ~RankedQuery() { free(hits); }
};

RankedQuery::RankedQuery(const Index& index, const Weights& weights, const char* query)
    : boolean_mode(strpbrk(query, "!&|()") != nullptr) {
    QueryTerms terms{index.flags, {}};
    terms.counts.init();
    UInt32List candidates{};
    // 1. Собираем слова и их повторы. В строгом режиме парсер одновременно отбирает
    // документы и отмечает положительные слова. Например, !wind только исключает документы.
    if (strlen(query) > 65536) {
        error = "Query exceeds 65536 bytes";
    } else if (boolean_mode) {
        Parser parser;
        parser.init(&index, query, count_positive_term, &terms);
        candidates = parser.parse();
        error = parser.error;
        parser.release();
    } else {
        tokenize(query, normalize_and_count_term, &terms);
        if (!terms.counts.size) {
            error = "Empty query";
        }
    }
    if (!error) {
        auto* dot_product =
            static_cast<double*>(calloc(static_cast<size_t>(index.docs.size) + 1, sizeof(double)));
        if (!dot_product) {
            fail("out of memory");
        }
        // 2. Для каждого слова запроса обходим только его список документов.
        // В свободном режиме первое совпадение добавляет документ в кандидаты.
        // Числитель косинуса — сумма произведений весов одних и тех же слов.
        double squared_query_norm = 0;
        for (size_t i = 0; i < terms.counts.size; ++i) {
            const Term* query_term = terms.counts.entries[i];
            const DiskTerm* index_term = index.find(query_term->word);
            if (!index_term) {
                continue;
            }
            double idf = inverse_frequency(index.docs.size, index_term->document_frequency);
            double query_weight =
                local_weight(static_cast<uint32_t>(query_term->occurrences_in_query)) * idf;
            squared_query_norm += query_weight * query_weight;
            uint64_t first = index_term->offset / 4;
            for (uint64_t posting_index = first;
                 posting_index < first + index_term->document_frequency; ++posting_index) {
                uint32_t document_id = index.postings[posting_index];
                if (!boolean_mode && dot_product[document_id] == 0) {
                    candidates.push(document_id);
                }
                dot_product[document_id] +=
                    query_weight * local_weight(weights.term_frequencies[posting_index]) * idf;
            }
        }
        // 3. Делим скалярное произведение на длины обоих векторов. Совпадающие
        // направления дают 1, отсутствие общих положительных слов — 0.
        const double query_norm = sqrt(squared_query_norm);
        hits = static_cast<Hit*>(alloc(static_cast<size_t>(candidates.size) * sizeof(Hit)));
        for (uint32_t i = 0; i < candidates.size; ++i) {
            uint32_t document_id = candidates.data[i];
            double score = 0.0;
            if (dot_product[document_id] > 0) {
                double denominator = query_norm * weights.document_norm[document_id];
                score = dot_product[document_id] / denominator;
            }
            hits[i] = {document_id, score};
        }
        // 4. Сортируем весь набор до выбора страницы.
        // В учебном примере документ «star star orbit» получает около 0,968439 по запросу
        // «star orbit», а «orbit orbit orbit» — около 0,707107: в нём встречается одно слово запроса.
        count = candidates.size;
        sort_hits(hits, count);
        free(dot_product);
    }
    candidates.release();
    terms.counts.release();
}

void search(const Index& index, const Weights& weights, const char* query, uint32_t limit,
            uint32_t offset, uint32_t target_document_id = 0) {
    const double start = clock_seconds();
    RankedQuery result(index, weights, query);
    printf("{\"query\":");
    print_json_string(query);
    if (result.error) {
        printf(",\"error\":");
        print_json_string(result.error);
        puts("}");
    } else {
        // В режиме probe сравниваем позиции целевой статьи до и после сортировки по весу.
        if (target_document_id) {
            printf(
                ",\"documents\":%u,\"index_fingerprint\":\"%016llx\",\"frequency_fingerprint\":\"%016llx\"",
                index.docs.size, (unsigned long long)weights.index_fingerprint,
                (unsigned long long)weights.frequency_fingerprint);
            uint32_t ranked_position = 0, earlier_ids = 0;
            for (uint32_t i = 0; i < result.count; ++i) {
                if (result.hits[i].document_id == target_document_id) {
                    ranked_position = i + 1;
                }
                if (result.hits[i].document_id < target_document_id) {
                    ++earlier_ids;
                }
            }
            printf(",\"target\":%u,\"target_title\":", target_document_id);
            print_json_string(index.docs.data[target_document_id - 1].title);
            printf(",\"target_url\":");
            print_json_string(index.docs.data[target_document_id - 1].url);
            if (ranked_position) {
                printf(",\"rank_docid\":%u,\"rank_tfidf\":%u", earlier_ids + 1, ranked_position);
            } else {
                printf(",\"rank_docid\":null,\"rank_tfidf\":null");
            }
        }
        printf(",\"mode\":\"%s\",\"total\":%u,\"offset\":%u,\"elapsed_ms\":%.6f,\"results\":[",
               result.boolean_mode ? "boolean" : "free", result.count, offset,
               (clock_seconds() - start) * 1000);
        uint64_t end = static_cast<uint64_t>(offset) + limit;
        if (end > result.count) {
            end = result.count;
        }
        for (uint64_t i = offset; i < end; ++i) {
            if (i != offset) {
                putchar(',');
            }
            const Hit& hit = result.hits[i];
            const Document& doc = index.docs.data[hit.document_id - 1];
            printf("{\"id\":%u,\"score\":%.14g,\"title\":", hit.document_id, hit.score);
            print_json_string(doc.title);
            printf(",\"url\":");
            print_json_string(doc.url);
            putchar('}');
        }
        puts("]}");
    }
    if (fflush(stdout)) {
        fail("output write failed");
    }
}
} // namespace ranker

// ─── Команды консольной программы ───
namespace ir {
int run(int argc, char** argv) {
    if (argc == 6 && strcmp(argv[1], "build") == 0) {
        Index index;
        index.load(argv[2], argv[3]);
        ranker::build(index, argv[4], argv[5]);
        index.release();
        return 0;
    }
    bool probe = argc == 5 && strcmp(argv[1], "probe") == 0;
    if (!probe && ((argc != 5 && argc != 6 && argc != 9) || strcmp(argv[1], "search"))) {
        fail("usage: rank build DIRECT INVERTED TOKEN_STREAM TF_FILE | "
             "rank probe DIRECT INVERTED TF_FILE | "
             "rank search DIRECT INVERTED TF_FILE [--limit N --offset N | --paged-stdin]");
    }
    uint32_t limit = 50, offset = 0;
    bool paged = argc == 6;
    if (paged && strcmp(argv[5], "--paged-stdin")) {
        fail("unknown option");
    }
    if (argc == 9) {
        if (strcmp(argv[5], "--limit") || strcmp(argv[7], "--offset")) {
            fail("invalid options");
        }
        limit = number(argv[6]);
        offset = number(argv[8]);
    }
    Index index;
    index.load(argv[2], argv[3]);
    ranker::Weights weights;
    weights.load(index, argv[4]);
    ByteBuffer row{};
    while (line(stdin, row)) {
        const char* query = row.data ? row.data : "";
        uint32_t target = 0;
        if (paged || probe) {
            char* rest = row.data;
            char* first = field(rest);
            if (!rest) {
                fail("expected number TAB query");
            }
            if (probe) {
                target = number(first);
                if (!target || target > index.docs.size) {
                    fail("target docID outside base index");
                }
                limit = 1;
            } else {
                offset = number(first);
            }
            query = rest;
        }
        ranker::search(index, weights, query, limit, offset, target);
    }
    row.release();
    weights.release();
    index.release();
    return 0;
}
} // namespace ir

#ifndef IR_UNIT_TEST
#ifdef _WIN32
// ─── Точка входа на Windows ───
// Windows передаёт пути в UTF-16. wmain переводит аргументы в UTF-8 и вызывает ir::run.
int wmain(int argc, wchar_t** wide) {
    auto** args = static_cast<char**>(ir::alloc(size_t(argc) * sizeof(char*)));
    for (int i = 0; i < argc; ++i) {
        int utf8_bytes = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
        args[i] = static_cast<char*>(ir::alloc(utf8_bytes));
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, args[i], utf8_bytes, nullptr, nullptr);
    }
    int status = ir::run(argc, args);
    for (int i = 0; i < argc; ++i) {
        free(args[i]);
    }
    free(args);
    return status;
}
#else
// В системах с аргументами UTF-8 main сразу вызывает тот же обработчик команд.
int main(int argc, char** argv) {
    return ir::run(argc, argv);
}
#endif
#endif // IR_UNIT_TEST
