/*
 * Шаг 9.1.12: реализация purrgo/gnss_io.h. Приём выделен из gnss_probe.c (шаги 7.2-7.3), см. gnss_port.h.
 *
 * LPDMA1 (домен SmartRun) видит только SRAM4, поэтому кольцо и узел linked-list лежат в .sram4
 * (STM32U585xx_PURRGO.ld). Канал, инициализированный CubeMX как LINKEDLIST_NORMAL, инициализируется заново:
 * замкнутая очередь допустима только в LINKEDLIST_CIRCULAR.
 */
#include "gnss_port.h"

#include "gnss_link.h"
#include "gnss_power.h"
#include "gnss_session.h"
#include "log.h"
#include "node_port.h"

#include "lpdma.h"
#include "main.h"
#include "usart.h"

#include "purrgo/gnss_duty.h"
#include "purrgo/hw_fault.h"
#include "purrgo/logger.h"
#include "purrgo/gnss_receiver.h"
#include "purrgo/gnss_ubx.h"

#include <string.h>

#define RING_SIZE     2048U   /* степень двойки */
#define HSI16_HZ      16000000ULL
#define TX_TIMEOUT_MS 100U

static uint8_t s_ring[RING_SIZE] __attribute__((section(".sram4"), aligned(4)));
static DMA_NodeTypeDef s_node __attribute__((section(".sram4"), aligned(32)));
static DMA_QListTypeDef s_queue;

static bool s_on;                       /* модуль включён и приём запущен */
static volatile bool s_rx_error;        /* приём остановлен ошибкой UART */
static volatile uint32_t s_wraps;       /* сколько раз DMA прошёл кольцо целиком */
static uint32_t s_read;                 /* сколько байт забрано с начала текущего приёма */
static purrgo_gnss_io_stats_t s_stats;

static purrgo_gnss_profile_t s_profile = PURRGO_GNSS_PROFILE_NAV;
static purrgo_gnss_session_t s_session;   /* bbr_known живёт между включениями модуля */
static purrgo_gnss_cfg_mode_t s_mode_seen;

/* Шаг 9.1.19: отказы узла (hw_health.h). */
static bool s_disabled;                 /* модуль признан неисправным: не включать до пробы */
static purrgo_gnss_link_t s_link;       /* связь с модулем: молчит, не тот протокол, замолчал */
static bool s_restart_reported;         /* о неудачном перезапуске приёма уже сообщено (иначе каждый проход - новое событие) */
static uint32_t s_err_seen;             /* ошибок UART учтено монитором шторма */
static uint32_t s_err_win_ms;           /* начало окна подсчёта ошибок */
static uint32_t s_err_win_n;
static uint32_t s_err_last_ms;
static bool s_storm;                    /* шторм ошибок: связь живой не считается */

static void session_start(void)
{
  s_mode_seen = PURRGO_GNSS_CFG_SENT;
  purrgo_gnss_session_start(&s_session, HAL_GetTick(), s_profile == PURRGO_GNSS_PROFILE_TRACKER_EN);
}

/* ------------------------------ приём ------------------------------------ */

static bool dma_setup(void)
{
  DMA_NodeConfTypeDef cfg;
  HAL_StatusTypeDef ret = HAL_OK;

  __HAL_RCC_SRAM4_CLK_ENABLE();

  memset(&cfg, 0, sizeof cfg);
  memset(&s_node, 0, sizeof s_node);
  memset(&s_queue, 0, sizeof s_queue);

  cfg.NodeType = DMA_LPDMA_LINEAR_NODE;
  cfg.Init.Request = LPDMA1_REQUEST_LPUART1_RX;
  cfg.Init.BlkHWRequest = DMA_BREQ_SINGLE_BURST;
  cfg.Init.Direction = DMA_PERIPH_TO_MEMORY;
  cfg.Init.SrcInc = DMA_SINC_FIXED;
  cfg.Init.DestInc = DMA_DINC_INCREMENTED;
  cfg.Init.SrcDataWidth = DMA_SRC_DATAWIDTH_BYTE;
  cfg.Init.DestDataWidth = DMA_DEST_DATAWIDTH_BYTE;
  cfg.Init.TransferEventMode = DMA_TCEM_BLOCK_TRANSFER;
  cfg.Init.Mode = DMA_NORMAL;
  cfg.TriggerConfig.TriggerPolarity = DMA_TRIG_POLARITY_MASKED;
  cfg.DataHandlingConfig.DataExchange = DMA_EXCHANGE_NONE;
  cfg.DataHandlingConfig.DataAlignment = DMA_DATA_RIGHTALIGN_ZEROPADDED;

  ret |= HAL_DMAEx_List_BuildNode(&cfg, &s_node);
  ret |= HAL_DMAEx_List_InsertNode_Tail(&s_queue, &s_node);
  ret |= HAL_DMAEx_List_SetCircularMode(&s_queue);

  handle_LPDMA1_Channel0.InitLinkedList.LinkedListMode = DMA_LINKEDLIST_CIRCULAR;
  ret |= HAL_DMAEx_List_Init(&handle_LPDMA1_Channel0);
  ret |= HAL_DMA_ConfigChannelAttributes(&handle_LPDMA1_Channel0, DMA_CHANNEL_NPRIV);
  ret |= HAL_DMAEx_List_LinkQ(&handle_LPDMA1_Channel0, &s_queue);

  __HAL_LINKDMA(&hlpuart1, hdmarx, handle_LPDMA1_Channel0);
  return ret == HAL_OK;
}

