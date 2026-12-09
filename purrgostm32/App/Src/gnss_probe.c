/*
 * Шаг 4.4: приём NMEA и определение типа старта GNSS. См. gnss_probe.h.
 */
#include "gnss_probe.h"
#include "log.h"

#include "lpdma.h"
#include "main.h"
#include "usart.h"
#if PURRGO_STAGE7_GNSS_TX
#include "ubx.h"
#endif

#include <stdlib.h>
#include <string.h>

#define PROBE_RING_SIZE   512U   /* степень двойки */
#define PROBE_LINE_MAX    96U
#define PROBE_FIELDS_MAX  16U

static purrgo_gnss_probe_t s_res;
static uint32_t s_t0_ms;
static volatile bool s_running;

/* Кольцо: производитель - прерывание приёма, потребитель - основной цикл. */
static uint8_t s_ring[PROBE_RING_SIZE];
static volatile uint32_t s_head;
static volatile uint32_t s_tail;
static uint8_t s_rx_byte;

#if PURRGO_STAGE7_GNSS_TX
static ubx_parser_t s_ubx;
static uint8_t s_tx_step;        /* сколько шагов передачи выполнено */
static uint32_t s_tx_due_ms;     /* срок следующей отправки, мс от t0 */
static bool s_psm_req;           /* запрошен переход в PSMCT в этом окне */
static uint8_t s_psm_step;       /* сколько ключей PSM отправлено */
static uint32_t s_psm_due_ms;    /* срок следующей отправки, мс от t0 (0 - при ближайшем poll) */
#if PURRGO_STAGE7_GNSS_BBR
static bool s_bbr_known;         /* конфигурация записана в BBR модуля (живёт между окнами) */
static bool s_bbr_check;         /* в этом окне ждём подтверждения BBR вместо отправки */
static bool s_bbr_force;         /* BBR не подтвердился: отправка без ожидания первой строки NMEA */
#define PROBE_CFG_LAYERS (UBX_LAYER_RAM | UBX_LAYER_BBR)
#else
#define PROBE_CFG_LAYERS UBX_LAYER_RAM
#endif
#endif

/* Сборка строки. */
static char s_line[PROBE_LINE_MAX];
static uint32_t s_line_len;
static bool s_in_line;

/* ------------------------------ приём ------------------------------------ */

#if !PURRGO_STAGE7_GNSS_TX
/* PA2 (TX): CubeMX настраивает обе линии, а передатчик не нужен. Hi-Z, чтобы не драйвить вход модуля. */
static void tx_line_hiz(void)
{
  GPIO_InitTypeDef g = {0};

  g.Pin = GPIO_PIN_2;
  g.Mode = GPIO_MODE_ANALOG;
  g.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &g);
}
#endif


#if PURRGO_STAGE7_GNSS_DMA
/*
 * Приём по DMA (шаг 7.2), по образцу старого gnss_io.c: LPDMA1 (домен SmartRun) видит только SRAM4, поэтому буфер и узел
 * linked-list лежат в .sram4 (STM32U585xx_PURRGO.ld). MX_LPDMA1_Init() инициализирует канал в режиме LINKEDLIST_NORMAL, а
 * замкнутая очередь допустима только в LINKEDLIST_CIRCULAR, поэтому канал инициализируется заново. Положение DMA в
 * буфере - по остатку блока (CBR1.BNDT).
 */
#define DMA_BUF_SIZE 2048U

static uint8_t s_dma_buf[DMA_BUF_SIZE] __attribute__((section(".sram4"), aligned(4)));
static DMA_NodeTypeDef s_dma_node __attribute__((section(".sram4"), aligned(32)));
static DMA_QListTypeDef s_dma_queue;
static uint16_t s_dma_tail;
static volatile uint16_t s_dma_last_head;   /* положение DMA, достоверное и после остановки по ошибке */
static volatile bool s_dma_err;             /* приём остановлен ошибкой UART: вычитать остаток и запустить заново */

