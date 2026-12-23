// LR5. Как часто встречается каждый терм и как частота зависит от ранга.
//
// Начните с appmain и проследите один токен: Dictionary находит его запись,
// счётчик растёт на единицу, затем сортировка ставит самое частое слово на ранг 1.
// В режиме --plot функция plot::draw читает две такие таблицы и строит график SVG.
// Windows начинает с wmain, другие системы — с main. Обе функции ниже вызывают appmain.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cerrno>
#include <cmath>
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

// Создаёт отдельную копию строки вместе с завершающим нулём.
inline char* copy(const char* s) {
    size_t n = strlen(s) + 1;
    char* p = (char*)allocate_bytes(n);
    memcpy(p, s, n);
    return p;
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

// ── Частотный словарь. От токена к счётчику ──

// Вычисляет FNV-1a по байтам строки для выбора корзины словаря.
inline uint64_t word_hash(const char* word) {
    uint64_t value = 14695981039346656037ull;
    while (*word) {
        value ^= static_cast<unsigned char>(*word);
        ++word;
        value *= 1099511628211ull;
    }
    return value;
}

struct Term {
    char* word;
    uint64_t occurrences;
    Term* next;
};

// Хеш слова выбирает корзину. Если в неё попали два разных слова, сравниваем
// их полностью по цепочке next. Отдельный список terms понадобится при сортировке.
struct Dictionary {
    Term** buckets;
    size_t bucket_count;
    Term** terms;
    size_t term_count, list_capacity;

    // Создаёт пустую хеш-таблицу с 1024 корзинами.
    void init() {
        bucket_count = 1024;
        term_count = 0;
        list_capacity = 0;
        terms = nullptr;
        buckets = (Term**)calloc(bucket_count, sizeof(Term*));
        if (!buckets) {
            fail("out of memory");
        }
    }

    // Удваивает число корзин и перестраивает цепочки без копирования самих термов.
    void rehash() {
        size_t new_count = bucket_count * 2;
        Term** larger_table = (Term**)calloc(new_count, sizeof(Term*));
        if (!larger_table) {
            fail("out of memory");
        }
        for (size_t i = 0; i < term_count; i++) {
            Term* term = terms[i];
            size_t slot = word_hash(term->word) & (new_count - 1);
            term->next = larger_table[slot];
            larger_table[slot] = term;
        }
        free(buckets);
        buckets = larger_table;
        bucket_count = new_count;
    }

    // Находит терм или создаёт его; при заполнении 75% расширяет таблицу.
    Term* get(const char* word) {
        size_t slot = word_hash(word) & (bucket_count - 1);
        for (Term* term = buckets[slot]; term; term = term->next) {
            if (!strcmp(term->word, word)) {
                return term;
            }
        }
        if (term_count * 4 >= bucket_count * 3) {
            rehash();
            slot = word_hash(word) & (bucket_count - 1);
        }
        Term* term = (Term*)allocate_bytes(sizeof(Term));
        term->word = copy(word);
        term->occurrences = 0;
        term->next = buckets[slot];
        buckets[slot] = term;
        if (term_count == list_capacity) {
            list_capacity = list_capacity ? list_capacity * 2 : 1024;
            terms = (Term**)resize_buffer(terms, list_capacity * sizeof(Term*));
        }
        terms[term_count] = term;
        ++term_count;
        return term;
    }

    // Освобождает слова и служебные массивы словаря.
    void release() {
        for (size_t i = 0; i < term_count; i++) {
            free(terms[i]->word);
            free(terms[i]);
        }
        free(terms);
        free(buckets);
    }
};

// ── Ранги. Сортировка термов по убыванию частоты ──

typedef bool (*Less)(const Term*, const Term*);

// Каждая половина уже отсортирована. Переносим в буфер лучшее из двух первых
// слов, пока хотя бы одна половина не закончится. Оставшийся хвост уже упорядочен.
inline void sort(Term** terms, size_t count, Less comes_first) {
    if (count < 2) {
        return;
    }
    Term** merged = static_cast<Term**>(allocate_bytes(count * sizeof(Term*)));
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
            size_t output = begin;
            while (left < middle && right < end) {
                if (comes_first(terms[right], terms[left])) {
                    merged[output] = terms[right];
                    ++right;
                } else {
                    merged[output] = terms[left];
                    ++left;
                }
                ++output;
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

// ── Закон Ципфа. Чтение таблиц и построение графика ──

namespace plot {
struct Point {
    uint64_t rank;
    uint64_t frequency;
};

struct Curve {
    uint64_t terms = 0;
    uint64_t tokens = 0;
    double harmonic = 0; // 1 + 1/2 + ... + 1/terms
    Point* points = nullptr;
    size_t count = 0;
    size_t capacity = 0;

    // Храним все первые ранги, затем разрежаем точки по логарифмической оси.
    void append(uint64_t frequency) {
        if (count == capacity) {
            capacity = capacity ? capacity * 2 : 256;
            points = static_cast<Point*>(ir::resize_buffer(points, capacity * sizeof(Point)));
        }
        points[count++] = {terms, frequency};
    }

    // Прогноз C/r с суммой модельных частот, равной числу токенов.
    double zipf_frequency(uint64_t rank) const {
        return (tokens / harmonic) / rank;
    }

    ~Curve() {
        free(points);
    }
};

static uint64_t positive(const char* text) {
    if (!text || *text < '0' || *text > '9') {
        return 0;
    }
    errno = 0;
    char* end;
    const auto value = strtoull(text, &end, 10);
    return errno || *end ? 0 : value;
}

static void read_table(FILE* input, Curve& curve) {
    ir::TextBuffer row;
    row.init();
    if (!ir::read_line(input, row) || !row.size || strcmp(row.data, "rank\tterm\tfrequency")) {
        ir::fail("expected header: rank TAB term TAB frequency");
    }
    uint64_t last = UINT64_MAX;
    uint64_t next_sample = 1;
    while (ir::read_line(input, row)) {
        char* fields = row.data;
        const uint64_t rank = positive(ir::next_tsv_field(fields));
        const char* term = ir::next_tsv_field(fields);
        const uint64_t count = positive(ir::next_tsv_field(fields));
        ++curve.terms;
        if (fields || !term || !*term || rank != curve.terms || !count || count > last) {
            fprintf(stderr, "ERROR: неверный ранг, терм или частота в позиции %llu\n",
                    (unsigned long long)curve.terms);
            exit(2);
        }
        if (curve.tokens > UINT64_MAX - count) {
            ir::fail("frequency sum exceeds uint64");
        }
        curve.tokens += count;
        curve.harmonic += 1.0 / rank;
        // Суммируем все частоты, на рисунок переносим выборку рангов.
        // В начале соседние ранги визуально далеко друг от друга и нужны все точки.
        if (rank == next_sample) {
            curve.append(count);
            next_sample = rank + 1 + rank / 160;
        }
        last = count;
    }
    if (!curve.terms) {
        ir::fail("empty frequency table");
    }
    if (curve.points[curve.count - 1].rank != curve.terms) {
        curve.append(last);
    }
    row.release();
}

static void load(const char* path, Curve& curve) {
    FILE* input = ir::open_file(path, "rb");
    read_table(input, curve);
    fclose(input);
}

// Координаты в окне SVG вычисляются по десятичному логарифму.
struct Axes {
    int xmax, ymin, ymax;

    double x(double rank) const {
        return 100 + 780 * log10(rank) / xmax;
    }

    double y(double frequency) const {
        return 430 - 340 * (log10(frequency) - ymin) / (ymax - ymin);
    }
};

static void grid(FILE* svg, const Axes& axes) {
    for (int power = 0; power <= axes.xmax; ++power) {
        double x = axes.x(pow(10., power));
        fprintf(svg,
                "<path d='M%.2f 90V430'/><text x='%.2f' y='452' text-anchor='middle'>"
                "10<tspan dy='-5' font-size='10'>%d</tspan></text>\n",
                x, x, power);
    }
    for (int power = axes.ymin; power <= axes.ymax; ++power) {
        double y = axes.y(pow(10., power));
        fprintf(svg,
                "<path d='M100 %.2fH880'/><text x='90' y='%.2f' text-anchor='end'>"
                "10<tspan dy='-5' font-size='10'>%d</tspan></text>\n",
                y, y + 4, power);
    }
}

static void series(FILE* svg, const Axes& axes, const Curve& curve, const char* id,
                   const char* color) {
    fprintf(svg, "<polyline id='%s' stroke='%s' fill='none' stroke-width='2.3' points='", id,
            color);
    for (size_t i = 0; i < curve.count; ++i) {
        fprintf(svg, "%.2f,%.2f ", axes.x(curve.points[i].rank), axes.y(curve.points[i].frequency));
    }
    fputs("'/>\n", svg);
    if (curve.count == 1) {
        fprintf(svg, "<circle cx='%.2f' cy='%.2f' r='3' fill='%s'/>\n", axes.x(1),
                axes.y(curve.points[0].frequency), color);
    }
}

static void draw(const char* raw_path, const char* stem_path, const char* output) {
    Curve raw, stems;
    load(raw_path, raw);
    load(stem_path, stems);
    if (raw.tokens != stems.tokens) {
        ir::fail("raw and stem token totals differ");
    }
    // Для ранга r закон предсказывает частоту C / r. Подбираем C так, чтобы сумма
    // всех предсказанных частот равнялась N — числу вхождений в исходном корпусе:
    // C × (1 + 1/2 + ... + 1/V) = N, где V — число разных словоформ.
    const double constant = raw.zipf_frequency(1);
    const double peak = fmax(constant, fmax(raw.points[0].frequency, stems.points[0].frequency));
    // На обеих осях отрезки 1–10 и 10–100 имеют равную длину. Границы выбираем
    // по степеням десяти, охватывающим и экспериментальные значения, и модель.
    const double largest_rank = fmax(raw.terms, stems.terms);
    const double smallest_prediction = raw.zipf_frequency(raw.terms);
    Axes axes;
    axes.xmax = static_cast<int>(fmax(1., ceil(log10(largest_rank))));
    axes.ymin = static_cast<int>(fmin(0., floor(log10(smallest_prediction))));
    axes.ymax = static_cast<int>(fmax(1., ceil(log10(peak))));
    FILE* svg = ir::open_file(output, "wb");
    fputs(
        "<svg xmlns='http://www.w3.org/2000/svg' width='920' height='495' viewBox='0 0 920 495'>\n"
        "<title>Ранговое распределение частот корпуса</title>\n"
        "<style>text{font-family:Arial,sans-serif;fill:#202d38;font-size:15px}"
        ".grid path{stroke:#dbe1e6;stroke-width:1}</style>\n"
        "<rect width='920' height='495' fill='white'/>\n"
        "<text x='490' y='31' text-anchor='middle' style='font-size:22px'>"
        "Частота терма в зависимости от ранга</text>\n"
        "<path d='M137 61h26' stroke='#0072b2' stroke-width='3'/><text x='171' y='66'>До стемминга</text>\n"
        "<path d='M353 61h26' stroke='#d55e00' stroke-width='3'/><text x='387' y='66'>После стемминга</text>\n"
        "<path d='M618 61h30' stroke='#222' stroke-width='2' stroke-dasharray='6 4'/>"
        "<text x='656' y='66'>Закон Ципфа C/r</text>\n"
        "<g class='grid'>\n",
        svg);
    grid(svg, axes);
    fputs("</g>\n<path d='M100 90V430H880' fill='none' stroke='#34424e'/>\n", svg);
    series(svg, axes, raw, "raw", "#0072b2");
    series(svg, axes, stems, "stem", "#d55e00");
    fprintf(svg,
            "<path id='zipf' d='M%.2f %.2fL%.2f %.2f' fill='none' stroke='#222' "
            "stroke-width='2' stroke-dasharray='6 4'/>\n",
            axes.x(1), axes.y(constant), axes.x(raw.terms), axes.y(smallest_prediction));
    fputs("<text x='490' y='483' text-anchor='middle'>Ранг терма</text>\n"
          "<text transform='translate(28 260) rotate(-90)' text-anchor='middle'>"
          "Количество вхождений</text>\n</svg>\n",
          svg);
    if (ferror(svg) || fclose(svg)) {
        ir::fail("cannot write SVG");
    }
    printf("Токенов %llu, разных термов %llu, основ %llu, C = %.3f. График сохранён в %s\n",
           (unsigned long long)raw.tokens, (unsigned long long)raw.terms,
           (unsigned long long)stems.terms, constant, output);
}
} // namespace plot

// ── Запуск программы и вывод ранговой таблицы ──

// Ставит частые термы первыми; при равной частоте сравнивает слова для повторяемости.
bool frequency(const ir::Term* a, const ir::Term* b) {
    if (a->occurrences != b->occurrences) {
        return a->occurrences > b->occurrences;
    }
    return strcmp(a->word, b->word) < 0;
}

// Считает повторы во всём потоке и присваивает ранг по позиции в словаре.
static uint64_t count_and_rank(FILE* input, ir::Dictionary& dictionary) {
    using namespace ir;
    TextBuffer input_row;
    input_row.init();
    uint64_t tokens = 0;
    while (read_line(input, input_row)) {
        const char* word = token_field(input_row);
        Term* term = dictionary.get(word);
        ++term->occurrences;
        tokens++;
    }
    sort(dictionary.terms, dictionary.term_count, frequency);
    input_row.release();
    return tokens;
}

// Считает все вхождения термов из TSV и выводит ранги и частоты для графика Ципфа.
int ir::appmain(int argc, char** argv) {
    if (argc == 5 && !strcmp(argv[1], "--plot")) {
        plot::draw(argv[2], argv[3], argv[4]);
        return 0;
    }
    if (argc != 1) {
        fail(
            "usage: zipf < tokens.tsv > frequencies.tsv | zipf --plot raw.tsv stems.tsv figure.svg");
    }
    Dictionary dictionary;
    dictionary.init();
    double start = time_seconds();
    uint64_t tokens = count_and_rank(stdin, dictionary);
    puts("rank\tterm\tfrequency");
    for (size_t i = 0; i < dictionary.term_count; i++) {
        const Term* term = dictionary.terms[i];
        const size_t rank = i + 1;
        printf("%zu\t%s\t%llu\n", rank, term->word,
               static_cast<unsigned long long>(term->occurrences));
    }
    if (fflush(stdout) || ferror(stdout)) {
        fail("output write failed");
    }
    fprintf(stderr, "{\"tokens\":%llu,\"terms\":%zu,\"seconds_internal\":%.6f}\n",
            (unsigned long long)tokens, dictionary.term_count, time_seconds() - start);
    dictionary.release();
    return 0;
}
