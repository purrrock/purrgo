#include "purrgo/hw_health.h"

#include "purrgo/logger.h"

#include <string.h>

/*
 * Пороги по узлам. fault_n сообщений за fault_window_ms либо эпизод длиной episode_ms - узел DEAD.
 * Частоты сообщений определяют сами драйверы: SD при ошибке монтирования повторяет попытку раз в 10 с и
 * сообщает о каждой неудаче; E-Ink повторяет операцию через 2 с; GNSS сообщает один раз за эпизод
 * (монитор связи), поэтому для него решает длительность эпизода (приёмник перезапускается по EN в течение
 * этого времени).
 */
#ifndef PURRGO_HW_SD_FAULT_N
#define PURRGO_HW_SD_FAULT_N 4U
#endif
#ifndef PURRGO_HW_SD_FAULT_WINDOW_MS
#define PURRGO_HW_SD_FAULT_WINDOW_MS 120000UL
#endif
#ifndef PURRGO_HW_SD_EPISODE_MS
#define PURRGO_HW_SD_EPISODE_MS 60000UL
#endif
#ifndef PURRGO_HW_SD_PROBE_MS
#define PURRGO_HW_SD_PROBE_MS 30000UL
#endif

#ifndef PURRGO_HW_GNSS_FAULT_N
#define PURRGO_HW_GNSS_FAULT_N 3U
#endif
#ifndef PURRGO_HW_GNSS_FAULT_WINDOW_MS
#define PURRGO_HW_GNSS_FAULT_WINDOW_MS 180000UL
#endif
#ifndef PURRGO_HW_GNSS_EPISODE_MS
#define PURRGO_HW_GNSS_EPISODE_MS 120000UL
#endif
#ifndef PURRGO_HW_GNSS_PROBE_MS
#define PURRGO_HW_GNSS_PROBE_MS 60000UL
#endif

#ifndef PURRGO_HW_DISPLAY_FAULT_N
#define PURRGO_HW_DISPLAY_FAULT_N 4U
#endif
#ifndef PURRGO_HW_DISPLAY_FAULT_WINDOW_MS
#define PURRGO_HW_DISPLAY_FAULT_WINDOW_MS 120000UL
#endif
#ifndef PURRGO_HW_DISPLAY_EPISODE_MS
#define PURRGO_HW_DISPLAY_EPISODE_MS 90000UL
#endif

#define RING 8U   /* больше любого fault_n */

typedef struct {
    uint8_t  fault_n;
    uint32_t fault_window_ms;
    uint32_t episode_ms;
    uint32_t probe_ms;       /* 0 - узел не восстанавливается */
} node_policy_t;

static const node_policy_t k_policy[PURRGO_HEALTH_NODES] = {
    [PURRGO_HWF_SD]      = { PURRGO_HW_SD_FAULT_N,      PURRGO_HW_SD_FAULT_WINDOW_MS,      PURRGO_HW_SD_EPISODE_MS,      PURRGO_HW_SD_PROBE_MS },
    [PURRGO_HWF_GNSS]    = { PURRGO_HW_GNSS_FAULT_N,    PURRGO_HW_GNSS_FAULT_WINDOW_MS,    PURRGO_HW_GNSS_EPISODE_MS,    PURRGO_HW_GNSS_PROBE_MS },
    [PURRGO_HWF_DISPLAY] = { PURRGO_HW_DISPLAY_FAULT_N, PURRGO_HW_DISPLAY_FAULT_WINDOW_MS, PURRGO_HW_DISPLAY_EPISODE_MS, 0U },
};

typedef struct {
    purrgo_health_t state;
    uint32_t last_fc;             /* счётчик сбоев на прошлом вызове */
    uint32_t events[RING];        /* времена последних сообщений о сбое */
    uint8_t  n_events;
    bool     episode_seen;        /* эпизод идёт, episode_since - его начало (с точностью до такта) */
    uint32_t episode_since;
    uint32_t next_probe;
    uint32_t probe_deadline;
    uint32_t probe_fc, probe_oc;
} node_t;

static node_t s_node[PURRGO_HEALTH_NODES];

