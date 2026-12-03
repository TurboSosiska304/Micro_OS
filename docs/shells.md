# Оболочки: человек — через `/bin/sh`, kshell — отладка

Правило владельца: **всё, что запускает человек, идёт через `/bin/sh`**.
`kshell` — только отладка ядра. Команда, нужная человеку, живёт в `/bin` как
программа; kshell держит только то, что опасно или бессмысленно без прямого
доступа к ядру.

Гейт `make x86-sh-only-smoke` проверяет две стороны: каждая команда класса
`program` существует в `/bin` и отвечает; ни одна команда класса `kernel-debug`
не появляется в `/bin`.

## Классы

- **program** — нужна человеку в обычной работе. Должна быть программой в
  `/bin` (или заменена программой с другим именем; тогда в колонке «что делать»
  указано имя).
- **kernel-debug** — опасна или бессмысленна без ядра/прямой отладки. Остаётся в
  kshell, не появляется в `/bin`.
- **obsolete** — дублирует программу или состояние оболочки; из справки человека
  уходит, в `/bin/sh` не нужна как отдельная kshell-команда.

## Полная таблица встроенных команд kshell (`components/kshell/src/*.c`)

| команда | нужна человеку? | класс | что делать |
|---|---|---|---|
| `help [command]` | нет | kernel-debug | оставить в kshell; в `/bin/sh` есть свой help |
| `uname` | да | program | есть `/bin/uname` |
| `uptime` | да | program | есть `/bin/uptime` |
| `ps` | да | program | есть `/bin/ps` |
| `echo [text...]` | да | program | есть `/bin/echo` |
| `sleep <ms>` | да | program | есть `/bin/sleep` (миллисекунды) |
| `suspend <seconds>` | да | program | в работе другой полосой (`acpi/gpuring/suspend`); не дублировать |
| `kill [-signal] <pid>` | да | program | есть `/bin/kill` |
| `jobs` | нет | kernel-debug | управление заданиями kshell; в `/bin/sh` — встроенная команда оболочки |
| `fg [%N]` | нет | kernel-debug | управление заданиями kshell; в `/bin/sh` — встроенная команда оболочки |
| `bg [%N]` | нет | kernel-debug | управление заданиями kshell; в `/bin/sh` — встроенная команда оболочки |
| `dmesg` | да | program | есть `/bin/dmesg` |
| `free` | да | program | есть `/bin/free` |
| `ulimit [-m|-c|-n]` | да | program | есть `/bin/ulimit` |
| `clear` | да | program | есть `/bin/clear` |
| `modules` | нет | kernel-debug | диагностика модулей ядра; оставить только в kshell |
| `bt [info]` | нет | kernel-debug | состояние BT-модуля ядра; оставить только в kshell |
| `abi` | нет | kernel-debug | таблица syscall ядра; оставить только в kshell |
| `shutdown [-f] [off\|halt\|reboot]` | да | program | есть `/bin/shutdown` |
| `poweroff [-f]` | да | program | есть `/bin/poweroff` |
| `halt [-f]` | да | program | есть `/bin/halt` |
| `reboot [-f]` | да | program | есть `/bin/reboot` |
| `acpi` | да | program | в работе другой полосой (`acpi/gpuring/suspend`); не дублировать |
| `pwd` | да | program | есть `/bin/pwd` |
| `cd <directory>` | нет | obsolete | состояние оболочки; в `/bin/sh` — встроенная команда |
| `ls [-la] [path]` | да | program | есть `/bin/ls` |
| `tree [-ad] [path]` | да | program | есть `/bin/tree` |
| `cat [-n] [file]` | да | program | есть `/bin/cat` |
| `write <file> <text...>` | нет | obsolete | дублируется `echo/printf` + редиректом в `/bin/sh` |
| `mkdir <directory>...` | да | program | есть `/bin/mkdir` |
| `rm [-r] <path>` | да | program | есть `/bin/rm` |
| `df [-h] [path]` | да | program | есть `/bin/df` |
| `lsblk` | да | program | есть `/bin/lsblk` |
| `mount [-a] [dev point type]` | да | program | есть `/bin/mount` |
| `umount <point>` | да | program | есть `/bin/umount` |
| `fsck [-y] [...]` | да | program | есть `/bin/fsck` (пока честный stub: нет syscall fsck в ABI; проверка/ремонт — в kshell) |
| `chmod <mode> <path>` | да | program | есть `/bin/chmod` |
| `chown <uid> <path>` | да | program | есть `/bin/chown` |
| `chgrp <gid> <path>` | да | program | есть `/bin/chgrp` |
| `stat <path>` | да | program | есть `/bin/stat` |
| `path [directories]` | нет | kernel-debug | состояние PATH kshell; в `/bin/sh` PATH — переменная окружения |
| `exec <program> [args...]` | нет | obsolete | в `/bin/sh` — встроенный `exec` оболочки |
| `memtest` | нет | kernel-debug | тест памяти ядра; опасен/бессмысленен без ядра |
| `mfetch` | да | program | есть `/bin/mfetch` |
| `date [-u] \| date set ...` | да | program | есть `/bin/time`, alias `/bin/date` |
| `gpuring` | да | program | в работе другой полосой (`acpi/gpuring/suspend`); не дублировать |

