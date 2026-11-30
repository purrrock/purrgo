# E-Ink driver (epd4g)

Дисплей и его параметры: [`hardware.md`](hardware.md).


Панель управляется библиотекой [`epd4g`](https://github.com/purrrock/eink_part_refresh)
(перенесена в проект: `third_party/epd4g`; изначально `eink_part_refresh/epd4g`). Устройство библиотеки,
API, настройки и подключение к проекту описаны в её [README](https://github.com/purrrock/eink_part_refresh#readme); ниже только то, что относится к PurrGO.

В `stm32/CMakeLists.txt` подключены `add_subdirectory(.../epd4g)` и `epd4g` в
`target_link_libraries` ([как подключать](https://github.com/purrrock/eink_part_refresh#подключение-к-своему-проекту)); метки CubeMX `EINK_CS/DC/RST/BUSY`
и `hspi1` используются штатным портом ([настройка CubeMX](https://github.com/purrrock/eink_part_refresh#настройка-stm32cubemx-для-готового-порта)).
Определение `EPD4G_BW_THRESHOLD=3` сохраняет семантику 1-bit режима: белый → белый, любой серый → чёрный
(по умолчанию порог 2, светло-серый стал бы белым; см. [конфигурацию](https://github.com/purrrock/eink_part_refresh#конфигурация)). Библиотека не входит в
`purrgo_sources_warnings`; она проверена с `-Wall -Wextra -Wconversion -Wshadow`.

| Файл | Роль |
|---|---|
| `include/purrgo/display_hal.h` | `display_set_mode(DISPLAY_MODE_GRAY4 / DISPLAY_MODE_MONO)`; `display_refresh()` и `display_flush()` неблокирующие, `display_sleep()` блокирующая |
| `src/core/ui/app_ui.c` | режим выбирается по экрану: карта и экран выключения — 4 gray, остальное — 1 bit |
| `stm32/port/display/display_eink.c` | очередь обновлений поверх epd4g |
| `stm32/port/display/display_stm32.c` | framebuffer, накопление области, `display_stm32_poll()`, `display_stm32_ready_for_render()` |
| `stm32/port/display/hat_power.c` | сон и пробуждение линий HAT (RST = 0, SPI1 выключен): `purrgo_hat_sleep_lines()` / `purrgo_hat_wake_lines()` |
| `stm32/port/display/eink_wake.c` | пробуждение МК по спаду BUSY (PB2, EXTI2): `purrgo_eink_busy_wake_arm()` / `_disarm()` на время сна, вектор `EXTI2_IRQHandler` |
| `stm32/port/app/stm32_app.c` | `display_stm32_poll()` на каждом проходе цикла; рендер только при `display_stm32_ready_for_render()` |
| `stm32/port/hwtest/eink_test.c` | самотесты на железе (`PURRGO_EINK_SELFTEST_4GRAY`, `PURRGO_EINK_SELFTEST_PARTIAL`) |
| `stm32/port/hwtest/hw_test.c` | аппаратные замеры вместо навигатора (`-DPURRGO_HW_TEST=SD_SPEED`), см. `docs/hardware.md` |
| `tests/host/test_display_eink.c` | host-тест очереди на модели панели (нужен сабмодуль) |

Framebuffer PurrGO (176×264, 2 бита на пиксель, 0 = чёрный … 3 = белый) совпадает с буфером epd4g
([формат](https://github.com/purrrock/eink_part_refresh#формат-буфера-кадра)): конвертации и поворота нет. Меню в 1-bit режиме выводятся прямо из него
(`EPD4G_SRC_2BPP`, см. [1-bit режим](https://github.com/purrrock/eink_part_refresh#1-bit-режим)), второй буфер не нужен.

Логика `display_eink.c`:

* Одно обновление в работе. `display_refresh()` / `display_flush()` только ставят запрос; пока идёт
  предыдущее, запросы сливаются (полное перекрывает частичное, области объединяются). Запуск из
  очереди — в `display_eink_poll()`. Простого вызова `epd4g_start_*` из `display_flush()` недостаточно:
  `epd4g_data_busy() == 0` не значит `epd4g_is_busy() == 0`, и `epd4g_start_*` вернёт `EPD4G_ERR_BUSY`.
* Рендер запрещён, пока `epd4g_data_busy()`: передача кадра по SPI (десятки мс), а для 1-bit partial
  ещё и до конца волны (~0,3 с: окно повторно пишется в RAM `0x24`, см. ниже). Волна 4 gray
  (секунды) рендеру не мешает.
* Первое обновление, смена режима и потеря картинки (ошибка) дают полное обновление. Смена режима
  панели требует `epd4g_init()` / `epd4g_bw_init()` и полного обновления ([переключение режимов](https://github.com/purrrock/eink_part_refresh#1-bit-режим));
  слой PurrGO делает это автоматически.
* Лимит частичных подряд контролирует сама библиотека: по достижении лимита очередной запрос она выполняет
  как полное обновление того же кадра ([`EPD4G_PARTIALS_BEFORE_FULL`, `EPD4G_BW_PARTIALS_BEFORE_FULL`](https://github.com/purrrock/eink_part_refresh#конфигурация)).
  Слой PurrGO счётчика не ведёт: `display_eink_partial_count()` читает `epd4g_partials_since_full()`, лимиты
  задаются через `epd4g_set_partials_before_full()` в `display_eink_init()` и
  `display_eink_set_partial_limits()`. Для 4 gray `prev` копируется как и раньше: при полном обновлении на
  панели тот же кадр.
* 4 gray: перерисовываются только пиксели, отличающиеся от буфера `prev` (11616 байт, «что на
  панели»). Сравнивается весь кадр, а не накопленная область, и копируется весь буфер:
  `epd4g_fb_copy_rect()` копирует целые байтовые столбцы (по 4 пикселя), поэтому по произвольной
  области `prev` получил бы пиксели, которые на панель не выводились. `prev` обновляется сразу после
  старта задания.
  Если отличий нет (`changed == 0`), библиотека ставит пустое задание ([`epd4g_start_noop()`](https://github.com/purrrock/eink_part_refresh#неблокирующий-режим));
  слой PurrGO обязан дождаться его завершения: иначе библиотека остаётся занятой и следующий
  `epd4g_start_*()` вернёт `EPD4G_ERR_BUSY`.
* Сдвиг карты (кнопки, автоследование, масштаб) на экране карты тоже выводится этим частичным обновлением:
  `ui_render_map()` после полной перерисовки карты регистрирует область (`display_refresh_region()`)
  вместо `purrgo_app_ui_request_full_refresh()`. Вход на экран карты, смена режима панели и лимит
  частичных подряд по-прежнему дают полное обновление. Отключается `PURRGO_MAP_SHIFT_PARTIAL_REFRESH=0`.
* 1 bit: частичное обновление окна накопленной области.
* Питание панели снимает библиотека ([`EPD4G_AUTO_POWEROFF_MS`](https://github.com/purrrock/eink_part_refresh#конфигурация), [как это работает](https://github.com/purrrock/eink_part_refresh#как-это-работает)):
  молчаливое задание power off идёт ~0,3 с с `epd4g_is_busy() == 1`. Поэтому `display_eink_poll()` вызывает
  `epd4g_poll()` на каждом проходе, даже когда своей операции нет, и не запускает новое задание, пока
  библиотека занята.
* Ожидание BUSY без опроса: пока задание ждёт BUSY (волна панели 0,3 .. 2,5 с), главный цикл спит
  (Sleep или Stop 2), а будит его спад BUSY (PB2, EXTI2) или будильник LPTIM1 на срок из
  `display_stm32_wait_ms()` (`epd4g_wait_hint()` плюс сроки самого драйвера). Линия EXTI включается из кода
  только на время сна (`stm32/port/display/eink_wake.c`, в CubeMX PB2 остаётся обычным входом).
  Если BUSY уже низкий, фронт упущен: спать нельзя, нужен опрос. Подробности по току:
  [`hardware.md`](hardware.md).
* Сон HAT: простой `PURRGO_EINK_SLEEP_AFTER_MS` (1 с) → `epd4g_start_power_off()` (питание аналога уже снято
  библиотекой, задание пустое), затем `purrgo_hat_sleep_lines()` (`stm32/port/display/hat_power.c`): RST = 0, SPI1
  выключен, SCK/MOSI/DC/CS = 0, BUSY в analog. Ток HAT ~0,3 мА вместо ~1,9 мА ([Docs/DISPLAY_POWER.md](https://github.com/purrrock/eink_part_refresh/blob/main/Docs/DISPLAY_POWER.md)).
  Картинка на панели остаётся, RAM контроллера теряется. Deep sleep панели (`epd4g_start_sleep()`, 0x10) не
  используется: он хуже на 0,2 мА. Следующее обновление будит HAT (`purrgo_hat_wake_lines()`) и инициализирует
  панель заново: в 4 gray `epd4g_start_init()` (обновление остаётся частичным), в 1 bit `epd4g_start_bw_restore()`
  с картинкой, которая сейчас на стекле (`s_prev`, без вспышки), или `bw_init` перед полным обновлением. Пока
  HAT спит, `display_eink_wait_ms()` возвращает `DISPLAY_EINK_WAIT_FOREVER`, и МК уходит в Stop 2 без BUSY-wake.
  Пауза до следующего обновления: после перерисовки карты и путевого компьютера `stm32_app.c` сообщает дисплею остаток
  интервала перерисовки по данным (`purrgo_ui_dirty_data_wait_ms()`: 5 с, на карте 7 с, `ui_dirty.h`) через
  `display_stm32_set_next_update_hint()`. Это срок, а не длительность: в момент решения о сне дисплей смотрит, сколько до
  него осталось, и при остатке меньше `PURRGO_EINK_HAT_SLEEP_MIN_MS` (1500 мс) HAT не усыпляет (и будит МК к сроку). Срок
  прошёл, а обновления нет — пауза неизвестна, HAT засыпает. Перерисовка по кнопке подсказку сбрасывает. На остальных
  экранах (меню, читалка) подсказки нет: пауза неизвестна — засыпает.
* Ошибка (например, таймаут BUSY): панель считается потерянной, запрос ставится заново как полное
  обновление, повтор через 2 с.
* Аналог панели нельзя оставлять включённым (перегрузка, риск неисправности), а HAT нельзя гасить при включённом
  аналоге. `epd4g_abort()` (ошибка операции, таймаут ожидания, отключение дисплея) сбрасывает признак «аналог
  включён» в библиотеке, но саму панель не трогает, и обычный `epd4g_power_off()` после этого ничего не шлёт. Поэтому
  каждый обрыв ставит `s_analog_unsure` (`panel_abort()` в `display_eink.c`), и до повтора и до сна HAT аналог
  выключается принудительно: `epd4g_start_force_power_off()` (ждёт спада BUSY и шлёт 0x22 0x83 0x20 безусловно),
  в `display_eink_poll()` это `OP_FORCEOFF`, в `disable_now()` и `display_eink_sleep()` блокирующий вызов. Так же
  после аварийного сброса (порог перезапусков, `stm32_app.c`) вызывается `display_eink_hat_off_after_reset()`. Если
  панель не отвечает, RST = 0 остаётся последним средством, и в лог пишется ошибка. Других мест, где линии HAT
  переводятся в analog или RST в 0, быть не должно.
* `display_sleep()` (выключение питания): ждёт все поставленные обновления, в том числе экран
  выключения, затем `epd4g_wait()` (доводит до конца автоматическое выключение питания), `epd4g_power_off()` и сон HAT; ограничение 30 с. Последовательность в ядре:
  `display_refresh()` → `display_sleep()` (`src/core/power/power.c`), `power_stm32.c` менять не нужно.
  Экран выключения — карта, рисуется без смены экрана, поэтому `purrgo_app_ui_render_power_off()`
  сам вызывает `display_set_mode(DISPLAY_MODE_GRAY4)`. Если после этого HAT всё ещё не спит (`epd4g_power_off()`
  не прошёл, панель не была инициализирована), `display_eink_sleep()` выключает аналог принудительно и усыпляет HAT
  в любом случае, в лог пишется WARN `HAT awake at power-down`.
* Контроль сна HAT (по току его не увидеть, поэтому он виден в логе). Каждая смена состояния пишется в DEBUG:
  `E-Ink: HAT sleep (<причина>), was awake N ms; total awake S s, asleep S s, wakes N` и `E-Ink: HAT wake, was asleep
  N ms` (причины: `idle`, `force-off`, `disabled`, `power-off`, `power-off, forced`, `power-off fallback`, `after
  reset`). Доля бодрствования = `total awake / (total awake + total asleep)`. Страховка: если HAT не спит, а запросов,
  операций и короткой паузы нет дольше `PURRGO_EINK_SLEEP_AFTER_MS + PURRGO_EINK_HAT_WATCHDOG_MS` (1 + 5 с), в лог
  пишется WARN `HAT awake in idle for ... ms (hw=.. ram_lost=.. pause_known=..)` и HAT усыпляется принудительно
  (`OP_FORCEOFF`, следующий запрос начнётся с init/restore). Строки WARN говорят, что в логике сна есть неучтённое
  состояние: их нужно присылать.
* Маршрутный компьютер после отрисовки значений регистрирует область всего экрана
  (`display_refresh_region`), иначе на панель уходит только строка подсказок кнопок.

SPI панели: делитель `/8` (`PURRGO_EINK_SPI_PRESCALER`), 10 МГц при ядре SPI1 80 МГц.

Остаточные строки в 1-bit partial (инвертированные строки в меню, копии маркёра на карте) исправлены в
библиотеке (`EPD4G_BW_RESYNC=1`), причина и механизм описаны в [README, 1-bit режим](https://github.com/purrrock/eink_part_refresh#1-bit-режим).
Следствие для PurrGO: `epd4g_data_busy()` для 1-bit partial остаётся 1 до конца повторной записи, рендер
откладывается на ~0,3 с. Для 4 gray проблемы нет (каждый проход пишет обе плоскости целиком). Запись только в
`0x26` не помогает.

Не реализовано (по необходимости):

* SPI через DMA: не нужен, пока `epd4g_poll()` укладывается в миллисекунду (CS и D/C
  переключаются пачками, а не на каждый байт; см. `TODO.md`, P2);
* градации серого в 1-bit режиме (серые заливки `landuse` дают чёрное), см. `TODO.md`.