static bool dma_setup(void)
{
  DMA_NodeConfTypeDef node_cfg;
  HAL_StatusTypeDef ret = HAL_OK;

  __HAL_RCC_SRAM4_CLK_ENABLE();   /* из SRAM4 читает и в SRAM4 пишет LPDMA1 */

  memset(&node_cfg, 0, sizeof node_cfg);
  memset(&s_dma_node, 0, sizeof s_dma_node);
  memset(&s_dma_queue, 0, sizeof s_dma_queue);

  node_cfg.NodeType = DMA_LPDMA_LINEAR_NODE;
  node_cfg.Init.Request = LPDMA1_REQUEST_LPUART1_RX;
  node_cfg.Init.BlkHWRequest = DMA_BREQ_SINGLE_BURST;
  node_cfg.Init.Direction = DMA_PERIPH_TO_MEMORY;
  node_cfg.Init.SrcInc = DMA_SINC_FIXED;
  node_cfg.Init.DestInc = DMA_DINC_INCREMENTED;
  node_cfg.Init.SrcDataWidth = DMA_SRC_DATAWIDTH_BYTE;
  node_cfg.Init.DestDataWidth = DMA_DEST_DATAWIDTH_BYTE;
  node_cfg.Init.TransferEventMode = DMA_TCEM_BLOCK_TRANSFER;
  node_cfg.Init.Mode = DMA_NORMAL;
  node_cfg.TriggerConfig.TriggerPolarity = DMA_TRIG_POLARITY_MASKED;
  node_cfg.DataHandlingConfig.DataExchange = DMA_EXCHANGE_NONE;
  node_cfg.DataHandlingConfig.DataAlignment = DMA_DATA_RIGHTALIGN_ZEROPADDED;

  ret |= HAL_DMAEx_List_BuildNode(&node_cfg, &s_dma_node);
  ret |= HAL_DMAEx_List_InsertNode_Tail(&s_dma_queue, &s_dma_node);
  ret |= HAL_DMAEx_List_SetCircularMode(&s_dma_queue);

  handle_LPDMA1_Channel0.InitLinkedList.LinkedListMode = DMA_LINKEDLIST_CIRCULAR;
  ret |= HAL_DMAEx_List_Init(&handle_LPDMA1_Channel0);
  ret |= HAL_DMA_ConfigChannelAttributes(&handle_LPDMA1_Channel0, DMA_CHANNEL_NPRIV);
  ret |= HAL_DMAEx_List_LinkQ(&handle_LPDMA1_Channel0, &s_dma_queue);

  __HAL_LINKDMA(&hlpuart1, hdmarx, handle_LPDMA1_Channel0);
  return ret == HAL_OK;
}

static bool dma_start_rx(void)
{
  s_dma_tail = 0U;
  s_dma_last_head = 0U;
  s_dma_err = false;
  return HAL_UART_Receive_DMA(&hlpuart1, s_dma_buf, DMA_BUF_SIZE) == HAL_OK;
}

/* Индекс следующего байта, который запишет DMA (как purrgo_gnss_ring_head_from_ndtr() старого проекта). */
static uint16_t dma_head(void)
{
  if (s_dma_err)
  {
    return s_dma_last_head;   /* HAL обнулил счётчик при остановке: берём последнее достоверное положение */
  }
  uint32_t ndtr = __HAL_DMA_GET_COUNTER(hlpuart1.hdmarx);
  if ((ndtr == 0U) || (ndtr > DMA_BUF_SIZE))
  {
    ndtr = DMA_BUF_SIZE;
  }
  const uint16_t head = (uint16_t)((DMA_BUF_SIZE - ndtr) & (DMA_BUF_SIZE - 1U));
  if (s_dma_err)   /* ошибка могла прийти между проверкой и чтением счётчика */
  {
    return s_dma_last_head;
  }
  s_dma_last_head = head;
  return head;
}

static void parse_char(char c);

/* Забрать из DMA-буфера всё накопленное и отдать разбору; после ошибки приём запускается заново. */
static void dma_drain(void)
{
  const uint16_t head = dma_head();

  while (s_dma_tail != head)
  {
    if (s_res.bytes == 0U)
    {
      s_res.t_byte_ms = HAL_GetTick() - s_t0_ms;
    }
    s_res.bytes++;
    parse_char((char)s_dma_buf[s_dma_tail]);
    s_dma_tail = (uint16_t)((s_dma_tail + 1U) & (DMA_BUF_SIZE - 1U));
  }

  if (s_dma_err && s_running)
  {
    (void)dma_start_rx();   /* буфер пишется с начала, tail и head обнулены */
  }
}
#endif /* PURRGO_STAGE7_GNSS_DMA */

#if PURRGO_STAGE7_GNSS_DMA
/* Приём по DMA: байты забирает dma_drain(), здесь только счётчики (запас для пробуждения из Stop 2). */
void HAL_UART_RxHalfCpltCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == LPUART1)
  {
    s_res.dma_ht++;
  }
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == LPUART1)
  {
    s_res.dma_tc++;
  }
}
#else
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance != LPUART1)
  {
    return;
  }

  if (s_res.bytes == 0U)
  {
    s_res.t_byte_ms = HAL_GetTick() - s_t0_ms;
  }
  s_res.bytes++;

  const uint32_t next = (s_head + 1U) & (PROBE_RING_SIZE - 1U);
  if (next == s_tail)
  {
    s_res.ring_lost++;
  }
  else
  {
    s_ring[s_head] = s_rx_byte;
    s_head = next;
  }
  if (s_running)
  {
    (void)HAL_UART_Receive_IT(&hlpuart1, &s_rx_byte, 1U);
  }
}
#endif

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance != LPUART1)
  {
    return;
  }
  s_res.rx_errors++;