static bool rx_start(void)
{
  s_wraps = 0U;
  s_read = 0U;
  s_rx_error = false;
  return HAL_UART_Receive_DMA(&hlpuart1, s_ring, RING_SIZE) == HAL_OK;
}

/* Сколько байт DMA записал с начала приёма. */
static uint32_t rx_written(void)
{
  uint32_t wraps;
  uint32_t head;

  do
  {
    wraps = s_wraps;
    uint32_t left = __HAL_DMA_GET_COUNTER(hlpuart1.hdmarx);

    if ((left == 0U) || (left > RING_SIZE))
    {
      left = RING_SIZE;
    }
    head = (RING_SIZE - left) & (RING_SIZE - 1U);
  } while (wraps != s_wraps);

  uint32_t total = (wraps * RING_SIZE) + head;

  if (total < s_read)
  {
    total += RING_SIZE;   /* DMA уже перешёл в начало, а прерывание окончания блока ещё не отработало */
  }
  return total;
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == LPUART1)
  {
    s_wraps++;
  }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == LPUART1)
  {
    (void)HAL_UART_AbortReceive(huart);
    s_stats.errors++;
    s_rx_error = true;
  }
}

/*
 * Ядро LPUART1 на HSI16 и автономный режим. MX_LPUART1_UART_Init() выбирает PCLK3, который в Stop 2 не тактируется.
 * HAL при выключенном HSI16 не знает его частоты, поэтому BRR пишется напрямую, при UE = 0.
 */
static void stop_mode_setup(void)
{
  __HAL_UART_DISABLE(&hlpuart1);
  __HAL_RCC_LPUART1_CONFIG(RCC_LPUART1CLKSOURCE_HSI);
  hlpuart1.Instance->BRR = (uint32_t)((256ULL * HSI16_HZ + (hlpuart1.Init.BaudRate / 2U)) / hlpuart1.Init.BaudRate);
  __HAL_UART_ENABLE(&hlpuart1);
  if (HAL_UARTEx_EnableStopMode(&hlpuart1) != HAL_OK)
  {
    purrgo_log("GNSS: LPUART1 Stop mode config failed");
  }
  SET_BIT(RCC->SRDAMR, RCC_SRDAMR_LPUART1AMEN | RCC_SRDAMR_LPDMA1AMEN | RCC_SRDAMR_SRAM4AMEN);
}

static bool uart_start(void)
{
  MX_LPDMA1_Init();
  MX_LPUART1_UART_Init();
  stop_mode_setup();
  return dma_setup() && rx_start();
}

static void uart_stop(void)
{
  (void)HAL_UART_Abort(&hlpuart1);
  (void)HAL_UART_DeInit(&hlpuart1);   /* MspDeInit: тактирование отключено, PA2 и PA3 в analog */
  hlpuart1.hdmarx = NULL;
  (void)HAL_DMA_DeInit(&handle_LPDMA1_Channel0);
  HAL_NVIC_DisableIRQ(LPDMA1_Channel0_IRQn);
  __HAL_RCC_LPDMA1_CLK_DISABLE();
  CLEAR_BIT(RCC->SRDAMR, RCC_SRDAMR_LPUART1AMEN | RCC_SRDAMR_LPDMA1AMEN | RCC_SRDAMR_SRAM4AMEN);
  __HAL_RCC_LPUART1_CONFIG(RCC_LPUART1CLKSOURCE_PCLK3);   /* HSI16 в мультиплексоре держит ток и без приёма */
}

/* ------------------------------ настройка -------------------------------- */

static void tx_frame(const uint8_t *data, size_t len)
{
  if (s_on && (len != 0U) && (len <= UINT16_MAX))
  {
    if (HAL_UART_Transmit(&hlpuart1, (uint8_t *)data, (uint16_t)len, TX_TIMEOUT_MS) != HAL_OK)
    {
      purrgo_hw_fault(PURRGO_HWF_GNSS, "TX failed (%u B, uart err 0x%lX)", (unsigned)len,
                      (unsigned long)hlpuart1.ErrorCode);
    }
  }
}

