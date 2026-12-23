// LR11. Сжатие координатного индекса
//
// Как читать программу на примере запроса «star wind»
// 1. В конце файла wmain (Windows) или main передаёт управление в ir::run. Там выбирается команда.
// 2. build собирает позиции слов в каждом документе. encode_number записывает их в plain или vbyte.
// 3. При поиске Cursor::next восстанавливает очередную пару (номер документа, позиция).
//    Phrase::match проверяет, что после позиции star в том же документе находится wind.
// 4. scan измеряет размер и время обхода выбранной группы слов. verify сравнивает каждую позицию.
// Для самого алгоритма сжатия достаточно прочитать encode_number, цикл записи в build и Cursor::next.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <climits>
#include <cerrno>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#endif

using namespace std;

// ─── Служебные буферы памяти ───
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
inline char* copy_text(const char* s) {
    size_t n = strlen(s) + 1;
    char* p = (char*)alloc(n);
    memcpy(p, s, n);
    return p;
}

// Буфер хранит байты UTF-8 или двоичные данные кодека. size — занятые байты, capacity — выделенные.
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
} // namespace ir

// ─── Кодирование и восстановление одного числа ───
// plain всегда отводит числу четыре байта. В VByte полезны семь младших битов каждого байта.
// Старший бит 1 означает «читаем следующий байт». Например, 130 = 1 × 128 + 2.
// Запишем сначала младшие 7 бит с признаком продолжения (0x82), затем остаток 1 (0x01).
namespace position {
using namespace ir;

inline void encode_number(ByteBuffer& out, uint32_t value, bool packed) {
    if (!packed) {
        for (int i = 0; i < 4; ++i) {
            out.add(static_cast<char>(value >> (8 * i)));
        }
        return;
    }
    constexpr unsigned payload_mask = 0x7F;     // семь битов числа
    constexpr unsigned continuation_bit = 0x80; // за этим байтом будет ещё один
    while (value >= 128) {
        unsigned low_seven_bits = value & payload_mask;
        out.add(static_cast<char>(low_seven_bits | continuation_bit));
        value >>= 7;
    }
    out.add(static_cast<char>(value));
}

// Декодер переносит каждую очередную семибитную группу на 7 битов левее предыдущей.
// Для 0x82 0x01 получается 2 + (1 << 7) = 130. У числа uint32_t не более пяти таких групп.
inline uint32_t decode_number(const unsigned char*& ptr, const unsigned char* end, bool packed) {
    if (!packed) {
        if (end - ptr < 4) {
            fail("truncated uint32");
        }
        uint32_t value = uint32_t(ptr[0]) | uint32_t(ptr[1]) << 8 | uint32_t(ptr[2]) << 16 |
                         uint32_t(ptr[3]) << 24;
        ptr += 4;
        return value;
    }
    uint32_t value = 0;
    for (int shift = 0; shift <= 28; shift += 7) {
        if (ptr == end) {
            fail("truncated Variable Byte number");
        }
        unsigned byte = *ptr++;
        if (shift == 28 && byte > 15) {
            fail("Variable Byte overflow");
        }
        value |= uint32_t(byte & 127) << shift;
        if (!(byte & 128)) {
            if (shift && !byte) {
                fail("noncanonical Variable Byte number");
            }
            return value;
        }
    }
    fail("invalid Variable Byte number");
    return 0;
}
} // namespace position

namespace ir {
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
    UInt32List coordinates;
    uint32_t last_header;
    Term* next;
};

// Слова с одним хешем образуют цепочку в корзине. Массив entries позволяет затем обойти все слова по порядку.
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
        t->word = copy_text(word);
        t->coordinates.init();
        t->last_header = 0;
        t->next = bucket[bucket_index];
        bucket[bucket_index] = t;
        if (size == entry_capacity) {
            entry_capacity = entry_capacity ? entry_capacity * 2 : 1024;
            entries = (Term**)resize(entries, entry_capacity * sizeof(Term*));
        }
        entries[size++] = t;
        return t;
    }

    // Освобождает слова, списки документов и служебные массивы словаря.
    void release() {
        for (size_t i = 0; i < size; i++) {
            free(entries[i]->word);
            entries[i]->coordinates.release();
            free(entries[i]);
        }
        free(entries);
        free(bucket);
    }
};