#if PURRGO_STAGE7_GNSS_DMA
  /* HAL при ошибке приёма по DMA останавливает DMA: основной цикл вычитает остаток и запустит приём заново. */
  (void)HAL_UART_AbortReceive(huart);
  s_dma_err = true;
  return;
#endif
  /* Неблокирующая ошибка приём не прерывает; если прервала - запустить снова. */
  if (s_running && (hlpuart1.RxState == HAL_UART_STATE_READY))
  {
    (void)HAL_UART_Receive_IT(&hlpuart1, &s_rx_byte, 1U);
  }
}

#if PURRGO_STAGE7_GNSS_STOP
/*
 * Шаг 7.3: LPUART1 на время окна переводится на kernel clock HSI16 и в автономный режим. MX_LPUART1_UART_Init() (CubeMX)
 * выбирает PCLK3, который в Stop 2 не тактируется. HAL считает BRR от частоты выбранного источника и при выключенном
 * HSI16 (HSION = 0) не знает его частоты, поэтому BRR пишется напрямую, при UE = 0.
 * HAL_UART_Init() сбрасывает UESM: HAL_UARTEx_EnableStopMode() вызывается после него.
 */
#define PROBE_HSI16_HZ 16000000ULL

static void stop_mode_setup(void)
{
  __HAL_UART_DISABLE(&hlpuart1);
  __HAL_RCC_LPUART1_CONFIG(RCC_LPUART1CLKSOURCE_HSI);
  hlpuart1.Instance->BRR = (uint32_t)((256ULL * PROBE_HSI16_HZ + (hlpuart1.Init.BaudRate / 2U)) / hlpuart1.Init.BaudRate);
  __HAL_UART_ENABLE(&hlpuart1);
  if (HAL_UARTEx_EnableStopMode(&hlpuart1) != HAL_OK)
  {
    purrgo_log("GNSS: LPUART1 Stop mode config failed");
  }
  SET_BIT(RCC->SRDAMR, RCC_SRDAMR_LPUART1AMEN | RCC_SRDAMR_LPDMA1AMEN | RCC_SRDAMR_SRAM4AMEN);
#if PURRGO_STAGE7_HSI_KERNEL_ON
  SET_BIT(RCC->CR, RCC_CR_HSIKERON);
#endif
}

static void stop_mode_teardown(void)
{
  CLEAR_BIT(RCC->SRDAMR, RCC_SRDAMR_LPUART1AMEN | RCC_SRDAMR_LPDMA1AMEN | RCC_SRDAMR_SRAM4AMEN);
#if PURRGO_STAGE7_HSI_KERNEL_ON
  CLEAR_BIT(RCC->CR, RCC_CR_HSIKERON);
#endif
  __HAL_RCC_LPUART1_CONFIG(RCC_LPUART1CLKSOURCE_PCLK3);   /* правило 7: вне окна HSI16 в мультиплексоре быть не должно */
}

static bool s_gate_ok;        /* последний ответ stop_ready() */
static uint16_t s_gate_head;
static uint32_t s_gate_t_ms;

bool purrgo_gnss_probe_stop_ready(uint32_t now_ms)
{
  s_gate_ok = false;
  if (!s_running || s_dma_err)
  {
    return false;
  }
#if PURRGO_STAGE7_STOP_RXNE
  /* Вариант как в старом проекте: Stop 2 только после тишины на входе. */
  const uint16_t head = dma_head();

  if (head != s_dma_tail)
  {
    return false;   /* необработанные байты: сначала poll() */
  }
  if (head != s_gate_head)
  {
    s_gate_head = head;
    s_gate_t_ms = now_ms;
    return false;   /* поток идёт: ждём тишины */
  }
  if ((uint32_t)(now_ms - s_gate_t_ms) < PURRGO_STAGE7_STOP_QUIET_MS)
  {
    return false;
  }
#else
  (void)now_ms;
#endif
  s_gate_ok = true;
  return true;
}

bool purrgo_gnss_probe_stop_arm(void)
{
  /* Под PRIMASK проверяется только состояние приёма. Байты, пришедшие после poll(), лежат в буфере LPDMA1 (SRAM4) и
   * не мешают сну: их заберёт ближайшее пробуждение (будильник, при STOP_RXNE - ещё и RXNE). Шаг 7.3b: прежняя проверка
   * head == tail уводила в Sleep 172 из 412 засыпаний, хотя поток не прерывается. */
  if (!s_gate_ok || !s_running || s_dma_err)
  {
    s_res.sleep_entries++;
    return false;
  }
#if PURRGO_STAGE7_STOP_RXNE
  __HAL_UART_ENABLE_IT(&hlpuart1, UART_IT_RXNE);
#endif
  s_res.stop_entries++;
  return true;
}

void purrgo_gnss_probe_stop_disarm(void)
{
#if PURRGO_STAGE7_STOP_RXNE
  __HAL_UART_DISABLE_IT(&hlpuart1, UART_IT_RXNE);
#endif
}
#endif /* PURRGO_STAGE7_GNSS_STOP */

