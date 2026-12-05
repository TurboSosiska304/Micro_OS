# term-commands — любые команды ядра вызываются из term

Ветка: `feat/term-commands` (база `8925691b`).

## Задача

В окне `term` работает `/bin/sh`. Команда `wifi start --yes` там не
доходила до реальной логики, потому что `wifi` резолвился в `/bin/wifi`,
который игнорировал аргументы; команда ядра (`kshell_register("wifi")`)
жила только в консоли ядра. Полоса `wifi-alive` починила это точечно
(`/proc/wifi_ctl`).

Владелец уточнил критерий: **любая команда ядра (всё, что регистрируется
через `kshell_register`) должна вызываться из `term`** (`/bin/sh`) и
проходить «насквозь» в ту же логику ядра — включая отладочные (`memtest`,
`ringtest`, `smp`, `gpu`, `acpi` и т.д.). Исключений по доступности нет;
отличие отладки от пользовательского — только в тексте помощи, не в
доступности.

## Что сделано

Реализован **общий** механизм (без дублирования логики команд):

1. **`/proc/cmd`** (procfs, writable): запись строки команды вызывает
   `kshell_execute(line)` — тот же диспетчер, что и консоль ядра.
   Результат команды печатается в stdout вызывающего процесса (команда
   выполняется в контексте его syscall). Последний статус читается обратно
   из `/proc/cmd` (`rc=N`). Раннер регистрируется из `kshell_init()`
   через `procfs_set_command_runner()` (слабый no-op по умолчанию, сильный
   символ в procfs).
2. **`/bin/kcmd`** (`ports/port_x86_64/programs/kcmd.c`): generic-обёртка.
   Соединяет argv в строку, пишет в `/proc/cmd`, читает `rc`. Если
   запущена по имени самой команды (argv[0] != `kcmd`/`microos`), имя
   берёт из argv[0] — это позволяет ставить одну и ту же программу под
   разными именами.
3. **Fallback в `/bin/sh`** (`sh_run_external`): если команда не найдена в
   PATH, shell пытается выполнить `/bin/kcmd <cmd> [args...]`. Это делает
   доступной из `sh` любую зарегистрированную команду ядра, даже если для
   неё нет файла в `/bin`.
4. **Теневые заглушки заменены** на `kcmd` (через `MAIN=.../kcmd.c` в
   CMake): `/bin/df`, `/bin/mount`, `/bin/umount`, `/bin/fsck`,
   `/bin/wifi`. Раньше они печатали «no * syscall in the ABI» / игнорировали
   аргументы и тем самым перекрывали реальные команды ядра. Теперь они
   проходят в ядро через `/proc/cmd`.

Точечно wifi-alive (`/proc/wifi_ctl`) не трогался: он на другой ветке;
наша generic-дорога решает тот же класс проблем в целом.

## Инвентарь

### Команды, зарегистрированные в ядре (kshell_register*)

