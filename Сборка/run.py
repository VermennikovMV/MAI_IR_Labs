"""Сборка и ручной запуск лабораторных. Пример: Сборка/start.cmd 17 test."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


# Расположение исходников и данных на диске

ROOT = Path(__file__).resolve().parents[1]
LABS = (1, 2, 3, 4, 5, 7, 8, 11, 13, 17)
# В LR1 и LR2 основную программу запускает Python. В остальных её собирает g++.
PROGRAMS = {
    3: "tokenize",
    4: "stem",
    5: "zipf",
    7: "index",
    8: "search",
    11: "positions",
    13: "rank",
}
INDEX = ROOT / "LR7" / "Булевы индексы"
DIRECT = INDEX / "Прямой индекс.bin"
RAW = INDEX / "Обратный индекс — словоформы.bin"
STEM = INDEX / "Обратный индекс — основы.bin"
POSITIONS = ROOT / "LR11" / "До и после сжатия" / "vbyte.bin"
WEIGHTS = ROOT / "LR13" / "Веса" / "weights.bin"


# Сборка основной программы из program.cpp

def compiler():
    name = os.environ.get("IR_CXX") or "g++"
    path = shutil.which(name)
    if not path:
        raise ValueError("Установите MinGW-w64 GCC с C++17 и укажите g++.exe в IR_CXX или PATH.")
    return Path(path).resolve()


def build_program(number, folder, cxx):
    source = ROOT / f"LR{number}" / "program.cpp"
    executable = folder / (PROGRAMS[number] + ".exe")
    # -municode даёт wmain доступ к именам файлов с русскими буквами.
    command = [cxx, "-std=c++17", "-O2", "-static", "-municode", "-o", executable, source]
    subprocess.run(command, check=True)
    return executable


# Считаем покрытие только рабочих исходников, входящих в тестовую сборку.
def report_coverage(folder, cxx, sources):
    gcov = os.environ.get("IR_GCOV") or str(cxx.with_name("gcov.exe"))
    command = [gcov, "--json-format", "--branch-probabilities", "test.gcno"]
    subprocess.run(command, cwd=folder, stdout=subprocess.DEVNULL, check=True)
    report_file = next(folder.glob("*.gcov.json.gz"))
    with gzip.open(report_file, "rt", encoding="utf-8") as file:
        report = json.load(file)

    build_dir = Path(report.get("current_working_directory", folder))
    entries = {(build_dir / item["file"]).resolve(): item for item in report["files"]}
    total_hit = total_lines = total_taken = total_branches = 0
    for relative in sources:
        source = (ROOT / relative).resolve()
        if source not in entries:
            raise ValueError(f"В отчёте gcov отсутствует код {relative}")
        counts = {}
        branches = []
        for row in entries[source]["lines"]:
            number = row["line_number"]
            counts[number] = counts.get(number, 0) + row["count"]
            branches.extend(row.get("branches", []))
        hit = sum(count > 0 for count in counts.values())
        taken = sum(branch["count"] > 0 for branch in branches)
        print(f"gcov {relative}: строки {hit}/{len(counts)}; переходы {taken}/{len(branches)}")
        total_hit += hit
        total_lines += len(counts)
        total_taken += taken
        total_branches += len(branches)
    print(f"gcov итого: строки {total_hit}/{total_lines}; переходы {total_taken}/{total_branches}")


# Модульные тесты используют локальные исходники GoogleTest. LR17 также измеряет покрытие.
def unit_tests(number, folder, cxx, flags, measure):
    source = ROOT / "LR17/tests.cpp"
    print(source.relative_to(ROOT), flush=True)
    gtest = ROOT / "Сборка/vendor/googletest"
    compile_flags = [cxx, "-std=c++17", "-I", gtest / "include", "-I", gtest]
    coverage = ["--coverage"] if measure else []
    runtime = ["-lgcov"] if measure else []
    executable = folder / "test.exe"
    subprocess.run([*compile_flags, f"-DIR_TEST_LAB={number}", *coverage, "-c", source, "-o", "test.o"], check=True, cwd=folder)
    subprocess.run([
        *compile_flags, "-static", "test.o", gtest / "src/gtest-all.cc",
        gtest / "src/gtest_main.cc", *runtime, "-o", executable,
    ], check=True, cwd=folder)
    env = os.environ.copy()
    if measure:
        env.update(GCOV_PREFIX=".", GCOV_PREFIX_STRIP="99")
    subprocess.run([executable, *flags], check=True, cwd=folder, env=env)
    if measure and "--gtest_list_tests" not in flags:
        sources = [f"LR{8 if number == 17 else number}/program.cpp"]
        if number in (7, 17):
            sources.append("Сборка/dictionary.hpp")
        # Тесты парсера LR8 и LR17 работают с готовыми массивами. В них gcov
        # не создаёт записей для функций чтения и записи полей файла.
        if number in (7, 13):
            sources.append("Сборка/index_format.hpp")
        if number in (8, 13, 17):
            sources.append("Сборка/index_reader.hpp")
        report_coverage(folder, cxx, sources)


# Сквозные тесты запускаются с копиями данных во временной папке.
def cli_tests(number, folder, cxx):
    cases = Path("LR17/Сквозные") / f"LR{number}"
    files = [cases / "test.cpp", cases / "input.txt", Path("Сборка/test_support.hpp")]
    if number == 2:
        files.append(Path("Сборка/test_services.py"))
    for relative in files:
        dest = folder / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / relative, dest)

    lab = folder / f"LR{number}"
    lab.mkdir()
    if number in PROGRAMS:
        build_program(number, folder, cxx)
    else:
        shutil.copy2(ROOT / lab.name / "program.py", lab)
    shutil.copy2(ROOT / "Сборка/web.py", folder / "Сборка/web.py")
    executable = folder / "cli_test.exe"
    subprocess.run([cxx, "-std=c++17", "-O2", "-static", folder / cases / "test.cpp",
                    "-o", executable], check=True)
    work = folder / "work"
    work.mkdir()
    env = dict(os.environ, IR_PYTHON=sys.executable, IR_BUILD=str(folder), IR_WORK=str(work),
               PYTHONUTF8="1", PYTHONIOENCODING="utf-8", PYTHONDONTWRITEBYTECODE="1")
    subprocess.run([executable, folder / cases / "input.txt"], cwd=lab, env=env, check=True)


# Демонстрация индексации. Исходные данные берём из полного архива LR1.

def full_index(number, folder, cxx):
    if number not in (7, 11, 13):
        raise ValueError("Индексация предусмотрена в LR7, LR11 и LR13.")
    archive = ROOT / "LR1/Корпус/corpus.jsonl.gz"
    if not archive.is_file():
        raise ValueError(f"Для полной индексации нужен архив {archive}.")
    print(f"Полная индексация LR{number}. Источник: {archive}", flush=True)

    manifest = folder / "manifest.tsv"
    tokens = folder / "tokens.tsv"
    stems = folder / "stems.tsv"
    prepare = [sys.executable, "-B", "-X", "utf8", ROOT / "LR1/program.py", "prepare"]
    subprocess.run([*prepare, archive, folder], check=True)
    with manifest.open("rb") as rows:
        documents = sum(1 for _ in rows)
    print(f"В манифесте {documents:,} документов. Разбиваем все тексты на токены.".replace(",", " "), flush=True)
    tokenizer = build_program(3, folder, cxx)
    with tokens.open("wb") as target:
        subprocess.run([tokenizer, "--packed", folder / "corpus.pack"], stdout=target, check=True)
    if number in (7, 13):
        print("Приводим все токены к основам.", flush=True)
        stemmer = build_program(4, folder, cxx)
        with tokens.open("rb") as source, stems.open("wb") as target:
            subprocess.run([stemmer, "--ru-en"], stdin=source, stdout=target, check=True)

    print("Строим файлы выбранной ЛР.", flush=True)
    program = build_program(number, folder, cxx)
    if number == 7:
        reference_files = [DIRECT, RAW, STEM]
        for reference, stream, flags in [(RAW, tokens, "0"), (STEM, stems, "3")]:
            subprocess.run([program, manifest, stream, folder / DIRECT.name,
                            folder / reference.name, flags], check=True)
    elif number == 11:
        reference_files = [POSITIONS.with_name("plain.bin"), POSITIONS]
        for reference in reference_files:
            subprocess.run([program, "build", reference.stem, manifest, tokens, folder / reference.name], check=True)
        subprocess.run([program, "verify", folder / "plain.bin", folder / "vbyte.bin"], check=True)
    else:
        reference_files = [WEIGHTS]
        subprocess.run([program, "build", DIRECT, STEM, stems, folder / WEIGHTS.name], check=True)

    # При первом запуске сохраняем индексы, при повторном проверяем воспроизводимость.
    for reference in reference_files:
        built = folder / reference.name
        if not reference.exists():
            reference.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(built, reference)
            print(f"Создан {reference}", flush=True)
            continue
        with built.open("rb") as first, reference.open("rb") as second:
            actual = hashlib.file_digest(first, "sha256").hexdigest()
            expected = hashlib.file_digest(second, "sha256").hexdigest()
        if actual != expected:
            raise ValueError(f"Содержимое {reference.name} отличается от предыдущей сборки.")
        print(f"{reference.name}: {built.stat().st_size} байт, SHA-256 совпал с {reference}.", flush=True)

    if number == 7:
        subprocess.run([sys.executable, "-B", "-X", "utf8", ROOT / "LR7/текстовые_индексы.py",
                        "--source", folder], check=True)


# Поиск по готовому корпусу. Браузер и консоль обращаются к одной программе своей ЛР.

def search(number, mode, folder, cxx):
    if number not in (8, 11, 13):
        raise ValueError("Поисковый интерфейс есть в LR8, LR11 и LR13.")
    exe = build_program(number, folder, cxx)

    if mode == "web":
        options = {
            8: ["--exe", exe, "--direct-index", DIRECT, "--index", RAW, "--stem-index", STEM],
            11: ["--exe", exe, "--index", POSITIONS],
            13: ["--exe", exe, "--direct-index", DIRECT, "--index", STEM, "--weights", WEIGHTS],
        }
        args = [sys.executable, "-B", "-X", "utf8", ROOT / "Сборка/web.py", str(number)]
        args.extend(options[number])
        args.append("--open")
    else:
        options = {
            8: [DIRECT, STEM],
            11: ["search", POSITIONS],
            13: ["search", DIRECT, STEM, WEIGHTS],
        }
        args = [exe, *options[number], "--limit", "5", "--offset", "0"]
        if sys.stdin.isatty():
            example = "aircraft && engine" if number == 8 else "flight control"
            print(f"Введите запрос и нажмите Enter. Пример: {example}. Выход: Ctrl+Z и Enter.", flush=True)
    subprocess.run(args, check=True)


# Точка входа. Выбираем действие по номеру ЛР и режиму запуска.

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("lab", type=int, choices=LABS)
    parser.add_argument(
        "mode", choices=("test", "all", "unit", "cli-test", "cli", "web", "queue", "corpus", "build", "index")
    )
    parser.add_argument("output", nargs="?", type=Path, help="каталог для собранной программы (build)")
    parser.add_argument("--coverage", action="store_true", help="измерить покрытие модульных тестов C++")
    parser.add_argument("--gtest_list_tests", action="store_true")
    parser.add_argument("--gtest_filter", metavar="PATTERN")
    args = parser.parse_args()
    gtest_flags = ["--gtest_list_tests"] if args.gtest_list_tests else []
    if args.gtest_filter is not None:
        gtest_flags.append("--gtest_filter=" + args.gtest_filter)
    if args.mode == "test" and args.lab != 17:
        parser.error("Режим test запускает LR17. Для локальных модульных тестов укажите unit.")
    if args.mode in ("unit", "cli-test") and args.lab == 17:
        parser.error("Для LR17 укажите режим test")
    run_units = args.mode == "unit" or (args.lab, args.mode) == (17, "test")
    if (gtest_flags or args.coverage) and (not run_units or args.lab in (1, 2)):
        parser.error("Флаги GoogleTest доступны при запуске модульных тестов")

    if args.mode == "all":
        if args.lab != 17 or args.output is not None:
            parser.error("Общий модульный прогон запускается командой 17 all")
        for number in LABS:
            mode = "test" if number == 17 else "unit"
            print(f"LR{number}", flush=True)
            subprocess.run([sys.executable, "-B", __file__, str(number), mode], check=True)
        return

    if args.mode == "corpus":
        if args.lab != 2 or args.output is not None:
            parser.error("corpus используется в LR2")
        python = [sys.executable, "-B", "-X", "utf8"]
        subprocess.run([*python, ROOT / "LR2/program.py", "--cluster", "start"], check=True)
        subprocess.run([*python, ROOT / "Сборка/corpus_mongo.py", "show"], check=True)
        return

    if args.mode == "queue":
        if args.lab != 2 or args.output is not None:
            parser.error("queue используется в LR2")
        command = [sys.executable, "-B", "-X", "utf8", ROOT / "LR2/program.py", "--demo"]
        subprocess.run(command, check=True)
        return

    if args.mode == "unit" and args.lab in (1, 2):
        if args.output is not None:
            parser.error("unit не принимает каталог вывода")
        subprocess.run([sys.executable, "-B", "-X", "utf8", ROOT / "LR17/tests.py", str(args.lab)], check=True)
        return
    cxx = compiler()
    os.environ["PATH"] = str(cxx.parent) + os.pathsep + os.environ.get("PATH", "")
    if args.mode == "build":
        if args.lab not in PROGRAMS or args.output is None:
            parser.error("build требует номер работы с основной программой C++ и каталог вывода")
        args.output.mkdir(parents=True, exist_ok=True)
        print(build_program(args.lab, args.output.resolve(), cxx))
        return
    if args.output is not None:
        parser.error("каталог вывода используется только с build")

    with tempfile.TemporaryDirectory(prefix=f"ir{args.lab}_") as temp:
        if run_units:
            unit_tests(args.lab, Path(temp), cxx, gtest_flags, args.coverage or args.lab == 17)
        elif args.mode == "cli-test":
            cli_tests(args.lab, Path(temp), cxx)
        elif args.mode == "index":
            full_index(args.lab, Path(temp), cxx)
        else:
            search(args.lab, args.mode, Path(temp), cxx)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(130)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