// Сортирует термы по слову слиянием соседних отсортированных серий.
void sort_terms(Term** terms, size_t count) {
    Term** merged = static_cast<Term**>(alloc(count * sizeof(Term*)));
    for (size_t width = 1; width < count; width *= 2) {
        for (size_t start = 0; start < count; start += 2 * width) {
            size_t middle = start + width;
            size_t end = middle + width;
            if (middle > count) {
                middle = count;
            }
            if (end > count) {
                end = count;
            }

            size_t left = start;
            size_t right = middle;
            size_t output = start;
            while (left < middle && right < end) {
                if (strcmp(terms[right]->word, terms[left]->word) < 0) {
                    merged[output++] = terms[right++];
                } else {
                    merged[output++] = terms[left++];
                }
            }
            while (left < middle) {
                merged[output++] = terms[left++];
            }
            while (right < end) {
                merged[output++] = terms[right++];
            }
        }
        memcpy(terms, merged, count * sizeof(Term*));
    }
    free(merged);
}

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
} // namespace ir

// ─── Двоичные файлы и таблица документов ───
namespace ir {
// Возвращает текущее байтовое смещение, поддерживая большие файлы в Windows.
inline uint64_t tell(FILE* f) {
#ifdef _WIN32
    __int64 p = _ftelli64(f);
#else
    long p = ftell(f);
#endif
    if (p < 0) {
        fail("tell failed");
    }
    return (uint64_t)p;
}

// Переходит к абсолютному байтовому смещению и проверяет успешность перехода.
inline void seek(FILE* f, uint64_t p) {
#ifdef _WIN32
    if (p > INT64_MAX || _fseeki64(f, (__int64)p, SEEK_SET)) {
        fail("seek failed");
    }
#else
    if (p > LONG_MAX || fseek(f, (long)p, SEEK_SET)) {
        fail("seek failed");
    }
#endif
}

// Записывает ровно n байт; неполная запись считается ошибкой.
inline void write(FILE* f, const void* p, size_t n) {
    if (fwrite(p, 1, n, f) != n) {
        fail("index write failed");
    }
}

// Читает ровно n байт и отклоняет обрезанный файл индекса.
inline void read(FILE* f, void* p, size_t n) {
    if (fread(p, 1, n, f) != n) {
        fail("truncated index");
    }
}

// Записывает 32-битное число в формате little-endian.
inline void put32(FILE* f, uint32_t n) {
    unsigned char b[4];
    for (int i = 0; i < 4; i++) {
        b[i] = (unsigned char)(n >> (8 * i));
    }
    write(f, b, 4);
}

// Записывает 64-битное число в формате little-endian.
inline void put64(FILE* f, uint64_t n) {
    unsigned char b[8];
    for (int i = 0; i < 8; i++) {
        b[i] = (unsigned char)(n >> (8 * i));
    }
    write(f, b, 8);
}

// Восстанавливает 32-битное число из четырёх байтов little-endian.
inline uint32_t get32(FILE* f) {
    unsigned char b[4];
    read(f, b, 4);
    uint32_t n = 0;
    for (int i = 0; i < 4; i++) {
        n |= (uint32_t)b[i] << (8 * i);
    }
    return n;
}

// Восстанавливает 64-битное число из восьми байтов little-endian.
inline uint64_t get64(FILE* f) {
    unsigned char b[8];
    read(f, b, 8);
    uint64_t n = 0;
    for (int i = 0; i < 8; i++) {
        n |= (uint64_t)b[i] << (8 * i);
    }
    return n;
}

struct Document {
    char* title;
    char* url;
};

// Прямой индекс: позиция в массиве соответствует docID минус один.
struct DocumentTable {
    Document* data;
    uint32_t size, capacity;

    // Создаёт пустой массив документов.
    void init() {
        data = nullptr;
        size = capacity = 0;
    }

    // Сохраняет собственные копии заголовка и URL следующего документа.
    void add(const char* title, const char* url) {
        if (size == capacity) {
            capacity = capacity ? capacity * 2 : 256;
            data = (Document*)resize(data, (size_t)capacity * sizeof(Document));
        }
        data[size++] = {copy_text(title), copy_text(url)};
    }

    // Освобождает строки и массив прямого индекса.
    void release() {
        for (uint32_t i = 0; i < size; i++) {
            free(data[i].title);
            free(data[i].url);
        }
        free(data);
    }
};
} // namespace ir

// ─── Входные данные для команды build --texts ───
// IRTEXT1: восемь байт сигнатуры, затем записи [uint32 LE, байты UTF-8].
struct PackedCorpus {
    FILE* input = nullptr;

    void open_file(const char* path) {
        input = ir::open_file(path, "rb");
        char magic[8];
        if (fread(magic, 1, 8, input) != 8 || memcmp(magic, "IRTEXT1\0", 8)) {
            ir::fail("invalid packed corpus header");
        }
    }

