// Общий загрузчик булевых индексов для LR8 и LR13.
#pragma once
#include "index_format.hpp"

namespace ir {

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

// Читает ровно n байт и отклоняет обрезанный файл индекса.
inline void read(FILE* f, void* p, size_t n) {
    if (fread(p, 1, n, f) != n) {
        fail("truncated index");
    }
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

inline void read_postings(FILE* f, uint32_t* ids, uint64_t n) {
    if (n > SIZE_MAX / sizeof(*ids)) {
        fail("postings exceed address space");
    }
    if (native_little_endian()) {
        while (n) {
            // Сохраняем совместимость с ограничениями CRT на размер единичного вызова.
            size_t count = n > (1u << 20) ? (1u << 20) : (size_t)n;
            read(f, ids, count * sizeof(*ids));
            ids += count;
            n -= count;
        }
    } else {
        for (uint64_t j = 0; j < n; j++) {
            ids[j] = get32(f);
        }
    }
}

inline uint64_t file_length(FILE* file) {
#ifdef _WIN32
    if (_fseeki64(file, 0, SEEK_END)) {
#else
    if (fseek(file, 0, SEEK_END)) {
#endif
        fail("seek failed");
    }
    uint64_t size = tell(file);
    seek(file, 0);
    return size;
}

// Обратный индекс — по слову находим начало списка номеров и его длину
struct DiskTerm {
    char* word;
    uint32_t document_frequency; // document frequency — число документов, где встретился терм.
    uint64_t offset;
};

struct Index {
    Documents docs;
    DiskTerm* term;
    uint32_t count, flags;
    uint32_t* postings;
    uint64_t postings_n;

    // Читает строку заданной длины, не выходя за границу секции и не допуская NUL внутри.
    char* read_string(FILE* file, uint32_t byte_length, uint64_t& remaining) {
        if (byte_length > 16 * 1024 * 1024 || byte_length > remaining) {
            fail("invalid index string length");
        }
        remaining -= byte_length;
        char* s = (char*)alloc((size_t)byte_length + 1);
        read(file, s, byte_length);
        s[byte_length] = 0;
        if (strlen(s) != byte_length) {
            fail("NUL in index string");
        }
        return s;
    }

    uint64_t load_documents(const char* path) {
        FILE* file = open_file(path, "rb");
        uint64_t size = file_length(file);
        char magic[8];
        read(file, magic, 8);
        if (memcmp(magic, direct_magic, 8) || get32(file) != 1) {
            fail("invalid direct index header");
        }
        uint32_t document_count = get32(file);
        uint64_t fingerprint = get64(file);
        uint64_t remaining = size - direct_header_size;
        docs.init();
        for (uint32_t i = 0; i < document_count; i++) {
            if (remaining < 12) {
                fail("invalid document record");
            }
            remaining -= 12;
            uint32_t id = get32(file);
            uint32_t title_length = get32(file);
            uint32_t url_length = get32(file);
            if (id != i + 1) {
                fail("document ids must be contiguous");
            }
            char* title = read_string(file, title_length, remaining);
            char* url = read_string(file, url_length, remaining);
            docs.add(title, url);
            free(title);
            free(url);
        }
        fclose(file);
        if (remaining || docs.fingerprint() != fingerprint) {
            fail("invalid document cards");
        }
        return fingerprint;
    }

    void load(const char* direct_path, const char* inverted_path) {
        uint64_t fingerprint = load_documents(direct_path);
        FILE* file = open_file(inverted_path, "rb");
        setvbuf(file, nullptr, _IOFBF, 1 << 20);
        uint64_t actual_file_size = file_length(file);
        char magic[8];
        read(file, magic, 8);
        if (memcmp(magic, inverted_magic, 8) || get32(file) != 2) {
            fail("invalid inverted index header");
        }
        flags = get32(file);
        uint32_t document_count = get32(file);
        count = get32(file);
        if (document_count != docs.size || get64(file) != fingerprint) {
            fail("direct and inverted indexes refer to different documents");
        }
        uint64_t postings_offset = get64(file);
        uint64_t file_size = get64(file);
        if ((flags != 0 && flags != 1 && flags != 3) || file_size != actual_file_size ||
            postings_offset < inverted_header_size || postings_offset > file_size ||
            (file_size - postings_offset) % 4) {
            fail("invalid inverted index header");
        }
        uint64_t remaining = postings_offset - inverted_header_size;
        if (count > remaining / 16) {
            fail("invalid dictionary size");
        }
        postings_n = (file_size - postings_offset) / 4;
        // Словарь хранит адрес каждого списка в байтах от начала секции postings.
        term = (DiskTerm*)alloc((size_t)count * sizeof(DiskTerm));
        uint64_t expected_list_offset = 0;
        for (uint32_t i = 0; i < count; i++) {
            if (remaining < 16) {
                fail("invalid term record");
            }
            remaining -= 16;
            uint32_t byte_length = get32(file);
            uint32_t df = get32(file);
            uint64_t list_offset = get64(file);
            char* word = read_string(file, byte_length, remaining);
            if (!byte_length || !df || df > document_count || list_offset != expected_list_offset ||
                list_offset > file_size - postings_offset ||
                (uint64_t)df * 4 > file_size - postings_offset - list_offset) {
                fail("invalid posting range");
            }
            if (i && strcmp(term[i - 1].word, word) >= 0) {
                fail("unsorted dictionary");
            }
            term[i] = {word, df, list_offset};
            expected_list_offset += (uint64_t)df * 4;
        }
        if (remaining || tell(file) != postings_offset ||
            expected_list_offset != file_size - postings_offset) {
            fail("bad dictionary boundary");
        }
        if (postings_n > SIZE_MAX / sizeof(uint32_t)) {
            fail("postings exceed address space");
        }
        postings = (uint32_t*)alloc((size_t)postings_n * sizeof(uint32_t));
        // Загружаем списки одним блоком. Затем проверяем возрастание docID внутри каждого списка.
        read_postings(file, postings, postings_n);
        fclose(file);
        for (uint32_t i = 0; i < count; i++) {
            DiskTerm& t = term[i];
            uint32_t previous_id = 0;
            for (uint32_t j = 0; j < t.document_frequency; j++) {
                uint32_t id = postings[t.offset / 4 + j];
                if (id <= previous_id || id > document_count) {
                    fail("invalid posting id");
                }
                previous_id = id;
            }
        }
    }

    // Ищет терм бинарным поиском в лексикографически отсортированном словаре.
    const DiskTerm* find(const char* word) const {
        uint32_t left = 0, right = count;
        while (left < right) {
            uint32_t middle = left + (right - left) / 2;
            int comparison = strcmp(term[middle].word, word);
            if (comparison < 0) {
                left = middle + 1;
            } else {
                right = middle;
            }
        }
        if (left < count && strcmp(term[left].word, word) == 0) {
            return &term[left];
        }
        return nullptr;
    }

    // Возвращает копию списка документов терма; неизвестному слову соответствует пустой список.
    DocumentIds lookup(const char* word) const {
        DocumentIds result;
        result.init();
        const DiskTerm* found = find(word);
        if (found) {
            for (uint32_t i = 0; i < found->document_frequency; i++) {
                result.push(postings[found->offset / 4 + i]);
            }
        }
        return result;
    }

    // Освобождает прямой индекс, строки словаря и все списки документов.
    void release() {
        docs.release();
        for (uint32_t i = 0; i < count; i++) {
            free(term[i].word);
        }
        free(term);
        free(postings);
    }
};
} // namespace ir