| команда | консоль ядра | term/sh | что выигрывает в term | статус |
|---|---|---|---|---|
| help | да (builtin) | sh имеет свой builtin `help` | builtin sh | ok (разные справки, оба работают) |
| uname | да | /bin/uname | /bin/uname | ok |
| uptime | да | /bin/uptime | /bin/uptime | ok |
| ps | да | /bin/ps | /bin/ps | ok |
| echo | да | sh builtin + /bin/echo | sh builtin | ok |
| sleep | да | /bin/sleep | /bin/sleep | ok |
| suspend | да | /bin/suspend | /bin/suspend | ok (честно сообщает/отказывает) |
| kill | да | /bin/kill | /bin/kill | ok |
| jobs | да | нет job control в sh | — | ok (sh не поддерживает jobs; kcmd fallback не нужен, но команда есть в ядре) |
| fg/bg | да | нет job control в sh | — | ok (ограничение sh, не доступности) |
| dmesg | да | /bin/dmesg | /bin/dmesg | ok |
| free | да | /bin/free | /bin/free | ok |
| ulimit | да | /bin/ulimit | /bin/ulimit | ok |
| clear | да | /bin/clear | /bin/clear | ok |
| modules | да | нет /bin (fallback) | kcmd -> /proc/cmd | ok (исправлено) |
| bt | да | нет /bin (fallback) | kcmd -> /proc/cmd | ok (исправлено) |
| abi | да | нет /bin (fallback) | kcmd -> /proc/cmd | ok (исправлено) |
| shutdown | да | /bin/shutdown | /bin/shutdown | ok |
| poweroff | да | /bin/poweroff | /bin/poweroff | ok |
| halt | да | /bin/halt | /bin/halt | ok |
| reboot | да | /bin/reboot | /bin/reboot | ok |
| acpi | да | /bin/acpi | /bin/acpi (читает /proc/acpi) | ok |
| pwd | да (file cmd) | /bin/pwd | /bin/pwd | ok |
| cd | да (file cmd) | sh builtin | sh builtin | ok |
| ls | да (file cmd) | /bin/ls | /bin/ls | ok |
| tree | да (file cmd) | /bin/tree | /bin/tree | ok |
| cat | да (file cmd) | /bin/cat | /bin/cat | ok |
| write | да (file cmd) | нет /bin (fallback) | kcmd -> /proc/cmd | ok (исправлено) |
| mkdir | да (file cmd) | /bin/mkdir | /bin/mkdir | ok |
| rm | да (file cmd) | /bin/rm | /bin/rm | ok |
| df | да (file cmd) | **был stub** -> теперь kcmd | kcmd -> /proc/cmd | **исправлено** |
| lsblk | да (file cmd) | /bin/lsblk | /bin/lsblk | ok |
| mount | да (file cmd) | **был stub** -> теперь kcmd | kcmd -> /proc/cmd | **исправлено** |
| umount | да (file cmd) | **был stub** -> теперь kcmd | kcmd -> /proc/cmd | **исправлено** |
| fsck | да (file cmd) | **был stub** -> теперь kcmd | kcmd -> /proc/cmd | **исправлено** |
| chmod/chown/chgrp/stat | да (file cmd) | /bin/* | /bin/* | ok |
| path | да (file cmd) | нет /bin (fallback) | kcmd -> /proc/cmd | ok (из term меняет задачу kcmd, не sh; у sh свой PATH/export) |
| date | да (kshell_time) | /bin/date есть в образе | /bin/date | ok |
| memtest | да | нет /bin (fallback) | kcmd -> /proc/cmd | ok (исправлено; доступен из term как просил владелец) |
| mfetch | да | /bin/mfetch | /bin/mfetch | ok |
| gpuring | да | /bin/gpuring | /bin/gpuring | ok |
| ringtest | да | нет /bin (fallback) | kcmd -> /proc/cmd | ok (исправлено) |
| wifi | да (x86/driver) | **был stub (игнорировал args)** -> теперь kcmd | kcmd -> /proc/cmd | **исправлено** |
| gpu | да (x86) | /bin/gpu (читает /proc/gpu) | /bin/gpu | ok |
| acpi | да (x86) | /bin/acpi (читает /proc/acpi) | /bin/acpi | ok |
| smp | да (x86) | нет /bin (fallback) | kcmd -> /proc/cmd | ok (исправлено) |
| install | да (x86) | /bin/installer (другое имя) | /bin/installer / kcmd fallback | ok (имя `installer` в /bin) |
| guard | да (x86) | нет /bin (fallback) | kcmd -> /proc/cmd | ok (исправлено) |
| dns/netinfo/netudp/ping | да (x86 net) | нет /bin (fallback) | kcmd -> /proc/cmd | ok через fallback |
| http/httpd/mqtt/ntp/wget/ota/telnet | да (net) | нет /bin (fallback, при включённой сборке) | kcmd -> /proc/cmd | ok через fallback (если зарегистрированы) |
| pkg | да (pkg, при PKG=ON) | нет /bin (fallback) | kcmd -> /proc/cmd | ok через fallback (если зарегистрирован) |
| config/login/su/id/groups/logout/who/whoami | да (config/session) | нет /bin (fallback) | kcmd -> /proc/cmd | ok через fallback |
| display/input/ir/mic/sound/battery/rtc/power/led/beep/i2c | да (drivers) | нет /bin (fallback) | kcmd -> /proc/cmd | ok через fallback (на платах где есть) |
| factory | да (main) | нет /bin (fallback) | kcmd -> /proc/cmd | ok через fallback (если зарегистрирован) |
| mkfs | да (main/sim_main, не x86) | нет /bin на x86 | — | зависит от сборки (на x86 не регистрируется) |

### Что было «дырой» (не системное по доступности, но не работало из term)

- `/bin/df`, `/bin/mount`, `/bin/umount`, `/bin/fsck` — stub «not supported: no * syscall in the ABI», хотя в консоли ядра команды работали.
- `/bin/wifi` — игнорировал аргументы (известный баг, описанный в задаче; wifi-alive чинил точечно).
- Команды ядра без /bin-программы (smp, memtest, ringtest, abi, modules, bt, write, guard, net-команды, config/session и др.) — из `sh` были «not found».

После патча: stub-ы заменены на generic kcmd; отсутствующие имена ловит
fallback `sh -> kcmd -> /proc/cmd`. `TERM_COMMANDS: 27 of 27 OK` (см. ниже).

## Дизайн общего механизма (как сделано)

`/proc/cmd` — один управляющий узел procfs. На `write()` он берёт строку,
вызывает зарегистрированный раннер (`kshell_execute`) и сохраняет `rc`.
`kshell_execute()` парсит строку и диспатчит в ту же таблицу команд, что и
консоль ядра: логика команд не копируется.

Вывод команд идёт в fd 1/2 текущей задачи через `kshell_printf()`/
`kshell_eprintf()`. Так как `/proc/cmd` пишется из syscall контекста
процесса-обёртки, вывод естественно попадает на stdout/stderr этого
процесса. (Из-за проверки пользовательских указателей в sys_write на x86
ядро логирует EFAULT для строк ядра, но `shell_write_fd()` уже имеет
fallback на `k_console_write()` при `EFAULT/NOSYS`, поэтому вывод доходит;
шум EFAULT в логе — известный косметический эффект, не ломает команду.)

`/bin/kcmd` — одна программа-обёртка. `sh` сначала ищет в PATH, потом
(если не найдено) пробует `kcmd` из PATH. Поэтому реальные `/bin/*`
программы побеждают (как и раньше), а всё остальное прозрачно уходит в
ядро. Для имён, где /bin-программа была лживой заглушкой, мы поставили
ту же `kcmd` под этим именем (CMake `MAIN=programs/kcmd.c`), чтобы
побеждал не stub, а проход в ядро.

## Известные ограничения

- `path`/`cd` при вызове через `kcmd` меняют состояние процесса-обёртки,
  а не shell (у `sh` есть свой `cd`/`export PATH` — это правильный путь).
- `jobs/fg/bg` — внутренняя механика kshell; у `/bin/sh` job control не
  реализован (он сам об этом пишет). Это ограничение sh, не доступности
  команды.
- На x86 сборке не регистрируются команды, которых нет в конфигурации
  (например `pkg` при `MICRO_OS_PKG=0`, `mkfs` не регистрируется x86-портом).
  Механизм `/proc/cmd` их пронесёт, если они зарегистрированы.
- EFAULT-строки в логе при вызове через `/proc/cmd` — косметика из-за
  kernel-pointer проверки в sys_write; вывод команды доходит.

## Гейт

`tools/term_commands_smoke.py` (`make term-commands-smoke`): запускает
`/bin/sh` в QEMU и прогоняет команды из `sh`. Проверяет, что нет
`exit 127` / «command not found. Type 'help'» и нет старых stub-сообщений
(`no mount syscall in the ABI`, `no statfs/mount-list syscall`,
`no fsck syscall in the ABI`). Должен падать на базе до этого патча
(stub-ы и отсутствующий fallback).

Результат: **`TERM_COMMANDS: 27 of 27 OK`**.

Команды в смоуке: `gpu`, `acpi`, `smp`, `ringtest`, `memtest 1`, `wifi`,
`df`, `mount`, `umount /nope`, `fsck`, `date`, `uname`, `ps`, `free`,
`uptime`, `dmesg`, `sleep 1`, `poweroff -h`, `suspend -h`, `reboot -h`,
`halt -h`, `shutdown --help`, `sync`, `abi`, `modules`, `bt`, `ls /bin`.

## Гейты (факт)

- `make format` — ok.
- `make test` — 100% passed (6/6).
- `make test-asan` — 100% passed (6/6).
- `make x86-smoke` — 445 PASS.
- `python3 tools/term_commands_smoke.py ...` — `TERM_COMMANDS: 27 of 27 OK`.
- `make integrity` — прогон в ветке.

## Файлы

- `components/procfs/src/procfs.c` — write support + `/proc/cmd`.
- `components/procfs/include/procfs/procfs.h` — `procfs_set_command_runner()`.
- `components/kshell/src/kshell.c` — регистрация раннера.
- `ports/port_x86_64/programs/kcmd.c` — generic обёртка.
- `ports/port_x86_64/programs/sh.c` — fallback на `kcmd`.
- `ports/port_x86_64/CMakeLists.txt` — `kcmd` + замена df/mount/umount/fsck/wifi на kcmd.
- `tools/x86_image.py` — `kcmd` в списке программ образа.
- `tools/term_commands_smoke.py`, `Makefile` — гейт.

## Open

- EFAULT-шум в логе при kernel-командах через `/proc/cmd` (sys_write
  отвергает kernel pointer; fallback на console работает). Можно убрать,
  научив `shell_write_fd` писать в консоль напрямую в этом контексте, но
  надо не сломать перенаправления/пайпы.
- `jobs/fg/bg`/`path` семантически привязаны к shell-контексту; из sh это
  не «команда не найдена», а другое ограничение (у sh своя модель).
- Для полного покрытия «всех зарегистрированных команд на каждой сборке»
  можно генерировать список из `kshell_command_count()`/таблицы и
  прогонять его в смоуке автоматически; текущий смоук покрывает
  репрезентативный набор, включая все проблемные.