/* ------------------------------ purrgo/gnss_io.h ------------------------- */

void purrgo_gnss_init(void)
{
  s_profile = PURRGO_GNSS_PROFILE_NAV;
  purrgo_gnss_power_on();
}

void purrgo_gnss_power_on(void)
{
  if (s_on)
  {
    return;
  }
  if (s_disabled)
  {
    PURRGO_LOGD("GNSS: power on ignored, node is switched off\r\n");
    return;
  }
  memset(&s_stats, 0, sizeof s_stats);
  s_err_seen = 0U;
  s_err_win_n = 0U;
  s_storm = false;
  s_restart_reported = false;
  purrgo_gnss_pwr_on();   /* блокирует: пауза после снятия VCC и перед EN */
  if (!uart_start())
  {
    purrgo_hw_fault(PURRGO_HWF_GNSS, "RX DMA start failed");
    uart_stop();
    purrgo_gnss_pwr_off();
    return;
  }
  s_on = true;
  session_start();
  purrgo_gnss_link_start(&s_link, HAL_GetTick());
  purrgo_log("GNSS: on, profile %d", (int)s_profile);
}

void purrgo_gnss_power_off(void)
{
  if (s_on)
  {
    s_on = false;
    uart_stop();   /* линии UART в Hi-Z до снятия VCC */
    purrgo_log("GNSS: off, %lu B, lost %lu, errors %lu", (unsigned long)s_stats.bytes, (unsigned long)s_stats.lost,
               (unsigned long)s_stats.errors);
  }
  purrgo_gnss_pwr_off();
}

bool purrgo_gnss_read_byte(uint8_t *byte)
{
  if (!s_on || s_rx_error)
  {
    return false;
  }
#if (PURRGO_STAGE9_FAULT_INJECT) & PURRGO_FAULT_INJECT_GNSS
  return false;   /* имитация оборванных линий: байты модуля до ядра не доходят */
#endif

  const uint32_t written = rx_written();

  if (written == s_read)
  {
    return false;
  }
  if ((written - s_read) > RING_SIZE)
  {
    s_stats.lost += (written - s_read) - RING_SIZE;
    s_read = written - RING_SIZE;
  }
  *byte = s_ring[s_read & (RING_SIZE - 1U)];
  s_read++;
  s_stats.bytes++;
  purrgo_gnss_session_byte(&s_session, HAL_GetTick(), *byte);
  return true;
}

bool purrgo_gnss_write(const uint8_t *data, uint16_t length)
{
  if (!s_on || (data == NULL) || (length == 0U))
  {
    return false;
  }
  if (HAL_UART_Transmit(&hlpuart1, (uint8_t *)data, length, TX_TIMEOUT_MS) != HAL_OK)
  {
    purrgo_hw_fault(PURRGO_HWF_GNSS, "TX failed (%u B, uart err 0x%lX)", (unsigned)length,
                    (unsigned long)hlpuart1.ErrorCode);
    return false;
  }
  return true;
}

void purrgo_gnss_restart_profile(purrgo_gnss_profile_t profile)
{
  s_profile = profile;
  if (s_disabled)
  {
    return;   /* профиль запомнен, включит проба */
  }
  purrgo_gnss_power_off();   /* VCC снимается: RAM модуля стирается, BBR остаётся */
  purrgo_gnss_power_on();
}

void purrgo_gnss_set_profile(purrgo_gnss_profile_t profile)
{
  if (profile == s_profile)
  {
    return;
  }
  s_profile = profile;
  if (s_on)
  {
    session_start();
  }
}

/* ------------------------------ главный цикл ----------------------------- */

