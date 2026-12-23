// Формат LR7. Поиск в LR8 и LR13 использует одни и те же карточки документов.
#pragma once

namespace ir {

constexpr char direct_magic[] = "IRDOCS1";
constexpr char inverted_magic[] = "IRBOOL2";
constexpr uint64_t direct_header_size = 24;
constexpr uint64_t inverted_header_size = 48;

struct Document {
    char* title;
    char* url;
};

// Прямой индекс: позиция в массиве соответствует docID минус один.
struct Documents {
    Document* data;
    uint32_t size, capacity;

    // Создаёт пустой массив документов.
    void init() {
        data = nullptr;
        size = 0;
        capacity = 0;
    }

    // Сохраняет собственные копии заголовка и URL следующего документа.
    void add(const char* title, const char* url) {
        if (size == capacity) {
            capacity = capacity ? capacity * 2 : 256;
            data = (Document*)resize(data, (size_t)capacity * sizeof(Document));
        }
        data[size] = {copy(title), copy(url)};
        ++size;
    }

    // FNV-1a по полям в порядке docID. Нулевой байт разделяет соседние строки.
    uint64_t fingerprint() const {
        uint64_t hash = 14695981039346656037ull;
        auto append = [&](const char* text) {
            do {
                hash ^= static_cast<unsigned char>(*text);
                hash *= 1099511628211ull;
            } while (*text++);
        };
        for (uint32_t i = 0; i < size; ++i) {
            append(data[i].title);
            append(data[i].url);
        }
        return hash;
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

// Записывает ровно n байт; неполная запись считается ошибкой.
inline void write(FILE* f, const void* p, size_t n) {
    if (fwrite(p, 1, n, f) != n) {
        fail("index write failed");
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

// На little-endian машине представление uint32_t совпадает с форматом файла.
// Один вызов на список экономит блокировки stdio при обработке миллионов docID.
inline bool native_little_endian() {
    const uint32_t one = 1;
    return *(const unsigned char*)&one == 1;
}

} // namespace ir
