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
view and the object's current transform. It widens the rectangle for eye
motion and tests up to four cells of a maximum-depth pyramid. A cluster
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