    // locator содержит смещение к полю длины записи; отсчёт от начала corpus.pack.
    void select(const char* manifest, const char* offset) {
        if (!input) {
            const char* name = manifest;
            for (const char* c = manifest; *c; ++c) {
                if (*c == '/' || *c == '\\') {
                    name = c + 1;
                }
            }
            ir::ByteBuffer path;
            path.init();
            for (const char* c = manifest; c < name; ++c) {
                path.add(*c);
            }
            for (const char* c = "corpus.pack"; *c; ++c) {
                path.add(*c);
            }
            open_file(path.data);
            path.release();
        }
        char* end = nullptr;
        errno = 0;
        const unsigned long long value = strtoull(offset, &end, 10);
        if (*offset < '0' || *offset > '9' || *end || errno || value < 8 || value > INT64_MAX) {
            ir::fail("invalid packed offset");
        }
#ifdef _WIN32
        if (_fseeki64(input, (__int64)value, SEEK_SET)) {
            ir::fail("packed seek failed");
        }
#else
        if (value > LONG_MAX || fseek(input, (long)value, SEEK_SET)) {
            ir::fail("packed seek failed");
        }
#endif
    }

    bool read(ir::ByteBuffer& body) {
        unsigned char size[4];
        const size_t n = fread(size, 1, 4, input);
        if (n == 0 && feof(input)) {
            return false;
        }
        if (n != 4) {
            ir::fail("truncated document header");
        }
        const uint32_t len = (uint32_t)size[0] | ((uint32_t)size[1] << 8) |
                             ((uint32_t)size[2] << 16) | ((uint32_t)size[3] << 24);
        if (len > 256u * 1024u * 1024u) {
            ir::fail("packed document exceeds 256 MiB");
        }
        body.reserve((size_t)len + 1);
        if (fread(body.data, 1, len, input) != len) {
            ir::fail("truncated document body");
        }
        if (memchr(body.data, 0, len)) {
            ir::fail("NUL in document body");
        }
        body.size = len;
        body.data[len] = 0;
        return true;
    }

    void close() {
        if (input) {
            fclose(input);
        }
    }
};

// ─── Чтение позиционного индекса IRPOS1 ───
namespace position {
using namespace ir;
constexpr uint64_t HeaderSize = 48;
constexpr char Magic[8] = {'I', 'R', 'P', 'O', 'S', '1', '\r', '\n'};

struct Entry {
    char* word;
    uint64_t collection_frequency, offset;
};

inline char* read_string(FILE* f, uint64_t end) {
    uint64_t at = tell(f);
    if (at > end || end - at < 4) {
        fail("truncated string length");
    }
    auto len = get32(f);
    if (len > 16 * 1024 * 1024 || len > end - at - 4) {
        fail("invalid string length");
    }
    char* s = static_cast<char*>(alloc(size_t(len) + 1));
    ir::read(f, s, len);
    s[len] = 0;
    if (strlen(s) != len) {
        fail("NUL inside index string");
    }
    return s;
}

inline void put_string(FILE* out, const char* s) {
    size_t len = strlen(s);
    if (len > 16 * 1024 * 1024) {
        fail("string too long");
    }
    put32(out, uint32_t(len));
    ir::write(out, s, len);
}

struct Reader {
    FILE* file;
    DocumentTable docs;
    Entry* terms;
    uint32_t count;
    uint64_t blocks, directory, total, file_at;
    bool packed;

    void load(const char* path) {
        file = ir::open_file(path, "rb");
#ifdef _WIN32
        if (_fseeki64(file, 0, SEEK_END)) {
            fail("seek failed");
        }
#else
        if (fseek(file, 0, SEEK_END)) {
            fail("seek failed");
        }
#endif
        total = tell(file);
        seek(file, 0);
        char magic[8];
        ir::read(file, magic, sizeof(magic));
        if (memcmp(magic, Magic, sizeof(magic)) || get32(file) != 1) {
            fail("unknown position index");
        }
        uint32_t codec = get32(file);
        uint32_t document_count = get32(file);
        count = get32(file);
        blocks = get64(file);
        directory = get64(file);
        if (codec > 1 || get64(file) != total || blocks < HeaderSize || directory < blocks ||
            directory > total || document_count > (blocks - HeaderSize) / 8 ||
            count > (total - directory) / 21) {
            fail("invalid position index header");
        }
        packed = codec == 1;
        docs.init();
        for (uint32_t i = 0; i < document_count; ++i) {
            char* title = read_string(file, blocks);
            char* url = read_string(file, blocks);
            docs.add(title, url);
            free(title);
            free(url);
        }
        if (tell(file) != blocks) {
            fail("document section boundary mismatch");
        }
        seek(file, directory);
        terms = static_cast<Entry*>(alloc((size_t(count) + 1) * sizeof(Entry)));
        for (uint32_t i = 0; i < count; ++i) {
            auto& e = terms[i];
            e.word = read_string(file, total);
            e.collection_frequency = get64(file);
            e.offset = get64(file);
            if (!*e.word || !e.collection_frequency || e.offset >= directory ||
                (!i && e.offset != blocks) ||
                (i &&
                 (e.offset <= terms[i - 1].offset || strcmp(terms[i - 1].word, e.word) >= 0))) {
                fail("invalid position dictionary");
            }
        }
        if (tell(file) != total || (!count && directory != blocks)) {
            fail("invalid directory end");
        }
        terms[count] = {nullptr, 0, directory};
        file_at = total;
    }

