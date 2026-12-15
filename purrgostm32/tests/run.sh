#!/usr/bin/env bash
# Host-тесты purrgostm32 (шаг 9.1.20): сборка с ASan + UBSan и запуск. Из любого каталога:
#   purrgostm32/tests/run.sh
# Для fs_hal_test нужны dosfstools и mtools (образ FAT16 создаётся заново при каждом запуске).
set -euo pipefail

cd "$(dirname "$0")/.."
OUT="${TMPDIR:-/tmp}/purrgostm32_tests"
rm -rf "$OUT" && mkdir -p "$OUT"
export MTOOLS_SKIP_CHECK=1
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
CFLAGS="-std=gnu11 -Wall -Wextra -Werror $SAN"
mkfs_vfat="$(command -v mkfs.vfat || echo /usr/sbin/mkfs.vfat)"

echo "== key_logic_test"
gcc $CFLAGS -I ../include -I App/Inc/drv tests/key_logic_test.c App/Src/drv/key_logic.c -o "$OUT/key_logic_test"
"$OUT/key_logic_test"

echo "== gnss_link_test"
gcc $CFLAGS -I App/Inc/drv tests/gnss_link_test.c App/Src/drv/gnss_link.c -o "$OUT/gnss_link_test"
"$OUT/gnss_link_test"

echo "== gnss_session_test"
gcc $CFLAGS -I App/Inc/drv tests/gnss_session_test.c App/Src/drv/gnss_session.c -o "$OUT/gnss_session_test"
"$OUT/gnss_session_test"

echo "== fs_hal_test"
IMG="$OUT/fs_hal_test.img"
dd if=/dev/zero of="$IMG" bs=1M count=16 status=none
"$mkfs_vfat" -F 16 "$IMG" >/dev/null
printf 'LOG=1\r\nSD_LOG=0\r\nLAST_UTC=2026-12-10\r\n' > "$OUT/cfg"
cp "$OUT/cfg" "$OUT/readme.txt"
head -c 70000 /dev/urandom > "$OUT/a.mlp"
mmd -i "$IMG" ::/PURRGO ::/PURRGO/MAPS ::/PURRGO/MAPS/BY
mcopy -i "$IMG" "$OUT/cfg" ::/PURRGO/PURRGO.CFG
mcopy -i "$IMG" "$OUT/readme.txt" ::/PURRGO/MAPS/readme.txt
mcopy -i "$IMG" "$OUT/a.mlp" ::/PURRGO/MAPS/BY/a.mlp
gcc $CFLAGS -I ../include -I App/Inc/drv -I App/Inc/port -I Middlewares/FatFs \
    tests/fs_hal_test.c App/Src/port/fs_hal.c App/Src/port/fs_cache.c App/Src/port/logger.c App/Src/port/fattime.c \
    Middlewares/FatFs/ff.c Middlewares/FatFs/ffsystem.c Middlewares/FatFs/ffunicode.c \
    ../src/core/sys/config.c ../src/core/sys/utc_clock.c ../src/core/sys/purrgo_time.c ../src/core/sys/purrgo_format.c \
    -ffunction-sections -Wl,--gc-sections -o "$OUT/fs_hal_test"
"$OUT/fs_hal_test" "$IMG"

echo "purrgostm32 host tests: all passed"
