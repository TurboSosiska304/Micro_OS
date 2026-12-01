# The GPU track: 3D by 3.0

* The owner's instruction of 30 November 2026: the GPU work goes **in parallel**
  with 2.6, 2.7 and 2.8, so that 3.0 can keep the promise of 3D.
* 3.0 already carries the lane `S1 GPU after software 3D` in
  [`plan-3.0.md`](plan-3.0.md): the software reference comes first, and a device
  has to match it. This file is that track in full.

## The one criterion of the track

The track is done when this sentence is true and proven by a gate:

> a program draws a textured, depth-tested scene of at least a thousand
> triangles at 640x400, the host port and the x86-64 machine of QEMU produce the
> **same** frame for the same scene, and the frame of QEMU is produced at no
> less than 15 frames per second.

"Same" means a golden image in `tests/corpus/` and a test that compares the
frame byte for byte; "15 frames per second" is measured by the gate and printed,
not estimated.

## Why software, and why now

The machine of this system is `x86-64` in QEMU and the host process; neither
has a 3D engine the kernel may talk to. `docs/roadmap.md` (K11) says what the
screen of x86-64 is: a linear framebuffer of RGB565 through Bochs VBE, not a
GPU, and a driver of a real card is not promised. So the 3D of 3.0 is a
**software rasterizer** that any port can run, and a device - `virtio-gpu` in
QEMU, a card on a real machine - is an accelerator that must produce the same
picture, never a separate path with its own bugs.

The track starts in 2.6 and not in 3.0 because the rasterizer needs three
things the releases of 2.6-2.8 are building anyway: a frame that can be
presented without tearing, a userland that can run a program that is a file
(2.7), and a gate that measures frames instead of guessing.

## Lanes

A lane is done when its gate is green with numbers. A GPU lane never blocks a
release lane: it lands when it is ready, and the release goes on without it.

| Lane | When | Work | Gate |
|---|---|---|---|
| **G1 The frame** | 2.6 | Double buffering in `kernel/fb_ops.h`: a program draws into the back buffer and the port presents it; a fence the program can wait on. The software path stays the reference. | `make x86-fb-smoke`: a full 1280x800 frame presented N times, every present complete, no torn line; the host copy of the frame identical to the device frame. |
| **G2 The math** | 2.6 | A fixed-point island: `vec3`, `vec4`, `mat4`, the clip of a homogeneous point, no `libm`, no floating point in the kernel. | Host test against `tests/corpus/vectors.txt`: every product, inverse and clip against the fixed numbers of the corpus. |
| **G3 The rasterizer** | 2.7 | `lib3d` for a user program: triangle setup, edge functions, a z-buffer, flat and Gouraud shading, back-face culling. | Golden images on the host: a cube, a sphere of 960 triangles, a plane; the frame of a fixed scene equals the corpus image. |
| **G4 The texture** | 2.7 | Textures with point sampling and wrap modes, the near plane cut, perspective-correct interpolation along a scanline. | Golden images of a textured cube at three camera angles; the perspective error of a long quad under one pixel column. |
| **G5 The program** | 2.8 | `/bin/demo3d`: a rotating textured cube rendered by `gfx3d` and presented through `/dev/fb0`, animated, Esc from `/dev/input0`. The program is a file in `/bin`, not a built-in. | `make x86-3d-smoke`: the program runs by name, reports triangles/size/frames/ms/fps, and frame 0 matches the cropped golden (200×100). Fact after the rasterizer took the division out of the pixel (1 December): **12 triangles, 17.8 fps at 1280×800 and 28.5 fps at 640×400 in QEMU**, 198 fps and 745 fps on the host, the golden frames unchanged to the pixel. The speed half of the criterion is met and passed; the **1000 triangles** of it is not, so G5 stays open on the count. |
| **G6 The reference** | 2.9 | The software rasterizer is the reference of the device: `virtio-gpu` 2D copy and fill through `kernel/fb_ops.h`, and the picture compared with the software one. | A scene drawn twice - software and device - compared byte for byte; a device that disagrees is a failure, not a slower path. |
| **G7 The real card** | 3.0 | A card of a person's machine, Intel first and AMD beside it, through the same frame contract; the driver is a port, the picture is compared with the software reference. | The same scene on the card and in software, byte for byte, on an Intel machine; the AMD machine repeats the gate when one is at hand. |

The order is the dependency: G3 without G1 tears, G4 without G2 has no depth,
G5 without a program that is a file (2.7 P1/P3) is a built-in, and G6 without
G3 has nothing to compare against.

## Where the pieces live

* `kernel/fb_ops.h` - the contract of a frame. It grows a present and a fence;
  it does not grow a triangle. The kernel knows nothing about a rasterizer.
* `components/gfx3d/` (new, userland) - the rasterizer: fixed-point math, the
  clip, triangle setup, the z-buffer, the textures. It is a library a program
  links, and it has no port-specific code.
* `tests/corpus/gfx3d/` - the scenes and the golden frames. A scene is a small
  text file (vertices, indices, camera, texture), so a person can add one
  without a tool.
