#!/bin/sh
# Сборка и запуск host-тестов (ядро + фейковая ФС) с ASan/UBSan.
# Запускать из корня репозитория. Каждый tests/host/test_*.c - отдельный бинарник.
# Дополнительные исходники и флаги отдельных тестов повторяют tests/host/CMakeLists.txt.
# Альтернатива: cmake --preset linux-gcc-test && ctest --preset linux-gcc-test
#
# Ошибка сборки одного теста не прерывает прогон: тест помечается BUILD-FAIL,
# код возврата ненулевой. Тесты драйверов прошивки - purrgostm32/tests/run.sh.
CC=${CC:-gcc}
OUT=${OUT:-/tmp/purrgo_host_tests}
mkdir -p "$OUT"
rc=0

CFLAGS="-std=c11 -D_DEFAULT_SOURCE -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Wall -Wextra -Wno-unused-parameter -DTEST_DATA_DIR=\"tests/host/data\" \
    -Iinclude -Isrc/core -Itests/host"
COMMON="src/platform/pc/display_hal.c src/platform/pc/purrgo_logger.c \
    tests/host/fake_fs.c tests/host/fake_power.c"

# purrgo_version.h (версия, ревизия git, признак Debug) в CMake-сборке генерирует
# cmake/PurrgoVersionGen.cmake; boot_banner.c его включает. Здесь тот же шаблон
# cmake/version.h.in заполняется через sed, чтобы скрипту не нужен был cmake.
GEN="$OUT/generated"
mkdir -p "$GEN"
VER=$(sed -n 's/^set(PURRGO_VERSION "\([^"]*\)".*/\1/p' cmake/PurrgoVersion.cmake | head -n 1)
REV=$(git describe --always --dirty --abbrev=7 2>/dev/null || echo nogit)
sed -e "s|@PURRGO_VERSION@|${VER:-0.0.0}|" \
    -e "s|@PURRGO_GIT_REVISION@|$REV|" \
    -e "s|@PURRGO_BUILD_IS_DEBUG@|1|" \
    cmake/version.h.in > "$GEN/purrgo_version.h"
CFLAGS="$CFLAGS -I$GEN"

# Ядро собирается в статическую библиотеку, как purrgo_core в CMake: из неё берутся
# только нужные тесту объектные файлы (тесты сами задают purrgo_system_time_ms и т.п.).
# PURRGO_TRACK_DIAG=0 - как в tests/host/CMakeLists.txt: тесты логгера считают обычную
# (не диагностическую) запись трека, а значение по умолчанию в track_logger.c может быть
# временно переключено на 1 для полевого теста. test_track_diag включает track_logger.c
# в себя с PURRGO_TRACK_DIAG=1 и от этого флага не зависит.
rm -rf "$OUT/core" && mkdir -p "$OUT/core"
for f in $(ls src/core/*/*.c); do
    o="$OUT/core/$(echo "$f" | tr / _).o"
    if ! $CC $CFLAGS -DPURRGO_TRACK_DIAG=0 -c "$f" -o "$o"; then echo "BUILD-FAIL core: $f"; exit 1; fi
done
ar rcs "$OUT/libpurrgo_core.a" "$OUT"/core/*.o
CORE="$OUT/libpurrgo_core.a"

# build NAME OUTPUT EXTRA_FLAGS_AND_SOURCES... -> 0, если собралось
run_one() {
    name=$1; shift
    echo "== $name"
    if ! $CC $CFLAGS "$@" "$CORE" -o "$OUT/$name" -lm 2>"$OUT/$name.build.log"; then
        echo "BUILD-FAIL (см. $OUT/$name.build.log)"
        rc=1
        return
    fi
    "$OUT/$name" $RUN_ARGS 2>&1 | grep -E "^(FAIL|XPASS)|checks,|all passed|mismatches" || true
    "$OUT/$name" $RUN_ARGS >/dev/null 2>&1 || { echo "FAILED: $name"; rc=1; }
}

for t in tests/host/test_*.c; do
    name=$(basename "$t" .c)
    RUN_ARGS=""
    extra=""
    case $name in
        test_gfx_line_equiv)
            extra="tests/host/gfx_line_ref.c" ;;
        test_sd_spi)
            extra="purrgostm32/App/Src/drv/sd_spi.c -Ipurrgostm32/App/Inc/drv" ;;
    esac
    run_one "$name" $COMMON $extra "$t"
done

exit $rc
