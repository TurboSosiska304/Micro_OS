# cleanroom-3.1

База: `8925691b` (`fix/cleanroom-3.1`). Источник дефектов: `docs/cleanroom/3.1.0.md` (`origin/qa/cleanroom-3.1`).

## Результат

| Дефект | Уровень | Что сделано | Гейт/число |
|---|---:|---|---|
| #6 `space_destroy double-free or stale cr3 ...` | L2 | `ports/port_x86_64/src/paging.c`: повторный destroy по уже очищенному (allocated, PTE_PRESENT==0) PML4 стал идемпотентным (тихий return); настоящий stale (unallocated) по-прежнему логируется. Устраняет повторный free/спам; первопричина двойного вызова до конца не локализована. | В QEMU-проверках после фикса `SPACE_DESTROY_WARNINGS=0` (3 прогона: confirm_fix/check_fix2/check_cr3). `x86-smoke` 445/445 PASS, `mmu-smoke` 53/53 PASS, `x86-isolation-smoke` 17/17 PASS, `fork-smoke` 13/13 PASS. |
| #1 `sh -c "..."` открывает интерактивный sh | L2 | `ports/port_x86_64/programs/sh.c`: разбор `-c`, выполнение строки команды и выход. | QEMU: `sh -c "echo HELLO"` -> `HELLO`, возврат в prompt (OK). |
| #4 `sqlite3` зависает | L2 | `ports/port_x86_64/programs/sqlite3.c`: не читать stdin до EOF при `isatty(0)`; для tty пустой ввод. | QEMU: `sqlite3 --version` -> версия (OK); `sqlite3 :memory: "select 1+1;"` -> `2` (OK). |
| #2 `df` из `/bin/sh` | L2 | `ports/port_x86_64/programs/df.c`: читает `/proc/meminfo` и печатает строку filesystem. | QEMU: `exec /bin/sh -c "df"` -> `df: / filesystem: ...` (OK). |
| #3 `id`/`whoami` не найдены из `/bin/sh` | L2 | добавлены `ports/port_x86_64/programs/id.c`, `whoami.c` (+ CMakeLists) и внесены в `tools/x86_image.py` PROGRAMS. | QEMU: `exec /bin/sh -c "id"` -> `uid=0 gid=0 ...` (OK); `exec /bin/sh -c "whoami"` -> `root` (OK). |
| #5 `tcc` не собирает `/etc/hello.c` (`crt1.o/crti.o` not found) | L2 | `tools/x86_image.py`: в образ добавлены `/usr/lib/crt1.o` (=crt0) и пустые `crti.o`/`crtn.o`. Ошибка «crt*.o not found» устранена. | QEMU: `ls /usr/lib/crt1.o,crti.o,crtn.o` существуют; `tcc -vv` находит crt1/crti и заголовки. **Но** `tcc -c -o /tmp/h.o /etc/hello.c` и `tcc -o /tmp/h /etc/hello.c` завершаются exit 1 без сообщения, `/tmp/h(.o)` не создан (гейт `tcc -o /tmp/h /etc/hello.c && /tmp/h` НЕ пройден). |
| #7 `mv`/`rmdir` печатают `error 2` | L3 | `ports/port_x86_64/programs/mv.c`, `rmdir.c`: `strerror(errno)`. | компиляция x86 (`mv.mox`,`rmdir.mox`), `make test` PASS. |
| #8 `edit/term/photo --help` | L3 | `edit.c`, `term.c`, `photo.c`: обработка `--help/-h`, usage, exit 0. | компиляция x86 (`edit.mox`,`term.mox`,`photo.mox`), `make test` PASS. |
| #9 расхождение builtin/`/bin/*` (`uname/ps/free/df`) | L3 | `uname.c`: вывод как у kshell (`name version arch`). `free.c`: формат `heap:` как у kshell. `df` ранее переведён на `/proc/meminfo`. `ps` не выравнивал. | QEMU: `exec /bin/sh -c "uname"` -> `MicroOS 3.1.0 x86_64` (OK); `exec /bin/sh -c "free"` -> `heap: ...` (OK); `df` (OK). |
| #11 `mkdir` по существующему каталогу | L4 | `components/kshell/src/kshell_files.c`: `already exists` + обновлён тест. | `make test` 6/6 PASS (92058 checks, 0 failures). |

