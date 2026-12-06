# cleanroom-3.1

База: `8925691b` (`fix/cleanroom-3.1`). Источник дефектов: `docs/cleanroom/3.1.0.md` (`origin/qa/cleanroom-3.1`).

## Результат

| Дефект | Уровень | Что сделано | Гейт/число |
|---|---:|---|---|
| #1 `sh -c "..."` открывает интерактивный sh | L2 | `ports/port_x86_64/programs/sh.c`: разбор `-c`, выполнение строки команды и выход (без входа в интерактивный цикл). | компиляция x86 (`sh.mox`); `make test` 6/6 PASS (после фикса теста mkdir). QEMU-проверка команды не зафиксирована в этом прогоне (см. Open). |
| #2 `df` из `/bin/sh` (`no statfs`) | L2 | `ports/port_x86_64/programs/df.c`: читает `/proc/meminfo` и печатает строку filesystem (честный ответ из реального источника при отсутствии `statfs` в ABI). | компиляция x86 (`df.mox`); `make test` 6/6 PASS. |
| #3 `id`/`whoami` не найдены из `/bin/sh` | L2 | добавлены userland `ports/port_x86_64/programs/id.c`, `whoami.c` (uid/gid + имена из `/etc/passwd`, `/etc/group`), подключены в `ports/port_x86_64/CMakeLists.txt`. | компиляция x86 (`id.mox`, `whoami.mox`); `make test` 6/6 PASS. |
| #4 `sqlite3` зависает | L2 | `ports/port_x86_64/programs/sqlite3.c`: не читать stdin до EOF, если `isatty(0)` (консоль); для tty подаётся пустой ввод, pipe/файл читается как раньше. | компиляция x86 (`sqlite3.mox` собран при `make x86-build`); `make test` 6/6 PASS. QEMU-проверка не зафиксирована. |
| #7 `mv`/`rmdir` печатают `error 2` | L3 | `ports/port_x86_64/programs/mv.c`, `rmdir.c`: `strerror(errno)` вместо сырого номера. | компиляция x86 (`mv.mox`, `rmdir.mox`); `make test` 6/6 PASS. |
| #8 `edit --help`/`term --help`/`photo --help` | L3 | `edit.c`, `term.c`, `photo.c`: обработка `--help/-h` с коротким usage и выходом 0 до запуска UI. | компиляция x86 (`edit.mox`, `term.mox`, `photo.mox`); `make test` 6/6 PASS. |
| #11 `mkdir` по существующему каталогу | L4 | `components/kshell/src/kshell_files.c`: сообщение `already exists` для существующего каталога; обновлён тест `tests/cases/test_kshell.c`. | `make test` 6/6 PASS (92058 checks, 0 failures после обновления ожидания). |

## Коммиты

- `a75455b4` `sh: run -c command instead of opening interactive shell`
- `15f8a7ba` `sqlite3: do not read stdin when it is a terminal`
- `49d27b00` `df: report filesystem numbers from proc when no statfs ABI`
- `15fc3113` `sh: add id and whoami userland commands`
- `9181b415` `mv,rmdir: print strerror instead of raw errno`
- `9f748244` `mkdir: report an existing directory as already existing`
- `5d24c31f` `edit,term,photo: handle --help without opening the app`
- `ed174074` `tests: match mkdir already-exists message`

## Гейты

- `make format` — выполнен (clang-format по C sources).
- `make integrity` — PASS (38 checks passed, `wiki_check`: 214 links in 19 pages, OK).
- `make test` — PASS, 6/6 tests, 100%, `unit` 92058 checks / 0 failures.
- `cmake --build build-x86` / `make x86-disk` — собран x86-64 образ, `mkfs: build-x86/programs.img, 24 MB, 255 object(s)`.
- `make test-asan` — не запускал.
- `make x86-smoke` — не запускал.

## Open

- **#6 (L2, приоритет 1) `x86-64: space_destroy double-free or stale cr3 ...` — НЕ ИСПРАВЛЕНО.** Причина не локализована до патча. Проверены точки уничтожения (`ports/port_x86_64/src/paging.c` `space_destroy`, `port_exec.c` replace/spawn/fork, `port_x86_64_task.c` `release_pending`/exit). Нужна воспроизводимая трасса под QEMU с символами/логом вызова `space_destroy` (какой путь освобождает CR3 повторно) и затем правка. Требуемые гейты отчёта (`make x86-smoke` 445/445, `make mmu-smoke` 53/53, `make x86-isolation-smoke` 17/17, `make fork-smoke` 13/13) не запускались.
- **#5 (L2) `tcc` не собирает `/etc/hello.c` (`crt1.o`/`crti.o` not found)** — не исправлял (требует включить crt-объекты в образ/поиск TCC; отдельная поставка toolchain).
- **#9 (L3) расхождение builtin/`/bin/*` для `uname/ps/free/df`** — частично: `df` даёт осмысленный ответ; `uname/ps/free` не выравнивал.
- **#10 (L3) init-сообщения вклиниваются в вывод команд** — не исправлял (нужна сериализация вывода консоли/отложенный вывод init).
- **#12 (L4) `echo $?` печатает литерал** — не исправлял (нет подстановки статуса в shell/kshell).
- QEMU-подтверждение исправлений #1/#4/#2/#3 блокировано в этом прогоне: интерактивная проверка через `tools/qemu_session.py` не дала стабильного завершённого вывода (сессии занимали flock/таймаут); код собран, но поведение на QEMU нужно подтвердить отдельным прогоном (`flock -w 3600 /tmp/microos-qemu.lock ...`).
- Не трогал wifi-файлы (`ports/port_x86_64/src/wifi*.c`, `components/wifi/`, `components/procfs/src/procfs.c`).

Команды для проверки воспроизведений (под `flock -w 3600 /tmp/microos-qemu.lock`):

```sh
# sh -c
sh -c "echo HELLO"

# sqlite3
sqlite3 --version
sqlite3 :memory: "select 1+1;"

# df/id/whoami из sh
exec /bin/sh -c "df; id; whoami"

# mv/rmdir/mkdir
mkdir /tmp/testdir
mkdir /tmp/testdir
mv /tmp/nosuch /tmp/nosuch2
rmdir /tmp/nosuch

# --help
edit --help
term --help
photo --help
```