    const Entry* find(const char* word) const {
        uint32_t lo = 0, hi = count;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (strcmp(terms[mid].word, word) < 0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return lo < count && !strcmp(terms[lo].word, word) ? terms + lo : nullptr;
    }

    // Один буфер разрастается до крупнейшего блока, размер остальных блоков чтению не мешает.
    void block(const Entry* e, ByteBuffer& buffer) {
        uint64_t bytes = e[1].offset - e->offset;
        if (bytes >= SIZE_MAX / 2) {
            fail("block exceeds address space");
        }
        buffer.reserve(size_t(bytes));
        if (file_at != e->offset) {
            seek(file, e->offset);
        }
        ir::read(file, buffer.data, size_t(bytes));
        buffer.size = size_t(bytes);
        file_at = e[1].offset;
    }

    void close() {
        fclose(file);
        docs.release();
        for (uint32_t i = 0; i < count; ++i) {
            free(terms[i].word);
        }
        free(terms);
    }
};

inline uint32_t absolute(uint32_t encoded, uint32_t previous, bool packed) {
    if (!packed) {
        if (encoded <= previous) {
            fail("non-increasing coordinate or document id");
        }
        return encoded;
    }
    if (!encoded || encoded > UINT32_MAX - previous) {
        fail("invalid coordinate gap");
    }
    return previous + encoded;
}

// Курсор помнит текущий документ и последнюю прочитанную позицию. Каждый вызов next()
// отдаёт одно вхождение. Например, после позиции 3 разность 2 даёт позицию 5.
struct Cursor {
    const unsigned char *next_byte, *block_end;
    uint64_t remaining_positions;
    uint32_t document_count, remaining_in_document, document_id, position_in_document;
    bool packed;

    void init(const ByteBuffer& buffer, uint64_t collection_frequency, uint32_t documents,
              bool use_packed) {
        next_byte = reinterpret_cast<const unsigned char*>(buffer.data);
        block_end = next_byte + buffer.size;
        remaining_positions = collection_frequency;
        document_count = documents;
        packed = use_packed;
        remaining_in_document = document_id = position_in_document = 0;
    }

    // Декодирует одну координату. Переход к новому документу сбрасывает базу позиции.
    bool next() {
        if (!remaining_positions) {
            if (remaining_in_document || next_byte != block_end) {
                fail("trailing bytes or inconsistent frequency");
            }
            return false;
        }
        if (!remaining_in_document) {
            document_id =
                absolute(decode_number(next_byte, block_end, packed), document_id, packed);
            remaining_in_document = decode_number(next_byte, block_end, packed);
            if (document_id > document_count || !remaining_in_document ||
                remaining_in_document > remaining_positions) {
                fail("invalid document id or term frequency");
            }
            position_in_document = 0;
        }
        position_in_document =
            absolute(decode_number(next_byte, block_end, packed), position_in_document, packed);
        --remaining_in_document;
        --remaining_positions;
        return true;
    }
};
} // namespace position

// ─── Построение и проверка позиционного индекса ───
namespace {
using namespace ir;
using namespace position;

// Строим рядом с целевым файлом. До успешного закрытия читатели видят прежний индекс.
FILE* draft = nullptr;
#ifdef _WIN32
wchar_t* draft_name = nullptr;
wchar_t* final_name = nullptr;
#else
char* draft_name = nullptr;
#endif

void discard_draft() {
    if (draft) {
        fclose(draft);
    }
    if (!draft_name) {
        return;
    }
#ifdef _WIN32
    _wremove(draft_name);
    free(final_name);
#else
    remove(draft_name);
#endif
    free(draft_name);
}

FILE* start_output(const char* destination) {
#ifdef _WIN32
    final_name = wide_path(destination);
    size_t n = wcslen(final_name) + 1;
    draft_name = static_cast<wchar_t*>(alloc((size_t(n) + 32) * sizeof(wchar_t)));
    swprintf(draft_name, size_t(n) + 32, L"%ls.partial.%lu", final_name, GetCurrentProcessId());
    draft = _wfopen(draft_name, L"wb");
#else
    draft_name = static_cast<char*>(alloc(strlen(destination) + 32));
    sprintf(draft_name, "%s.partial.%ld", destination, static_cast<long>(getpid()));
    draft = fopen(draft_name, "wb");
#endif
    if (!draft) {
        fail("cannot create temporary index");
    }
    if (atexit(discard_draft)) {
        discard_draft();
        fail("cannot register output cleanup");
    }
    return draft;
}

void finish_output(const char* destination) {
    int error = fclose(draft);
    draft = nullptr;
    if (error) {
        fail("could not finish index");
    }
#ifdef _WIN32
    (void)destination;
    if (!MoveFileExW(draft_name, final_name, MOVEFILE_REPLACE_EXISTING)) {
        fail("cannot install index");
    }
    free(final_name);
#else
    if (rename(draft_name, destination)) {
        fail("cannot install index");
    }
#endif
    free(draft_name);
    draft_name = nullptr;
}

struct Builder {
    Dictionary words;
    uint32_t document = 0, position = 0;
    uint64_t occurrences = 0;