void purrgo_gnss_probe_start(uint32_t t0_ms)
{
  memset(&s_res, 0, sizeof s_res);
  s_res.t_byte_ms = PURRGO_PROBE_NEVER;
  s_res.t_nmea_ms = PURRGO_PROBE_NEVER;
  s_res.t_date_ms = PURRGO_PROBE_NEVER;
  s_res.t_fix_ms = PURRGO_PROBE_NEVER;
  s_t0_ms = t0_ms;
  s_head = 0U;
  s_tail = 0U;
  s_line_len = 0U;
  s_in_line = false;
#if PURRGO_STAGE7_GNSS_TX
  ubx_parser_reset(&s_ubx);
  s_tx_step = 0U;
  s_tx_due_ms = 0U;
  s_psm_req = false;
  s_psm_step = 0U;
  s_psm_due_ms = 0U;
  s_res.t_psm_ms = PURRGO_PROBE_NEVER;
  s_res.t_pvt_ms = PURRGO_PROBE_NEVER;
  s_res.t_pvt_time_ms = PURRGO_PROBE_NEVER;
  s_res.t_pvt_fix_ms = PURRGO_PROBE_NEVER;
  s_res.t_pvt_3d_ms = PURRGO_PROBE_NEVER;
  s_res.hacc_first_mm = 0xFFFFFFFFU;
  for (uint32_t i = 0U; i < PURRGO_PROBE_TX_STEPS; i++)
  {
    s_res.t_tx_ms[i] = PURRGO_PROBE_NEVER;
  }
  s_res.t_msgset_ms = PURRGO_PROBE_NEVER;
#if PURRGO_STAGE7_GNSS_BBR
  s_bbr_check = s_bbr_known;
  /* Окно с отправкой: модуль мог уже быть в UBX-режиме из BBR (тогда NMEA нет вообще и ждать его первой строки нельзя) -
   * MON-VER уходит по таймеру, а не по первой строке NMEA. */
  s_bbr_force = !s_bbr_known;
  s_tx_due_ms = s_bbr_known ? 0U : (PURRGO_STAGE7_TX_FIRST_MS + 500U);
  s_res.cfg_mode = s_bbr_known ? PURRGO_CFG_KEPT : PURRGO_CFG_SENT;   /* KEPT уточняется в tx_poll */
#endif
  s_res.t_nmea_last_ms = PURRGO_PROBE_NEVER;
#endif

#if PURRGO_STAGE7_GNSS_DMA
  MX_LPDMA1_Init();   /* тактирование LPDMA1, прерывание, канал (LINKEDLIST_NORMAL) */
  MX_LPUART1_UART_Init();
#if PURRGO_STAGE7_GNSS_STOP
  stop_mode_setup();
  s_gate_ok = false;
  s_gate_head = 0U;
  s_gate_t_ms = HAL_GetTick();
#endif
#if !PURRGO_STAGE7_GNSS_TX
  tx_line_hiz();
#endif
  s_running = true;
  if (!dma_setup() || !dma_start_rx())
  {
    s_running = false;
    purrgo_log("GNSS: RX DMA start failed");
  }
#else
  MX_LPUART1_UART_Init();
  tx_line_hiz();
  s_running = true;
  (void)HAL_UART_Receive_IT(&hlpuart1, &s_rx_byte, 1U);
#endif
}

void purrgo_gnss_probe_stop(void)
{
#if PURRGO_STAGE7_GNSS_BBR
  /* Конфигурация считается лежащей в BBR, если все кадры ушли и модуль не ответил NAK. */
  if (s_running && !s_bbr_check && (s_tx_step >= PURRGO_PROBE_TX_STEPS) && (s_res.nak == 0U) &&
      (s_res.ack >= (PURRGO_PROBE_TX_STEPS - 1U)) && (s_res.cfg_mode != PURRGO_CFG_KEPT))
  {
    s_bbr_known = true;
  }
#endif
#if PURRGO_STAGE7_GNSS_DMA
  if (s_running)
  {
    dma_drain();   /* успеть забрать байты, пришедшие после последнего poll */
  }
  s_running = false;
  (void)HAL_UART_Abort(&hlpuart1);
  (void)HAL_UART_DeInit(&hlpuart1);   /* MspDeInit: тактирование отключено, PA2 и PA3 в analog */
  hlpuart1.hdmarx = NULL;
  (void)HAL_DMA_DeInit(&handle_LPDMA1_Channel0);
  HAL_NVIC_DisableIRQ(LPDMA1_Channel0_IRQn);
  __HAL_RCC_LPDMA1_CLK_DISABLE();
#if PURRGO_STAGE7_GNSS_STOP
  stop_mode_teardown();
#endif
#else
  s_running = false;
  (void)HAL_UART_Abort(&hlpuart1);
  (void)HAL_UART_DeInit(&hlpuart1);   /* MspDeInit: тактирование отключено, PA2 и PA3 в analog */
#endif
}