## Команды, зарегистрированные в kshell вне `components/kshell/src`

Эти команды приходят из других компонентов через `kshell_register*`. Они не
входят в «таблицу команд kshell.c», но видны в kshell; для полноты аудита
зафиксированы здесь.

| команда | источник | класс | что делать |
|---|---|---|---|
| `config` | `components/config/src/config_cmd.c` | program | нужен человеку; кандидат в `/bin/config` |
| `login` | `components/config/src/config_login.c` | program | нужен человеку; кандидат в `/bin/login` |
| `su` | `components/config/src/config_login.c` | program | нужен человеку; кандидат в `/bin/su` |
| `id` | `components/config/src/config_login.c` | program | нужен человеку; кандидат в `/bin/id` |
| `groups` | `components/config/src/config_login.c` | program | нужен человеку; кандидат в `/bin/groups` |
| `logout` | `components/config/src/config_session.c` | obsolete | состояние сессии; в `/bin/sh` — `exit`/logout оболочки |
| `who` | `components/config/src/config_session.c` | program | кандидат в `/bin/who` |
| `whoami` | `components/config/src/config_session.c` | program | кандидат в `/bin/whoami` |
| `battery` | `components/drivers/src/drv_battery.c` | program | диагностика устройства; кандидат в `/bin/battery` |
| `beep` | `components/drivers/src/drv_buzzer.c` | program | кандидат в `/bin/beep` |
| `led` | `components/drivers/src/drv_buzzer.c` | program | кандидат в `/bin/led` |
| `display` | `components/drivers/src/drv_display.c` | kernel-debug | низкоуровневая настройка дисплея |
| `i2c` | `components/drivers/src/drv_i2c_scan.c` | kernel-debug | скан шины I2C |
| `input` | `components/drivers/src/drv_input.c` | kernel-debug | отладка кнопок |
| `ir` | `components/drivers/src/drv_ir.c` | kernel-debug/program | зависит от сценария; пока оставить в kshell |
| `mic` | `components/drivers/src/drv_mic.c` | kernel-debug | отладка микрофона |
| `power` | `components/drivers/src/drv_power.c` | kernel-debug | низкоуровневое питание/PMIC |
| `rtc` | `components/drivers/src/drv_rtc.c` | kernel-debug | отладка RTC/будильника |
| `sound` | `components/drivers/src/drv_sound.c` | kernel-debug | отладка детектора звука |
| `wifi` | `components/drivers/src/drv_wifi.c` | program | есть `/bin/wifi` (программа); kshell-регистрация — legacy/диагностика |
| `http` | `components/net/src/net.c` | program | кандидат в `/bin/http` |
| `wget` | `components/net/src/net.c` | program | кандидат в `/bin/wget` |
| `ota` | `components/net/src/net.c` | program | кандидат в `/bin/ota` |
| `ntp` | `components/net/src/net.c` | program | кандидат в `/bin/ntp` |
| `httpd` | `components/net/src/net.c` | program | кандидат в `/bin/httpd` |
| `mqtt` | `components/net/src/net.c` | program | кандидат в `/bin/mqtt` |
| `pkg` | `components/pkg/src/pkg.c` | program | есть `/bin/pkg`/ports путь в образе; проверить наличие в `/bin` |
| `telnet` | `components/telnet/src/telnet_server.c` | program | кандидат в `/bin/telnet` |
| `factory` | `main/src/factory.c` | kernel-debug | опасная фабричная операция |
| `mkfs` | `main/src/main.c` | kernel-debug | опасное форматирование; не для обычного пользователя |

## Что осталось

- Не дублировать полосы в работе: `acpi`, `gpuring`, `suspend` (program-класс,
  но в другой полосе).
- `fsck` в `/bin` пока честный stub: нет userland syscall fsck в ABI; реальная
  проверка/ремонт остаётся в kshell до появления syscall.
- Внешние регистрации (config/net/login/drivers): отдельная волна после базового
  гейта person-shell; здесь фиксируются для полноты, не все переводятся в этой
  полосе.
- Дальше: сократить справку kshell для человека, оставить kernel-debug команды
  только в debug-контуре.
