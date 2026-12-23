// LR7. Построение булева индекса
// Начните с ir::appmain в разделе «Построение индекса». В Windows его вызывает wmain.
// read_manifest читает заголовки и ссылки. read_tokens собирает для каждого слова номера
// документов. write_direct сохраняет карточки, write_inverted — словарь и списки docID.
// Пример: orbit встречается в первом документе дважды и во втором один раз.
// В списке orbit будут только два номера: 1 и 2. Этот список впоследствии читает LR8.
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
inline FILE* open(const char* path, const char* mode) {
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

// Считает кодовые точки UTF-8, а не байты строки.
inline uint64_t chars(const char* s) {
    uint64_t n = 0;
    while (*s) {
        decode(s);
        ++n;
    }
    return n;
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
    return (uint32_t)n;
}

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

} // namespace ir

// Словарь, используемый при чтении токенов. Его же вызывает модульный тест LR17.
#include "../Сборка/dictionary.hpp"

namespace ir {

// Сортировка словаря слиянием
// В первом проходе соединяем одиночные слова в отсортированные пары, затем пары в четвёрки.
// Переставляем указатели на термы. Сами строки и списки документов остаются на месте.
void sort_terms(Term** terms, size_t count) {
    Term** merged = static_cast<Term**>(alloc(count * sizeof(Term*)));
    for (size_t width = 1; width < count; width *= 2) {
        for (size_t start = 0; start < count; start += 2 * width) {
            size_t middle = start + width;
            size_t end = start + 2 * width;
            if (middle > count) {
                middle = count;
            }
            if (end > count) {
                end = count;
            }

            size_t left = start;
            size_t right = middle;
            // Берём меньшее слово из голов двух уже упорядоченных отрезков.
            for (size_t dest = start; dest < end; ++dest) {
                if (right == end ||
                    (left < middle && strcmp(terms[left]->word, terms[right]->word) <= 0)) {
                    merged[dest] = terms[left];
                    ++left;
                } else {
                    merged[dest] = terms[right];
                    ++right;
                }
            }
        }
        memcpy(terms, merged, count * sizeof(Term*));
    }
    free(merged);
}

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

} // namespace ir

#include "../Сборка/index_format.hpp"

