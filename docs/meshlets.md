# Ordered meshlets

Available from v0.187.73. Each cluster holds up to 64 distinct vertices
and 128 consecutive triangles. Packing never changes triangle or corner
order. Spatially coherent source order gives tighter bounds.

## CPU queries

Pass one material range per call. Units are index elements or, without an
index, vertices. Supply the actual range after intersecting with draw limits.
The builder accepts float32 XYZ positions and optional uint16 or uint32
indices. It returns NULL on an empty or invalid range, incomplete triangles,
out-of-range indices, nonfinite referenced positions or allocation failure.

```c
t3_meshlet_set *s = t3_meshlets_build(geometry, first, count);
if (s) {
  t3_frustum f;
  t3_frustum_from_matrix(&f, &model_view_projection);
  uint32_t ids[256];
  uint32_t visible = t3_meshlets_visible(s, &f, ids, 256);
  /* Consume the first min(visible, 256) IDs or allocate visible entries and retry. */
  t3_meshlets_free(s);
}
```

The set owns its arrays and does not reference the geometry. Rebuild it
after edits. Bounds describe static base positions. Deformed meshes need
bounds that account for their animation. The root at node zero covers the
whole range. Each internal node's left child follows it, the right child
starts at the left child's escape index. An escape index skips a subtree.
For meshlet `m` and source element `i` in its range, the original vertex is
`s->vertices[m.vertex_offset + s->indices[i - s->first]]`.

## WebGPU

```c
t3_renderer_set_triangle_culling(renderer, 2048);
t3_renderer_set_meshlet_culling(renderer, true);
```

The first call sets the minimum triangle count per eligible draw. The second
opts into variable clusters for full ranges. The renderer builds its own
cache keyed by attribute identity, version and packing mode. Increment the
attribute version after modifying its data. The CPU hierarchy is for queries.
The GPU tests a conservative sphere per meshlet, tests individual triangles
in surviving groups and emits ordered indices for indirect draws. It uses
the source vertex and index buffers directly. Subranges keep the fixed
tile path. Budget or buffer limits can fall back to individual triangle
tests or ordinary draws. GLES is unchanged.

Check `t3_renderer_info(renderer)->meshlets_tested` alongside
`triangle_cull_draws`. Measure both warm frames and initial preparation.
A meshlet costs two 16-byte records in the GPU arena and may leave lanes
idle, especially with little vertex reuse. The default remains fixed tiles.

## Reject hidden parts of a mesh

From v0.187.77, call `t3_renderer_set_meshlet_occlusion(renderer, true)`
alongside both switches above and supply a conservative perspective depth
grid with `t3_renderer_set_occlusion`. Use the original camera and a depth
grid of farthest view distances in metres. Mark sky and holes with 1e30.
Refresh the grid when the view changes and clear it when occluders move.

The compute pass projects each cluster sphere through the grid's original
view and the object's current transform. With a stationary eye it tests up to
four cells of a maximum-depth pyramid. From v0.187.91, when eye travel
requires extra padding, the shader finds the nearest depth in cells covering
the projected rectangle. It uses that depth to widen the rectangle for
motion, then checks the farthest depth across the widened area. Each lookup
covers at most 4 by 4 cells. This keeps nearby objects elsewhere on screen
from forcing a large margin across the whole scene. Moving views pack both
minimum and maximum depths into the same table. A cluster
survives if any cell could see it. A sphere crossing the eye, outside the old
view or covering more than a quarter of it also survives the depth test.

The renderer reuses the CPU pyramid and uploads whole levels into spare
space in the draw table. Large tables get coarser levels or skip this test.
No new storage binding or GPU readback is required. The opt-in applies to
frustum-culled meshes on the matching camera. A stale moving occluder can
hide newly visible surfaces. Leave the switch off for unreliable grids.

`t3_renderer_info(renderer)->meshlets_hiz` counts clusters submitted with
depth data. It does not count rejections. Run `test_triangle_cull` with
`T3_TEST_MESHLETS=1` to check the actual indirect counts and pixel equality
for a partly covered mesh, an opening, camera travel and a camera mismatch.

## Pick a level by projected error

From v0.187.78, `t3_lod` can use a pixel budget. Add child objects in
distance order as usual. Supply their simplification errors in local units,
starting with zero for the original mesh. Use one sphere enclosing all
levels in the parent LOD's coordinates.

```c
float errors[] = { 0, 0.01f, 0.04f };
t3_sphere bounds = { { 0, 0, 0 }, 2.0f };
bool configured = t3_lod_set_errors(lod, bounds, errors, 3, 1.0f);
```

The setter copies the errors. A wrong count, descending error, negative
budget or nonfinite input leaves the old configuration intact. Adding a
level invalidates the table. Passing NULL for the errors restores distance
selection. `t3_lod_update` still explicitly selects by distance.

At render time each view selects the coarsest level within budget.
`current_level` and `error_px` report the last selection. The projection
uses the actual viewport height, including render targets and ArrayCamera
subviews. Orthographic scale is independent of camera distance. Perspective
scale accounts for silhouette motion at the edge of the screen, and a
sphere reaching the eye keeps full detail. As with any simplification
budget, this depends on accurate bounds and error estimates.

With automatic updates disabled, update world matrices first and call
`t3_lod_update_view(lod, camera, height)`. For your own cluster hierarchy
compute `t3_lod_lens` once per view and call `t3_lod_pixels` for each
world-space sphere. Multiply the returned scale by world-space error.

## Independent geometry pages

`t3_geometry_page_encode(g, NULL, 0)` measures a static mesh. Allocate
that many bytes and call the same function with the destination and size.
Zero means the geometry is unsupported or the destination is too small.
`t3_geometry_page_decode(bytes, size)` validates the page and creates an
independent geometry, or returns NULL. Call it on the renderer thread.
Release the input bytes immediately. Drop the geometry and any meshes
referencing it to allow the renderer to recycle its buffers.

One page contains a full triangle list with one material supplied by the
caller. Split groups first. Each page has 1–65,535 vertices and at most
131,072 triangles. Positions are required. Normals, UVs, tangents, RGBA
colours and a second UV set are optional. Named, instanced, skinned and
morph attributes are unsupported. A non-indexed list gets sequential indices.

The little-endian format starts with four ASCII bytes `T3P1`, then three
unsigned 32-bit integers for the attribute mask, vertex count and index
count. Bits 0–5 denote position (3), normal (3), UV (2), tangent (4),
colour (4) and UV1 (2). Each present attribute is a contiguous array of
finite float32 components in mask order. Unsigned 16-bit vertex indices
follow without padding. The decoder accepts unaligned input and requires
the exact byte count. Keep texture data and the page hierarchy separate.
