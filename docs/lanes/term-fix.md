# Lane: term-fix

## Что сделано

Починен путь `program -> /proc/cmd -> kshell`, из-за которого вывод команд
в `term` (wm, pty) пропадал.

Причина (строка/функция): `components/kshell/src/kshell.c`, `shell_write_fd()`
писал вывод через `microos_write(fd, ...)`, а при вызове из обработчика
syscall (контекст `write_cmd()` в procfs) `ksys_write` отвергает указатель
ядра как пользовательский (`-KERR_FAULT`). `shell_write_fd()` ловил `EFAULT`
и уходил в `k_console_write()` — то есть в последовательную консоль ядра,
мимо stdout процесса и мимо pty окна `term`. Поэтому в `term` команды
молчали, а в serial-консоли тот же вывод был виден.

Фикс:
- `components/kshell/src/kshell.c`, `components/kshell/include/kshell/kshell.h`:
  добавлен режим захвата вывода (`kshell_capture_begin/end`,
  `kshell_execute_captured`). В режиме захвата `shell_write_fd()` складывает
  байты в буфер и не пишет ни в fd, ни в `k_console_write()`.
- `components/procfs/src/procfs.c`, `components/procfs/include/procfs/procfs.h`:
  `write_cmd()` выполняет команду через захват и сохраняет результат как
  `rc=<N>\n<captured output>`; `read_cmd()` отдаёт этот текст. Буфер
  увеличен до 2048.
- `ports/port_x86_64/programs/kcmd.c`: читает `rc=...` и пишет захваченный
  вывод в свой stdout (fd 1), поэтому он попадает в pty `term`.
- `tools/term_gui_smoke.py`: гейт «тот же stick.img + wm + Alt+T + команды в
  term + screendump». Сравнивает кадр до Enter и после выполнения; падение =
  текст не появился (diff пикселей ниже порога).

## Почему прежний гейт не поймал

`tools/term_commands_smoke.py` гонял команды через `/bin/sh` в
последовательной консоли (`qemu_session`, `-nographic`), а не через `term`
внутри wm и не на `build-uefi/stick.img`. В консоли вывод, утёкший в
`k_console_write()`, всё равно виден на serial, поэтому гейт был зелёным.
Итоговый гейт должен проверять ровно тот артефакт, который передаётся
(`build-uefi/stick.img`, sha256), загруженный в desktop, с командами,
набранными в `term`; доказательство — `screendump`, а не `exit 0`
(см. AGENTS.md «A handover image is tested as it is»).

## Гейты

- `make test` — PASS (100%).
- `make test-asan` — (в работе/не гнался здесь; см. итог ниже).
- `make x86-smoke` — (в работе).
- `make integrity` / `make format` — format применён.
- `tools/term_gui_smoke.py` (stick + wm + Alt+T + screendump) — см. итог ниже.

## Статус

Ветка: `fix/term-commands`. Коммит(ы): см. `git log --oneline -5`.
Push: (будет указан после пуша).
