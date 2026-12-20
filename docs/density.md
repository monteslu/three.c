# Surface elements from a density field

Available from v0.187.92. Use a volume for terrain with multiple surfaces
above a point, such as a rock shelf. Sample your signed field once on the
CPU and cache a list of oriented surface elements (surfels) for each block.
The extractor has no renderer dependency and makes no allocations.

## Extract a block

```c
#include <math.h>
#include "three.h"

static float samples[17*17*17];
static t3_surfel elements[16*16*16];

int rock_shelf(void) {
  for (int z=0; z<=16; z++) for (int y=0; y<=16; y++) for (int x=0; x<=16; x++) {
    float u=(x-8)/7.f, v=(y-9)/2.f, w=(z-8)/5.f;
    float shelf=u*u+v*v+w*w-1;
    float pillar=(x-4)*(x-4)+(z-8)*(z-8)-4.f;
    samples[x+17*(y+17*z)]=fminf(shelf,fmaxf(pillar,y-9.f));
  }
  return t3_density_surfels(samples,17*17*17,16,elements,16*16*16);
}
```

Pass 1 to 128 cells per side and exactly `(cells+1)^3` finite floats.
Use negative values inside and zero or positive values outside. Adjacent
blocks share a lattice face. Compute shared samples from identical global
integer coordinates to avoid discrepancies. Keep the block origin separate.
Subtract the camera origin in high precision before converting to float.

The return value is the total number of sign-changing cells. A null output
counts them. A short buffer gets the first `capacity` results in x-fastest
order. Compare the return value with capacity before drawing. Invalid inputs
return -1 without modifying output. Use separate input and output buffers.

## Spread a block across frames

From v0.187.93, `t3_density_surfels_range` can process a slab as soon as
its last sample plane arrives. Keep the full lattice allocated. For cell
layers `[first_z, end_z)`, fill the sample planes from `first_z` through
`end_z` inclusive. The last plane is also the first plane of the next
slab. Other planes may still be uninitialized. Each output retains the
full block's cell index and position.

For the 16-cell example above, keep `written` and `first_z` between ticks.
Reset both to zero when changing blocks. Once two more cell layers have
been sampled, call this function.

```c
static int append_layers(int first_z, int written) {
  int room=16*16*16-written;
  int n=t3_density_surfels_range(samples,17*17*17,16,first_z,first_z+2,
                                 elements+written,room);
  return n<0 || n>room ? -1 : written+n;
}
```

Check the return value before advancing. A nonnegative result is the new
total written by this example. Process only the newly added elements for
lighting, then advance `first_z` by two. After eight calls in increasing
order, the result matches one full extraction. The API itself reports
the crossing count for just that call, including elements beyond capacity.
Equal bounds return zero. Reversed or out-of-block bounds, a wrong lattice
size or a nonfinite sample in a required plane return -1 without writing.

## Interpret the surface

Each record carries the cell index, the mean of its interpolated edge
crossings, a unit normal toward increasing density and a radius covering
the cell projected onto the tangent plane. Multiply center and radius by
the same cell size. At a stationary point the steepest crossing edge
supplies a fallback direction. The mean need not lie on the exact surface.
Multiple sheets in a single cell may merge. A feature with no sign change
at the corners is invisible. Refine the grid for thin details.

The [draw example](../test/test_density_views.c) orients instanced opaque
discs using these normals. It compares six 256 × 256 silhouettes with an
analytic sphere on GLES and WebGPU. The test allows a two-pixel boundary
band and up to 630 differing pixels per view. The discs are triangle fans.
This provides a coverage reference for future GPU implementations.
Gaussian blending, GPU generation and streaming are outside this API.

## Verify a change

After `./build.sh`, run the CPU checks with the following commands on Linux.

```sh
cc -std=c99 -O2 -I include test/test_density.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/density
./build/density
```

The test covers all 256 sign masks, invalid samples, two faces of a slab,
analytic sphere error and matching results when a volume is split into
eight blocks. The full test suite includes the draw example on both backends
when built with WebGPU.

## Explore Wind Arch in WebGL 2

With Emscripten 4.0.18 and Node 24 in PATH, run these commands from the
repository root.

```sh
sh examples/density/build.sh
node test/density-web.mjs
```

Open `build/density-web/arch.html` directly in a browser. Drag to rotate,
scroll to zoom and select Reset to return to the front. Look through the
opening and check that the shadow stays on the floor as the view moves.
The offline test checks the ceiling, floor and roof and compares two
complete generations before any browser processing.

[arch.c](../examples/density/arch.c) samples the scalar field in blocks
of 32 cells, estimates smoother normals with the same field and bakes
sun visibility at load time. [The viewer](../examples/density/arch.html)
uses raw WebGL 2 to submit the 32-byte records as a single instanced
draw. Each quad is trimmed to a disc in the fragment shader. The canvas
is limited to 1280 × 720 and redraws on demand. Discs can be visible
along sharp edges at close range. This finite model has fixed detail
and lighting. It needs neither WebGPU nor a server.
