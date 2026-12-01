# gfx3d corpus

Golden images and vectors for the gfx3d software rasterizer (plan-gpu.md).

- `cube.ppm`, `sphere.ppm`, `plane.ppm`, `tex_*.ppm` — golden rendered scenes,
  compared byte-for-byte by the gfx3d tests.
- `math.txt` — fixed-point math vectors.
- `demo3d_frame0.ppm` — deterministic frame 0 of `/bin/demo3d` (1280x800,
  angle 0, fixed texture/camera), **cropped to the compared 200×100 top-left
  region** (60 KB). The x86-3d-smoke gate compares this crop against the same
  region of the live screendump; the full frame is deterministic but only the
  compared crop is stored in the corpus.
