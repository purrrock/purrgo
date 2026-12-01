#include "bench.h"

/* Тело цикла: только регистры, без обращений к данным. */
#define BENCH_LOOP_BODY                                  \
  "1:\n"                                                 \
  "adds r2, r2, #1\n"                                    \
  "eors r3, r3, r2\n"                                    \
  "lsls r4, r3, #1\n"                                    \
  "adds r5, r5, r4\n"                                    \
  "subs %0, %0, #1\n"                                    \
  "bne 1b\n"

void __attribute__((noinline)) bench_work_loop(uint32_t iters)
{
  __asm volatile(BENCH_LOOP_BODY : "+r"(iters) : : "r2", "r3", "r4", "r5", "cc");
}

/* Копируется стартовым кодом в SRAM1 вместе с .data. long_call: SRAM далеко от Flash. */
void __attribute__((noinline, long_call, section(".data.bench_ram"))) bench_work_ram(uint32_t iters)
{
  __asm volatile(BENCH_LOOP_BODY : "+r"(iters) : : "r2", "r3", "r4", "r5", "cc");
}

/* 8192 команд по 2 байта = 16 КБ линейного кода: больше ICACHE (8 КБ), каждый
 * проход идёт через Flash. */
__asm__(
  ".section .text.bench_stream,\"ax\",%progbits\n"
  ".syntax unified\n"
  ".thumb\n"
  ".balign 16\n"
  ".global bench_stream_once\n"
  ".type bench_stream_once, %function\n"
  ".thumb_func\n"
  "bench_stream_once:\n"
  ".rept 8192\n"
  "adds r2, r2, #1\n"
  ".endr\n"
  "bx lr\n"
  ".size bench_stream_once, .-bench_stream_once\n"
  ".text\n");
