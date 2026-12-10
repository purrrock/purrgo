/*
 * Хост-тест App/Src/drv/ubx.c (шаг 7.2b):
 *   gcc -Wall -Wextra -Werror -I App/Inc/drv tests/ubx_test.c App/Src/drv/ubx.c -o /tmp/ubx_test && /tmp/ubx_test
 */
#include "ubx.h"

#include <stdio.h>
#include <string.h>

static int g_fail;

#define CHECK(c)                                                  \
  do                                                              \
  {                                                               \
    if (!(c))                                                     \
    {                                                             \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);         \
      g_fail++;                                                   \
    }                                                             \
  } while (0)

/* Подать буфер разборщику как поток; возвращает последний результат кадра. */
static ubx_feed_t feed_all(ubx_parser_t *p, const uint8_t *d, size_t n)
{
  ubx_feed_t r = UBX_FEED_NEED_MORE;

  for (size_t i = 0; i < n; i++)
  {
    if (!ubx_parser_busy(p))
    {
      if (d[i] == UBX_SYNC1)
      {
        ubx_parser_begin(p);
      }
      continue;
    }
    r = ubx_parser_feed(p, d[i]);
  }
  return r;
}

int main(void)
{
  uint8_t buf[64];
  ubx_parser_t p;

  /* MON-VER poll: B5 62 0A 04 00 00 0E 34 (известный кадр из Interface Description). */
  size_t n = ubx_build_poll(buf, sizeof buf, UBX_CLS_MON, UBX_ID_MON_VER);
  const uint8_t ver_poll[] = {0xB5, 0x62, 0x0A, 0x04, 0x00, 0x00, 0x0E, 0x34};
  CHECK(n == sizeof ver_poll);
  CHECK(memcmp(buf, ver_poll, sizeof ver_poll) == 0);

  /* Слишком мало места. */
  CHECK(ubx_build_poll(buf, 7U, UBX_CLS_MON, UBX_ID_MON_VER) == 0U);

  /* VALSET NAV-PVT UART1 = 1 в RAM: длина данных 9, ключ LE. */
  n = ubx_build_valset_u1(buf, sizeof buf, UBX_LAYER_RAM, UBX_KEY_MSGOUT_NAV_PVT_UART1, 1U);
  CHECK(n == 17U);
  CHECK(buf[2] == 0x06 && buf[3] == 0x8A && buf[4] == 9 && buf[5] == 0);
  CHECK(buf[6] == 0 && buf[7] == 0x01 && buf[10] == 0x07 && buf[11] == 0x00 && buf[12] == 0x91 && buf[13] == 0x20 &&
        buf[14] == 0x01);

  /* Шаг 7.5: VALSET CFG-UART1OUTPROT-NMEA = 0 (L) в RAM: ключ 0x10740002, значение 0. */
  uint8_t nmea_off[32];

  n = ubx_build_valset_u1(nmea_off, sizeof nmea_off, UBX_LAYER_RAM, UBX_KEY_UART1OUTPROT_NMEA, 0U);
  CHECK(n == 17U);
  CHECK(nmea_off[10] == 0x02 && nmea_off[11] == 0x00 && nmea_off[12] == 0x74 && nmea_off[13] == 0x10 &&
        nmea_off[14] == 0x00);

  /* Разбор собственного кадра: мусор, затем кадр, затем второй кадр подряд. */
  uint8_t stream[128];
  size_t m = 0;
  stream[m++] = 0x00;
  stream[m++] = '$';
  memcpy(&stream[m], buf, n);
  m += n;
  memcpy(&stream[m], ver_poll, sizeof ver_poll);
  m += sizeof ver_poll;

  ubx_parser_reset(&p);
  size_t i = 0;
  int frames = 0;
  while (i < m)
  {
    if (!ubx_parser_busy(&p))
    {
      if (stream[i] == UBX_SYNC1)
      {
        ubx_parser_begin(&p);
      }
      i++;
      continue;
    }
    ubx_feed_t r = ubx_parser_feed(&p, stream[i++]);
    if (r == UBX_FEED_FRAME)
    {
      frames++;
      if (frames == 1)
      {
        CHECK(p.cls == 0x06 && p.id == 0x8A && p.len == 9U && p.payload[8] == 1U);
      }
      else
      {
        CHECK(p.cls == 0x0A && p.id == 0x04 && p.len == 0U);
      }
    }
  }
  CHECK(frames == 2);

  /* Неверная сумма. */
  uint8_t bad[32];
  memcpy(bad, buf, n);
  bad[n - 1U] ^= 0x55U;
  ubx_parser_reset(&p);
  CHECK(feed_all(&p, bad, n) == UBX_FEED_BAD);
  CHECK(!ubx_parser_busy(&p));

  /* B5 без 62: байт возвращается вызывающему. */
  ubx_parser_begin(&p);
  CHECK(ubx_parser_feed(&p, '$') == UBX_FEED_NOT_UBX);
  CHECK(!ubx_parser_busy(&p));

  /* Кадр длиннее буфера: сумма проверяется, данные не сохраняются, состояние не ломается. */
  static uint8_t big[UBX_PAYLOAD_MAX + 64U + UBX_FRAME_OVERHEAD];
  static uint8_t pl[UBX_PAYLOAD_MAX + 64U];
  for (size_t k = 0; k < sizeof pl; k++)
  {
    pl[k] = (uint8_t)(k * 7U);
  }
  const size_t bn = ubx_build(big, sizeof big, 0x01, 0x35, pl, (uint16_t)sizeof pl);
  CHECK(bn == sizeof big);
  ubx_parser_reset(&p);
  CHECK(feed_all(&p, big, bn) == UBX_FEED_FRAME);
  CHECK(p.oversize && p.len == sizeof pl);

  /* Кадр ровно по размеру буфера. */
  static uint8_t exact[UBX_PAYLOAD_MAX + UBX_FRAME_OVERHEAD];
  const size_t en = ubx_build(exact, sizeof exact, 0x0A, 0x04, pl, UBX_PAYLOAD_MAX);
  CHECK(en == sizeof exact);
  ubx_parser_reset(&p);
  CHECK(feed_all(&p, exact, en) == UBX_FEED_FRAME);
  CHECK(!p.oversize && memcmp(p.payload, pl, UBX_PAYLOAD_MAX) == 0);

  /* ACK-ACK: B5 62 05 01 02 00 06 8A 98 C1 (известный кадр). */
  const uint8_t ack[] = {0xB5, 0x62, 0x05, 0x01, 0x02, 0x00, 0x06, 0x8A, 0x98, 0xC1};
  ubx_parser_reset(&p);
  CHECK(feed_all(&p, ack, sizeof ack) == UBX_FEED_FRAME);
  CHECK(p.cls == UBX_CLS_ACK && p.id == UBX_ID_ACK_ACK && p.payload[0] == 0x06 && p.payload[1] == 0x8A);

  /* NAV-PVT (шаг 7.2c): поля по смещениям из Interface Description SPG 5.10. */
  uint8_t pvt[UBX_NAV_PVT_LEN];
  ubx_nav_pvt_t v;
  memset(pvt, 0, sizeof pvt);
  pvt[4] = 0xEA; pvt[5] = 0x07;                 /* year 2026 */
  pvt[6] = 12; pvt[7] = 7;                      /* 7 декабря */
  pvt[8] = 13; pvt[9] = 12; pvt[10] = 41;       /* 13:12:41 */
  pvt[11] = UBX_PVT_VALID_DATE | UBX_PVT_VALID_TIME | UBX_PVT_VALID_RESOLVED;
  pvt[20] = 3; pvt[21] = UBX_PVT_FLAG_FIXOK; pvt[23] = 10;
  pvt[40] = 0xD2; pvt[41] = 0x04;               /* hAcc 1234 мм */
  pvt[76] = 0x5A; pvt[77] = 0x00;               /* PDOP 0.90 */
  memset(&v, 0xFF, sizeof v);
  CHECK(ubx_parse_nav_pvt(pvt, sizeof pvt, &v));
  CHECK(v.year == 2026U && v.month == 12U && v.day == 7U && v.hour == 13U && v.min == 12U && v.sec == 41U);
  CHECK(v.valid == 0x07U && v.fix_type == 3U && v.flags == 1U && v.num_sv == 10U);
  CHECK(v.hacc_mm == 1234U && v.pdop == 90U);
  pvt[43] = 0x01;                               /* hAcc > 16 бит: 0x010004D2 */
  CHECK(ubx_parse_nav_pvt(pvt, sizeof pvt, &v) && v.hacc_mm == 0x010004D2UL);
  CHECK(!ubx_parse_nav_pvt(pvt, (uint16_t)(sizeof pvt - 1U), &v));
  CHECK(!ubx_parse_nav_pvt(NULL, sizeof pvt, &v));
  CHECK(!ubx_parse_nav_pvt(pvt, sizeof pvt, NULL));

  printf(g_fail == 0 ? "ubx_test: OK\n" : "ubx_test: %d FAILED\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