#if PURRGO_STAGE7_GNSS_TX
/* ------------------------------ UBX и передача --------------------------- */

/* Копия строки из данных кадра без выхода за границы (поле фиксированной длины, может быть без нуля). */
static void copy_field(char *dst, size_t dst_size, const uint8_t *src, size_t src_len)
{
  size_t n = 0U;

  while ((n < src_len) && (n < (dst_size - 1U)) && (src[n] != 0U))
  {
    dst[n] = ((src[n] >= 0x20U) && (src[n] < 0x7FU)) ? (char)src[n] : '?';
    n++;
  }
  dst[n] = '\0';
}

static void handle_ubx(const ubx_parser_t *u, uint32_t now_rel)
{
  if (u->oversize)
  {
    return;
  }
  if ((u->cls == UBX_CLS_ACK) && ((u->id == UBX_ID_ACK_ACK) || (u->id == UBX_ID_ACK_NAK)) && (u->len == 2U))
  {
    if (u->id == UBX_ID_ACK_ACK)
    {
      s_res.ack++;
    }
    else
    {
      s_res.nak++;
    }
    s_res.last_ack_nak = (u->id == UBX_ID_ACK_NAK);
    s_res.last_ack_cls = u->payload[0];
    s_res.last_ack_id = u->payload[1];
  }
  else if ((u->cls == UBX_CLS_NAV) && (u->id == UBX_ID_NAV_PVT) && (u->len == 92U))
  {
    if (s_res.pvt == 0U)
    {
      s_res.t_pvt_ms = now_rel;
    }
    s_res.pvt++;
    s_res.pvt_fix = u->payload[20];
    s_res.pvt_flags = u->payload[21];
    s_res.pvt_sv = u->payload[23];

    ubx_nav_pvt_t pvt;
    if (ubx_parse_nav_pvt(u->payload, u->len, &pvt))
    {
      const uint8_t date_time = UBX_PVT_VALID_DATE | UBX_PVT_VALID_TIME;
      const bool fix_ok = ((pvt.flags & UBX_PVT_FLAG_FIXOK) != 0U);

      if (((pvt.valid & date_time) == date_time) && (s_res.t_pvt_time_ms == PURRGO_PROBE_NEVER))
      {
        s_res.t_pvt_time_ms = now_rel;
      }
      if (fix_ok && (pvt.fix_type >= 2U) && (s_res.t_pvt_fix_ms == PURRGO_PROBE_NEVER))
      {
        s_res.t_pvt_fix_ms = now_rel;
      }
      if (fix_ok && (pvt.fix_type >= 3U) && (s_res.t_pvt_3d_ms == PURRGO_PROBE_NEVER))
      {
        s_res.t_pvt_3d_ms = now_rel;
        s_res.hacc_first_mm = pvt.hacc_mm;
      }
#if PURRGO_STAGE7_GNSS_MSGSET
      /* NMEA выключается: окно и итог (fix+hold, HOT/COLD, спутники, дата) живут по NAV-PVT. */
      if (fix_ok && (pvt.fix_type >= 2U) && (s_res.t_fix_ms == PURRGO_PROBE_NEVER))
      {
        s_res.t_fix_ms = now_rel;
      }
      s_res.sats = pvt.num_sv;
      if ((s_res.date[0] == '\0') && ((pvt.valid & UBX_PVT_VALID_DATE) != 0U))
      {
        s_res.date[0] = (char)('0' + (pvt.day / 10U));
        s_res.date[1] = (char)('0' + (pvt.day % 10U));
        s_res.date[2] = (char)('0' + (pvt.month / 10U));
        s_res.date[3] = (char)('0' + (pvt.month % 10U));
        s_res.date[4] = (char)('0' + ((pvt.year % 100U) / 10U));
        s_res.date[5] = (char)('0' + (pvt.year % 10U));
        s_res.date[6] = '\0';
      }
#endif
      s_res.psm_cnt[(pvt.flags >> 2) & 7U]++;
      s_res.hacc_last_mm = pvt.hacc_mm;
      s_res.pdop_last = pvt.pdop;
      s_res.pvt_valid = pvt.valid;
    }
  }
  else if ((u->cls == UBX_CLS_MON) && (u->id == UBX_ID_MON_VER) && (u->len >= 40U))
  {
    copy_field(s_res.ver_sw, sizeof s_res.ver_sw, u->payload, 30U);
    const uint32_t n_ext = (uint32_t)(u->len - 40U) / 30U;
    for (uint32_t i = 0U; (i < n_ext) && (i < (sizeof s_res.ver_ext / sizeof s_res.ver_ext[0])); i++)
    {
      copy_field(s_res.ver_ext[i], sizeof s_res.ver_ext[i], &u->payload[40U + (30U * i)], 30U);
    }
  }
}

