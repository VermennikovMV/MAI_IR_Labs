// LR3. Токенизация текста UTF-8.
//
// Начните с appmain: она выбирает обычный текст, список документов (--manifest)
// или упакованный корпус (--packed). Все три пути ведут к tokenize.
// Например, из «МИГ‑29!» tokenize выделяет «миг-29». emit печатает этот токен
// и прибавляет шесть символов к статистике. В конце appmain вычисляет среднюю длину.
// Windows начинает с wmain, другие системы — с main. Обе функции ниже вызывают appmain.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <climits>
#include <cerrno>
#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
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

// Открывает файл по пути UTF-8; в Windows переводит путь в UTF-16.
inline FILE* open_file(const char* path, const char* mode) {
#ifdef _WIN32
    int wide_length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
    if (!wide_length) {
        fail("invalid UTF-8 path");
    }
    wchar_t* wide_path = (wchar_t*)allocate_bytes((size_t)wide_length * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide_path, wide_length);
    wchar_t wide_mode[16];
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, wide_mode, 16);
    FILE* file = _wfopen(wide_path, wide_mode);
    free(wide_path);
#else
    FILE* file = fopen(path, mode);
#endif
    if (!file) {
        fprintf(stderr, "Cannot open: %s\n", path);
        fail("file open failed");
    }
    return file;
}

// Читает одну строку без LF/CRLF; false означает конец файла без данных.
inline bool read_line(FILE* input, TextBuffer& buffer, uint64_t* byte_count = nullptr) {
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
    if (byte_count) {
        *byte_count += physical_bytes;
    }
    if (buffer.size && buffer.data[buffer.size - 1] == '\r') {
        buffer.data[--buffer.size] = 0;
    }
    return physical_bytes != 0;
}

// ── Символы UTF-8 и правила нормализации ──

// Одна буква может занимать несколько байтов. Начальный байт задаёт их количество,
// каждый следующий байт вида 10xxxxxx добавляет ещё шесть бит номера символа.
// Например, D0 81 даёт U+0401 («Ё»). При ошибке U+FFFD станет разделителем токенов.
inline uint32_t read_codepoint(const char*& cursor) {
    const unsigned char* next_byte = (const unsigned char*)cursor;
    uint32_t codepoint = *next_byte;
    ++next_byte;
    int continuation_count = 0;
    uint32_t lowest_value = 0;
    if (codepoint < 128) {
        cursor = (const char*)next_byte;
        return codepoint;
    }
    if (codepoint >= 0xc2 && codepoint <= 0xdf) {
        codepoint &= 31;
        continuation_count = 1;
        lowest_value = 128;
    } else if (codepoint >= 0xe0 && codepoint <= 0xef) {
        codepoint &= 15;
        continuation_count = 2;
        lowest_value = 2048;
    } else if (codepoint >= 0xf0 && codepoint <= 0xf4) {
        codepoint &= 7;
        continuation_count = 3;
        lowest_value = 65536;
    } else {
        ++cursor;
        return 0xfffd;
    }
    for (int i = 0; i < continuation_count; i++) {
        if (!*next_byte || (*next_byte & 0xc0) != 0x80) {
            ++cursor;
            return 0xfffd;
        }
        const uint32_t six_bits = *next_byte & 0x3f;
        codepoint = (codepoint << 6) | six_bits;
        ++next_byte;
    }
    cursor = (const char*)next_byte;
    if (codepoint < lowest_value || codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
        return 0xfffd;
    }
    return codepoint;
}

// Дописывает кодовую точку в строку в виде байтов UTF-8.
inline void append_codepoint(TextBuffer& token, uint32_t codepoint) {
    if (codepoint < 128) {
        token.append_byte((char)codepoint);
    } else if (codepoint < 2048) {
        token.append_byte((char)(0xc0 | (codepoint >> 6)));
        token.append_byte((char)(0x80 | (codepoint & 63)));
    } else if (codepoint < 65536) {
        token.append_byte((char)(0xe0 | (codepoint >> 12)));
        token.append_byte((char)(0x80 | ((codepoint >> 6) & 63)));
        token.append_byte((char)(0x80 | (codepoint & 63)));
    } else {
        token.append_byte((char)(0xf0 | (codepoint >> 18)));
        token.append_byte((char)(0x80 | ((codepoint >> 12) & 63)));
        token.append_byte((char)(0x80 | ((codepoint >> 6) & 63)));
        token.append_byte((char)(0x80 | (codepoint & 63)));
    }
}

