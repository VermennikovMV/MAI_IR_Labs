// Хеш-словарь индекса LR7. Та же реализация проверяется модульными тестами LR17.
// Подключается после определения ir::DocumentIds и функций ir::fail, alloc, copy, resize.
#pragma once

namespace ir {

// Обратный индекс — хеш-таблица термов и списки номеров документов
// Вычисляет FNV-1a по байтам строки для выбора корзины словаря.
inline uint64_t term_hash(const char* word) {
    uint64_t hash_value = 14695981039346656037ull;
    while (*word) {
        hash_value ^= (unsigned char)*word++;
        hash_value *= 1099511628211ull;
    }
    return hash_value;
}

struct Term {
    char* word;
    DocumentIds docs;
    Term* next;
};

// Собственный словарь: в одной корзине может быть несколько слов. Массив terms нужен для сортировки.
struct Dictionary {
    Term** buckets;
    size_t bucket_count;
    Term** terms;
    size_t term_count, term_capacity;

    // Создаёт пустую хеш-таблицу с 1024 корзинами.
    void init() {
        bucket_count = 1024;
        term_count = term_capacity = 0;
        terms = nullptr;
        buckets = (Term**)calloc(bucket_count, sizeof(Term*));
        if (!buckets) {
            fail("out of memory");
        }
    }

    // Удваивает число корзин и перестраивает цепочки без копирования самих термов.
    void rehash() {
        size_t new_bucket_count = bucket_count * 2;
        Term** new_buckets = (Term**)calloc(new_bucket_count, sizeof(Term*));
        if (!new_buckets) {
            fail("out of memory");
        }
        for (size_t i = 0; i < term_count; i++) {
            Term* term = terms[i];
            size_t bucket_index = term_hash(term->word) & (new_bucket_count - 1);
            term->next = new_buckets[bucket_index];
            new_buckets[bucket_index] = term;
        }
        free(buckets);
        buckets = new_buckets;
        bucket_count = new_bucket_count;
    }

    // Находит терм или создаёт его; при заполнении 75% расширяет таблицу.
    Term* get(const char* word) {
        // Число корзин — степень двойки. Маска оставляет младшие биты хеша и даёт номер корзины.
        size_t bucket_index = term_hash(word) & (bucket_count - 1);
        // Даже при одинаковом хеше слова могут различаться, поэтому сравниваем строки.
        for (Term* term = buckets[bucket_index]; term; term = term->next) {
            if (!strcmp(term->word, word)) {
                return term;
            }
        }
        if (term_count * 4 >= bucket_count * 3) {
            rehash();
            bucket_index = term_hash(word) & (bucket_count - 1);
        }
        Term* term = (Term*)alloc(sizeof(Term));
        term->word = copy(word);
        term->docs.init();
        term->next = buckets[bucket_index];
        buckets[bucket_index] = term;
        if (term_count == term_capacity) {
            term_capacity = term_capacity ? term_capacity * 2 : 1024;
            terms = (Term**)resize(terms, term_capacity * sizeof(Term*));
        }
        terms[term_count] = term;
        ++term_count;
        return term;
    }

    // Освобождает слова, списки документов и служебные массивы словаря.
    void release() {
        for (size_t i = 0; i < term_count; i++) {
            free(terms[i]->word);
            terms[i]->docs.release();
            free(terms[i]);
        }
        free(terms);
        free(buckets);
    }
};

} // namespace ir