## Коммиты

- `a75455b4` `sh: run -c command instead of opening interactive shell`
- `15f8a7ba` `sqlite3: do not read stdin when it is a terminal`
- `49d27b00` `df: report filesystem numbers from proc when no statfs ABI`
- `15fc3113` `sh: add id and whoami userland commands`
- `9181b415` `mv,rmdir: print strerror instead of raw errno`
- `9f748244` `mkdir: report an existing directory as already existing`
- `5d24c31f` `edit,term,photo: handle --help without opening the app`
- `ed174074` `tests: match mkdir already-exists message`
- `36d59629` `x86-64: make space_destroy idempotent for repeated free`
- `aa28323b` `uname,free: align userland output with the kernel shell`
- `19c1b951` `x86-64: ship crt objects and id/whoami in the disk image`
- (этот отчёт — отдельным коммитом)

## Гейты

- `make format` — выполнен.
- `make integrity` — PASS (38 checks passed, `wiki_check`: 214 links in 19 pages, OK).
- `make test` — PASS, 6/6 tests, 100%, unit: **92058 checks / 0 failures**.
- `make test-asan` — PASS, 6/6 tests, 100%.
- `make x86-smoke` — **PASS, 445/445** (`OK: 445 check(s) passed`, `RESULT: PASS`).
- `make mmu-smoke` — **PASS, 53/53**.
- `make x86-isolation-smoke` — **PASS, 17/17**.
- `make fork-smoke` — **PASS, 13/13**.
- `make x86-disk` — образ собран (`24 MB, 260 object(s)`).

## Поведенческое подтверждение (QEMU)

`flock -w 3600 /tmp/microos-qemu.lock ... tools/qemu_session.py`:
- `sh -c "echo HELLO"` -> `HELLO` + возврат prompt: OK.
- `sqlite3 --version` -> версия; `sqlite3 :memory: "select 1+1;"` -> `2`: OK.
- `exec /bin/sh -c "df"` -> строка filesystem: OK.
- `exec /bin/sh -c "id"` -> `uid=0 gid=0 ...`; `exec /bin/sh -c "whoami"` -> `root`: OK.
- `exec /bin/sh -c "uname"` -> `MicroOS 3.1.0 x86_64`; `exec /bin/sh -c "free"` -> `heap: ...`: OK.

## Open

- **#5 `tcc` не компилирует `/etc/hello.c` — НЕ ЗАКРЫТ полностью.** crt1.o/crti.o/crtn.o теперь в `/usr/lib` (ошибка «crt*.o not found» ушла, `tcc -vv` видит crt/headers). Но компиляция (`tcc -c -o /tmp/h.o /etc/hello.c`, `tcc -o /tmp/h /etc/hello.c`) завершается exit 1 без сообщения об ошибке, объект/бинарь не создаётся. Причина глубже (порт tcc/MOX линковка/кодогенерация) — нужна отдельная отладка tcc.
- **#6 root-cause двойного destroy не доказан.** Симптом закрыт идемпотентностью (warning не печатается, повторный free не происходит); smokes 445/53/17/13 проходят. Но источник второго вызова не найден трассой — остаётся техдолг.
- **#9 `ps` builtin/`/bin/ps` формат** не выравнивал (только uname/free/df).
- **#10 init-сообщения вклиниваются в вывод** — не исправлял (нужна сериализация/буферизация вывода init относительно консоли).
- **#12 `echo $?` печатает литерал** — не исправлял (нет подстановки статуса в kshell/sh).

Не трогал wifi-файлы (`ports/port_x86_64/src/wifi*.c`, `components/wifi/`, `components/procfs/src/procfs.c`).
