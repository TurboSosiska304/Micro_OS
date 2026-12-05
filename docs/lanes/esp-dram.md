# esp-dram

- Ветка: `fix/esp-dram` (worktree `.worktrees/esp-dram`)
- База: `4bc586c7` (`release_candidate` HEAD на момент полосы)
- Коммит: см. `git log --oneline -1`

## Причина

На базе `4bc586c7` линковка ESP32 падает ASSERT'ом окна программы данных:
`Micro OS: DRAM reaches the 8 KiB window of the program data at 0x3FFCE000` /
`collect2: ld returned 1 exit status` (`components/port_esp32/exec_windows.ld`).
`_bss_end=0x3ffcfa50` при лимите `0x3FFCE000` — перелив **6736 байт** (0x1A50).
Крупные статические BSS-буферы в DRAM: `s_cache` 4104 B (`port_esp32/blockdev_flash.c`,
кэш сектора flash) и `s_chunk` 4092 B (`drivers/drv_display.c`, DMA-чанк дисплея).

## Правка (минимальная, порт/драйвер)

- `components/port_esp32/src/blockdev_flash.c`: статический `s_cache` (4 KiB сектор)
  вынесен в heap (`heap_caps_calloc`, предпочтительно SPIRAM, fallback internal).
  PSRAM готова до монтирования ФС; при OOM устройство не регистрируется.
- `components/drivers/src/drv_display.c`: статический `s_chunk` (4092 B, DMA)
  вынесен в heap (`heap_caps_malloc`, `MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL`) —
  SPI DMA ESP32 не читает PSRAM, поэтому буфер остаётся во внутренней RAM, но
  уходит из статического DRAM в heap-область выше окна.
- `components/kernel/` не трогался.

## Гейты

| Гейт | Результат |
|---|---|
| `make idf-build` (IDF_EXPORT=/home/nik/microos/esp-idf/export.sh) | PASS, линковка OK, `Project build complete` |
| `make idf-size` | PASS (см. числа) |
| `make test` | PASS, 6/6 |
| `make integrity` | PASS, 42 checks (в worktree меньше, чем в полном дереве) |

## Числа

| Метрика | До (сломано) | После |
|---|---:|---:|
| `_bss_end` (лимит 0x3FFCE000) | `0x3ffcfa50` (**+6736 B** за окном) | `0x3ffcda58` |
| Запас DRAM до окна программы | -6736 B (перелив) | **1448 B** (0x5A8, >= 1 KiB) |
| `_iram_end` (лимит 0x4009E000) | `0x4009cfb8` (запас 4168 B) | `0x4009cfb8` (запас 4168 B, без изменений) |
| DRAM used/remain (idf-size, 131072) | ~129616 / ~1456 B (оценка по _bss_end) | 121432 / 9640 B (92.65%, bss 103888, data 17544) |
| IRAM used/remain (idf-size) | 118710 / 12362 B | 118710 / 12362 B (без изменений) |

Open: запас 1448 B небольшой; следующее разрастание static DRAM снова потребует выноса буфера (кандидаты: `body$0` в net, MFS dir buffers) — вне этой полосы.
