/*
 * Шаг 7.2b: сборка и разбор кадров UBX. См. ubx.h.
 */
#include "ubx.h"

#include <string.h>

enum
{
  ST_IDLE = 0,
  ST_SYNC2,
  ST_CLS,
  ST_ID,
  ST_LEN1,
  ST_LEN2,
  ST_PAYLOAD,
  ST_CKA,
  ST_CKB
};

static void ck_add(uint8_t *a, uint8_t *b, uint8_t v)
{
  *a = (uint8_t)(*a + v);
  *b = (uint8_t)(*b + *a);
}

size_t ubx_build(uint8_t *out, size_t cap, uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t len)
{
  const size_t total = (size_t)len + UBX_FRAME_OVERHEAD;
  uint8_t a = 0U;
  uint8_t b = 0U;

  if ((out == NULL) || (total > cap) || ((len != 0U) && (payload == NULL)))
  {
    return 0U;
  }
  out[0] = UBX_SYNC1;
  out[1] = UBX_SYNC2;
  out[2] = cls;
  out[3] = id;
  out[4] = (uint8_t)(len & 0xFFU);
  out[5] = (uint8_t)(len >> 8);
  if (len != 0U)
  {
    memcpy(&out[6], payload, len);
  }
  for (size_t i = 2U; i < (size_t)len + 6U; i++)
  {
    ck_add(&a, &b, out[i]);
  }
  out[(size_t)len + 6U] = a;
  out[(size_t)len + 7U] = b;
  return total;
}

size_t ubx_build_valset_u1(uint8_t *out, size_t cap, uint8_t layers, uint32_t key, uint8_t value)
{
  uint8_t pl[9];

  pl[0] = 0U;       /* version */
  pl[1] = layers;
  pl[2] = 0U;       /* reserved */
  pl[3] = 0U;
  pl[4] = (uint8_t)(key & 0xFFU);
  pl[5] = (uint8_t)((key >> 8) & 0xFFU);
  pl[6] = (uint8_t)((key >> 16) & 0xFFU);
  pl[7] = (uint8_t)((key >> 24) & 0xFFU);
  pl[8] = value;
  return ubx_build(out, cap, UBX_CLS_CFG, UBX_ID_CFG_VALSET, pl, (uint16_t)sizeof pl);
}

size_t ubx_build_poll(uint8_t *out, size_t cap, uint8_t cls, uint8_t id)
{
  return ubx_build(out, cap, cls, id, NULL, 0U);
}

void ubx_parser_reset(ubx_parser_t *p)
{
  p->state = ST_IDLE;
  p->idx = 0U;
  p->len = 0U;
  p->oversize = false;
}

bool ubx_parser_busy(const ubx_parser_t *p)
{
  return p->state != ST_IDLE;
}

void ubx_parser_begin(ubx_parser_t *p)
{
  ubx_parser_reset(p);
  p->state = ST_SYNC2;
}

ubx_feed_t ubx_parser_feed(ubx_parser_t *p, uint8_t b)
{
  switch (p->state)
  {
    case ST_SYNC2:
      if (b == UBX_SYNC2)
      {
        p->ck_a = 0U;
        p->ck_b = 0U;
        p->state = ST_CLS;
        return UBX_FEED_NEED_MORE;
      }
      ubx_parser_reset(p);
      return UBX_FEED_NOT_UBX;

    case ST_CLS:
      p->cls = b;
      ck_add(&p->ck_a, &p->ck_b, b);
      p->state = ST_ID;
      return UBX_FEED_NEED_MORE;

    case ST_ID:
      p->id = b;
      ck_add(&p->ck_a, &p->ck_b, b);
      p->state = ST_LEN1;
      return UBX_FEED_NEED_MORE;

    case ST_LEN1:
      p->len = b;
      ck_add(&p->ck_a, &p->ck_b, b);
      p->state = ST_LEN2;
      return UBX_FEED_NEED_MORE;

    case ST_LEN2:
      p->len = (uint16_t)(p->len | ((uint16_t)b << 8));
      ck_add(&p->ck_a, &p->ck_b, b);
      p->idx = 0U;
      p->oversize = (p->len > UBX_PAYLOAD_MAX);
      p->state = (p->len == 0U) ? ST_CKA : ST_PAYLOAD;
      return UBX_FEED_NEED_MORE;

    case ST_PAYLOAD:
      if (!p->oversize)
      {
        p->payload[p->idx] = b;
      }
      p->idx++;
      ck_add(&p->ck_a, &p->ck_b, b);
      if (p->idx >= p->len)
      {
        p->state = ST_CKA;
      }
      return UBX_FEED_NEED_MORE;

    case ST_CKA:
      if (b != p->ck_a)
      {
        ubx_parser_reset(p);
        return UBX_FEED_BAD;
      }
      p->state = ST_CKB;
      return UBX_FEED_NEED_MORE;

    case ST_CKB:
    {
      const bool ok = (b == p->ck_b);
      /* Данные кадра остаются в p до следующего ubx_parser_begin(). */
      p->state = ST_IDLE;
      return ok ? UBX_FEED_FRAME : UBX_FEED_BAD;
    }

    default:
      ubx_parser_reset(p);
      return UBX_FEED_NOT_UBX;
  }
}

/* ------------------------------ NAV-PVT (шаг 7.2c) ------------------------------ */

static uint16_t rd_u16(const uint8_t *p)
{
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool ubx_parse_nav_pvt(const uint8_t *payload, uint16_t len, ubx_nav_pvt_t *out)
{
  if ((payload == NULL) || (out == NULL) || (len != UBX_NAV_PVT_LEN))
  {
    return false;
  }
  out->year = rd_u16(&payload[4]);
  out->month = payload[6];
  out->day = payload[7];
  out->hour = payload[8];
  out->min = payload[9];
  out->sec = payload[10];
  out->valid = payload[11];
  out->fix_type = payload[20];
  out->flags = payload[21];
  out->num_sv = payload[23];
  out->hacc_mm = rd_u32(&payload[40]);
  out->pdop = rd_u16(&payload[76]);
  return true;
}