// Понижает регистр русских и английских букв; обе формы ё заменяет на е.
inline uint32_t lowercase(uint32_t codepoint) {
    if (codepoint >= 'A' && codepoint <= 'Z') {
        return codepoint + 32;
    }
    if (codepoint >= U'А' && codepoint <= U'Я') {
        return codepoint + 32;
    }
    if (codepoint == U'Ё' || codepoint == U'ё') {
        return U'е';
    }
    return codepoint;
}

// Разрешает в токенах русские и английские строчные буквы и цифры.
inline bool is_token_character(uint32_t codepoint) {
    return (codepoint >= 'a' && codepoint <= 'z') || (codepoint >= '0' && codepoint <= '9') ||
           (codepoint >= U'а' && codepoint <= U'я');
}

// Распознаёт обычный, типографский и неразрывный дефисы.
inline bool is_hyphen(uint32_t codepoint) {
    return codepoint == '-' || codepoint == 0x2010 || codepoint == 0x2011;
}

// Считает кодовые точки UTF-8, а не байты строки.
inline uint64_t character_count(const char* text) {
    uint64_t count = 0;
    while (*text) {
        read_codepoint(text);
        ++count;
    }
    return count;
}

// ── От токенов документа к выходным строкам и статистике ──
struct TokenOutput {
    uint64_t token_count = 0;
    uint64_t character_count = 0;
    bool include_document_id = false;
    char document_prefix[16];
    size_t prefix_size = 0;

    // Один номер документа повторяется перед каждым токеном; формируем префикс один раз.
    void begin_document(uint32_t id) {
        prefix_size = snprintf(document_prefix, sizeof(document_prefix), "%u\t", id);
    }
};

void emit(const char* word, TokenOutput& output) {
    if (output.include_document_id) {
        fwrite(output.document_prefix, 1, output.prefix_size, stdout);
    }
    puts(word);
    ++output.token_count;
    output.character_count += character_count(word);
}

// Внутренний дефис сохраняет обозначения «Ту-154» и «F-16» целиком.
// Откладываем запись дефиса до следующей буквы: в «полёт!» и «полёт-» получается один токен.
inline bool next_token(const char*& text, TextBuffer& token) {
    token.clear();
    bool pending_hyphen = false;
    while (*text) {
        const uint32_t original = read_codepoint(text);
        const uint32_t codepoint = lowercase(original);
        if (is_token_character(codepoint)) {
            if (pending_hyphen) {
                token.append_byte('-');
                pending_hyphen = false;
            }
            append_codepoint(token, codepoint);
        } else if (is_hyphen(codepoint) && token.size && !pending_hyphen) {
            pending_hyphen = true;
        } else {
            if (token.size) {
                return true;
            }
            pending_hyphen = false;
        }
    }
    return token.size != 0;
}

inline void tokenize(const char* text, TokenOutput& output) {
    TextBuffer token;
    token.init();
    while (next_token(text, token)) {
        emit(token.data, output);
    }
    token.release();
}

// Отделяет следующее поле TSV на месте и сдвигает p к следующему полю.
inline char* next_tsv_field(char*& cursor) {
    if (!cursor) {
        return nullptr;
    }
    char* value = cursor;
    char* tab = strchr(cursor, '\t');
    if (tab) {
        *tab = 0;
        cursor = tab + 1;
    } else {
        cursor = nullptr;
    }
    return value;
}