static bool reached(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static void forget_events(node_t* n)
{
    n->n_events = 0U;
    n->episode_seen = false;
}

void purrgo_hw_health_reset(uint32_t now_ms)
{
    (void)now_ms;
    memset(s_node, 0, sizeof s_node);
    for (unsigned i = 0U; i < PURRGO_HEALTH_NODES; i++) {
        s_node[i].state = PURRGO_HEALTH_OK;
        s_node[i].last_fc = purrgo_hw_fault_count((purrgo_hw_t)i);
    }
}

static void add_events(node_t* n, uint32_t now, uint32_t count)
{
    if (count > RING) {
        count = RING;
    }
    for (uint32_t k = 0U; k < count; k++) {
        if (n->n_events == RING) {
            memmove(&n->events[0], &n->events[1], (RING - 1U) * sizeof n->events[0]);
            n->n_events--;
        }
        n->events[n->n_events++] = now;
    }
}

static unsigned recent_events(const node_t* n, uint32_t now, uint32_t window_ms)
{
    unsigned c = 0U;

    for (uint8_t k = 0U; k < n->n_events; k++) {
        if ((uint32_t)(now - n->events[k]) <= window_ms) {
            c++;
        }
    }
    return c;
}

static void to_dead(node_t* n, uint32_t now, const node_policy_t* p)
{
    n->state = PURRGO_HEALTH_DEAD;
    forget_events(n);
    n->next_probe = now + (uint32_t)PURRGO_HW_RECOVER_PERIOD_MS;
    (void)p;
}

void purrgo_hw_health_service(uint32_t now_ms, bool supply_blocked, purrgo_hw_health_events_t* ev)
{
    purrgo_hw_health_events_t local;

    memset(&local, 0, sizeof local);

    for (unsigned i = 0U; i < PURRGO_HEALTH_NODES; i++) {
        const purrgo_hw_t hw = (purrgo_hw_t)i;
        const node_policy_t* p = &k_policy[i];
        node_t* n = &s_node[i];
        const uint32_t fc = purrgo_hw_fault_count(hw);
        const uint32_t oc = purrgo_hw_ok_count(hw);
        const uint8_t bit = (uint8_t)(1U << i);

        switch (n->state) {
        case PURRGO_HEALTH_OK:
            if (supply_blocked) {
                /* Просадка питания: сбои этого времени отказом узла не считаются. */
                n->last_fc = fc;
                forget_events(n);
                break;
            }
            {
                const int32_t d = (int32_t)(fc - n->last_fc);   /* d < 0: счётчики сбросили (тесты) */

                if (d > 0) {
                    add_events(n, now_ms, (uint32_t)d);
                }
                n->last_fc = fc;
            }

            if (purrgo_hw_fault_active(hw)) {
                if (!n->episode_seen) {
                    n->episode_seen = true;
                    n->episode_since = now_ms;
                }
            } else {
                n->episode_seen = false;
            }

            if (recent_events(n, now_ms, p->fault_window_ms) >= p->fault_n ||
                (n->episode_seen && (uint32_t)(now_ms - n->episode_since) >= p->episode_ms)) {
                PURRGO_LOGE("HW DEAD [%s]: too many faults, node disabled\r\n", purrgo_hw_name(hw));
                to_dead(n, now_ms, p);
                local.died |= bit;
            }
            break;

        case PURRGO_HEALTH_DEAD:
            n->last_fc = fc;   /* сообщения от отключённого узла (хвост прерывания) не копим */
            if (p->probe_ms != 0U && !supply_blocked && reached(now_ms, n->next_probe)) {
                n->state = PURRGO_HEALTH_PROBING;
                n->probe_deadline = now_ms + (uint32_t)p->probe_ms;
                n->probe_fc = fc;
                n->probe_oc = oc;
                local.probe_started |= bit;
                PURRGO_LOGI("HW PROBE [%s]: trying to bring the node back\r\n", purrgo_hw_name(hw));
            }
            break;

        case PURRGO_HEALTH_PROBING:
            if (fc == n->probe_fc && oc != n->probe_oc) {
                n->state = PURRGO_HEALTH_OK;   /* узел сообщил, что исправен, и ни одного сбоя */
                n->last_fc = fc;
                forget_events(n);
                local.recovered |= bit;
                PURRGO_LOGI("HW PROBE [%s]: node is back\r\n", purrgo_hw_name(hw));
            } else if (fc != n->probe_fc || reached(now_ms, n->probe_deadline)) {
                PURRGO_LOGW("HW PROBE [%s]: failed, next try in %lu s\r\n", purrgo_hw_name(hw),
                            (unsigned long)(PURRGO_HW_RECOVER_PERIOD_MS / 1000UL));
                to_dead(n, now_ms, p);
                n->last_fc = fc;
                local.probe_failed |= bit;
            }
            break;
        }
    }

    if (ev != NULL) {
        *ev = local;
    }
}

purrgo_health_t purrgo_hw_health_state(purrgo_hw_t hw)
{
    return ((unsigned)hw < PURRGO_HEALTH_NODES) ? s_node[hw].state : PURRGO_HEALTH_OK;
}

bool purrgo_hw_dead(purrgo_hw_t hw)
{
    return purrgo_hw_health_state(hw) == PURRGO_HEALTH_DEAD;
}

uint8_t purrgo_hw_dead_mask(void)
{
    uint8_t m = 0U;

    for (unsigned i = 0U; i < PURRGO_HEALTH_NODES; i++) {
        if (s_node[i].state == PURRGO_HEALTH_DEAD) {
            m |= (uint8_t)(1U << i);
        }
    }
    return m;
}

bool purrgo_hw_mode_available(purrgo_hw_mode_t mode)
{
    const bool sd = !purrgo_hw_dead(PURRGO_HWF_SD);
    const bool gnss = !purrgo_hw_dead(PURRGO_HWF_GNSS);
    const bool disp = !purrgo_hw_dead(PURRGO_HWF_DISPLAY);

    switch (mode) {
    case PURRGO_MODE_TRACKER:  return gnss && sd;
    case PURRGO_MODE_NAV:      return gnss && disp;
    case PURRGO_MODE_MAP_BOOK: return sd && disp;
    default:                   return false;
    }
}

bool purrgo_hw_any_mode_available(void)
{
    for (unsigned m = 0U; m < (unsigned)PURRGO_MODE_COUNT; m++) {
        if (purrgo_hw_mode_available((purrgo_hw_mode_t)m)) {
            return true;
        }
    }
    return false;
}