    // При чтении документа номер первого слова равен 1. Для каждого нового
    // документа создаём группу [номер документа, число вхождений, позиции...].
    static void token(const char* word, void* context) {
        auto& builder = *static_cast<Builder*>(context);
        if (builder.position == UINT32_MAX) {
            fail("too many tokens in document");
        }
        auto* term = builder.words.get(word);
        auto& grouped_positions = term->coordinates;
        if (!grouped_positions.size ||
            grouped_positions.data[term->last_header] != builder.document) {
            term->last_header = grouped_positions.size;
            grouped_positions.push(builder.document);
            grouped_positions.push(0);
        }
        size_t frequency_field = term->last_header + 1;
        ++grouped_positions.data[frequency_field];
        ++builder.position;
        grouped_positions.push(builder.position);
        ++builder.occurrences;
    }

    void select(uint32_t id) {
        if (id < document || !id) {
            fail("token documents out of order");
        }
        if (id != document) {
            document = id;
            position = 0;
        }
    }

    void token_row(char* token_line, uint32_t document_count) {
        char* remaining_fields = token_line;
        char* id = field(remaining_fields);
        char* word = field(remaining_fields);
        if (!word || !*word || remaining_fields) {
            fail("invalid token line");
        }
        uint32_t document_id = number(id);
        if (document_id > document_count) {
            fail("unknown token document");
        }
        select(document_id);
        token(word, this);
    }

    // Читает TSV блоками, чтобы CRT Windows не блокировала FILE на каждый байт.
    void read_tokens(const char* path, uint32_t document_count) {
        FILE* f = ir::open_file(path, "rb");
        ByteBuffer row;
        row.init();
        char chunk[65536];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), f)) != 0) {
            size_t begin = 0;
            while (begin < n) {
                char* lf = static_cast<char*>(memchr(chunk + begin, '\n', n - begin));
                size_t end = lf ? size_t(lf - chunk) : n;
                size_t count = end - begin;
                row.reserve(row.size + count + 1);
                memcpy(row.data + row.size, chunk + begin, count);
                row.size += count;
                if (lf) {
                    if (row.size && row.data[row.size - 1] == '\r') {
                        --row.size;
                    }
                    row.data[row.size] = 0;
                    token_row(row.data, document_count);
                    row.clear();
                }
                begin = end + 1;
            }
        }
        if (ferror(f)) {
            fail("token input read failed");
        }
        if (row.size) {
            row.data[row.size] = 0;
            token_row(row.data, document_count);
        }
        row.release();
        fclose(f);
    }
};