* `ports/port_x86_64` and `ports/port_host` - the frame: the framebuffer of the
  port, the present, the clock the animation reads. The host port presents into
  a file; that is how a golden image is made on a machine without a screen.

## The machines: Intel first, AMD beside it

The owner's rule of 30 November 2026: the GPU work is written for **both Intel
and AMD from the start, and Intel goes first**. The owner's own machines are
Intel, so Intel is where a gate can be run and where a driver is measured; AMD
is the second target whose gate runs when a machine with the card is at hand.

What that means in practice, and what keeps it from being a promise nobody can
keep:

* the frame contract and the rasterizer are vendor-neutral: nothing in
  `kernel/fb_ops.h` or `gfx3d` names a vendor, a register or a BAR;
* a driver is a **port**, one file of its own under `ports/`, and it may only
  fill, copy and present a frame - never draw a triangle differently;
* the first real driver is Intel (G7), because that is the machine the gate
  can run on; AMD follows the same contract and the same golden images, and a
  lane that works only on one vendor is not "the GPU", it is that vendor's
  port;
* a vendor whose driver is absent still gets the software reference: the
  machine boots, the scene is drawn, and only the frames per second differ.

## What is not in this track

* no shaders, no OpenGL and no GLES compatibility: a program of this system
  calls `lib3d`, and the promise is the picture;
* no 3D on the board: the ESP32 is a compatibility port (ADR 0018), and a
  software rasterizer of this size does not fit its memory;
* no GPU in the kernel: the contract passes a frame, and the device behind it
  is a port, not a piece of the kernel.

## The risk, named

The frame rate of QEMU's TCG is the honest risk of the promise: a scene that is
smooth on the host may be slow in the emulator. The gate measures frames per
second and fails below 15; when it fails, the answer is a cheaper rasterizer
(scanline spans, no per-pixel divide), not a smaller scene and not a quieter
number.

## Why Mesa is not a port, and not "a small correction"

The question comes back every few months - can we take Mesa and "slightly
adjust" it instead of writing our own 3D - so it is answered here once, with
the numbers. **Mesa is a library of the user, not a driver of the kernel**: it
speaks to the kernel through the `ioctl` of DRM. Putting it "into the kernel"
would mean putting the C library, the shader compiler and the driver there too.

| what Mesa needs | what this machine has | the gap |
|---|---|---|
| a DRM driver: GPU memory (GEM, VRAM, GGTT), a **command ring**, fences, GPU interrupts, context save and restore | a plane, a GGTT slot and a flip; **no command ring at all** | i915 is hundreds of thousands of lines; a minimal render-only ring driver is 20-50 thousand |
| an address space of hundreds of megabytes (buffers, shaders, textures) | the arena of a program is **96 MiB** (`0x10000000..0x16000000`) | the window and the page tables have to grow first |
| a C library with threads, TLS, atomics, `mmap`, `ioctl`, `dlopen`, the maths | a subset, no real threads, no dynamic linker | large but finite |
| **libdrm** (the wrappers of the ioctl) | nothing | a port, or a replacement |
| a compiler of shaders (NIR to the ISA of Gen9 or of GCN) | nothing | the heart of Mesa, about a million lines |
| a licence that fits | the tree is MIT, and copyleft arrives only as a package outside it (ADR 0025) | the port lives outside the tree, like the GPL utilities |

The realistic order, if hardware 3D is ever wanted:

1. the ring and the model of GPU memory (neither exists today) - this is what
   turns "the device shows a frame" into "the device draws a frame";
2. a libdrm-like layer over it;
3. Mesa as a package of its own, on a userland that has threads and a linker.

Until step 1 exists, "Mesa" is not a shortcut but a different project. What the
tree does instead is the fixed-function half - blit, fill, scale, format
conversion, flip without a copy - which is what a photograph and a video need,
and which needs no shader at all.

## The device computes (G8-G10)

The arithmetic of the UHD 620 is not the problem: 24 execution units, seven
threads of eight lanes each, near a gigahertz - about 192 lanes at once, and a
hundred thousand operations are roughly a microsecond of raw work. What is
missing is **the way to give the device work**. None of the steps below needs
Mesa and none needs a compiler of shaders: a fixed kernel is a few dozen
instructions.

| Gate | What it proves | Rough size |
|---|---|---|
| **G8 the ring answers** | a ring buffer with an empty batch, a `PIPE_CONTROL`, and the device writes a word into memory that the CPU reads back | 2-4 thousand lines |
| **G9 the first kernel** | `y[i] = a*x[i] + b` over 100 000 elements in EU machine code, written by hand; the array is compared with the CPU, byte for byte | 1-2 thousand lines |
| **G10 the scale** | ten million elements, the microseconds reported, the speed-up against the CPU measured | the same code, a bigger array |

The gate of G9 prints one sentence and it is the whole promise of the track:

```
gpu: 100000 ops in 38 us (cpu 2.41 ms), 63x, result identical
```

A result that is fast but not identical is a red gate. The order of the work is
the order above: the ring is the door, and without it every number about "the
GPU computes" is a story. This is the terrain of 4.x, after the fixed-function
half of 2.9-3.0; AMD needs a separate path (its own ISA and PM4 packets) and
comes later still.