/* Отправка кадра модулю. PA2 уже AF (MX_LPUART1_UART_Init), передача блокирующая: 38400 бод, около 0,26 мс на байт. */
static bool tx_frame(const uint8_t *f, size_t n)
{
  return (n != 0U) && (HAL_UART_Transmit(&hlpuart1, (uint8_t *)f, (uint16_t)n, 100U) == HAL_OK);
}

/* Расписание передачи (из purrgo_gnss_probe_poll): MON-VER, VALSET NAV-PVT, (7.5) NMEA off и NAV-SAT. */
/* Кадры VALSET по порядку (индекс в таблице + 1 = номер шага, шаг 0 - опрос MON-VER). */
typedef struct
{
  uint32_t key;
  uint8_t  value;
  uint8_t  layers;
} probe_cfg_item_t;

static const probe_cfg_item_t k_cfg[PURRGO_PROBE_TX_STEPS - 1U] = {
  { UBX_KEY_MSGOUT_NAV_PVT_UART1, 1U, PROBE_CFG_LAYERS },
#if PURRGO_STAGE7_GNSS_MSGSET
  { UBX_KEY_UART1OUTPROT_NMEA, 0U, PROBE_CFG_LAYERS },
#if PURRGO_STAGE7_MSGSET_SAT
  { UBX_KEY_MSGOUT_NAV_SAT_UART1, 1U, PROBE_CFG_LAYERS },
#endif
#endif
#if PURRGO_STAGE7_GNSS_PSM
  { UBX_KEY_SIGNAL_SBAS_ENA, 0U, PROBE_CFG_LAYERS },
  { UBX_KEY_SIGNAL_BDS_B1C_ENA, 0U, PROBE_CFG_LAYERS },
  { UBX_KEY_PM_DONOTENTEROFF, 1U, UBX_LAYER_RAM },
  { UBX_KEY_PM_OPERATEMODE, UBX_PM_MODE_PSMCT, UBX_LAYER_RAM },
#endif
};

/* Шаг 7.8b: ключи PSM, отправляемые в уже идущем окне (только слой RAM, см. purrgo_gnss_probe_enter_psm). */
#define PROBE_PSM_STEPS 4U
static const probe_cfg_item_t k_psm_cfg[PROBE_PSM_STEPS] = {
  { UBX_KEY_SIGNAL_SBAS_ENA, 0U, UBX_LAYER_RAM },
  { UBX_KEY_SIGNAL_BDS_B1C_ENA, 0U, UBX_LAYER_RAM },
  { UBX_KEY_PM_DONOTENTEROFF, 1U, UBX_LAYER_RAM },
  { UBX_KEY_PM_OPERATEMODE, UBX_PM_MODE_PSMCT, UBX_LAYER_RAM },
};

void purrgo_gnss_probe_enter_psm(void)
{
  if (s_running && !s_psm_req)
  {
    s_psm_req = true;
    s_psm_step = 0U;
    s_psm_due_ms = 0U;
  }
}

static void psm_tx_poll(uint32_t now_rel)
{
  uint8_t f[UBX_FRAME_OVERHEAD + 9U];

  if (!s_psm_req || (s_psm_step >= PROBE_PSM_STEPS))
  {
    return;
  }
  /* Сначала обычная отправка окна (MON-VER, NAV-PVT, NMEA off): окно KEPT с неё начинается с готового расписания. */
#if PURRGO_STAGE7_GNSS_BBR
  if (s_bbr_check || (s_tx_step < PURRGO_PROBE_TX_STEPS))
#else
  if (s_tx_step < PURRGO_PROBE_TX_STEPS)
#endif
  {
    return;
  }
  if ((int32_t)(now_rel - s_psm_due_ms) < 0)
  {
    return;
  }
  const probe_cfg_item_t *it = &k_psm_cfg[s_psm_step];
  const size_t n = ubx_build_valset_u1(f, sizeof f, it->layers, it->key, it->value);

  if (s_res.t_psm_ms == PURRGO_PROBE_NEVER)
  {
    s_res.t_psm_ms = now_rel;
  }
  if (tx_frame(f, n))
  {
    s_res.psm_tx_sent++;
  }
  else
  {
    s_res.psm_tx_fail++;
  }
  s_psm_step++;
  s_psm_due_ms = now_rel + PURRGO_STAGE7_MSGSET_GAP_MS;
}

