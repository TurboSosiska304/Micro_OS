# "First light": the bar of the first public appearance

The owner's list, written down so it does not drift: the first appearance happens
when the machine can show four things **by itself**, on the metal, in front of a
person:

1. **WiFi works** - the radio associates and the machine has a lease.
2. **YouTube plays on the OS.**
3. **A hundred thousand calculations run on the GPU.**
4. **The project's own site opens on the OS, and the presentation video plays
   on it.**

This file says what each of them really costs, because three of the four are
weeks-months and one is a different project.

## Honest sizes

| # | What it really needs | Size |
|---|---|---|
| 1 | W5-W7 of `autopilot/WIFI_LANE.md`: scan, association, WPA2-PSK, DHCP over the radio. The door and ALIVE are the front half | months of one lane, and the metal is the judge |
| 2 | **A browser**: an HTML parser, CSS, layout, a JavaScript engine, a network stack with TLS, and video decoding (H.264/VP9). None of it exists; the arena of a program is 96 MiB and the JS of one page is megabytes | years - this is not a lane of a release |
| 3 | G8 (the command ring answers) and G9 (`y[i] = a*x[i] + b` over 100 000 elements in EU machine code), then G10 (ten million, the microseconds, the parity with the CPU) | weeks-months, after the fixed-function half |
| 4 | A renderer for the subset of HTML our own page uses (headings, paragraphs, links, images through TJpgDec), and a player that decodes MJPEG frames into a surface and presents them - the decoder and the present path already exist | weeks |

## What "YouTube" can mean, in order of honesty

* **YouTube itself**: no. It needs the browser of item 2, and that is a project
  of years with a team.
* **A video from the internet, in a window, decoded by us**: yes, and it is
  nearly the same demonstration to a person - our HTTP client fetches a file,
  our MJPEG player decodes it, the frame goes through the present path. The
  source can be any server we control, including our own page.
* **The presentation video playing on the machine**: yes, and this is item 4
  anyway.

So the bar proposed for the first appearance keeps three items as they are, and
replaces "YouTube" with "a video from the network, decoded and shown by the
machine" - the same picture to the audience, and a project that can be finished
instead of a browser that cannot be finished in a year.

## The order that gets there

1. `?2` the desk does not lag (in work: `fix/wm-damage`).
2. `?3` the photograph in tens of milliseconds, and the MJPEG player on top of
   it (the same decoder, a loop instead of one frame).
3. A subset HTML renderer for our own page, with images.
4. `?5` install to the disk and boot from it (in work: `feature/installer`).
5. G8/G9 the device computes a hundred thousand operations, parity with the CPU.
6. W5-W7 the radio.
7. The presentation itself: the video recorded **on the machine**, the page
   served **by the machine**, the numbers printed by the machine.

A release may ship with any of these still open; the first appearance does not
happen until the four are true, and each of them is proven by a number, not by a
promise.

## Why a browser is not a kilo port

`kilo` is a thousand lines: `read`, `write`, ANSI escapes, and a file. The
browser is not "a bigger kilo" - the size of the code is not the wall, the
surface of the machine it stands on is:

| what any browser needs | what this machine has |
|---|---|
| threads (TLS, curl, rendering pipelines) | no real pthreads |
| a large heap per page (a heavy page is hundreds of MiB) | the arena of a program is 96 MiB |
| `dlopen`, `iconv`, locale, `poll` over many fds | a libc subset; dynamic linking does not exist |
| a toolkit (windows, fonts, images) | `components/ui` and a 5x7/Spleen bitmap font, ours |
| TLS | mbedTLS is in the tree - the one piece that is ready |
| a JavaScript engine, to run YouTube | nothing; QuickJS is ~60k lines by itself, and YouTube asks for DOM, CSS layout and H.264/VP9 on top |

What is realistic, in order:

1. **our own renderer for the subset of HTML our page uses** (headings,
   paragraphs, links, images through TJpgDec): a few thousand lines, fits the
   arena, needs no threads - weeks, and it is enough for "the project's site
   opens on the machine";
2. **a text browser port** (`links`/`elinks`: no images, no JS, renders a page
   as text on our console): a real port - termcap or a shim over our console,
   mbedTLS, file and socket layers, and the tests - months, and a good
   achievement ("the machine browses the web, in text");
3. **Dillo** (images, a CSS subset, no JS): plausible with a shim of its toolkit
   over `components/ui`, but it needs fonts, image decoders and a heap the
   arena may not hold; months to a year;
4. **YouTube in any of them**: no. Even a full Dillo or links cannot play it,
   because the wall is not the browser's size but the JavaScript engine and the
   video pipeline behind it.