/* Шаг 9.1.19: сообщить о шторме ошибок UART и о состоянии связи с модулем (gnss_link.h). */
static void health_poll(uint32_t now_ms)
{
  const uint32_t errors = s_stats.errors;

  if (errors != s_err_seen)
  {
    if (((uint32_t)(now_ms - s_err_win_ms) > PURRGO_GNSS_ERR_STORM_WINDOW_MS) || (s_err_win_n == 0U))
    {
      s_err_win_ms = now_ms;
      s_err_win_n = 0U;
    }
    s_err_win_n += errors - s_err_seen;
    s_err_seen = errors;
    s_err_last_ms = now_ms;
    if (!s_storm && (s_err_win_n >= PURRGO_GNSS_ERR_STORM_N))
    {
      s_storm = true;
      purrgo_hw_fault(PURRGO_HWF_GNSS, "UART error storm: %lu errors in %lu ms (noise, baud or wiring)",
                      (unsigned long)s_err_win_n, (unsigned long)(now_ms - s_err_win_ms));
    }
  }
  else if (s_storm && ((uint32_t)(now_ms - s_err_last_ms) > PURRGO_GNSS_ERR_STORM_WINDOW_MS))
  {
    s_storm = false;
  }

  const uint32_t up_s = (uint32_t)(now_ms - s_link.t_start) / 1000U;

  switch (purrgo_gnss_link_poll(&s_link, now_ms, s_stats.bytes, s_session.heard))
  {
    case PURRGO_GNSS_LINK_ALIVE:
      PURRGO_LOGD("GNSS: link alive after %lu s\r\n", (unsigned long)up_s);
      if (!s_storm)
      {
        purrgo_hw_fault_clear(PURRGO_HWF_GNSS);
      }
      break;
    case PURRGO_GNSS_LINK_NO_DATA:
      purrgo_hw_fault(PURRGO_HWF_GNSS, "module sends no data for %lu s (check wiring and power)", (unsigned long)up_s);
      break;
    case PURRGO_GNSS_LINK_NOT_VALID:
      purrgo_hw_fault(PURRGO_HWF_GNSS, "module data is not NMEA/UBX (%lu s, %lu B): wrong baud, noise or wiring",
                      (unsigned long)up_s, (unsigned long)s_stats.bytes);
      break;
    case PURRGO_GNSS_LINK_STOPPED:
      purrgo_hw_fault(PURRGO_HWF_GNSS, "module stopped sending data (%lu B received)", (unsigned long)s_stats.bytes);
      break;
    default:
      break;
  }
}

void purrgo_gnss_io_service(uint32_t now_ms)
{
  if (!s_on)
  {
    return;
  }
  if (s_rx_error)
  {
    if (!rx_start())
    {
      s_rx_error = true;
      if (!s_restart_reported)
      {
        s_restart_reported = true;
        purrgo_hw_fault(PURRGO_HWF_GNSS, "RX restart failed (uart err 0x%lX)", (unsigned long)hlpuart1.ErrorCode);
      }
    }
    else
    {
      s_restart_reported = false;
    }
  }
  health_poll(now_ms);
  const bool send = purrgo_gnss_session_poll(&s_session, now_ms, purrgo_gnss_ubx_cfg_replies(),
                                             purrgo_gnss_ubx_cfg_count(), purrgo_gnss_ubx_cfg_nak_mask() != 0U);

  if (s_session.mode != s_mode_seen)
  {
    s_mode_seen = s_session.mode;
    purrgo_log("GNSS: config %s", (s_mode_seen == PURRGO_GNSS_CFG_KEPT) ? "KEPT in BBR" : "lost in BBR, RESENT");
    if (s_mode_seen == PURRGO_GNSS_CFG_RESENT)
    {
      purrgo_gnss_tracker_note_config_lost();
    }
  }
  if (send)
  {
    purrgo_gnss_receiver_configure_profile(tx_frame, s_profile);
    purrgo_gnss_session_sent(&s_session, HAL_GetTick());   /* отправка блокирующая: срок ответа от её конца */
  }
}

uint32_t purrgo_gnss_io_next_ms(uint32_t now_ms)
{
  if (!s_on)
  {
    return UINT32_MAX;
  }

  const uint32_t ms = purrgo_gnss_session_wait_ms(&s_session, now_ms);

  return (ms < PURRGO_GNSS_IO_POLL_MS) ? ms : PURRGO_GNSS_IO_POLL_MS;
}

bool purrgo_gnss_io_stop_ready(void)
{
  return !s_on || !s_rx_error;
}

void purrgo_gnss_io_stats(purrgo_gnss_io_stats_t *out)
{
  *out = s_stats;
}

void purrgo_gnss_set_disabled(bool disabled)
{
  s_disabled = disabled;
}

bool purrgo_gnss_is_disabled(void)
{
  return s_disabled;
}

void purrgo_gnss_io_log_state(void)
{
  static const char *const names[4] = {"in", "out", "af", "an"};

  purrgo_log("LPUART1: PA2=%s PA3=%s LPUART1EN=%d LPDMA1EN=%d LPUART1SEL=%lu", names[(GPIOA->MODER >> 4U) & 3U],
             names[(GPIOA->MODER >> 6U) & 3U], (int)((RCC->APB3ENR & RCC_APB3ENR_LPUART1EN) != 0U),
             (int)((RCC->AHB3ENR & RCC_AHB3ENR_LPDMA1EN) != 0U),
             (unsigned long)((RCC->CCIPR3 & RCC_CCIPR3_LPUART1SEL) >> RCC_CCIPR3_LPUART1SEL_Pos));
}