static void tx_poll(uint32_t now_rel)
{
  uint8_t f[UBX_FRAME_OVERHEAD + 9U];
  size_t n;

#if PURRGO_STAGE7_GNSS_BBR
  if (s_bbr_check)
  {
    /* Окно с ожиданием BBR: только смотрим, что приходит. */
    if (s_res.sentences != 0U)
    {
      /* пошёл NMEA: BBR потерян */
    }
    else if (s_res.pvt != 0U)
    {
      s_res.cfg_mode = PURRGO_CFG_KEPT;   /* UBX без NMEA с первых байт: постоянная часть конфигурации цела */
      s_bbr_check = false;
      s_tx_step = PURRGO_PROBE_TX_VOLATILE_FIRST;   /* без PSM это конец расписания: ничего не отправляется */
      s_tx_due_ms = now_rel;
      return;
    }
    else if (now_rel < PURRGO_STAGE7_BBR_WAIT_MS)
    {
      return;
    }
    s_res.cfg_mode = PURRGO_CFG_RESENT;
    s_bbr_check = false;
    s_bbr_known = false;
    s_bbr_force = true;
    s_tx_step = 0U;
    s_tx_due_ms = now_rel;   /* без ожидания NMEA: MON-VER сразу */
  }
  if ((s_tx_step >= PURRGO_PROBE_TX_STEPS) || ((s_res.t_nmea_ms == PURRGO_PROBE_NEVER) && !s_bbr_force && (s_tx_step == 0U)))
#else
  if ((s_tx_step >= PURRGO_PROBE_TX_STEPS) || ((s_res.t_nmea_ms == PURRGO_PROBE_NEVER) && (s_tx_step == 0U)))
#endif
  {
    return;
  }
  if ((s_tx_step == 0U) && (s_tx_due_ms == 0U))
  {
    s_tx_due_ms = s_res.t_nmea_ms + PURRGO_STAGE7_TX_FIRST_MS;   /* модуль уже говорит, но даём ему догрузиться */
  }
  if ((int32_t)(now_rel - s_tx_due_ms) < 0)
  {
    return;
  }
  if (s_tx_step == 0U)
  {
    n = ubx_build_poll(f, sizeof f, UBX_CLS_MON, UBX_ID_MON_VER);
  }
  else
  {
    const probe_cfg_item_t *it = &k_cfg[s_tx_step - 1U];

    n = ubx_build_valset_u1(f, sizeof f, it->layers, it->key, it->value);
#if PURRGO_STAGE7_GNSS_MSGSET
    if (it->key == UBX_KEY_UART1OUTPROT_NMEA)
    {
      s_res.t_msgset_ms = now_rel;
      s_res.bytes_at_msgset = s_res.bytes;
    }
#endif
  }
  s_res.t_tx_ms[s_tx_step] = now_rel;
  if (tx_frame(f, n))
  {
    s_res.tx_sent++;
  }
  else
  {
    s_res.tx_fail++;
  }
  s_tx_step++;
  /* Пауза до следующего кадра: после MON-VER длиннее (модулю надо ответить), дальше по одному ключу. */
  s_tx_due_ms = now_rel + ((s_tx_step == 1U) ? PURRGO_STAGE7_TX_GAP_MS : PURRGO_STAGE7_MSGSET_GAP_MS);
}
#endif /* PURRGO_STAGE7_GNSS_TX */

/* ------------------------------ разбор NMEA ------------------------------ */

static uint8_t hex_val(char c)
{
  if ((c >= '0') && (c <= '9'))
  {
    return (uint8_t)(c - '0');
  }
  if ((c >= 'A') && (c <= 'F'))
  {
    return (uint8_t)(c - 'A' + 10);
  }
  if ((c >= 'a') && (c <= 'f'))
  {
    return (uint8_t)(c - 'a' + 10);
  }
  return 0xFFU;
}

/* Разделить строку по запятым на месте; возвращает число полей. */
static uint32_t split_fields(char *s, char *f[], uint32_t max)
{
  uint32_t n = 0U;

  f[n++] = s;
  for (; *s != '\0'; s++)
  {
    if ((*s == ',') && (n < max))
    {
      *s = '\0';
      f[n++] = s + 1;
    }
  }
  return n;
}

static void mark_fix(uint32_t now_rel)
{
  if (s_res.t_fix_ms == PURRGO_PROBE_NEVER)
  {
    s_res.t_fix_ms = now_rel;
  }
}

/* Строка без '$' и без '*сумма', контрольная сумма уже проверена. */
static void handle_sentence(char *body, uint32_t now_rel)
{
  char saved[sizeof s_res.first_rmc];
  char *f[PROBE_FIELDS_MAX];

  if (strlen(body) < 5U)
  {
    return;
  }
  const bool is_rmc = (memcmp(body + 2, "RMC", 3) == 0);
  const bool is_gga = (memcmp(body + 2, "GGA", 3) == 0);
  if (!is_rmc && !is_gga)
  {
    return;
  }
  strncpy(saved, body, sizeof saved - 1U);
  saved[sizeof saved - 1U] = '\0';

  const uint32_t n = split_fields(body, f, PROBE_FIELDS_MAX);

  if (is_rmc && (n >= 10U))
  {
    if ((s_res.first_rmc[0] == '\0'))
    {
      memcpy(s_res.first_rmc, saved, sizeof saved);
    }
    memcpy(s_res.last_rmc, saved, sizeof saved);
    if ((strlen(f[9]) == 6U) && (s_res.t_date_ms == PURRGO_PROBE_NEVER))
    {
      s_res.t_date_ms = now_rel;
      memcpy(s_res.date, f[9], 6U);
      s_res.date[6] = '\0';
    }
    if (f[2][0] == 'A')
    {
      mark_fix(now_rel);
    }
  }
  else if (is_gga && (n >= 8U))
  {
    if (s_res.first_gga[0] == '\0')
    {
      memcpy(s_res.first_gga, saved, sizeof saved);
    }
    if ((f[6][0] >= '1') && (f[6][0] <= '9'))
    {
      mark_fix(now_rel);
    }
    s_res.sats = (uint8_t)strtoul(f[7], NULL, 10);
  }
}