namespace ir {
inline void write_postings(FILE* f, const uint32_t* ids, uint32_t n) {
    if (native_little_endian()) {
        write(f, ids, (size_t)n * sizeof(*ids));
    } else {
        for (uint32_t j = 0; j < n; j++) {
            put32(f, ids[j]);
        }
    }
}

// Построение индекса

void read_manifest(const char* manifest_path, Documents& documents) {
    FILE* manifest = open(manifest_path, "rb");
    TextBuffer row;
    row.init();
    while (line(manifest, row)) {
        if (row.size == 0) {
            continue;
        }
        char* cursor = row.data;
        char* id_text = field(cursor);
        char* path = field(cursor);
        char* title = field(cursor);
        char* url = field(cursor);
        if (!path || !title || !url || cursor || number(id_text) != documents.size + 1) {
            fail("manifest requires contiguous id, path, title, url");
        }
        // Нумерация с единицы позволяет искать заголовок документа по позиции id - 1.
        documents.add(title, url);
    }
    row.release();
    fclose(manifest);
}

uint64_t read_tokens(FILE* input, uint32_t document_count, Dictionary& dictionary) {
    TextBuffer row;
    row.init();
    uint32_t previous_id = 0;
    uint64_t token_count = 0;
    while (line(input, row)) {
        char* cursor = row.data;
        char* id_text = field(cursor);
        char* word = field(cursor);
        if (!word || !*word || cursor) {
            fail("invalid token record");
        }
        uint32_t id = number(id_text);
        if (id < previous_id || id == 0 || id > document_count) {
            fail("token docids must be ordered and in manifest");
        }
        previous_id = id;
        ++token_count;
        Term* term = dictionary.get(word);
        DocumentIds& ids = term->docs;
        // Токены идут по номерам документов. Для удаления повтора достаточно последнего номера.
        if (ids.size == 0 || ids.data[ids.size - 1] != id) {
            ids.push(id);
        }
    }
    row.release();
    return token_count;
}

struct IndexLayout {
    uint64_t postings_offset = inverted_header_size;
    uint64_t file_size = 0;
    uint64_t posting_count = 0;
    uint64_t term_characters = 0;
};

IndexLayout measure_layout(const Dictionary& dictionary) {
    IndexLayout layout;
    for (size_t i = 0; i < dictionary.term_count; ++i) {
        const Term& term = *dictionary.terms[i];
        // У слова в словаре три поля: его длина (4), число документов (4), смещение списка (8).
        layout.postings_offset += 16 + strlen(term.word);
        layout.posting_count += term.docs.size;
        layout.term_characters += chars(term.word);
    }
    layout.file_size = layout.postings_offset + 4 * layout.posting_count;
    return layout;
}

uint32_t normalization_flags(const char* option) {
    if (!option || !*option || strcmp(option, "0") == 0) {
        return 0;
    }
    if (strcmp(option, "1") == 0) {
        return 1;
    }
    if (strcmp(option, "3") == 0) {
        return 3;
    }
    fail("normalization flag must be 0, 1 or 3");
    return 0;
}

void write_direct(FILE* out, const Documents& documents, uint64_t fingerprint) {
    write(out, direct_magic, 8);
    put32(out, 1);
    put32(out, documents.size);
    put64(out, fingerprint);
    for (uint32_t i = 0; i < documents.size; ++i) {
        const Document& doc = documents.data[i];
        size_t title_size = strlen(doc.title);
        size_t url_size = strlen(doc.url);
        put32(out, i + 1);
        put32(out, static_cast<uint32_t>(title_size));
        put32(out, static_cast<uint32_t>(url_size));
        write(out, doc.title, title_size);
        write(out, doc.url, url_size);
    }
}

void write_inverted(FILE* out, uint32_t document_count, uint64_t fingerprint,
                    const Dictionary& dictionary, const IndexLayout& layout, uint32_t flags) {
    write(out, inverted_magic, 8);
    put32(out, 2);
    put32(out, flags);
    put32(out, document_count);
    put32(out, static_cast<uint32_t>(dictionary.term_count));
    put64(out, fingerprint);
    put64(out, layout.postings_offset);
    put64(out, layout.file_size);

    // Смещение списка измеряется от начала секции списков. Каждый docID занимает четыре байта.
    uint64_t list_offset = 0;
    for (size_t i = 0; i < dictionary.term_count; ++i) {
        const Term& term = *dictionary.terms[i];
        size_t word_size = strlen(term.word);
        put32(out, static_cast<uint32_t>(word_size));
        put32(out, term.docs.size);
        put64(out, list_offset);
        write(out, term.word, word_size);
        list_offset += 4ull * term.docs.size;
    }
    for (size_t i = 0; i < dictionary.term_count; ++i) {
        const DocumentIds& ids = dictionary.terms[i]->docs;
        write_postings(out, ids.data, ids.size);
    }
    if (tell(out) != layout.file_size) {
        fail("index output incomplete");
    }
}

int appmain(int argc, char** argv) {
    if (argc != 5 && argc != 6) {
        fail("usage: index manifest.tsv tokens.tsv direct.bin inverted.bin [flags: 0=raw, "
             "1=Russian stems, 3=Russian and English stems]");
    }
    if (strcmp(argv[3], argv[4]) == 0) {
        fail("direct and inverted indexes need separate files");
    }
    uint32_t flags = normalization_flags(argc == 6 ? argv[5] : getenv("IR_STEMMED"));
    double start = seconds();
    Documents documents;
    documents.init();
    read_manifest(argv[1], documents);
    Dictionary dictionary;
    dictionary.init();
    FILE* input = open(argv[2], "rb");
    setvbuf(input, nullptr, _IOFBF, 1 << 20);
    uint64_t token_count = read_tokens(input, documents.size, dictionary);
    fclose(input);
    sort_terms(dictionary.terms, dictionary.term_count);
    if (dictionary.term_count > UINT32_MAX) {
        fail("too many terms");
    }
    IndexLayout layout = measure_layout(dictionary);
    uint64_t fingerprint = documents.fingerprint();
    FILE* direct = open(argv[3], "wb");
    write_direct(direct, documents, fingerprint);
    uint64_t direct_size = tell(direct);
    if (fclose(direct) != 0) {
        fail("direct index output incomplete");
    }
    FILE* inverted = open(argv[4], "wb");
    write_inverted(inverted, documents.size, fingerprint, dictionary, layout, flags);
    if (fclose(inverted) != 0) {
        fail("inverted index output incomplete");
    }
    double mean_length = 0;
    if (dictionary.term_count) {
        mean_length = double(layout.term_characters) / dictionary.term_count;
    }
    fprintf(stderr,
            "{\"documents\":%u,\"terms\":%zu,\"tokens\":%llu,\"postings\":%llu,"
            "\"direct_bytes\":%llu,\"inverted_bytes\":%llu,\"mean_term_length\":%.8f,\"seconds_internal\":%.6f,"
            "\"stemmed\":%s,\"flags\":%u}\n",
            documents.size, dictionary.term_count, (unsigned long long)token_count,
            (unsigned long long)layout.posting_count, (unsigned long long)direct_size,
            (unsigned long long)layout.file_size,
            mean_length, seconds() - start, flags ? "true" : "false", flags);
    dictionary.release();
    documents.release();
    return 0;
}
} // namespace ir

// Точка входа — передача аргументов в appmain
#ifndef IR_UNIT_TEST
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