// Читает десятичное число, проверяя наличие значения и диапазон uint32_t.
inline uint32_t parse_uint32(const char* s) {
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

// ── Чтение упакованного корпуса ──

// IRTEXT1: восемь байт сигнатуры, затем записи [uint32 LE, байты UTF-8].
struct PackedCorpus {
    FILE* input = nullptr;

    void open(const char* path) {
        input = ir::open_file(path, "rb");
        char magic[8];
        if (fread(magic, 1, 8, input) != 8 || memcmp(magic, "IRTEXT1\0", 8)) {
            ir::fail("invalid packed corpus header");
        }
    }

    // В манифесте @pack:8 означает: заголовок длины документа начинается на восьмом байте файла.
    void select(const char* manifest, const char* offset) {
        if (!input) {
            const char* name = manifest;
            for (const char* c = manifest; *c; ++c) {
                if (*c == '/' || *c == '\\') {
                    name = c + 1;
                }
            }
            ir::TextBuffer path;
            path.init();
            for (const char* c = manifest; c < name; ++c) {
                path.append_byte(*c);
            }
            for (const char* c = "corpus.pack"; *c; ++c) {
                path.append_byte(*c);
            }
            open(path.data);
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

    bool read(ir::TextBuffer& body) {
        unsigned char length_bytes[4];
        const size_t bytes_read = fread(length_bytes, 1, 4, input);
        if (bytes_read == 0 && feof(input)) {
            return false;
        }
        if (bytes_read != 4) {
            ir::fail("truncated document header");
        }
        const uint32_t body_length = (uint32_t)length_bytes[0] | ((uint32_t)length_bytes[1] << 8) |
                                     ((uint32_t)length_bytes[2] << 16) |
                                     ((uint32_t)length_bytes[3] << 24);
        if (body_length > 256u * 1024u * 1024u) {
            ir::fail("packed document exceeds 256 MiB");
        }
        body.reserve((size_t)body_length + 1);
        if (fread(body.data, 1, body_length, input) != body_length) {
            ir::fail("truncated document body");
        }
        if (memchr(body.data, 0, body_length)) {
            ir::fail("NUL in document body");
        }
        body.size = body_length;
        body.data[body_length] = 0;
        return true;
    }

    void close() {
        if (input) {
            fclose(input);
        }
    }
};

// ── Запуск программы и выбор источника документов ──

// Входной поток — один текст. Считаем исходные байты, включая концы строк.
static void read_text(FILE* input, ir::TokenOutput& output, uint64_t& bytes) {
    ir::TextBuffer row;
    row.init();
    while (ir::read_line(input, row, &bytes)) {
        if (row.size && memchr(row.data, 0, row.size)) {
            ir::fail("NUL in document body");
        }
        ir::tokenize(row.size ? row.data : "", output);
    }
    row.release();
}

// Обрабатывает stdin или документы manifest; токены пишет в stdout, измерения — в stderr.
int ir::appmain(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    double start = time_seconds();
    setvbuf(stdout, nullptr, _IOFBF, 1 << 20);
    TokenOutput output;
    TextBuffer input_row;
    input_row.init();
    uint64_t input_bytes = 0;
    uint32_t document_count = 0;
    if (argc == 3 && !strcmp(argv[1], "--manifest")) {
        output.include_document_id = true;
        FILE* manifest = open_file(argv[2], "rb");
        PackedCorpus packed;
        TextBuffer body;
        body.init();
        while (read_line(manifest, input_row)) {
            if (!input_row.size) {
                continue;
            }
            char* fields = input_row.data;
            char* id = next_tsv_field(fields);
            char* path = next_tsv_field(fields);
            if (!path) {
                fail("manifest requires id and path");
            }
            output.begin_document(parse_uint32(id));
            if (!strncmp(path, "@pack:", 6)) {
                packed.select(argv[2], path + 6);
                if (!packed.read(body)) {
                    fail("missing packed document");
                }
                tokenize(body.data, output);
                input_bytes += body.size;
                ++document_count;
                continue;
            }
            FILE* document_file = open_file(path, "rb");
            read_text(document_file, output, input_bytes);
            fclose(document_file);
            ++document_count;
        }
        packed.close();
        body.release();
        fclose(manifest);
    } else if ((argc == 3 || argc == 5) && !strcmp(argv[1], "--packed")) {
        // Один файл исключает сотни тысяч отдельных открытий. Длины даны в байтах UTF-8.
        if (argc == 5 && strcmp(argv[3], "--limit")) {
            fail("expected --limit");
        }
        const uint32_t limit = argc == 5 ? parse_uint32(argv[4]) : UINT32_MAX;
        PackedCorpus packed;
        packed.open(argv[2]);
        output.include_document_id = true;
        while (document_count < limit && packed.read(input_row)) {
            input_bytes += input_row.size;
            ++document_count;
            output.begin_document(document_count);
            tokenize(input_row.data, output);
        }
        packed.close();
    } else if (argc == 1) {
        read_text(stdin, output, input_bytes);
        document_count = input_bytes ? 1 : 0;
    } else {
        fail("usage: tokenize [--manifest manifest.tsv | --packed corpus.bin [--limit N]]");
    }
    if (fflush(stdout) || ferror(stdout)) {
        fail("output write failed");
    }
    double mean_length = 0;
    if (output.token_count > 0) {
        mean_length = static_cast<double>(output.character_count) / output.token_count;
    }
    fprintf(stderr,
            "{\"documents\":%u,\"tokens\":%llu,\"characters\":%llu,\"mean_length\":%."
            "8f,\"seconds_internal\":%.6f,\"scanned_bytes_approx\":%llu}\n",
            document_count, (unsigned long long)output.token_count,
            (unsigned long long)output.character_count, mean_length, time_seconds() - start,
            (unsigned long long)input_bytes);
    input_row.release();
    return 0;
}