void build(bool packed, const char* manifest, const char* token_path, const char* destination) {
    double start = clock_seconds();
    Builder builder;
    builder.words.init();
    auto* manifest_file = ir::open_file(manifest, "rb");
    auto* out = start_output(destination);
    // Пока размеры секций неизвестны, оставляем место для заголовка в начале файла.
    unsigned char header[HeaderSize] = {};
    ir::write(out, header, HeaderSize);
    ByteBuffer manifest_row, document_text;
    manifest_row.init();
    document_text.init();
    uint32_t documents = 0;
    bool read_texts = strcmp(token_path, "--texts") == 0;
    PackedCorpus corpus;
    while (line(manifest_file, manifest_row)) {
        if (!manifest_row.size) {
            continue;
        }
        // Каждый вызов field забирает по одному столбцу TSV и сдвигает remaining_fields.
        char* remaining_fields = manifest_row.data;
        char* id = field(remaining_fields);
        char* path = field(remaining_fields);
        char* title = field(remaining_fields);
        char* url = field(remaining_fields);
        if (!path || !title || !url || remaining_fields || documents == UINT32_MAX ||
            number(id) != documents + 1) {
            fail("invalid manifest row");
        }
        ++documents;
        put_string(out, title);
        put_string(out, url);
        if (read_texts) {
            builder.select(documents);
            if (!strncmp(path, "@pack:", 6)) {
                corpus.select(manifest, path + 6);
                if (!corpus.read(document_text)) {
                    fail("missing packed document");
                }
                tokenize(document_text.data, Builder::token, &builder);
            } else {
                auto* text_file = ir::open_file(path, "rb");
                while (line(text_file, document_text)) {
                    tokenize(document_text.data ? document_text.data : "", Builder::token,
                             &builder);
                }
                fclose(text_file);
            }
        }
    }
    fclose(manifest_file);
    corpus.close();
    if (!read_texts) {
        builder.read_tokens(token_path, documents);
    }
    manifest_row.release();
    document_text.release();
    // Слова в словаре располагаются по алфавиту. При поиске достаточно двоичного поиска.
    sort_terms(builder.words.entries, builder.words.size);
    if (builder.words.size > UINT32_MAX) {
        fail("too many terms");
    }
    auto* entries = static_cast<Entry*>(alloc(builder.words.size * sizeof(Entry)));
    ByteBuffer buffer;
    buffer.init();
    uint64_t blocks_start = tell(out);
    for (size_t i = 0; i < builder.words.size; ++i) {
        auto& term = *builder.words.entries[i];
        auto& coordinates = term.coordinates;
        uint32_t previous_document_id = 0;
        uint64_t collection_frequency = 0;
        buffer.clear();
        for (uint32_t cursor = 0; cursor < coordinates.size;) {
            uint32_t document_id = coordinates.data[cursor++];
            uint32_t term_frequency = coordinates.data[cursor++];
            uint32_t previous_position = 0;

            // Если слово есть в документах 4 и 9, достаточно сохранить разности 4 и 5.
            uint32_t stored_document = document_id;
            if (packed) {
                stored_document = document_id - previous_document_id;
            }
            encode_number(buffer, stored_document, packed);
            encode_number(buffer, term_frequency, packed);
            previous_document_id = document_id;
            collection_frequency += term_frequency;
            for (uint32_t occurrence = 0; occurrence < term_frequency; ++occurrence) {
                uint32_t position_in_document = coordinates.data[cursor++];
                // В документе позиции 3, 5, 130 превращаются в 3, 2, 125.
                // Для следующего документа предыдущая позиция снова станет нулём.
                uint32_t stored_position = position_in_document;
                if (packed) {
                    stored_position = position_in_document - previous_position;
                }
                encode_number(buffer, stored_position, packed);
                previous_position = position_in_document;
            }
        }
        entries[i] = {term.word, collection_frequency, tell(out)};
        ir::write(out, buffer.data, buffer.size);
        coordinates.release();
    }
    uint64_t dictionary_start = tell(out);
    for (size_t i = 0; i < builder.words.size; ++i) {
        put_string(out, entries[i].word);
        put64(out, entries[i].collection_frequency);
        put64(out, entries[i].offset);
    }
    uint64_t file_size = tell(out);
    // Все смещения в байтах уже известны. Заполняем зарезервированный заголовок.
    seek(out, 0);
    ir::write(out, Magic, 8);
    put32(out, 1);
    put32(out, packed);
    put32(out, documents);
    put32(out, uint32_t(builder.words.size));
    put64(out, blocks_start);
    put64(out, dictionary_start);
    put64(out, file_size);
    finish_output(destination);
    printf("{\"documents\":%u,\"terms\":%zu,\"positions\":%llu,\"total_bytes\":%llu,"
           "\"metadata_bytes\":%llu,\"blocks_bytes\":%llu,\"seconds\":%.6f}\n",
           documents, builder.words.size, (unsigned long long)builder.occurrences,
           (unsigned long long)file_size,
           (unsigned long long)(blocks_start + file_size - dictionary_start),
           (unsigned long long)(dictionary_start - blocks_start), clock_seconds() - start);
    buffer.release();
    free(entries);
    builder.words.release();
}

