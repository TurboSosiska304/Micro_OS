# TJpgDec

TJpgDec R0.03 by ChaN (http://elm-chan.org/fsw/tjpgd/00index.html),
vendored for `/bin/photo` in Micro OS.

Files come from the upstream `tjpgd3.zip` archive: `tjpgd.c`, `tjpgd.h`,
`tjpgdcnf.h`. `tjpgdcnf.h` is configured for this tree: RGB565 output
(`JD_FORMAT=1`) and 32-bit optimization (`JD_FASTDECODE=1`).

License: ChaN's permissive license, see `LICENSE`. Source redistributions
retain the copyright notice in the source files.