static void finish_line(uint32_t now_rel)
{
  s_line[s_line_len] = '\0';

  /* Вид "GNRMC,...*hh": сумма - XOR всех символов между '$' и '*'. */
  char *star = strchr(s_line, '*');
  if ((star == NULL) || (strlen(star) < 3U) || (hex_val(star[1]) > 15U) || (hex_val(star[2]) > 15U))
  {
    s_res.bad_sum++;
    return;
  }
  uint8_t sum = 0U;
  for (const char *p = s_line; p < star; p++)
  {
    sum ^= (uint8_t)*p;
  }
  if (sum != (uint8_t)((hex_val(star[1]) << 4) | hex_val(star[2])))
  {
    s_res.bad_sum++;
    return;
  }
  *star = '\0';

  s_res.sentences++;
  s_res.t_nmea_last_ms = now_rel;
  if (s_res.t_nmea_ms == PURRGO_PROBE_NEVER)
  {
    s_res.t_nmea_ms = now_rel;
  }
  handle_sentence(s_line, now_rel);
}

static void parse_char(char c)
{
#if PURRGO_STAGE7_GNSS_TX
  if (ubx_parser_busy(&s_ubx))
  {
    switch (ubx_parser_feed(&s_ubx, (uint8_t)c))
    {
      case UBX_FEED_FRAME:
        s_res.ubx_frames++;
        handle_ubx(&s_ubx, HAL_GetTick() - s_t0_ms);
        return;
      case UBX_FEED_BAD:
        s_res.ubx_bad++;
        return;
      case UBX_FEED_NEED_MORE:
        return;
      case UBX_FEED_NOT_UBX:
      default:
        break;   /* B5 был случайным байтом: этот байт разбирается как NMEA */
    }
  }
  else if ((uint8_t)c == UBX_SYNC1)
  {
    s_in_line = false;   /* в NMEA бывает только 7-битный ASCII: строка оборвана */
    ubx_parser_begin(&s_ubx);
    return;
  }
#endif
  if (c == '$')
  {
    s_line_len = 0U;
    s_in_line = true;
  }
  else if (s_in_line)
  {
    if ((c == '\r') || (c == '\n'))
    {
      if (s_line_len > 0U)
      {
        finish_line(HAL_GetTick() - s_t0_ms);
      }
      s_in_line = false;
    }
    else if (s_line_len < (PROBE_LINE_MAX - 1U))
    {
      s_line[s_line_len++] = c;
    }
    else
    {
      s_in_line = false;   /* слишком длинная: мусор */
      s_res.bad_sum++;
    }
  }
}

void purrgo_gnss_probe_poll(void)
{
#if PURRGO_STAGE7_GNSS_DMA
  if (s_running)
  {
    dma_drain();
    s_res.t_last_ms = HAL_GetTick() - s_t0_ms;
#if PURRGO_STAGE7_GNSS_TX
    tx_poll(s_res.t_last_ms);
    psm_tx_poll(s_res.t_last_ms);
#endif
  }
#else
  while (s_tail != s_head)
  {
    const char c = (char)s_ring[s_tail];
    s_tail = (s_tail + 1U) & (PROBE_RING_SIZE - 1U);
    parse_char(c);
  }
#endif
}

const purrgo_gnss_probe_t *purrgo_gnss_probe_result(void)
{
  return &s_res;
}

bool purrgo_gnss_probe_has_fix(void)
{
  return s_res.t_fix_ms != PURRGO_PROBE_NEVER;
}

void purrgo_gnss_log_uart_state(void)
{
  static const char *const names[4] = {"in", "out", "af", "an"};

  purrgo_log("LPUART1: PA2=%s PA3=%s LPUART1EN=%d LPDMA1EN=%d LPUART1SEL=%lu", names[(GPIOA->MODER >> 4U) & 3U],
             names[(GPIOA->MODER >> 6U) & 3U], (int)((RCC->APB3ENR & RCC_APB3ENR_LPUART1EN) != 0U),
             (int)((RCC->AHB3ENR & RCC_AHB3ENR_LPDMA1EN) != 0U),
             (unsigned long)((RCC->CCIPR3 & RCC_CCIPR3_LPUART1SEL) >> RCC_CCIPR3_LPUART1SEL_Pos));
}