bool in_group(uint64_t collection_frequency, const char* group) {
    if (strcmp(group, "all") == 0) {
        return true;
    }
    if (strcmp(group, "rare") == 0) {
        return collection_frequency <= 5;
    }
    if (strcmp(group, "medium") == 0) {
        return collection_frequency > 5 && collection_frequency <= 100;
    }
    if (strcmp(group, "high") == 0) {
        return collection_frequency > 100;
    }
    fail("group must be all, rare, medium or high");
    return false;
}

void scan(Reader& index, const char* group) {
    in_group(1, group);
    uint32_t terms = 0;
    uint64_t positions = 0, bytes = 0, sum = 0;
    ByteBuffer buffer;
    buffer.init();
    const double start = clock_seconds();
    for (uint32_t i = 0; i < index.count; ++i) {
        const Entry& e = index.terms[i];
        if (!in_group(e.collection_frequency, group)) {
            continue;
        }
        ++terms;
        index.block(&e, buffer);
        bytes += buffer.size;
        Cursor cursor;
        cursor.init(buffer, e.collection_frequency, index.docs.size, index.packed);
        while (cursor.next()) {
            ++positions;
            sum += uint64_t(cursor.document_id) * 1000003 + cursor.position_in_document;
        }
    }
    printf("{\"terms\":%u,\"positions\":%llu,\"bytes\":%llu,\"checksum\":%llu,\"seconds\":%.8f}\n",
           terms, (unsigned long long)positions, (unsigned long long)bytes, (unsigned long long)sum,
           clock_seconds() - start);
    buffer.release();
}

// Оба файла могут иметь разный размер. Корректность сжатия проверяем после декодирования:
// в каждом терме должны совпасть все пары (документ, позиция) вплоть до конца списка.
void verify(Reader& first_index, Reader& second_index) {
    if (first_index.count != second_index.count ||
        first_index.docs.size != second_index.docs.size) {
        fail("different dimensions");
    }
    for (uint32_t i = 0; i < first_index.docs.size; ++i) {
        if (strcmp(first_index.docs.data[i].title, second_index.docs.data[i].title) ||
            strcmp(first_index.docs.data[i].url, second_index.docs.data[i].url)) {
            fail("different documents");
        }
    }
    ByteBuffer first_block, second_block;
    first_block.init();
    second_block.init();
    uint64_t count = 0;
    for (uint32_t i = 0; i < first_index.count; ++i) {
        auto& first_term = first_index.terms[i];
        auto& second_term = second_index.terms[i];
        if (strcmp(first_term.word, second_term.word) ||
            first_term.collection_frequency != second_term.collection_frequency) {
            fail("different dictionaries");
        }
        first_index.block(&first_term, first_block);
        second_index.block(&second_term, second_block);
        Cursor first_cursor, second_cursor;
        first_cursor.init(first_block, first_term.collection_frequency, first_index.docs.size,
                          first_index.packed);
        second_cursor.init(second_block, second_term.collection_frequency, second_index.docs.size,
                           second_index.packed);
        while (first_cursor.next()) {
            if (!second_cursor.next() || first_cursor.document_id != second_cursor.document_id ||
                first_cursor.position_in_document != second_cursor.position_in_document) {
                fail("different occurrence");
            }
            ++count;
        }
        if (second_cursor.next()) {
            fail("extra occurrence");
        }
    }
    first_block.release();
    second_block.release();
    printf("{\"documents\":%u,\"terms\":%u,\"positions\":%llu}\n", first_index.docs.size,
           first_index.count, (unsigned long long)count);
}

// ─── Поиск точной фразы по координатам ───
struct Phrase {
    Reader* index;
    const Entry* terms[64];
    size_t size = 0;
    bool absent = false, too_long = false;

    static void append(const char* word, void* context) {
        auto& phrase = *static_cast<Phrase*>(context);
        if (phrase.size == 64) {
            phrase.too_long = true;
            return;
        }
        const Entry* entry = phrase.index->find(word);
        if (!entry) {
            phrase.absent = true;
        }
        phrase.terms[phrase.size++] = entry;
    }

    // В документе «star star wind» позиции star — 1 и 2, позиция wind — 3.
    // Начало в 1 не подходит: во второй позиции нет wind. Начало в 2 подходит: 2 + 1 = 3.
    // Курсор каждого следующего слова продвигаем до нужной пары (документ, позиция).
    // Дошли до конца хотя бы одного списка — продолжения фразы уже не будет.
    void match(UInt32List& result, uint64_t& matches) {
        if (absent || !size) {
            return;
        }
        Cursor cursors[64];
        ByteBuffer buffers[64];
        for (size_t i = 0; i < size; ++i) {
            buffers[i].init();
            // Повтор слова в запросе использует тот же блок со своим положением курсора.
            size_t first = 0;
            while (terms[first] != terms[i]) {
                ++first;
            }
            if (first == i) {
                index->block(terms[i], buffers[i]);
            }
            cursors[i].init(buffers[first], terms[i]->collection_frequency, index->docs.size,
                            index->packed);
        }
        bool list_exhausted = false;
        while (!list_exhausted && cursors[0].next()) {
            const uint32_t document_id = cursors[0].document_id;
            const uint32_t start_position = cursors[0].position_in_document;
            bool matches_here = true;
            for (size_t word_offset = 1; word_offset < size; ++word_offset) {
                Cursor& cursor = cursors[word_offset];
                const uint64_t required_position = uint64_t(start_position) + word_offset;
                while (cursor.document_id < document_id ||
                       (cursor.document_id == document_id &&
                        cursor.position_in_document < required_position)) {
                    if (!cursor.next()) {
                        list_exhausted = true;
                        break;
                    }
                }
                if (list_exhausted || cursor.document_id != document_id ||
                    cursor.position_in_document != required_position) {
                    matches_here = false;
                    break;
                }
            }
            if (matches_here) {
                ++matches;
                if (!result.size || result.data[result.size - 1] != document_id) {
                    result.push(document_id);
                }
            }
        }
        for (size_t i = 0; i < size; ++i) {
            buffers[i].release();
        }
    }
};

void search(Reader& index, uint32_t limit, uint32_t offset) {
    ByteBuffer row;
    row.init();
    while (line(stdin, row)) {
        const double start = clock_seconds();
        Phrase phrase{};
        phrase.index = &index;
        char* q = row.data;
        tokenize(q ? q : "", Phrase::append, &phrase);
        printf("{\"query\":");
        print_json_string(q ? q : "");
        if (!phrase.size || phrase.too_long) {
            printf(",\"error\":\"Expected a phrase of 1 to 64 tokens\"}\n");
            continue;
        }
        UInt32List hits;
        hits.init();
        uint64_t matches = 0;
        phrase.match(hits, matches);
        printf(",\"elapsed_ms\":%.6f,\"total\":%u,\"occurrences\":%llu,\"results\":[",
               (clock_seconds() - start) * 1000, hits.size, (unsigned long long)matches);
        uint64_t end = uint64_t(offset) + limit;
        for (uint32_t k = offset; k < hits.size && k < end; ++k) {
            const uint32_t id = hits.data[k];
            if (k > offset) {
                putchar(',');
            }
            printf("{\"id\":%u,\"title\":", id);
            print_json_string(index.docs.data[id - 1].title);
            printf(",\"url\":");
            print_json_string(index.docs.data[id - 1].url);
            putchar('}');
        }
        printf("]}\n");
        hits.release();
    }
    row.release();
}
} // namespace

// ─── Команды консольной программы ───
namespace ir {
int run(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (argc == 6 && strcmp(argv[1], "build") == 0) {
        if (strcmp(argv[2], "plain") != 0 && strcmp(argv[2], "vbyte") != 0) {
            fail("unknown codec");
        }
        bool use_compression = strcmp(argv[2], "vbyte") == 0;
        build(use_compression, argv[3], argv[4], argv[5]);
    } else if (argc >= 3) {
        Reader first;
        first.load(argv[2]);
        if (argc == 4 && strcmp(argv[1], "verify") == 0) {
            Reader second;
            second.load(argv[3]);
            verify(first, second);
            second.close();
        } else if (argc == 3 && strcmp(argv[1], "profile") == 0) {
            const char* groups[] = {"all", "rare", "medium", "high"};
            for (int repeat = 0; repeat < 4; ++repeat) {
                for (const char* group : groups) {
                    scan(first, group);
                }
            }
        } else if (argc == 4 && strcmp(argv[1], "scan") == 0) {
            scan(first, argv[3]);
        } else if ((argc == 3 || argc == 7) && strcmp(argv[1], "search") == 0) {
            if (argc == 7 &&
                (strcmp(argv[3], "--limit") != 0 || strcmp(argv[5], "--offset") != 0)) {
                fail("invalid search options");
            }
            uint32_t page_size = 50;
            uint32_t offset = 0;
            if (argc == 7) {
                page_size = number(argv[4]);
                offset = number(argv[6]);
            }
            search(first, page_size, offset);
        } else {
            fail("unknown command or invalid arguments");
        }
        first.close();
    } else {
        fail(
            "usage: positions build plain|vbyte manifest.tsv tokens.tsv|--texts output.bin | verify a.bin b.bin | scan index.bin all|rare|medium|high | search index.bin [--limit N --offset N]");
    }
    if (fflush(stdout) || ferror(stdout)) {
        fail("output failed");
    }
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
