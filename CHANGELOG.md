# Changelog

What each release added, changed and fixed. Releases are git tags named
`v0.<three.js revision>.<three.c release>`; `T3_VERSION` in `include/three.h`
says which one a checkout is. Releases before 0.186.19 are described by their
tag's commit message.

## Unreleased

- A scene made at a freed scene's address no longer draws the freed one's
  objects: freeing an object with children counts as a change of the graph
  (`t3_graph_version`), as removing them does. An empty scene, which changes
  nothing itself, read freed memory before.
- An InstancedMesh with morph targets draws, every copy with the mesh's
  influences, and casts its shadow. three.js numbers the instance matrix's
  attributes after the morph nodes' there, which the program model refused,
  and there was no caster program (`depth+instbig+morph`, from the runtime
  builder).
- A host can say where runtime-built programs come from
  (`t3_renderer_set_program_source`): kept from an earlier run, or made on
  another thread while frames go on without what needs them
  (`t3_renderer_take_pending` counts the draws left out). A builder of the
  host's own makes a program's model as text on any thread
  (`t3_program_builder_model`), and `t3_program_builder_version` says which
  models are still good. Without a source nothing changes, but a build opens
  one JS runtime fewer, about a third off its time.
- On WebGPU, `t3_renderer_set_async_pipelines` makes a mesh's pipeline with
  `wgpuDeviceCreateRenderPipelineAsync`, so a shader the driver has not seen
  (40 to 100 ms of Metal's compiler) isn't compiled on the frame. The draws
  left out meanwhile are counted with the others.
- MeshPhysicalMaterial's other maps (clear coat, sheen, iridescence, anisotropy,
  transmission, thickness, specular and diffuse roughness; each on either UV
  set), `dispersion`, and `specular_map` on Phong: `t3_material_set_texture`,
  and the glTF loader reads them. Their programs come from the runtime builder
  or a project table. r187's node renderer leaves `iridescenceMap` out; it is
  read here as WebGLRenderer reads it. A program's features have a second word
  (`features2`, `T3_GEN2_*`), since the first is full.
- `t3_renderer_set_encoded_blending` on WebGPU: colours are mixed as
  WebGLRenderer mixes them. Each program tone maps and encodes its own colour
  and draws into the output texture, so translucent surfaces and multisampled
  edges blend sRGB values, the clear colour isn't tone mapped, and there is no
  output pass; what transmissive materials let through is drawn first, as
  linear light. Off by default (r187's node renderer).
- `t3_renderer_set_antialias` on WebGPU: the renderer's own targets are
  multisampled (4x, WebGPU's one count) and resolved before the output pass
  reads them, as r187's WebGPURenderer draws its framebuffer target with
  `samples`. Before, the WebGPU backend drew one sample whatever the setting.
  A renderer's screen targets are released on destroy.
- The runtime builder builds extension states: a state with `x<name>` loads
  the generator extension from `ext-<name>.mjs` among the builder's files, which
  `build.sh` embeds from `T3_EXTEND` (and an embedder's own `t3_builder_files`
  can carry). Before, every x-state was offline only.
- `t3_mesh_set_materials`: a mesh of any kind given several materials after it
  is made, one a geometry group. A SkinnedMesh could only have one.
- A `map` that wraps mirrored, or differently on each axis, draws: the sampler
  does the wrapping. Before, its mesh was skipped ("map wrapping").
- A transparent double-sided material draws each object's back faces, then its
  front ones, each with that side's program, as r187 does; `force_single_pass`
  (r187's `forceSinglePass`) draws it once. Before, only a transmissive one drew
  its back faces first, and any other was lit on its back faces as on its front
  ones: its `ds` state was captured from r187's two passes, so it held the front
  faces' program.

## v0.187.94 (2026-12-20)

- [Collect every completed GPU timer query](docs/perf.md#collect-every-completed-query)
  from `t3_render_info.gpu_samples` after each render. GL and WebGPU keep
  results that arrive together and preserve the existing latest-frame fields.
  Recompile consumers that copy `t3_render_info` by value.

## v0.187.93 (2026-12-20)

- [Extract surface elements in depth ranges](docs/density.md#spread-a-block-across-frames)
  with `t3_density_surfels_range`. Adjacent ranges share one sample plane
  and preserve the full block's positions, normals, radii and cell indices.

- [Wind Arch](docs/density.md#explore-wind-arch-in-webgl-2) builds a single
  offline HTML file with WebAssembly terrain generation and WebGL 2 drawing.

## v0.187.92 (2026-12-19)

- [Extract oriented surface elements from signed fields](https://github.com/monteslu/three.c/blob/v0.187.92/docs/density.md)
  with `t3_density_surfels`. Query capacity or fill a caller-owned buffer
  in cell order. The CPU test checks block boundaries and an analytic
  sphere. GLES and WebGPU draw instanced discs from six directions.

## v0.187.91 (2026-12-19)

- [Cull hidden meshlets during camera travel](docs/meshlets.md#reject-hidden-parts-of-a-mesh)
  using the nearest depth around each projected cluster. A foreground object
  elsewhere on screen can now leave distant occlusion tests effective.
  The WebGPU test checks pixel equality and indirect triangle counts with
  a nearby depth sample outside the mesh.

## v0.187.90 (2026-12-19)

- [Import repeated mesh placements](docs/r187-renderer.md#shared-gltf-meshes)
  faster by indexing names during glTF loading. Duplicate names retain
  their original suffix order, including collisions with authored names.

## v0.187.89 (2026-12-19)

- [Shared glTF meshes](docs/r187-renderer.md#shared-gltf-meshes) now load
  every triangle primitive, including those past the former limit of 64.
  Later placements no longer inherit the first node's transform, children
  or morph weight overrides.

## v0.187.88 (2026-12-18)

- [Clearcoat normal maps on UV1](docs/r187-renderer.md#clearcoat-normals-on-uv1)
  now sample the selected channel on GLES and WebGPU. Regenerate project
  shader tables for materials using this combination.

## v0.187.87 (2026-12-18)

- [glTF texture transforms](docs/r187-renderer.md#gltf-texture-transforms)
  now preserve offset, scale and rotation per material slot. Matching views
  share one texture. Different views retain their own UV channels and
  transforms even when a transformed slot loads first.

## v0.187.86 (2026-12-17)

- [Fractional shadow coverage](docs/r187-renderer.md#fractional-shadow-coverage)
  on GLES and WebGPU. Enable `t3_material.shadow_dither` to cast a
  neutral shadow from opacity, texture alpha and a separate mask.
  Both program tables include plain, instanced, skinned, morph and
  batched casters. Rebuild applications that use `t3_material`.

## v0.187.85 (2026-12-17)

- [Copy render target regions](docs/r187-renderer.md#copy-render-target-regions)
  with `t3_renderer_copy_rects` on GLES and WebGPU. Batched, same-format
  colour copies keep atlas data on the GPU and validate all rectangles
  before the first write.

## v0.187.84 (2026-12-17)

- Added [2D compressed textures](docs/r187-renderer.md#block-compressed-textures)
  on GLES and WebGPU. Material maps can use BC3, BC4, BC5 or BC7 with
  supplied mipmaps. Core WebGPU can change the color space of BC3 and BC7
  maps after the CPU copy is released.
- Both compressed texture constructors check dimensions, mip counts and
  input length before allocating or copying blocks.

## v0.187.83 (2026-12-17)

- Added [per-render GPU timings](docs/perf.md#per-render-gpu-timing) on
  WebGPU devices with timestamp queries enabled. Each asynchronous result
  includes its original render frame. Immediate, deferred and caller-owned
  encoders all support timing. Devices without the feature continue drawing.
- Fixed the WebGPU renderer entering the GLES timer path when timing was enabled.

## v0.187.82 (2026-12-17)

- Added per-renderer [GLES program cache callbacks](docs/r187-renderer.md#gles-program-cache) for loading and saving compiled shaders with the final GLSL as the key. Storage stays with the embedder.

## v0.187.81 (2026-12-17)

- Fixed WebGPU draws of [multipart instances](docs/r187-renderer.md#shared-instance-matrices) that share matrices but have different colour attributes. Separate named instance buffers now start at their own first row.

## v0.187.80 (2026-12-17)

- Added [rectangular atlas updates](docs/r187-renderer.md#atlas-tiles) on GLES and WebGPU. Rebuild consumers against the updated `t3_texture` layout.

## v0.187.79 (2026-12-17)

- Added [independent geometry pages](docs/meshlets.md#independent-geometry-pages).
  Encode and decode static meshes with local indices, bounds and separately
  owned attributes. Decoding rejects incomplete pages, invalid indices and
  nonfinite data before the geometry can be drawn.

## v0.187.78 (2026-12-17)

- Added optional [screen-space error selection](docs/meshlets.md#pick-a-level-by-projected-error)
  for LOD objects, including orthographic cameras and multiple viewports.
  Distance selection remains the default.
- The WebGPU indirect draw pass scans up to 512 tile counts per workgroup
  iteration. Four consecutive counts per lane and alternating shared arrays
  preserve index order while reducing workgroup barriers.

## v0.187.77 (2026-12-17)

- Added optional WebGPU [meshlet occlusion](docs/meshlets.md#reject-hidden-parts-of-a-mesh).
  Use `t3_renderer_set_meshlet_occlusion` with a matching camera depth grid.
  Check `meshlets_hiz` for the number of clusters submitted with depth data.
- The GPU reuses the draw table for maximum-depth levels and previous camera
  transforms. Fixed tiles, partial ranges and GLES retain their existing paths.

## v0.187.76 (2026-12-17)

- Alpha-tested meshes now cast cutout shadows on GLES and WebGPU. The depth
  pass follows texture alpha, a separate grayscale mask or their product,
  including UV transforms and changes to the cutoff.
- Added 15 caster states for plain, instanced, skinned, morphing and batched
  geometry. Projects using shader extensions or a second UV set should
  [capture the additional depth states](docs/r187-renderer.md#cutout-shadows).

## v0.187.75 (2026-12-16)

- Fix explicit blending on opaque materials. WebGPU now honors the requested
  blend mode. GLES blends in linear space before converting to sRGB.
  Opaque materials with normal blending still replace the destination.
- Test both opaque and transparent draws against expected pixel values for
  ten blend configurations on GLES and WebGPU.

## v0.187.74 (2026-12-16)

- Generate shader tables concurrently on mock devices. Set `T3_CAPTURE_JOBS`
  to tune the number of workers. Real devices keep serial execution.
- Checked project tables compare two independent captures per state and
  backend, eliminating a redundant third capture. Failed batches no longer
  leave unverified entries for the next build to reuse.

## v0.187.73 (2026-12-16)

- Add [ordered meshlets](docs/meshlets.md) with a compact local index stream,
  a bounding box hierarchy and object-space frustum queries.
- WebGPU can opt into variable meshlets in the indirect triangle culling
  pass. Track meshlets submitted via `t3_render_info.meshlets_tested`.
  Existing applications retain fixed tiles. Rebuild against the new header.
- Reject out-of-range unsigned indices when reading tile bounds.

## v0.187.72 (2026-12-14)

### Changed
- **WebGPU: skinned meshes with different bone counts share one program** (`src/renderer_gen.inc` `gen_bone_capacity`): a WebGPU pipeline carries the length of the bone uniform array, so the same material on a 38, 48 and 58 bone rig built three pipelines, each a stall the first time it drew. Above 16 bones the array is now rounded up to a multiple of 32 (at most 256), for colour and shadow passes. The skeleton's bone texture already holds that many zeroed matrices; joint indices, `bone_count` and GL skinning are unchanged. A skinned draw streams at most 31 more matrices (1,984 bytes). In a four-player Street Toughs fight on the Radeon 890M, new pipelines over frames 180 to 720 fell from 31 to 10.
- **Morph targets: meshes with different vertex counts share one program, GL and WebGPU** (`gen_morph_params`): the shader carried the morph texture's row width, which for a single-row texture was the vertex count. Every index is wrapped by a fixed pitch of 4096 now; a single-row texture keeps its tight allocation, since every index in it is below both its width and the pitch.

### Added
- Test `test_wgpu_skin` (13 skeleton sizes from 1 to 256 bones and 12 morph meshes across the texture's row boundary: identical pixels at two poses, and the colour and shadow program counts).

## v0.187.71 (2026-12-13)

### Fixed
- **WebGPU: a large buffer upload goes to the queue in writes of 4 MiB at most** (`src/gen_wgpu_write.h` `t3_write_buffer`; `src/gen_wgpu.c`, `src/gen_wgpu_cull.inc`): vertex, index, interleaved geometry, instance record, culling position and tile, and frame stream uploads each went to `wgpuQueueWriteBuffer` as one write of any size, and a write of tens of MiB could abort in Dawn's staging path (seen on Vulkan when a game changed scenes and uploaded a new one's geometry at once). Each upload is now written in order in 4 MiB pieces at the same offsets, so the buffer holds the same bytes before the next draw. Test test_wgpu_write (a recording queue, no adapter: sizes from 0 to 30,350,496 bytes arrive whole, in order, in writes of 4 MiB or less that are multiples of four bytes).

## v0.187.70 (2026-12-11)

### Fixed
- **An InstancedMesh whose geometry is swapped for another draws the whole of it on GLES** (`src/renderer.c` `use_geometry_bind`): the mesh's vertex array was made again only when the version of the geometry drawn differed from the one it was made for, and two geometries are often at one version, so the new geometry's index count was drawn from the old one's buffers: part of a model, or a crash when the old geometry had been freed. It is now kept by the geometry's id, and an InstancedMesh with a `shadow_geometry` (which drew both geometries through one array) keeps one for each. An `instance_matrix` or `instance_color` replaced by another attribute is seen too. `T3_TEST_INSTANCE_VAO=1` is the old rule (a test's control).
- **An InstancedMesh whose `instance_matrix` is replaced by another attribute at the same version is culled by the new instances** (`src/core.c`), both backends: its bounds were kept by the attribute's version. Bounds kept for a geometry are no longer read for another made at its address after it was freed (`T3_TEST_FREED_BOUNDS=1`, the old rules, a control).
- **WebGPU: instance colours freed and replaced by others at the same address and version are drawn** (`src/gen_wgpu.c`, `src/renderer_wgpu.inc`): instance records and kept draws compared addresses (`T3_TEST_IREC_ADDRESS=1`, a control).
- **WebGPU triangle culling: geometries that share an index are each culled by their own triangles** (`src/gen_wgpu_cull.inc` `t3_wgpu_cull_tiles`): the tiles' spheres are kept on the index, and a second geometry of that index with other positions at the same version was culled by the first one's, losing triangles in view (`T3_TEST_TILES_VERSION=1`, a control).

### Added
- `t3_attribute.id`: like `t3_geometry.id`, never another attribute's, a freed one's included. Ids are handed out atomically, so objects made on several threads never share one.
- Test `test_instance_geometry` (GLES and WebGPU; its controls must fail); new cases in `test_named_attributes` and `test_triangle_cull`.

## v0.187.69 (2026-12-10)

### Fixed
- **A transparent draw no longer reads the culled-draw table out of bounds on WebGPU** (`src/renderer_wgpu.inc` `tc_draw`): with triangle culling on, every draw asked which opaque item it was by subtracting the opaque list's start from the item's address, transparent items too. A pointer subtraction between different arrays is undefined; clang divides the byte difference exactly by the item size (88 bytes), so an item of another list got any index, and a negative one passed the `index < n` check and read `tc_job` far out of bounds: a native WebGPU game crashed with SIGSEGV every few runs (where the lists sat in memory decided it), and an index that landed in range could draw a transparent item with an opaque item's culled list. The index now comes from `t3__item_index` (internal): the item must lie in the list, on an item's start. `T3_TEST_ITEM_INDEX_SUB=1` is the subtraction as compiled (a test's control). Test test_item_index (control: an item 0x7820 bytes on, the crash's distance, gets index -1561805940).

## v0.187.68 (2026-12-10)

### Fixed
- **A project table of thousands of states is generated** (`tools/gen-project-table.mjs`): the state lists went to `tools/gen-programs.mjs` and `tools/emit-programs.mjs` as one comma-joined argument, and Linux caps one argument at 128 KiB, so a table of a few thousand states (a racing game's 3,582) could not start the child (E2BIG) and the regeneration ended with exit 1 and no message. The lists now go in files beside the captures; `tools/gen-programs.mjs --states` takes a file of states (one per line, # comments) as well as a comma list, as `tools/emit-programs.mjs` already did. A step that fails now says which and why (the step, its state count, the exit, signal or spawn error). `T3_TEST_STATES_ARGV=1` passes the old argument (a test's control). Test test_long_state_list (8,000 states; control `T3_TEST_STATES_ARGV=1`).

## v0.187.67 (2026-12-09)

### Changed
- **A skeleton's bone matrices are computed again only for the bones that moved** (`src/renderer.c` `t3__skeleton_refresh`): after a world change anywhere in the scene (most frames of a game), a render's skeleton update computed every bone's matrix again; it now computes again only the rows whose bone's world matrix was recomputed (its world version) or whose bone was replaced, each row the same product the whole update makes, so `bone_matrices` holds the same bytes. A figure standing still, or animated every few frames at a distance, costs a comparison a bone. Change for embedders: a bone's `matrix_world` written directly (not through an update or `t3_object_set_matrix_world`), or `bone_inverses` changed in place, is now seen when that bone's own world matrix is next recomputed, not at the next world change anywhere. `T3_TEST_SKELETON_KEEP=1` is 0.187.65's rule (a reference), `=4` keeps a row while its bone is the same object however it moved (a test's control). Test test_skeleton_keep (controls `T3_TEST_SKELETON_KEEP=2` and `=4`; also run under `=1`).

## v0.187.66 (2026-12-09)

### Changed
- **The scene update checks a parent's world matrix for the identity only when a child recomputes its own** (`src/core.c` `update_world`): a child of an untransformed parent takes its local matrix as its world matrix without the multiply, and the check (a read of the parent's whole world matrix) was made for every parent of the scene every update, before its children were looked at; most children of most parents do not move in a frame. The same matrices, bit for bit. `T3_TEST_WORLD_IDENT=1` checks every parent, as before (a reference); `=2` takes every parent as the identity (a control that must draw another picture). Test test_world_ident (its control fails).

### Fixed
- **The renderer's scissor box is set again when the scissor test is turned on after `T3_FORGET_SCISSOR`** (`src/renderer.c`): an embedder that moved the GL scissor box while the test was off (a pass of its own that drew in another rectangle) and said so with `t3_renderer_forget(r, T3_FORGET_SCISSOR)` got the renderer's next scissored render in the embedder's rectangle, as the box three.c set last was trusted. Test test_scissor_forget (control `T3_TEST_SCISSOR_KEEP_BOX=1`, the old rule, fails).

## v0.187.65 (2026-12-09)

### Changed
- **A skeleton's bone matrices are kept across the renders of a frame while no world matrix changed** (`src/renderer.c` `t3__skeleton_refresh`): a render updates a skinned mesh's skeleton once (WebGLRenderer.projectObject's `skeleton.update()`), and an embedder that renders a scene several times a frame (a depth prepass, the colour pass, the transparent pass, a few objects again, the shadow maps) recomputed every bone each time. A render that finds no world matrix changed since the skeleton's last update (`t3__world_epoch`, which a camera with nothing under it does not move), its bones, count and inverses the same, keeps `bone_matrices` as they are: the same bytes. A bone's world matrix written directly into `matrix_world` (not through an update or `t3_object_set_matrix_world`), or inverses changed in place, is seen at the next world change. `T3_TEST_SKELETON_KEEP=0` updates every render (a reference). Test `test_skeleton_keep` (a depth pass first, bones moved by position, by a set world matrix and by their parent, another object moved, every bone matrix world x inverse bit for bit; its control `T3_TEST_SKELETON_KEEP=2`, kept after a move, must fail).
- **The flattened scene's walks skip subtrees with nothing they act on** (`src/renderer.c` `flat_add`, `src/renderer_gen.inc`): the render's projection, the lights' walk, the shadow casters' walk and the cull-ahead run go on past a subtree of bones, empty groups and cameras (no mesh, line, point, sprite, light or LOD below) without reading its objects. A figure's skeleton is about a hundred objects a figure walked several times a frame. The type alone decides, so it holds while the graph does. `T3_TEST_FLAT_INERT=0` skips nothing (a reference). Test `test_flat_inert` (a mesh and a light held 150 and 120 bones deep, 3000 empty groups, a camera, a skinned mesh, a hidden bone above the held mesh: the same draws, the light lighting the ground, the caster in a depth pass; its control `T3_TEST_FLAT_INERT=2`, a bone's subtree skipped whole, must fail).
- **WebGPU instance records are shared by the parts of one instance attribute and written again by their changed rows** (`src/gen_wgpu.c` `t3_wgpu_instance_record`): InstancedMeshes of other geometries that share one instance matrix attribute (a scattered model's parts drawing one set of instances) share its record when their geometries add the same per-instance columns (none, for most); the record was made again, all of it uploaded, at each part's draw, every frame. A record made again in place at its size (its inputs' versions moved, their update ranges given) writes only the rows those ranges and any new rows touched, where it sits: its own buffer's store when no draw since the last submit reads it, its arena slot when no such draw reads the arena's buffer (a draw kept with its plan reads the slot without asking for the record); else it takes a new place written whole, as before. The same bytes on the GPU. `T3_TEST_IREC_GEOMETRY=1` keys the record by its geometry and `T3_TEST_IREC_ROWS=0` writes it whole (the references). Test `test_wgpu_irec_rows` (two parts drawing one set of 300 instances with colours and casting the sun's shadow over 15 frames: a few rows moved, all of them, the count dropped and grown, colours changed, the shadow map held for two frames, and two renders in one submit with rows moved between them; every frame byte for byte against the references, records written in part; its controls `T3_TEST_IREC_ROWS=2`, the changed rows not written, and `=3`, written in place under a draw of the open submit, must fail).

## v0.187.64 (2026-12-08)

### Fixed
- **A render no longer waits long for a cull-ahead run whose thread is off the CPU** (`t3_renderer_cull_ahead`, 0.187.61): a render that comes to a run still going stops it and waits for it at most 50 us (its parts leave at their next entry; what they answered stands, the render tests the rest). A run that does not stop in that time, its threads preempted (more threads than the machine gives the program), is left to end on its own: the render tests everything itself and reads none of its answers, and the next wait that must not let it run on (a change of the scene graph, the flattened scene made again, the occlusion depth set again, an attribute or a geometry freed, the next run, `t3_renderer_cull_ahead_finish`) waits for it. Before, the render waited for every part, so on a browser held to 4 CPUs with a pool sized for the whole machine the scene render waited 20 ms and more for preempted workers. The occlusion depth's pyramids are made when the run is set up, on the thread that renders. `t3_renderer_cull_ahead_stats` counts such runs with the ones stopped early. `test/test_cull_ahead.c` keeps the run off the CPU for 20 ms every fourth frame: the same pictures and counts.

## v0.187.63 (2026-12-08)

### Added
- **CompressedArrayTexture** (`t3_compressed_array_texture_new(w, h, depth, format, levels, data, bytes)`, `T3_COMPRESSED_ARRAY_TEXTURE`, `src/core.c`, `src/gen_wgpu.c`, `src/renderer.c`): a 2D array texture in a block-compressed format, three.js's `RGBA_S3TC_DXT5_Format` (BC3), `RGBA_BPTC_Format` (BC7), `RED_RGTC1_Format` (BC4) and `RED_GREEN_RGTC2_Format` (BC5), with its mip levels given (each level's layers one after another), sampled per layer as a DataArrayTexture is. WebGPU uploads each level in its BC format (the device needs texture-compression-bc); GLES uploads each level with `glCompressedTexImage3D`. `t3_renderer_texture_format_supported(r, format)` says whether the device samples a format (WebGPU: the device feature; GLES: the format's extension). `t3_texture_block_bytes` gives a format's block size. An sRGB colour space takes the format's sRGB form (BC3, BC7).
- Test `test_extension` (GLES and WebGPU): four layers of BC7 blocks that decode exactly to four colours draw the picture of the same colours in RGBA8 byte for byte, through the per-layer index; its control (`T3_TEST_BC_WRONG=1`, two layers' blocks swapped) must fail. The WebGPU test device asks for texture-compression-bc where the adapter has it.

## v0.187.62 (2026-12-08)

### Fixed
- The cull-ahead run's timing (`t3_renderer_cull_ahead_stats`, `T3_CULL_AHEAD_TRACE`) builds where the C library declares no POSIX clocks: 0.187.61's cart build (Emscripten, strict C99) failed on `clock_gettime`. Without `CLOCK_MONOTONIC` it reads `clock()`, the process's CPU time, so the run's microseconds there are its threads' CPU time summed, not how long it took.

## v0.187.61 (2026-12-08)

### Added
- **The camera's culling tests made ahead, on other threads** (`t3_renderer_cull_ahead`, `t3_renderer_cull_ahead_run`, `t3_renderer_cull_ahead_finish`, `t3_renderer_cull_ahead_stats`; `T3_CULL_AHEAD`): an embedder can have the tests a render through a camera makes of the scene (each mesh's bounding sphere against the frustum and the occlusion depth of `t3_renderer_set_occlusion`, and the occlusion tests of the blocks of instances an InstancedMesh draws in runs) made on another thread while its own thread goes on, drawing the shadow maps, say. `t3_renderer_cull_ahead` brings the flattened scene up to date and takes the camera's frustum and the occlusion depth; the run walks the flattened scene as the render will and tests what it reaches, its tests in parts on the embedder's threads through an optional parallel-for callback. The render reads an answer in place of its test only when the sphere is still the very values the run tested and the object's world version is the same (a block's sphere likewise), so an object moved meanwhile is tested as before; a new frustum, occlusion depth, scene graph or bounds drops every answer; a render that comes before the run is done stops it and tests the rest itself. The renderer calls the embedder's wait before anything that reads what the run writes or changes what it reads (a render that builds lists, a change of the scene graph, a flattened scene made again, `t3_renderer_set_occlusion`, an attribute freed). The same arithmetic on the same values as the render's own tests: the same lists, the same instances, the same counts in `t3_renderer_occlusion_stats`. `test/test_cull_ahead.c` (GLES: twelve frames of moving boxes and fleets of instances, the run racing a depth render or stopped part way, its parts on three threads, a new depth mid-run; the same pictures and counts both ways) and its control `T3_TEST_CULL_AHEAD_WRONG=1` (seen spheres read as hidden), which must fail. `test/test_cull_ahead_wgpu.c` (WebGPU: four InstancedMeshes of 1,200 boxes behind an occlusion depth, two fleets moving, every frame the same picture and occlusion counts with the instance blocks' answers read; its control the same switch). `T3_CULL_AHEAD_TRACE=1` prints what waited for each run.

### Changed
- `t3__instance_runs`' occlusion callback (internal) takes the mesh and the block (or super-block) it asks about; the blocks' spheres are made by shared functions (`t3__iblk_local`, `t3__iblk_world`) the cull-ahead run computes its own copy with, so the same floats.

## v0.187.60 (2026-12-08)

### Changed
- **Colour draws over a depth prepass whose program discards are tested depth EQUAL** (`src/renderer_gen.inc` `pp_equal_pick`, GLES and WebGPU, `T3_PREPASS_EQUAL`): a mesh the prepass drew with its own colour program (an alpha test, alpha to coverage or an extension's cut: no depth program has those discards), whose colour draw then loads the prepass's depth (`t3_renderer_set_prepass_loaded`, or the prepass inside the colour render), is drawn with its depth tested EQUAL instead of LessEqual. The depth there is the mesh's exactly where its discards kept a fragment, so the same fragments are drawn; the cut-out parts of a leaf card fail the depth test before the fragment program runs, where LessEqual let them through to be shaded and discarded. The program keeps its discards: where two cards cross or lie in one plane, a fragment one card's discard drops can have the very depth the other wrote, and only the discard keeps it out. Only over a material tested LessEqual (the default). `t3_render_info.prepass_equal` counts these draws. `T3_TEST_PREPASS_EQUAL=0` draws as before; `=3` also drops the discards (a timing experiment that changes those crossings); `=2` drops them and alpha to coverage under LessEqual (a control). A game's foliage on a 780M at a fixed 2600 MHz, WebGPU GPU frame mean / p95: wood 9.79 / 10.38 to 9.12 / 9.66 ms, spire 8.99 / 9.85 to 8.68 / 9.34, start 8.86 / 9.40 to 8.68 / 9.16, pictures the same byte for byte.
- Test `test_prepass_equal` (new, in `test/run.sh`, GLES and WebGPU): crossed alpha-tested cards, two coplanar cards with complementary cuts and an alpha-to-coverage plane, single sampled and 4x multisampled, the prepass inline and (GLES) a render of its own: the picture without a prepass byte for byte with the six cut meshes drawn EQUAL; controls `T3_TEST_PREPASS_EQUAL=2`, `=3` and `=0` must fail.

### Fixed
- Test `test_prepass_enclosing_gl`: its rug now shares the floor's triangles (the same 14 x 14 plane, drawn over five of its cells by its draw range, with the bounding sphere of those cells), so the rug and the floor have the same depth to the bit on any rasterizer. A rug of its own triangles interpolated other depths than the floor's, and on a Radeon RX 7600 (RADV) the floor won nearly every pixel, so the check that the rug shows failed although the prepass picture was the same byte for byte. The feature was right; the test's equal-depth pair was not.

## v0.187.59 (2026-12-08)

### Fixed
- **WebGPU mip levels under 8 texels on a side are drawn through a scratch target, a workaround for a software rasterizer's memory fault on tiny mip levels; pictures are identical** (`src/gen_wgpu.c` generate_mipmaps_layers): each such level is drawn into a target of at least 8 x 8 with the level's size as the viewport and scissor, then copied into place, so the chain holds the same bytes (on lavapipe and a Radeon 890M, byte for byte against drawing in place). Mesa's lavapipe (26.0 and 26.2, x86-64) drawing straight into such a level of a mipmapped texture corrupts memory now and then: on CI runners about one run in a hundred of a lit scene with a mipmapped map came out with +Inf in every lit pixel; through the scratch target none did in over two thousand runs. `T3_TEST_MIP_DIRECT=1` draws in place as before.
- Test `test_wgpu_mip_small` (new, in `test/run.sh`): a 37 x 20 and a 64 x 64 sRGB chain, no mip pass into a target under 8 on a side, every level the bytes the in-place path gives; its control (`T3_TEST_MIP_DIRECT=1`) must fail the target check.

## v0.187.58 (2026-12-08)

### Changed
- **GLES: fewer GL calls a draw** (`src/gen_program.c` `gl_texture_units`, `src/renderer_gen.inc` `gen_group_share`, `src/renderer.c`). In a browser each WebGL call is validated and sent to the GPU process, so on a scene of about a thousand draws the calls take much of the main thread. Redundant calls (a state already set) were already skipped; what remained were calls made because programs did not share what they could:
  - A sampler that reads a texture from a source every program shares (the DFG table, a light's shadow map, the environment, an extension texture of one name, such as an embedder's lighting grid) has one texture unit for every program (units 17 to 30, given out as programs are built; a material's own textures take the units from 0). Each program put such a texture on the unit its manifest order gave it, so a program change bound it again on another unit.
  - A group block (but the per-draw one) is read from the buffer of any program whose block there holds the same bytes this render: the camera, lights and fog, and an extension's render-hook values, are uploaded once and a program change leaves the binding where it is. Each program held its own copy in buffers of its own, uploaded each render and bound at each program change.
  - Culling is enabled only from off and its face set only when it changes; 2D array and 3D texture bindings are cached as 2D and cube ones are.
  Slop New York's browser route on GL (about 1,200 draws a frame): 7,583 WebGL calls a frame to 4,597 (bindTexture 956 to 86, activeTexture 990 to 65, glBindBufferBase 966 to 183, bufferSubData 202 to 33, bindBuffer 218 to 49, cullFace 75 to 4); on a Radeon 780M V8's sampler puts the page's WebGL calls at 5.2 ms a frame from 7.2. Its route frames are the same byte for byte on GL and WebGPU. `T3_TEST_GL_CALLS_OLD=1` makes the calls as before.
- Test `test_gl_calls` (new, in `test/run.sh`): every GL call of a frame counted through wrappers over every GLES 3.0 entry point (`test/gl_count_gen.mjs` writes them from GLES3/gl3.h), a scene of shared and own geometries, textured and plain materials, an InstancedMesh, PCF shadows and the inline prepass: the frame inside its call budget (274 calls; the old calls take 283), no redundant state call past the three the test names, and the old calls' picture byte for byte over four frames; controls `T3_TEST_CONTROL=1` (every budget one call under) and `T3_TEST_GL_CALLS_OLD=1` must fail. Rendering notes (`docs/r187-renderer.md`).

## v0.187.56 (2026-12-08)

### Added
- **The inline depth prepass takes the light opaque meshes around the camera** (`t3_renderer_set_prepass_enclosing(r, max_triangles)`, `T3_PREPASS_ENCLOSING`, `src/renderer.c`): the painter sort places a mesh by its bounding sphere's centre, and a mesh whose bounds hold the camera (a sky box, a sea or ground plane, a room) has no meaningful centre, so it sorts near the front and its pixels are shaded before the meshes in front of it cover them. With a limit set, the depth prepass inside the colour render (`t3_renderer_set_prepass_layers`) also takes the plain opaque meshes (no alpha test or alpha to coverage, not an InstancedMesh, whose bounds hold instances spread over the scene) of at most that many triangles whose world bounding sphere holds the camera: their depth is laid first, so the pixels the meshes in front of them cover fail the depth test before they are shaded. The colour draws keep their order, so equal depths resolve as before and the picture is the same. 0 (the default): none. Slop New York (a harbour plane under the city), 2048 triangles: GL per-draw timers on an RX 7600 at the street, the water 0.748 to 0.009 ms and the scene pass 3.88 to 3.26 ms; on a Radeon 780M the scene pass 8.57 to 7.30 ms on GL and 7.55 to 6.66 on WebGPU; its route frames byte for byte on WebGPU and GL.
- Test `test_prepass_enclosing_gl` (new, in `test/run.sh`): a room and a floor around the camera, a rug at the floor's depth drawn after it, boxes and an alpha-tested box: byte for byte over three frames with the room and the floor in the prepass; controls `T3_TEST_CONTROL=1` (the prepass drawn nearer) and `T3_TEST_PREPASS_ENCLOSING=1` (a limit under their triangles) must fail. Rendering notes (`docs/r187-renderer.md`).

## v0.187.55 (2026-12-07)

### Fixed
- **One render drawn twice draws one picture** (`src/renderer_wgpu.inc` `iruns_key`, `src/core.c` `t3__instance_runs`): a render keeps the instance runs it found for an InstancedMesh (its prepass and colour pass test once) under a key of its renderer and stamp, and that key (0.187.46) was `stamp | 1`, which two stamps share; a render could then take the runs the render before it found for another view, and a shadow pass (whose runs are not kept) wrote over the kept runs without clearing their key. After a camera move, the first render of a scene with a shadow map and InstancedMeshes drew some instances wrong and the next identical render drew them right. The key is now the stamp times an odd number (every stamp its own), and a pass that keeps no runs clears the key. test/test_instance_runs_again.c (six InstancedMeshes under a shadow-casting sun, the camera moved each frame, each frame rendered twice: the two pictures byte for byte); its control (`T3_TEST_IRUNS_KEY_OLD=1`, the old key) draws them apart on 7 of 8 frames. Slop New York's route frames 300 to 4150 every 150 are the same to the bit on WebGPU and GL.

## v0.187.54 (2026-12-07)

### Changed
- **WebGPU: frame blocks with the same bytes are streamed once, and a group that is a uniform block alone is one bind group for every program** (`src/gen_wgpu.c` `t3_wgpu_stream_shared`, `t3_wgpu_bind_group_ex`): each program streamed its own copy of its frame values (the camera, the render's settings) and bound them through its own bind group, so every program change set the group again though most programs' frame blocks hold the same bytes. A block another program already streamed this stage takes that offset, and programs whose group is that block alone (the same binding and size: group-equivalent layouts) share one bind group, so a program change leaves it bound. Slop New York: setBindGroup 1,387 to 1,071 calls a frame (the frame group's 466 to 149), streamed bytes 637 to 594 KB. The same pictures (`T3_TEST_WGPU_SHARED_OFF=1`: every program's own, as before).
- **A render's item signatures are taken once a render** (`ro_signature`): its object, material and buffer halves for an item are kept on the item, so the depth prepass and the colour pass of one render do not hash them twice (`T3_TEST_RO_SIG_EVERY=1`: each pass, as before).

## v0.187.53 (2026-12-07)

### Changed
- **A GLES depth prepass no longer runs the lighting of the draws it makes with their colour programs** (`src/renderer_gen.inc` `gl_pass_pick`, `src/gen_program.c` `alpha_only_output`): a prepass draw with no depth program of its own (an alpha-tested or alpha-to-coverage material such as a leaf card, a skinned mesh) drew its colour program with colour writes off, and Mesa's radeonsi compiled and ran its whole lighting anyway. It now draws that program built with its one output reduced to its alpha (`fragColor = vec4( 0.0, 0.0, 0.0, ( <its value> ).w )`): the discard, its alpha test, any `gl_FragDepth` and the alpha that alpha to coverage reads are the same statements, so the depth is the same to the bit, and the compiler drops everything that only fed the colour. The variant is built beside the colour program the first time a prepass draws it (`t3_gen_params.alpha_only`); a program with more than one output keeps its text. `t3_render_info.prepass_alpha` counts those draws; `T3_TEST_PREPASS_ALPHA_OFF=1` draws the colour program as before. WebGPU is unchanged (its drivers drop the work from the colour target's write mask). Ember Throne's GL prepass on a Radeon 780M at 2600 MHz, per-draw GPU timers: the alpha-tested draws 0.60 to 0.34 ms where play starts and 1.40 to 0.90 ms in the wood, the prepass 1.22 to 0.99 and 2.13 to 1.61 ms (the colour pass within the noise of those runs); on the Steam Machine's RX 7600 (automatic clocks, interleaved) the whole GL frame 4.63 to 4.38 ms where play starts and 3.99 to 3.84 ms in the wood; the same frames.
- Test `test_prepass_alpha_gl` (new, in `test/run.sh`, table `pptab`): a floor and a box cut by an alpha-tested map, the prepass then the colour render over its depth draw the colour render's picture alone byte for byte over three frames, the box's prepass draw made by the alpha-only program; controls `T3_TEST_CONTROL=1` (three.c's `T3_TEST_PREPASS_ALPHA_WRONG`: the variant's discards dropped too, the floor behind the box's holes lost) and `T3_TEST_PREPASS_ALPHA_OFF=1` must fail. Rendering notes (`docs/r187-renderer.md`).

## v0.187.52 (2026-12-07)

### Changed
- **A walk's frustum tests are made a block of 4 spheres at a time as it first reads them** (`src/renderer.c` `cull_lazy`, `vis_lazy`): a render's walk of the flattened scene, and a depth views call's first view, tested every sphere of the scene before walking (`cull_flat_to`), though a walk reads only the entries it reaches shown. Slop New York's scene has 21,609 spheres and its walks reach about 3,000 shown entries (1,000 in view). The same answers, each block tested exactly as before (`T3_TEST_CULL_EAGER=1` tests every sphere first, as before).
- **Occlusion rectangles 4 corners at a time** (`sphere_box_rect`): a sphere's box corners through the occlusion camera, its rectangle's extremes and its eye test, with every lane's sums in the corner loop's order; the same rectangle bit for bit (`test/test_occl_rect.c` against the corner loop on a million random spheres; control `T3_TEST_CONTROL=1`; `T3_TEST_OCCL_RECT_SCALAR=1` uses the corner loop).
- **WebGPU instance records are made again in place** (`src/gen_wgpu.c` `t3_wgpu_instance_record`): a record whose columns keep their places (the same stride and inputs) is made again into its own allocation, only its new rows and the rows each input's version moved written (a fixed-size copy a row), where every column of every row was copied anew into a new allocation with a library copy a row. Ember Throne's meadow made its scatter's records again each frame: 0.84 ms of its main thread to 0.05 (`T3_TEST_IREC_COLUMNS=1` copies column by column, as before; `test_wgpu_instance_record` both ways).

### Added
- `t3_extension_program`, `t3_extension_renderer` and `t3_extension_render_stamp` (`T3_EXTENSION_PROGRAM`): the program a draw hook fills, its renderer and that renderer's render, so a hook whose values for a program follow from a key it can name (the material) sets them once a render for each key a program meets (cartwheel-engine's foliage, surfaces, rim light, skin shading and gi parts do).

## v0.187.51 (2026-12-07)

### Changed
- **The scene walk reads only what it draws** (`src/renderer.c`): an InstancedMesh's culling sphere is checked against its instances when a render's walk first reaches it shown in the frame (`inst_live`), not all of them at the frame's first render, so a mesh under a hidden group is not read at all; and the occlusion depth (`t3_renderer_set_occlusion`) is tested for the meshes the walk reaches shown and on the camera's layers, not for every sphere in view before the walk. Slop New York holds 16,806 tree InstancedMeshes in 200 m cells, about 95% of them under hidden cells: both had been read every frame. The same answers for every mesh drawn (`T3_TEST_INST_EAGER=1` and `T3_TEST_OCCL_BULK=1` do it the old way; `test_inst_frame` and `test_occlusion` run both ways).
- **A depth views call's later views read only the casters the first listed** (`gen_collect_casters`): each tests its listed casters' spheres alone (not every sphere of the scene), and leaves a caster out of view without reading the object when the first view's answer is the one the caster test reads (frustum culled, its own geometry, no shadow geometry); `T3_TEST_CAST_SKIP_OFF=1` reads every one.
- **Instance runs decide 8 blocks at once** (`t3__instance_runs`): every 8 blocks of instances are bounded by one sphere (a margin over rounding), tested first against the frustum (wholly out: skipped; wholly in: its blocks need no frustum test) and the occlusion depth (hidden: its blocks are). `T3_TEST_IRUNS_FLAT=1` tests each block on its own; `test_instance_runs` holds the picture.
- **The occlusion tests project a sphere's box with half the multiplies** (`sphere_box_rect`): each coordinate's two products made once, summed in the same order, so the same rectangle.
- **GLES: an InstancedMesh drawn through a program's own VAO binds that VAO alone** (`use_geometry_bind`, `use_named_geometry`): the mesh's own VAO was bound first on every draw (a second bindVertexArray, dear in a browser), and the named attributes were looked up by name every draw; now the mesh's VAO is bound only to send an index again, and a program whose VAO is kept on the geometry as it is needs no lookup.
- Slop New York in Chromium on an RX 7600 at automatic clocks (the Steam Machine), the whole benchmark route, with engine 0.110.2's other parts: WebGPU main thread 6.16 / 6.04 to 5.24 / 5.24 ms a frame, frame 6.69 / 6.55 to 5.74 / 5.74 ms; GL main thread median 5.09 / 5.03 to 4.79 / 4.78 ms (mean 5.5 unchanged: its long frames wait on the GPU process). The route's pictures byte for byte on WebGPU and GL.

## v0.187.50 (2026-12-07)

### Changed
- **The background over a depth prepass is drawn only where it shows** (`src/renderer_env.inc` `gen_background`): a colour render over a prepass of its own (`t3_renderer_set_prepass_loaded`) draws the scene's background texture depth tested, so it is left out wherever the prepass drew a mesh, whose colour draw covers that pixel anyway. The same picture, byte for byte, without shading the sky behind the whole scene: about 0.15 ms of a 780M's frame at 1080p in a forest (a cube background drawn with no depth test, as r187 draws it, shaded every pixel). Not when the prepass drew a mesh with colorWrite off (the background shows through it), nor with reversed depth. `t3_render_info.background_tested` (new) is 1 when a render drew it so; `T3_TEST_BG_DEPTH_OFF=1` draws it over every pixel as before.
- Test `test_background_prepass_gl` (new, in `test/run.sh`): the colour render over the prepass draws the colour render's picture alone byte for byte over three frames with the background depth tested, the background over the whole prepass's depth with every mesh hidden is missing where the prepass drew, and a box with colorWrite off keeps the background everywhere; control `T3_TEST_CONTROL=1` (the background drawn everywhere) must fail.

## v0.187.49 (2026-12-06)

### Fixed
- **Triangle culling in a cart drew wrong triangles, and cost more the longer it ran** (`src/gen_wgpu_cull.inc`): the culling's bind groups were cached by their buffers' handles, and a cart's handles (emdawnwebgpu's) are addresses in its own memory, handed to the next object as soon as one is let go. When a scratch buffer grew, the new one could get the old one's handle and find the old bind group: the compute wrote its lists and indirect arguments into the old buffer while the draws read the new one, so they drew stale ranges with other draws' first index and base vertex. Erosion's canyon came out as shards and its frame on a Radeon 780M at fixed clocks (WebGPU through romdev) went to 15.85 ms against 12.52 with culling off, windows of 120 frames up to 24.8 ms (every triangle kept but drawn indirectly: 24.3 ms); native runs were never wrong (there a bind group keeps its buffer alive). Each cached bind group now holds a reference to every buffer of its key, let go when the entry is dropped. With the fix Erosion's frames are byte for byte the ones culling off draws, and its culled draws cost the 780M nothing measurable (12.91 / 12.54 ms against 12.91 / 12.88, two rounds). `T3_TEST_TRICULL_REGROW=1` makes the scratch buffers again at every run (a cart then hands their handles out again), `T3_TEST_TRICULL_UNHELD=1` holds no reference (the control, which must fail): cartwheel-engine's `tests/triangle-cull-cart.mjs` runs both as a cart through romdev; `test/run.sh` runs the regrow natively (the same pictures).

### Changed
- **A render culls only when it holds enough to cull** (`tc_prepare`): by default a render's draws of 2,048 triangles or more must hold 524,288 triangles in all (`T3_TRIANGLE_CULL_RENDER_DEFAULT`, `T3_TRIANGLE_CULL_RENDER` in the environment) before the compute pass runs; below that every draw is drawn as before. The pass, its job table and the indirect draws cost the CPU 0.13 to 0.16 ms a frame of their own: Erosion's culled draws (about 300,000 triangles a frame, 60 to 80% of them left out) gained an RX 7600M XT 0.04 ms of GPU and the 780M nothing, while Slop New York's (about a million a frame, 60% left out) gain 0.40 ms on the 7600M XT (GPU 7.29 to 6.89 ms, frame 7.98 to 7.60 ms at fixed clocks) and 0.34 ms on the 780M (GPU 23.21 to 22.87 ms, frame 24.03 to 23.70 ms). A threshold set with `t3_renderer_set_triangle_culling`, or `T3_TRIANGLE_CULL`, culls every render as before.
- `T3_TEST_TRICULL_MODE` 7 and 8 (timing): every triangle kept and drawn directly from the compacted list, or indirectly with the original indices.

## v0.187.48 (2026-12-06)

### Fixed
- **Triangle culling's tile spheres are a geometry's, not a draw's** (`t3_wgpu_cull_tiles`): the spheres of each 128 triangles are made once for the whole index (counted from its first triangle) and kept on it while it and the positions are the same; a draw's tile reads the one or two geometry tiles it spans and is skipped only when both are wholly outside a clip plane. 0.187.47 made them for each draw range and kept them in a table that filled and was cleared when ranges kept changing (a chunk's level of detail), making them again on the CPU and in the vertex arena. The same pictures (`test/test_triangle_cull.c`: a draw range that starts mid-tile). `T3_TEST_TRICULL_MODE` sets the culling's timing modes from the environment (1 the compute alone, 2 every triangle kept, 3 the cull dispatch alone).

## v0.187.47 (2026-12-06)

### Added
- **WebGPU: triangles that cannot draw a sample are left out before rasterisation** (`t3_renderer_set_triangle_culling`, `src/gen_wgpu_cull.inc`): a plain mesh drawn with 2,048 triangles or more (its draw range or group) gets, before the render's pass, a compute pass that tests each triangle against the view: outside a clip plane, facing away under the material's side, or covering no sample of the pass's pattern (the pixel centre, or the standard four). Each test keeps a margin for rounding (the vertex program's float matrices against a model-view-projection made in double, the rasteriser's sub-pixel snapping); a triangle within it is drawn. The kept triangles keep their order and their indices (a count, scan and write), and the draw reads them with `drawIndexedIndirect`: the picture is the same to the bit. The pass reads positions from a copy of four floats a vertex, places each tile's vertices once in workgroup memory, and skips a tile of 128 triangles whose sphere is wholly outside a clip plane; the colour pass and the depth prepass inside the render share its lists. Opaque draws of a single camera whose vertex program places vertices as r187's standard transform does. RDNA3's Vulkan driver (RADV) culls no triangles in its vertex stage, where its GL driver does: Slop New York on an RX 7600M XT at fixed clocks in Chromium (one timing hold, two runs each): WebGPU GPU 7.29 / 7.28 to 6.89 / 6.89 ms a frame, frame 8.06 / 8.01 to 7.63 / 7.62 ms, its route's pictures byte for byte; Erosion on a Radeon 780M, the scene pass about 8.6 to 4.2 ms. `renderer.info.triangle_cull_draws` and `triangle_cull_tested`. `test/test_triangle_cull.c` (one and four samples, the prepass, BackSide, double-sided, mirrored, 16-bit, 32-bit and no indices, groups, a draw range, a camera 6 km from the origin, a compatibility-mode device); control `T3_TEST_TRICULL_WRONG=1` must fail. GLES is unchanged.

### Changed
- **Occlusion tests read the depth's pyramids** (`occl_hidden`): the depth grid's farthest and nearest depths in a pyramid of 2 x 2 squares, made on the first test after each `t3_renderer_set_occlusion`, answer each test without reading most of its texels: its middle texel or any texel of the least widened rectangle as far as the object makes it seen, none in a rectangle widened by a sweep at least as wide as the texel loops' makes it hidden, else the rectangle's own nearest depth and a walk of the pyramid that leaves out every square wholly nearer. The same answer as the texel loops every time (`test/test_occl_pyramid.c`: 800,000 tests over 40 grids; control `T3_TEST_CONTROL=1` leaves the sweep out and must disagree; `T3_TEST_OCCL_PYRAMID=0` the loops alone). Slop New York in Chromium: the main thread's frame 6.86 / 6.78 to 6.32 / 6.27 ms with the triangle culling above.

## v0.187.46 (2026-12-06)

### Changed
- **WebGPU instance runs cost less to find and to draw** (`t3__instance_runs`): instances out of view between two runs are drawn with them unless they hold more than 32,768 triangles, so a mesh partly in view is almost always one draw with fewer instances (0.187.45 drew a run per gap: Slop New York's route had 1,060 draws a frame against 780, and a browser pays for each draw on its main thread); the runs a render finds for a mesh are kept for its other passes and groups in that render (its prepass and colour pass test once); the blocks' spheres in the world are kept while the mesh's world matrix and instances are the same; a block over more than 16 x 16 texels of the occlusion depth is not tested against it. The same picture to the bit (`test/test_instance_runs.c`, Slop New York's route frames 300 to 4150 on WebGPU). Slop New York on an RX 7600M XT at fixed clocks, in Chromium: 780 to 758 draws a frame, GPU 7.40 to 7.29 ms, frame 8.09 to 8.03 ms.

## v0.187.45 (2026-12-06)

### Changed
- **WebGPU: an InstancedMesh partly in view draws only its instances in view** (`t3__instance_runs`, `src/core.c`; the colour, prepass and shadow passes): its instances are tested in blocks of consecutive ones (one instance when the mesh holds fewer than 128, 8 up to 2,047, 32 past that) by a sphere around their spheres grown by a tenth, against the view's frustum (a depth render's cull box) and, for blocks of 8 or more, the occlusion depth (`t3_renderer_set_occlusion`); the blocks in view are drawn as runs, each a draw whose first instance is the run's start, so every instance keeps its place, order and `instance_index`. A block out of view between two in view is drawn with them; a mesh wholly in view, with `frustum_culled` off or with a bounding sphere set by hand is drawn whole. Instances out of view draw nothing, so the picture is the same to the bit; their vertex work goes, which RDNA3's Vulkan driver does not cull in the shader as its GL driver does. A city seen from above (Slop New York's route, an RX 7600M XT at fixed clocks): 10 to 23% fewer triangles a frame. `renderer.info.instances_culled` counts the instances left out. GLES draws every instance as before (GLES 3.0 has no first instance for a draw).
- Tests: `test/test_instance_runs.c` (new, WebGPU): a grid of 1,600 boxes and a row of 40 spheres partly in view under a shadow-casting sun, four frames (the camera turned and the matrices changed half way): the picture with the runs is the one every instance draws (`T3_TEST_INSTANCE_RUNS=0`) byte for byte, with instances left out each frame; the control (`T3_TEST_CONTROL=1`, the tested spheres shrunk) must fail.

## v0.187.44 (2026-12-06)

### Added
- **A mesh may cast its shadow with a geometry of its own** (`t3_mesh_set_shadow_geometry`, `t3_mesh.shadow_geometry`, retained; NULL: its geometry, as three.js): three.c's shadow maps and the depth renders whose target sets the new `t3_external_target.shadow_map` draw it in place of `mesh->geometry`, with the same material, groups and matrices, culled by its own bounding sphere; colour renders, depth prepasses and other depth renders draw `mesh->geometry`. An embedder whose meshes switch geometry by distance from the camera (a level of detail) can keep the shadows at a level picked for the light. GLES and WebGPU.
- Tests: `test/test_shadow_geometry.c` (new, GLES and WebGPU): a caster on a layer the camera does not see, its geometry a small box and its shadow geometry a big sphere: the picture is the one with the sphere as its geometry byte for byte (and not the box's); a depth render marked `shadow_map` draws the sphere's depth to the bit, one not marked the box's; set back to NULL, the box's picture. Control: `T3_TEST_SHADOW_GEOMETRY_OFF=1` (shadow maps draw the geometry) must fail.

## v0.187.43 (2026-12-05)

### Changed
- **WebGPU fragment programs move statements past the loops and ifs that do not need them** (every table, project tables included): when a WebGPU program is built, `t3_gen_sink_statements` (`src/gen_sink.inc`) moves a statement of `main` to just after a block when nothing in between, the block included, depends on it or is depended on by it, and only when every variable it reads is either written by a statement that moves with it or still needed after the block. r187 computes the lighting model's indirect terms (the dielectric single and multiple scattering, the ambient and hemisphere irradiance) before the direct lights and reads them only after, so a loop over lights ran with them held in registers. The same operations run on the same operands: the same picture to the bit. Statements move inside every block's bodies too, never into or out of a block, never across `discard`, `return`, `break`, `continue` or a case label, and a statement that takes derivatives stays where it is. On an RX 7600 (RDNA3, RADV) a clustered-lights road and sidewalk program go from 96 registers to 80 (10 to 12 waves a SIMD); of a city's 1,083 fragment programs 387 need fewer registers, 2 more (a small GI-buffer program, 56 to 64), and none spills. GLES keeps r187's order: Mesa's GLSL compiler grafts a value into its one use within a basic block, then folds constants and rebalances the expression it made, so a value moved next to its use rounds differently there (a few pixels of the city's frames, up to 60/255, on radeonsi). The program tables keep r187's text.
- Tests: `test/test_sink.c` (new): known WGSL and GLSL programs moved as expected (a value read only after the loop moves with what computes only it; one whose move would hold an operand longer, one the block reads, one taking a derivative and one past a discard stay), every fragment program of the base GL and WebGPU tables with the same lines and the text outside `main` unchanged, the GLES backend changing no program; built for WebGPU, every changed program of the WebGPU table compiles and a lit scene with a shadow-casting sun draws byte for byte against r187's programs (`T3_TEST_SINK_OFF=1`) over two frames. Its control (`T3_TEST_SINK_WRONG=1`: a statement may move past a block that reads it) must fail.

## v0.187.42 (2026-12-05)

### Changed
- **The colour draws over a depth prepass write no depth for the meshes the prepass drew** (GLES and WebGPU): their depth there is already the prepass's to the bit, so the picture and the depth are the same, and a draw that writes no depth may have its depth tested before its fragment program runs although that program discards (an alpha-tested leaf card): the pixels behind the nearest surface are no longer shaded. Inside the colour render (`t3_renderer_set_prepass_layers`) this is always so. For a prepass of its own (`t3_renderer_render_prepass`) the embedder says which colour render draws over it with `t3_renderer_set_prepass_loaded` (`T3_PREPASS_LOADED`); `t3_render_info.prepass_loaded` counts the draws. A mesh the prepass did not draw (off its layers, hidden for it, an auto-instanced batch) writes its own depth as before.
- **GLES: a depth prepass of its own draws with the depth programs** where they draw the colour programs' depth (as WebGPU's prepass has since 0.187.33): before, it drew each mesh's colour program with colour writes off, running the whole vertex stage for every varying the fragment stage reads.
- Tests: `test/test_prepass_depth_gl.c` (new, GLES: the prepass of its own then the colour render over it draws the colour render's picture byte for byte, with six draws loaded and a mesh hidden from the prepass writing its own depth; controls `T3_TEST_CONTROL=1`, `T3_TEST_PREPASS_DEPTH_WRITE=1` and `T3_TEST_PREPASS_LOADED_ALL=1` must fail), `test/test_prepass_depth.c` (WebGPU: six draws loaded, the InstancedMesh off the prepass's layers still the picture without a prepass; the same two controls must fail) and `test/test_prepass_layers_gl.c` (control `T3_TEST_PREPASS_LOADED_ALL=1` must fail).

## v0.187.41 (2026-12-04)

### Changed
- **Occlusion culling tests a large plain mesh by its box when its sphere is not hidden** (`t3_renderer_set_occlusion`): for a sphere of 20 m or more, the corners of its world box (its geometry's box through its world matrix, grown by `grow` and 2% of the radius) give the rectangle of the depth it covers and its nearest depth, with the same dilation, sweep and margin as a sphere. A large low mesh (a district's ground, a block of low buildings) has a sphere that reaches far above it into texels where nothing was drawn (sky), which keeps it; its box falls wholly behind the walls in front of it. Instanced meshes, and smaller meshes (whose vertices a vertex program may move off their geometry: wind, a billboard), are tested by their sphere alone. `test/test_occlusion.c`: a 48 m slab 100 m away under the horizon, its sphere in the sky's half of the depth, is left out by its box, drawn when raised into the sky's half or with the wall behind it; its control (`T3_TEST_OCCL_BOX=0`, spheres only) must fail.

## v0.187.40 (2026-12-04)

### Fixed
- **WebGPU: a vertex or index arena never grows past the device's `maxBufferSize`.** A full arena moved to a buffer twice the size of its contents rounded up to a power of two, so a scene whose static geometry of one stride passed half the limit asked for a buffer over it (Slop New York: 416 MiB against the default 256 MiB, in about one browser run in four, depending on what was made again before it): the buffer was invalid, and so was every command buffer that drew from it, so the whole frame was lost every frame while the timings looked like a fast GPU. An arena now grows to at most the limit, starts over (everything in it made again on its next draw) when what it holds and the new data do not fit there, and hands data that does not fit even then a buffer of its own. `test/test_wgpu_arenas.c` runs with a device limit of 6 MB (`T3_TEST_ARENA_LIMIT`): no arena past it and the same pictures; its control (`T3_TEST_ARENA_UNCAPPED=1`) must fail.

## v0.187.39 (2026-12-04)

### Added
- `t3_renderer_get_shadow_hold` (`T3_SHADOW_HOLD_GET`): whether the renderer holds its shadow maps now, so code that holds them for renders of its own (a probe capture, an extra view) can put back the hold it found instead of letting it go. test/test_render_objects_lit.c reads it after each set.

## v0.187.38 (2026-12-03)

### Added
- **The depth prepass inside the colour render on GLES too** (`t3_renderer_set_prepass_layers`, `T3_PREPASS_LAYERS_GL`): before the opaque list, the opaque meshes on the prepass layers are drawn depth-only from the render's own sorted list, as WebGPU has done since 0.187.33, so an embedder no longer pays a second walk, sort and render of the scene for a prepass of some layers on GL. The colour programs draw it with colour writes off (GL's separate prepass draws the same), so each pixel's depth is the colour pass's to the bit. Not for an ArrayCamera's views, which draw as before. test/test_prepass_layers_gl.c: the picture with the prepass is the one without it byte for byte over three frames, with one draw more for each mesh on the layer; its control (`T3_TEST_PREPASS_NEAR=1`: the prepass drawn nearer) must change the picture.

## v0.187.37 (2026-12-03)

### Added
- **Cheaper PMREM filters for scene captures, opt in** (`T3_PMREM_FILTER_OPTIONS`): `t3_pmrem_scene_options` takes `ggx_samples` (the sharp levels' GGX samples, r187's 256 by default; a program of its own per count, the loop bound and the Hammersley divisor substituted in r187's text and the lodBias following the count), `integration_size` (the three roughest levels' source mip, r187's 16 by default; r187's `sourceSize` uniform set in the program's block) and `filter = T3_PMREM_FILTER_MIRROR` (the source's own mip chain, a box filter, copied into the sharp levels, for a capture only near-mirror surfaces read). Level 0 is the faces in every mode. A 256 capture with r187's filter reads about 37.7 million texels (31.5 on its two GGX levels, 6.2 on the three integration levels, which cost the same at any cube size); 32 samples and an 8-texel source read 5.5 million, a seventh. `test/test_pmrem_filter.c` (GLES) measures each against r187's on a room of coloured walls and bright lamps, through metal balls of roughness 0.02 to 1: 32 samples and an 8-texel source differ by 1.7 8-bit levels on average at most (25 at a lamp's edge), 16 samples by 2.5 (42), the mirror filter by 11.8 (222: no soft glow round a lamp on a slightly rough ball); its second control (`T3_TEST_PMREM_R187_ONLY=1`, every capture filtered as r187's) must fail.
- **A scene job's filter in steps**: `t3_pmrem_scene_options.filter_steps` splits a job's filter into that many steps of about equal work (whole faces of levels, each copied into the target in its own step), so a capture spread over frames can spread its filter too; `t3_pmrem_scene_job_steps_left` counts them. The PMREM is the one a whole capture makes, byte for byte (`test/test_pmrem_filter.c`, r187's filter and every variant in 2, 3, 5 and 64 steps, into a target holding another room; its control, `T3_TEST_PMREM_DROP_UNIT=1`, leaves a step's last face undone and must fail). Without the options a capture is drawn as before, draw for draw.

## v0.187.36 (2026-12-03)

### Fixed
- **A renderer made after another one was destroyed in the same GL context drew its first frame without some shadows on NVIDIA** (driver 580 and 595: an InstancedMesh caster drawn after a plain mesh's cast nothing; the second frame was right, and Mesa and AMD drew both frames right). Geometries and InstancedMeshes keep their VAOs for every renderer of the context, and the new renderer drew from VAOs the destroyed one's programs had drawn from. Destroying a GLES renderer now has those VAOs made again at their next use, as a new geometry version does (a geometry's morph texture is kept through it, where a new version used to leak it). `test/test_vao_successor.c` models that driver (a draw from a VAO drawn with a deleted program draws nothing) and its control, the VAOs kept (`T3_TEST_KEEP_VAOS=1`), must fail. `test_cast_memo` caught it there (917 texels from a fresh renderer's picture) and passes there now, as `test_vao_successor` does; with the VAOs kept both fail on that driver.

## v0.187.35 (2026-12-03)

### Changed
- **An instanced mesh hidden at a frame's first render is tested the scalar way** by a later render of the frame that finds it shown (its sphere taken then from its instances), where 0.187.34 kept a list of the hidden ones and checked it at every later render: in a city whose game hides most of its instanced meshes, that list cost about what the once-a-frame check saved (the browser profile of a Slop New York port route: `flat_instances` 0.55 ms a frame before 0.187.34, 0.75 with it). The flags are a byte per entry the walks read beside the culling result. test/test_inst_frame.c unchanged (its hidden-then-shown case passes the new way; its control must still fail).

## v0.187.34 (2026-12-03)

### Added
- **Instanced culling spheres checked once a frame**: `t3_renderer_begin_frame(r)` (`T3_BEGIN_FRAME`) marks the start of an embedder's frame of several renders (shadow maps, probes, the scene). An InstancedMesh's culling sphere then follows a change of its instances (`instance_matrix->version`, `count`) from the frame's first render and is kept by its later renders, where every render checked every instanced mesh; a mesh hidden at the frame's first render and shown since is checked at the render that finds it shown. r187 computes an InstancedMesh's bounding sphere only when asked (`computeBoundingSphere`), so this still follows more than it does. Without calls to it every render checks, as before; `T3_TEST_INST_PER_PASS=1` checks at every render even so. test/test_inst_frame.c (GLES; the control must fail), which also times a frame of six renders over 3,000 instanced meshes: 0.410 ms with every render checking, 0.325 ms checked once (llvmpipe, this machine's CPU).

## v0.187.33 (2026-12-03)

### Added
- **A depth prepass inside the colour render**: `t3_renderer_set_prepass_layers(r, layers)` (WebGPU; `T3_PREPASS_LAYERS`) draws the opaque meshes on those layers depth-only before the render's opaque list, from the render's own sorted list and in its own pass, so the colour draws after them shade each of their pixels once. A separate `t3_renderer_render_prepass` walks, culls and sorts the scene a second time and records a pass of its own (about 0.9 ms of CPU a frame for a city of 21,600 meshes). 0 (the default) draws none; GLES ignores it. `t3_renderer_get_prepass_layers`.
- **A WebGPU depth prepass draws with the depth programs** (`T3_PREPASS_DEPTH_PROGRAMS`): each opaque mesh with no alpha test, alpha to coverage, transmission, morph targets or skinning, whose exact caster state (`depth+<instancing>+x<extension>`) a table holds, is drawn with that program in a depth prepass, the inline one above and `t3_renderer_render_prepass` alike, in place of its colour program with no colour written; both vertex stages compute the same `@invariant` clip position, so the depth is the same to the bit. `t3_render_info.prepass_depth` counts them. `T3_TEST_PREPASS_COLOUR=1` draws the colour programs as before. test/test_prepass_depth.c (WebGPU): the scene with the inline prepass draws the picture without it byte for byte over three frames, six meshes drawn with depth programs and the alpha-tested one with its colour program; its control (`T3_TEST_PREPASS_PLAIN_CASTER=1`: the plain depth program for an InstancedMesh too) must fail.

## v0.187.32 (2026-12-03)

### Added
- **Texture update ranges (r187's `Texture.addUpdateRange`)**: `t3_texture_add_update_range(t, start, count)` (in components, as three.js counts them) and `t3_texture_clear_update_ranges`: the next upload after a version bump sends only the texels the ranges cover, on GLES (`texSubImage2D` of each range, as r187's WebGLRenderer does for a DataTexture) and WebGPU (`writeTexture` of each), when the GPU texture already holds the rest (a 2D texture of the same size and format, not flipped); the ranges are sorted and merged, a range over several rows goes as its partial first row, its whole rows and its partial last row, the mip chain if any is made again, and the upload clears them. A texture an app rewrites in part each frame (a pose or a records texture) no longer sends all its texels. `test/test_texture_ranges.c` (GLES and WebGPU): RGBA8 and half float DataTextures through rounds of partial rows, whole rows, overlapping and out-of-order ranges and more ranges than are kept draw what a whole upload of the same pixels draws, byte for byte, with the ranges counted as sent; its control writes a texel outside the ranges and must fail.
- **Several depth views in one call**: `t3_renderer_render_depth_views(r, scene, cameras, targets, count)` draws what `count` calls of `t3_renderer_render_depth_to` draw (a light's cascades into the quarters of an atlas, the tiles of a shadow atlas), but walks the scene for its casters once: the first view walks it (its world matrices brought up to date then, as each call does) and records the entries where casters may be, and the other views draw from that list over the same flattened scene, each culled by its own frustum, with the material hook called for each view's draws as before. `T3_RENDER_DEPTH_VIEWS` tests for it. `test/test_depth_views.c` (GLES and WebGPU): four views with every kind of caster (auto-instanced meshes, groups, an InstancedMesh, a hidden parent, a mesh that does not cast, two cull projections) draw the depth of a call each byte for byte, with the same draws and hook calls, over moves, hides and shows; its control (`T3_TEST_DEPTH_VIEWS_STALE=1`) keeps only the first view's casters and must fail. On WebGPU the views' per-draw data goes to the GPU in one buffer write after the last view, where each view wrote its own.
- **An extension's render hook**: `t3_renderer_set_extension_render(r, name, fill, user)` (r187's `onRenderUpdate` beside the draw hook's `onObjectUpdate`) runs once a render (a render, a depth render, a shadow map's pass, an ArrayCamera view) for each program with the extension, before the draw hook of its first draw there, for values the same for every draw of the render; what it sets holds for the render's draws the draw hook does not set again. `T3_EXTENSION_RENDER` tests for it. `test/test_extension_render.c` (GLES and WebGPU): per-render values set by the render hook and per-object values by the draw hook draw what the draw hook setting all of them draws, byte for byte, with a shadow pass between and two cameras over four frames; its control (`T3_TEST_EXT_RENDER_ONCE=1`) must fail.

## v0.187.31 (2026-12-03)

### Fixed
- **WebGPU: a texture whose pixels were dropped after its upload kept its old colour space** when the change came with a new version (the `needsUpdate` three.js code sets after changing `colorSpace`): with nothing to upload the new version was not taken, and the texture stayed in its old format for good. It now follows the change on the GPU, as it did without a new version and as GLES does. `test/test_texture_on_update.c` changes sRGB to none and back with a new version each time, on GLES and WebGPU (core and compatibility).

## v0.187.30 (2026-12-03)

### Added
- **Multisampled colour resolved without being stored**: `t3_external_target.discard_multisampled` (WebGPU) ends the render's pass with the colour and MRT samples resolved and not stored, as r187's `storeMultisampledColorBuffer = false`, for an embedder that reads only the resolve views; a render whose transmissive draw copies the colour mid-pass stores them all the same. `T3_EXTERNAL_TARGET_DISCARD_MULTISAMPLED` tests for it. `test/test_wgpu_external.c`: the same pictures with and without, the glass with transmission included; its control leaves the flag off and the check that the pass discarded must fail.
- **Material hook**: `t3_renderer_set_material_hook(r, fn, user)` calls `fn(material, object, pass, user)` for each draw a render collects, before anything of the material is read for it (its visibility, program, pipeline state, list, sort and batching, the WebGPU render object), on GLES and WebGPU: the colour lists (`T3_MATERIAL_PASS_COLOR`, or `T3_MATERIAL_PASS_PREPASS` in a depth prepass), each shadow map's casters (`T3_MATERIAL_PASS_SHADOW`) and a depth render's (`T3_MATERIAL_PASS_DEPTH`). It may change the material, its extension too. A render collects its colour lists before its shadow maps, so when the shadow passes called the hook the colour draws are called again before the colour pass. `T3_MATERIAL_HOOK` tests for it. `test/test_material_hook.c` (GLES and WebGPU) with a control that must fail.

### Changed
- **WebGPU render objects**, as r187's `RenderObject`: what each (object, material, group, pass, render context) draws with is kept from draw to draw, its program and its plan (pipeline, vertex buffers and offsets, index buffer), and a draw whose inputs are what they were reuses them instead of choosing the program, building the pipeline state and planning its buffers again. The inputs: the renderer's program inputs (lights, fog, environment, shadows) and the pass's targets (in the key, so a depth or reflection render keeps render objects of its own), the material (every field its program and pipeline state come from, read once a frame, so a field written without a version bump is still seen), the object and its instance attributes, the geometry and every attribute's version. Skinned, morphed and auto-instanced draws plan every draw as before. A per-draw uniform block is compared with what was last streamed where it was streamed. `test/test_wgpu_render_objects.c`: twenty frames of changes a game makes between renders draw what every draw planned in full draws, byte for byte, also with every reuse checked (`T3_TEST_RO_VERIFY=1`); its control must fail.

### Fixed
- **Tests**: `test/test_texture_parity.c` takes anisotropic filtering as the driver's own (GLES and WebGPU agree under 6% of pixels with anisotropy 8, the controls over 10%); `test/test_cast_memo.c` names where its pictures differ, compares a fresh renderer's second frame too and can dump its pictures (`T3_TEST_DUMP`).

## v0.187.29 (2026-12-03)

### Added
- **Occlusion culling from an earlier frame's depth**: `t3_renderer_set_occlusion` takes an embedder's grid of the farthest view depth over the screen (read back from the GPU a frame or two late) with the camera and view-projection it was drawn with; a render through that camera leaves out the objects whose bounding sphere lies wholly behind the grid where it falls, its rectangle widened by the eye's travel since (`sweep` over the nearest depth the rectangle holds, `dilate`, `grow`). Spheres reaching the eye, not wholly inside that view or over a quarter of it are kept; depth passes and other cameras are not affected. `t3_renderer_occlusion_stats` counts the spheres tested and culled; `T3_OCCLUSION` tests for it. `test/test_occlusion.c` (GLES) with a control that gives the grid to another camera and must fail.

## v0.187.28 (2026-12-02)

### Added
- **MRT outputs (r187's `mrt()`)**: a generator extension's `apply` may return `{ mrt: { name: node } }`; the capture draws the state with `renderer.setMRT( mrt( { output, ... } ) )` into a render target of one texture per output, so the program writes them at locations 1.. beside the colour (`t3_gen_program.outputs`, a field tables before it leave 0). An embedder gives the attachments in `t3_external_target` on WebGPU (`mrt_count`, `mrt`, `mrt_resolve`, `mrt_format`, `mrt_blended`; multisampled ones resolve at the pass's end) and with `t3_renderer_set_mrt` on GLES (glDrawBuffers per draw). Opaque draws of programs with the outputs write them; other draws and blended ones leave them as they are. `t3_renderer_mrt_supported`: GLES 3 and core WebGPU devices (compatibility mode cannot mask one target and write another, so the attachments are ignored there). `T3_EXTERNAL_TARGET_MRT` tests for all of it. `test/test_mrt.c` on GLES and WebGPU (1x and 4x MSAA) with a control that declares no attachment and must fail.
- **Extension values by slot**: `t3_extension_slot(name)` resolves a name once to a number (the same for every renderer and program), and `t3_extension_set_uniform_slot` / `t3_extension_set_texture_slot` set what `t3_extension_set_uniform` / `t3_extension_set_texture` set with that name, with the same answers and miss-hook calls; a program finds its entries for a slot on first use and keeps them, so a hook that sets dozens of values a draw does no name lookup or string comparison on the draw. `T3_EXTENSION_SLOTS` tests for it. `test/test_extension_slots.c` (GLES and WebGPU): every value by name on one renderer and by slot on another draw the same pictures byte for byte; its control sets one value by slot to another and must fail.
- **A depth render's casters culled by a box of the caller's**: `t3_external_target.cull_projection` (16 floats) culls the casters of `t3_renderer_render_depth_to` by that projection with the camera's view instead of the camera's own projection, so an embedder that reads only part of a shadow map (a cascade read over its slice of the view) leaves out the casters wholly outside that part; the map is still drawn through the camera's projection, so what is drawn does not change. `T3_EXTERNAL_TARGET_CULL_PROJECTION` tests for it. `test/test_depth_cull.c` (GLES) with a control that passes no projection and must fail.
- **3D textures (r187's Data3DTexture)**: `t3_data3d_texture_new` (a volume of width x height x depth texels, slice after slice; RGBA with 8-bit, half or 32-bit float texels; `t3_texture.is_3d`, `wrap_r`), uploaded as GLES TEXTURE_3D and a WebGPU 3d texture, again on a version bump, and sampled with TSL `texture3D` in an extension or a surface; the capture binds such a slot 3d. An extension texture whose dimension does not match its program's slot skips the draw, named, instead of a GL error or an invalid bind group. Checked by the cartwheel engine's volume-surface gate (GLES and WebGPU, 8-bit, half and float volumes, a rewrite).
- **texture.onUpdate and renderer.initTexture**: `t3_texture.on_update` runs right after either backend uploads a texture (mip chain included) and may drop the pixels the GPU now holds; `t3_renderer_init_texture` uploads at once instead of at the first draw. A texture whose pixels were dropped still follows wrap, filter and anisotropy changes, and a colour space change of an RGBA8 2D texture (a GPU copy into the other format and fresh mips on WebGPU, a read back and respecify on GLES). `test/test_texture_on_update.c` (GLES, WebGPU core and compatibility) with a control that frees the pixels before the upload.

### Fixed
- **WebGPU: 32-bit float textures on a device without float32-filterable** (`T3_FLOAT_TYPE` data textures, data array and 3D textures, float render targets read as maps): bound as unfilterable-float with a nearest sampler (bind group and pipeline layout variants chosen from what each draw binds) where they were an invalid bind group and a lost draw; with the feature they filter as before. Such a texture has no mipmaps without the feature. `test/test_wgpu_float_filter.c` with and without the feature, with a control that puts the old bind back.
- **WebGPU: a draw whose program reads a geometry attribute by name the geometry lacks** is skipped and reported, as on GLES; it was dropped with nothing counted. `test/test_named_attributes.c`.
- **WebGPU: cube textures with flip_y** made their CPU mip chain from freed rows.
- `test/test_camera_position.c` covers TSL cameraPosition in Lambert programs, plain and with a light map.

### Changed
- **Less CPU a frame in big scenes, most of it on WebGPU**: static geometry in arenas drawn with baseVertex and interleaved vertex sets (named per-vertex attributes too) shared between geometries of the same attributes; instance records in arenas started with firstInstance, grown on the GPU with their contents kept; auto-instanced batches bound once a pass; pipelines and buffers found in growing tables; unchanged per-draw uniform blocks keep their bind group; culling spheres refreshed only for objects that moved; shadow caster programs remembered per renderer; extension values compared inline and set by slot. Pictures unchanged (each with its own test in test/run.sh).

## v0.187.27 (2026-12-01)

### Added
- **Geometry attributes read by name, per vertex and per instance**: a program that reads TSL `attribute( name, type )` on a name outside three.c's own slots (an extension's, or a game's surface) binds the geometry's attribute of that name (`t3_geometry_set_named_attribute`), as r187 does. `t3_instanced_buffer_attribute_new` makes r187's `InstancedBufferAttribute` (`t3_attribute.mesh_per_attribute`): set on an InstancedMesh's geometry, it is stepped per instance with the same program text (GLES: divisor; WebGPU: an instance-step vertex buffer). GLES places such attributes at locations the program leaves free and draws through a VAO kept per program; WebGPU binds them by name. A draw whose geometry lacks one is skipped and named in the renderer's error. Geometries with named attributes are not auto-instanced (their attributes are their own). The capture gives its geometry each attribute an extension reads (r187 otherwise compiles the constant 0 for a missing one); give `attribute()` its type (float, vec2, vec3, vec4). `T3_HAS_INSTANCED_BUFFER_ATTRIBUTE` says it exists. `test/test_named_attributes.c` (GLES and WebGPU): a mesh coloured and shifted by per-vertex attributes and an InstancedMesh by per-instance ones; its control gives the instanced geometry per-vertex attributes and must fail.
- **Path, Shape, ShapeUtils, Earcut, ShapeGeometry, ExtrudeGeometry, CapsuleGeometry**: r187's algorithms, computed in doubles as JS computes (`t3_path_*`, `t3_shape_*`, `t3_shape_utils_*`, `t3_earcut_triangulate`, `t3_shape_geometry_new` / `_multi`, `t3_extrude_geometry_new` with `t3_extrude_options`: depth, steps, curve segments, bevels, holes, the WorldUVGenerator's uvs and the cap / side groups; `t3_capsule_geometry_new`). `extrudePath` is not supported yet. `test/test_shapes.c` and `test/test_shapes.mjs` build 21 cases with three.c and with three.js r187 and compare positions, normals and uvs (within 1e-5; worst 3.6e-6), index buffers and groups (exact); the control compares each case with another and must fail.

### Fixed
- **CylinderGeometry / ConeGeometry with a zero radius**: no zero-area tip triangles, as r187's generateTorso (a 12-segment cone is 24 triangles, was 36; index buffer and groups now equal three.js's). `test/test_cylinder_tips.c` with a control.
- **TSL `cameraPosition` in an extension program**: the capture stopped ("uniforms that change with the renderer and have no property: render.cameraPosition") unless the state had transmission; r187's render-group camera position is now a property of every state. `test/test_camera_position.c` (GLES and WebGPU) with a control.

## v0.187.26 (2026-11-28)

### Added
- **`test/test_render_objects_lit_wgpu.c`**: `t3_renderer_render_objects_lit` checked on WebGPU, drawn as an embedder draws (into its own colour and depth views through `t3_renderer_set_external_target`, every pass on its own command encoder through `t3_renderer_set_external_encoder`, read back by it). The scene and the check are those of `test/test_render_objects_lit.c`: a lit set with PCF shadows drawn alone, with the shadow maps held, equals the scene drawn with everything else hidden, byte for byte, at three frames, and no WebGPU validation error is raised. Its control (`T3_TEST_CONTROL=1`) draws the set unlit with `t3_renderer_render_objects` and must fail on that comparison; `test/run.sh` runs both in its WebGPU block. No change to the library: WebGPU already drew the set as the scene does.

## v0.187.25 (2026-11-28)

### Added
- **`t3_renderer_render_objects_lit`**: as `t3_renderer_render_objects`, a few meshes of a scene drawn without walking it, but lit as the scene's render lights them: the scene's lights (visible, on the camera's layers), its environment and its fog, with the shadow maps the last render drew (none is drawn). For a pass that draws a few lit meshes after the rest of the frame, such as a surface that samples a copy of what was drawn under it. `T3_RENDER_OBJECTS_LIT` says it exists. `test/test_render_objects_lit.c`: a lit, shadowed set drawn this way equals the scene drawn with everything else hidden, byte for byte; the control draws it unlit and must fail.

## v0.187.24 (2026-11-28)

### Fixed
- **GLES: a skinned crowd no longer costs the main thread a millisecond a frame** (a regression of 0.187.23). Each
  skinned or morphed draw wrote its bone matrices (or morph influences) to the draw ring by itself: a
  `glMapBufferRange`, a `glUnmapBuffer` and a fence poll a draw, each of which waits for Mesa's glthread driver thread.
  They are now packed after the per-draw blocks of the render call or caster pass they draw in and go up with them,
  one write; a draw outside the prepared lists still writes its own. A third-person scene with 34 animated figures on
  a Radeon RX 7600 (radeonsi): the frame's CPU time 1.2 ms lower than 0.187.23's in every one of 8 paired rounds.
  `T3_TEST_RING_SLICE_EACH=1` writes a slice a draw again (a control). The same packing applies in a cart, where each
  of those writes was a `glBufferSubData` crossing into the host.

### Changed
- **GLES: the uniform ring's store is `GL_DYNAMIC_DRAW`**, not `GL_STREAM_DRAW`: radeonsi keeps a stream buffer in
  system memory, so on a discrete card every per-draw block and bone matrix was read over the bus (about 0.15 ms of
  GPU time a frame in the scene above). `T3_TEST_RING_STREAM=1` is the control.

### Added
- `t3_renderer_render_objects(renderer, scene, camera, objects, count)` (`T3_RENDER_OBJECTS`): draws only the listed
  meshes with the camera, as a render would draw them, without walking the scene: their world matrices as they are,
  culled, sorted and drawn as a render's lists into the current target; no lights (for unlit materials), no fog, no
  background, no shadow maps. `test/test_render_objects.c`: a set of boxes, an instanced mesh and two skinned walkers
  drawn alone equals the whole scene drawn with everything else hidden, byte for byte; the control adds a mesh.
- `test/test_ubo_ring.c` also counts the uniform buffer writes (at most 12 a frame; the control
  `T3_TEST_CONTROL=each` must fail) and the stores' usage (`GL_DYNAMIC_DRAW`; `T3_TEST_CONTROL=stream` must fail).

## v0.187.23 (2026-11-27)

### Changed
- **GLES: the per-draw uniform blocks come from a ring, not an orphaned buffer.** Every render call's per-draw blocks
  and every shadow caster pass's are one slice of a ring buffer bound with `glBindBufferRange`; before, each call
  gave its buffer new storage (`glBufferData` with no data: 1930 times in 300 frames of a four-view race), which
  made the driver find a store and rebind it every time. A slice is written with an unsynchronized
  `glMapBufferRange` once the fence put after the draws that read the slices before it has signalled; a slice that
  would meet one still in use, or does not fit, makes a new store twice the size (up to 16 MB, then the oldest slice
  in the way is waited for). In a cart the slices go up with `glBufferSubData` (the wasmcart `gl` module has no
  unsynchronized map), with no fences.
- **GLES: each draw's bone matrices and morph influences go to a second ring**, a slice a draw bound by range. Each
  skinned or morphed draw used to write them into its program's one uniform buffer, which the draw before could still
  be reading: some drivers then copy through a staging buffer and wait between the two draws.
- `test/test_ubo_ring.c`: 300 frames of three render calls with shadows over 240 boxes of a material each and six
  skinned walkers make 9 uniform buffer stores in all (7210 with the old orphaning, the control
  `T3_TEST_UBO_ORPHAN=1`), and frames 1, 150 and 300 match a fresh renderer's byte for byte.

## v0.187.22 (2026-11-24)

### Added
- **`t3_renderer_set_cover`**: a draw whose program state is in none of the tables no longer has to be skipped. With
  cover on, it draws with the nearest program of the same material kind that covers it: exactly (the same pixels)
  with more lights of each kind, as any draw, and with fog the draw has none of, filled with inert values (a range
  fog from 1e30 to 2e30, a density of 0: the factor is exactly 0); approximately when the program lacks fog, received
  shadows (with reversed depth) or the scene's environment map, or carries another extension that the embedder's
  `cover_ext` accepts (it gets the material's extension and the program's, and whether it is a caster's depth
  program; a shadow caster with an extension no table has takes the depth program cover_ext accepts at the lowest
  cost). Every other feature must be the draw's own (a program reading a map, bones or an alpha test the draw does
  not bind is never used). Exact covers win, then the fewest approximations, then the fewest lights. Each covered
  state is listed once in `t3_renderer_generated_covered` ("<state> <program state>" a line), passed to the hook
  with the draw's object and material and whether the cover is exact, and written to `T3_MISSING_LOG` (the state
  still belongs in the table); it is not in `t3_renderer_generated_missing`. Off by default, so three.c draws as
  three.js r187 (which builds every program) unless an embedder asks. `T3_COVER` says it exists.
  test/test_cover.c (GLES and WebGPU) links the core table and registers parts of the full table: Lambert under one
  light drawn with `lambert+fog` (one more light, inert fog) is byte-identical to its own `lambert+l1000`; a received
  shadow the only program lacks draws unshadowed and is listed as approximate; an extension the embedder lets go of
  draws with the plain program and the plain caster; a map no program has stays missing and undrawn. Its control
  (cover off) skips those draws and fails.

## v0.187.21 (2026-11-23)

### Fixed
- WebGPU: `material.alpha_to_coverage` turns the pipeline's `alphaToCoverageEnabled` on when the pass is
  multisampled (a 4x render target or external target), as r187's WebGPUPipelineUtils does; the WebGPU backend left
  it off, so alpha-tested foliage cards drew with hard, flickering edges there under MSAA while GLES smoothed them.
  The pipeline cache keys on it. `T3_ALPHA_TO_COVERAGE_WGPU` says it exists. three.js's alphaToCoverage program
  (its alpha test as `smoothstep(alphaTest, alphaTest + fwidth(a), a)`, the alpha kept) is not a state of three.c's
  own tables: an extension sets `alphaToCoverage` on its capture material (test/extensions/a2c.mjs), as the
  material's header comment now says. test/test_alpha_coverage.c draws an alpha-ramped plane multisampled on GLES
  and WebGPU and checks the cut-out edge differs with alpha to coverage on from off; its control draws both off and
  fails (the WebGPU run fails without the fix).

## v0.187.20 (2026-11-23)

### Added
- **`t3_renderer_render_transparent`**: the transparent queue alone (transparent and transmissive draws, the back
  faces of double-sided transmissive ones first), the half `t3_renderer_render_opaque` leaves out. It clears
  nothing (an external target's colour and depth are loaded, a background colour does not clear), draws no
  background, reuses the shadow maps the opaque render drew, and with nothing transparent in view draws and binds
  nothing. Opaque then transparent is the picture one `t3_renderer_render` draws, to the byte, with room for an
  embedder's passes over the opaque picture between them (fog from the opaque depth, before transparent surfaces
  blend over it). `T3_RENDER_TRANSPARENT` says it exists. test/test_render_transparent.c checks the byte match,
  an embedder's pass kept under and between the transparent draws, and no draw for a scene with nothing
  transparent (GLES, WebGPU); its control draws the second half with `t3_renderer_render` and fails.

### Fixed
- GLES: a `t3_renderer_render_opaque` to the screen no longer takes the direct path (sRGB encoded in each program,
  straight to the screen) when the scene has transparent draws it left out: the two halves of a split render meet
  in the linear target.

## v0.187.19 (2026-11-21)

### Added
- **`t3_renderer_set_extension_miss_hook`**: the renderer tells an embedder when an extension hook sets a uniform
  or texture the draw's program does not have (`t3_extension_set_uniform` or `t3_extension_set_texture` about to
  return false for want of the name), with the program's state and the name. A program table generated before an
  extension gained a value lacks it, and the value was dropped without a word. `T3_EXTENSION_MISS_HOOK` says it
  exists. test/test_extension.c checks no call while every name exists and one per missing uniform and texture
  (GLES, WebGPU, compatibility mode); its control registers no hook and fails.

## v0.187.18 (2026-11-19)

### Added
- **`t3_extension_camera`**: an extension hook can ask which camera the draw it fills is drawn from (the render's
  camera, a view of an ArrayCamera, a shadow pass's light camera, a cube face's camera in a PMREM scene capture), so
  values it derives from a camera (view-space light positions, say) follow the camera of each render, as r187's
  nodes are built per render camera. `T3_EXTENSION_CAMERA` says it exists. test/test_extension.c checks every
  draw of two renders with two cameras (GLES, WebGPU, compatibility mode); its control expects the first camera for
  the second render and fails.

## v0.187.17 (2026-11-19)

### Fixed
- **Auto-instanced meshes cast their shadows as one instanced draw.** render's lists drew meshes sharing a geometry
  and a material as one instanced draw, but each shadow pass still drew every one of them as a caster of its own:
  200 boxes were 1 colour draw and 200 caster draws. A caster pass now groups the meshes render's lists would batch
  (same rules: a plain mesh, no morph targets, a shear-free matrix, opaque, an extension only when it batches) by
  material, geometry and group, and draws each group of two or more with the InstancedMesh caster r187 uses
  (`depth+instbig`, or `depth+instbig+x<name>`), their world matrices in an instance stream of the pass's own; a
  group whose instanced caster the tables lack draws one by one as before. Meshes outside the light's frustum are
  left out of the group as before. test/test_cast_batch.c (GLES and WebGPU): 200 boxes on a ground plane under a
  directional light's shadow, 4 draws instead of 203, the same picture texel for texel; its control (casters one
  by one, `T3_TEST_CAST_ONE_BY_ONE`) fails. CPU per frame with the map drawn every frame, 890M: GLES 0.045 ms
  against 0.076 to 0.089 one by one, WebGPU 0.077 against 0.093 to 0.116 (GPU time the same within noise, 0.03 ms).

## v0.187.16 (2026-11-19)

### Added
- **ArrayCamera** (`t3_array_camera_new`, `t3_array_camera_add`): several cameras, each with a viewport, drawn
  by one `t3_renderer_render` call (split screen, a map beside the main view). The views share the scene's matrix
  update, the light list, the shadow maps, the target's bind and clear, the instance and per-draw uniform uploads,
  the WebGPU render pass and the GLES output pass; each view has its own lists, culled against its own frustum
  and sorted by its own depth. It draws with the ordinary programs (r187 has array-indexed camera programs for
  this; three.c refills the per-frame values per view), so no table changes. The parity scene `c1-array-camera`
  (four views: wide, close, from above, a narrow one; shadows, a transparent sphere, auto-instanced spheres)
  matches r187's ArrayCamera on WebGPU and GLES. test/test_array_camera.c: two and four views equal the same views
  rendered one by one, a view that looks away adds no draws, and its control (one camera moved) fails.
  Measured on a Radeon 890M (GLES, 512 x 320, 400 meshes with a material each, a shadowed sun, two interleaved rounds of 200 frames, CPU and GPU together): two views 0.81 / 0.75 ms as two renders against 0.69 / 0.67 ms as one ArrayCamera render; four views 1.06 / 1.01 ms against 0.89 / 0.84 ms (the renders one by one draw the shadow map once each). Transmission's framebuffer copy and back-face pass are not made under an ArrayCamera.
  `T3_ARRAY_CAMERA` is appended to the object types.

### Fixed
- tools/emit-programs.mjs writes the `buffer` member of `t3_gen_property` that 0.187.14 added to src/gen/programs.h
  by hand: regenerating three.c's own tables dropped it and the library no longer compiled.
- **A second renderer in one process drew its lit materials white.** What each texture unit holds is tracked per
  process; a renderer that was destroyed had deleted textures (its shadow maps, the DFG table) whose names the driver
  hands out again, and a unit believed to hold such a name was never bound again for the next renderer.
  `t3_renderer_new` and `t3_renderer_destroy` now forget the units. Found by test/test_array_camera.c, which makes
  several renderers and checks that the picture is not saturated.

## v0.187.15 (2026-11-19)

### Fixed
- `T3_VERSION` says 0.187.15: the v0.187.14 tag's checkout still said 0.187.13, and this file had no section for it
  (the one below). Nothing else changed.

## v0.187.14 (2026-11-19)

### Added
- **Extensions can read an r187 `uniformArray`.** Its buffer binding (one of its own in the object group) is filled
  by the extension hook, element by element, with `t3_extension_set_uniform` under the names the extension registered
  (`ext.arr0` .. `ext.arrN`), and uploaded for each draw that changed it, on GLES and WebGPU. `t3_gen_property`
  gains `buffer` as its last field (0: the group's uniform struct, k + 1: the group's buffer k); tables made before
  stay valid as they are. A buffer no property fills is still refused, by the generator and at build, naming the
  binding. test/test_uniform_array.c draws a plane in the colour two elements make, on GLES and WebGPU; its control
  leaves an element at zero and must fail; test/extensions/arrbare.mjs (elements no property names) is refused.

## v0.187.13 (2026-11-19)

### Fixed
- **A program with a buffer binding three.c does not fill is refused, loudly.** An extension reading an r187
  `uniformArray` gets a buffer binding of its own in the object group (`NodeBuffer_object_1` on GLES), which three.c
  never filled; its values were written over the start of the object block instead, and the mesh silently did not
  draw in the colour pass. The generator (tools/program-model.mjs) now stops with the state, the binding and its
  group, and a program from an older table is incomplete at build with the same words in
  `t3_renderer_last_error` (its draws are skipped and counted). Bone matrices and morph influences, the buffers
  three.c fills, are unchanged. test/run.sh `test_uniform_array_refused` (test/extensions/arr.mjs); the generator
  without the check is the control and fails it.

## v0.187.12 (2026-11-19)

### Added
- **BatchedMesh** (`t3_batched_mesh_new`, `_add_geometry`, `_add_instance`, `_set_matrix_at`,
  `_set_visible_at`, `_delete_instance`, `per_object_frustum_culled`, `sort_objects`): many different
  geometries with one material, each instance with its own matrix and visibility, drawn with r187's BatchedMesh
  programs (matrices texture read through the indirect texture) and casting and receiving shadows
  (`depth+batch`). **It feeds the instance id differently from r187, on purpose.** r187 gives the program the
  id once per draw (a uniform on WebGL2, the instance index on WebGPU), so it issues one draw call an instance.
  three.c writes the id into a vertex attribute (`T3_ATTR_BATCH_ID`; each instance owns a copy of its
  geometry's vertices), so a run of visible instances that follow each other in the buffer is one draw on GLES
  and on WebGPU, and culling an instance uploads nothing. The picture is r187's: the parity scene `b1-batched`
  matches r187's BatchedMesh on WebGPU and GLES. Each instance is frustum culled by its bounding sphere, against
  the light's frustum in a shadow pass. test/test_batched.c: a batch equals the same 60 meshes drawn one by one,
  in 1 draw (3 with one hidden and one deleted), and a camera that sees part of the grid draws only those
  instances; its control (another instance hidden) fails. `bridge_indices` (three.c's own, 0 by default) lets two runs with only
  out-of-view instances between them draw as one, the gap clipped; `version` moves with every change to the
  instances, for an embedder's shadow cache. Not there yet: setColorAt, setGeometryAt, optimize(),
  raycasting; opaque instances are not depth sorted.
- State feature `batch` (it takes the place of the feature name `clip`, which no state ever carried: no table
  changes), texture sources `batch.indirect` / `batch.matrices`, 18 states in the base tables (396 in all).
  `T3_ATTR_BATCH_ID` is appended to the attribute slots, so `T3_ATTR_COUNT` grows by one (code that loops to
  it needs no change), and `T3_BATCHED_MESH` to the object types.

## v0.187.11 (2026-11-19)

### Added
- **IESSpotLight and IESLoader.** `t3_ies_spot_light_new` and `t3_light_set_ies_map` (`light->ies_map`): a spot
  light whose shape is a photometric profile, drawn with the programs r187 generates for its IESSpotLightNode (the
  profile replaces the cone: its x is the tilt off the light's axis, its y the twist around it), with or without a
  shadow. `t3_ies_texture_parse` is IESLoader.parse: the text of an IES file (LM-63) as that texture, 180 texels of
  tilt by one row (a single horizontal angle) or 360 (mirrored as the file's range asks; a range ending between
  180 and 360 gets its missing 360 entry), half floats normalized to the brightest direction. `T3_IES` says it
  exists. test/test_ies.mjs compares three profiles with three.js's IESLoader texel for texel (its control, another
  profile, differs); the parity scene `l1-ies` (a symmetric profile casting a shadow, a 0 to 180 degree one, a plain
  spot) matches r187 on WebGPU and GLES.
- **State token `ies<hex>`**: the spot lights of the vector (by id) that are IESSpotLights with an iesMap, as a bit
  mask (`standard+l0030+ies3`); `t3_gen_program` gains `ies` as its last field. States without the token are
  unchanged; a project's table needs regenerating against this version's programs.h, as for any release that changes
  it. Up to eight spot lights can be IES ones.

### Fixed
- A capture with spot lights of two classes (a SpotLight after an IESSpotLight) counted shadow casters per class,
  not per light type (tools/capture-core.mjs); no state of the base tables had both.

## v0.187.10 (2026-11-19)

### Changed
- **Extension names and hooks grow on demand.** A material's extension name may be up to 63 characters (was 31), a
  process may name up to 4096 extensions (was 64), and a renderer holds a hook and a batching flag for every one of
  them (was 64 hooks; the hook of a draw is now found by the extension's id, not by a search). An application that
  joins several extensions into one name per combination ran out of all three. Signatures are unchanged.
  `test/test_extension_names.c` names 300 extensions, one of 63 characters, with hooks on one renderer; its control
  asks for the old limits to hold and fails.

## v0.187.9 (2026-11-19)

### Added
- **MeshToonMaterial** (`t3_mesh_toon_material_new`, `T3_MESH_TOON_MATERIAL`): r187's ToonLightingModel, drawn with
  the programs r187 generates for it. Colour and map, `gradient_map` (`t3_material_set_texture( T3_GRADIENT_MAP )`:
  the light ramp, one tone a texel; without one r187's two tones), emissive with its map and intensity, normal map,
  ambient occlusion, light map, alpha map, vertex and instance colours, fog, skinning, every light type and shadows.
  As three.js asks, a gradientMap is NearestFilter for both filters and clamped: the program reads it that way, and
  one that is not is refused with the reason in the renderer's error. New state kind `toon` and feature `gmap`
  (36 states in the base tables, 376 in all). The parity scene `m1-toon` matches r187 on WebGPU and GLES;
  test/test_toon.c counts the tones a sphere shows (2, 3 and 5 for no map, three and five texels), and its control
  (the same spheres as Lambert) fails.

## v0.187.8 (2026-11-18)

### Fixed
- **Distant surfaces no longer break up into holes on Metal when a depth prepass runs.** The prepass and the
  colour pass draw the same vertices through two programs (WebGPU: two pipelines), and the colour pass keeps a pixel
  only where its depth is not behind the prepass's. Nothing told the compiler to compute the clip position the same
  in both, and Metal (Dawn, so Chrome on macOS and native WebGPU there) did not: about half the pixels of distant,
  nearly flat-on ground failed the depth test and the background showed through in blotches (a racing game's far
  mountains looked bright and patchy). Every WebGPU vertex program now declares its position `@invariant` and every
  GL vertex program `invariant gl_Position` (GL has the prepass too, and WebGL on a Mac runs on Metal through
  ANGLE). `t3_gen_wgsl_invariant_position`, `t3_gen_glsl_invariant_position` (gen_program.h); a program without
  the one declaration they expect is refused, naming it. test/test_invariant_position.c checks all 340 WebGPU and
  340 GL vertex programs of the base tables; its control (the programs without the rewrite) fails. Proved on a
  macOS runner (Apple GPU): the game's cart in Chrome draws the mountains whole with this, with holes without it.

## v0.187.7 (2026-11-09)

### Added
- `t3_renderer_set_missing_hook`: a callback once for each program state the tables lack, when a draw first
  asks for it, with that draw's object and material (valid during the call), so an embedder can say which of its
  objects is not drawn instead of only listing states. The draw is still skipped and the state still listed by
  `t3_renderer_generated_missing`. `T3_MISSING_HOOK` says it exists. test/test_missing_hook.c: the core
  table alone names the sphere and its material once over two frames; the full table never calls it.

## v0.187.6 (2026-11-09)

### Added
- `t3_pmrem_scene_options.min_size`: a scene capture smaller than r187's 256 cube (16 at least).
  r187 raises every `fromScene` to 256, so a probe that asked for 64 or 128 paid for 256.
- `t3_pmrem_scene_job_*`: `fromScene` over several calls, a face of the scene a step, then the
  blur, then the filtered levels, for a capture that would otherwise be one frame's spike. A job keeps
  a source cube of its own, so other PMREMs made between its steps leave it alone.
  `T3_PMREM_SCENE_JOB` says both exist.
- `t3_renderer_set_shadow_hold`: renders made while held draw no shadow map that has been drawn before;
  they use it as it stands, and a map due to be drawn again is still drawn by the first render after the
  hold. For extra views of a scene within a frame (a reflection probe's faces).

### Changed
- PMREM (every `fromScene`, `fromCubemap`, `fromEquirectangular` and a scene's environment):
  the filtered levels' six faces are drawn side by side into one 2D target and copied into the
  cube's faces, where r187 draws each face of each level into the cube on its own (30 passes, each
  waiting on the one before it for a new attachment, and on WebGPU a submit each). The same programs
  and values draw every texel, so the levels are unchanged (GL frames byte-identical). Level 0
  (roughness 0) is the source's own faces, copied: r187's GGX pass reads the source once a texel
  there. On an AMD 890M a 256 scene capture went from about 3.7 to 2.4 ms of GPU time on GL and
  from 5.2 to 3.0 ms on WebGPU.

## v0.187.5 (2026-11-07)

### Added
- WebGPU: `t3_renderer_set_encoder_hook` tells an embedder of each command encoder the
  renderer opens on its own (the frame encoder when no external one is set, a mip chain's,
  a cube's mip chain) right after it opens and right before it finishes, so the embedder can
  write timestamps into those command buffers and time work such as a PMREM capture without
  the gaps between submits. `T3_ENCODER_HOOK` says it exists. GLES: accepted and ignored.

## v0.187.4 (2026-11-01)

### Fixed
- WebGPU: dynamic vertex/index and auto-instance data remain intact when an external
  encoder is detached before submission, including partial attribute updates and
  uniform-stream growth. Track buffers actually bound by outstanding commands and
  reuse their storage after submission; attaching an encoder alone does not force
  allocation. Dynamic streams discard obsolete capacities and release their pool
  on destruction. The constant output triangle is uploaded once.

## v0.187.3 (2026-10-30)

### Fixed
- macOS: a program using three.c failed to link, on an undefined `eglGetProcAddress` from
  `t3_renderer_set_reversed_depth`, since v0.187.0. The weak reference that Linux and Android resolve to
  nothing is an error on macOS. A reversed depth buffer on GLES there now notes and stays off, as on Windows;
  WebGPU has it on every platform.

## v0.187.2 (2026-10-30)

### Added
- `t3_renderer_set_forward_shadows`: the renderer's shadow maps stay on forward depth under a
  reversed depth buffer, so a project's program tables need no `+rdepth` states. three.c's own:
  three.js reverses them too, which stays the default.

## v0.187.1 (2026-10-30)

### Fixed
- Reversed depth at a large far / near: the projection's z row was taken as `w - z` from
  the rounded floats, where `-1 + f / (f - n)` cancels and most of the term is rounding
  error. It now comes from near and far in double, as three.js builds it.

## v0.187.0 (2026-10-30)

three.c on three.js r187: every program recaptured from 0.187.0, PMREMs as cube
render targets, a reversed depth buffer, depth-only render targets, rough diffuse
and a second UV set.

### Added
- `t3_renderer_set_reversed_depth`: reversedDepthBuffer. Depth runs from 1 at the
  near plane to 0 at the far plane in a 32-bit float buffer, so precision is spread
  evenly out to the horizon: no z-fighting far away, and a much farther far plane.
  WebGPU always; GLES where the context has EXT_clip_control, otherwise it notes
  that and stays off, as three.js does. A cart on GL has no such call, so it runs
  with forward depth. Shadow programs take a `+rdepth` state.
- `t3_render_target_options.depth_only` (three.js `count: 0`): a render target with
  no colour attachment, only its depth texture.
- `t3_material.diffuse_roughness`: MeshPhysicalMaterial.diffuseRoughness, EON rough
  diffuse. Rough surfaces look soft and flat at grazing angles instead of plastic.
- `t3_texture.channel`: the second UV set on map, normalMap, aoMap, emissiveMap,
  roughnessMap, metalnessMap, alphaMap and lightMap (states `+c1map` and so on).
  The glTF loader honours `texCoord` and KHR_texture_transform's.
- `t3_cube_render_target_new` and `t3_renderer_set_render_target_ex`: CubeRenderTarget
  and setRenderTarget(rt, face, mip). A cube target with generate_mipmaps builds its
  chain after a render into face 5.
- `t3_texture.mip_levels`: a PMREM's prefiltered levels (isPMREMTexture).
- `t3_external_target.keep_multisampled` and the WebGPU depth prepass, from main since
  0.186.22: `t3_renderer_render_prepass` draws on WebGPU too (`T3_WGPU_DEPTH_PREPASS`).

### Changed
- PMREMs are cube render targets with a mip chain, as in r187, instead of the cube-UV
  atlas. Materials look slightly different, as they do in r187. Face sizes are at least
  256 (a smaller `size` is raised) and no longer capped at 1024.
- WebGPU point shadows use r187's face directions, and point shadow programs read the
  shadow camera's near and far.
- Project program tables must be regenerated: every program changed, and the
  `pmremggx+z<n>` and `pmremblur+z<n>` states are now `pmremggx`, `pmremintegration` and
  `pmremblur`.
- WebGPU: the pass-state cache no longer adds and releases references on every change,
  two host calls fewer per changed binding in a cart.

### Removed
- `T3_CUBE_UV_REFLECTION_MAPPING` and `T3_CUBE_UV_REFRACTION_MAPPING`, as in r187. Test
  `texture->mip_levels > 0` to tell a PMREM.

### Fixed
- Everything r187 fixed in its programs arrives with the recapture, among them specular
  intensity in direct lighting, the ACES Filmic fit, point light shadow seams and the
  PCF radius on non-square shadow maps.
- A PMREM made before the renderer's first render drew with no camera and came out black.

## v0.186.22 (2026-10-28)

A scene structure counter for embedders' caches, cheaper per-draw extension
lookups and texture re-uploads, and shadow maps drawn before a renderer's
first render on GLES.

### Added
- `t3_graph_version()`: a counter that moves on every add, remove and
  reparent (in any scene) and when an object's layers or raycast override
  change through their setters, not on moves, visibility or field writes. An
  embedder keeps a cache of a scene's lights or meshes valid while the value
  is unchanged instead of walking the scene each frame. three.c's own:
  three.js has no such counter.

### Changed
- GLES: a texture's new version of the same size and format is uploaded into
  its existing storage (`texSubImage2D`, as r186's WebGLTextures re-uploads
  into `texStorage2D`) instead of specifying the storage again
  (`texImage2D`); a data texture rewritten every view (clustered light lists,
  froxel lists) no longer reallocates its storage each time.
- `t3_extension_set_uniform` and `t3_extension_set_texture` remember the
  entry a name found, keyed by the name's address and checked against the
  name before use, instead of comparing the name with every uniform of the
  program on each draw (a stack of shading parts filling 15 names a draw over
  up to 64 entries costs one lookup a name).

### Fixed
- GLES `t3_renderer_render_depth` bumps the render stamp, as the WebGPU path
  does. Before a renderer's first render the stamp and every program's were
  0, so shadow casters drawn first (an embedder's cascaded or atlas shadows)
  got no camera uniforms and the shadow map came out empty on the first
  frame.

### Tests
- `test/test_graph_version.c` (no GL): the counter moves on adds, removes,
  reparents and the layers setter and not on moves; the control
  (`T3_TEST_CONTROL=1`, which expects no change across an add) must fail.

## v0.186.21 (2026-10-28)

WebGPU vertex buffers: the layout three.c binds is a tool API, and a program
over the device's limit is refused by name. Destroying a WebGPU renderer makes
no GL call.

### Added
- `tools/program-model.mjs` exports `vertexBufferLayout(attributes, { batched })`
  and `WEBGPU_MAX_VERTEX_BUFFERS` (8): the WebGPU vertex buffers three.c
  binds for a captured program (one per geometry attribute, the instance
  matrix's four columns in one instance-step buffer as r186's
  InstancedInterleavedBuffer, the instance colour in its own). A tool that
  compiles a captured program the way a host draws it uses this layout: one
  buffer per attribute counts the matrix four times, 10 buffers for an
  InstancedMesh with vertex colours, tangents and instance colours that
  three.c draws with 7, and Dawn refuses that pipeline ("Vertex buffer count
  exceeds the maximum number of vertex buffers (8)").
- `programModel` refuses a WebGPU program that needs more than 8 vertex
  buffers, naming its attributes, so a table never carries one.

### Fixed
- `t3_renderer_destroy` on a WebGPU renderer makes no GL call. It deleted
  GL objects it never made (`glDeleteTextures(0)` for each generated shadow
  map among them), and an embedder that imports both APIs (a dual GL /
  WebGPU wasm cart running on WebGPU) trapped when a scene was freed.
  `test/test_wgpu_destroy.c` counts GL deletes around a WebGPU renderer's
  destroy (2 before the fix, 0 now); the control, a GLES renderer, must see
  them.
- WebGPU: a program needing more vertex buffers than the device's
  `maxVertexBuffers` does not build, and the renderer's error names it,
  where its pipeline was a validation error and the draw was lost.

### Tests
- `test/test_vertex_buffers.c`: an InstancedMesh with every optional vertex
  attribute (uv1, vertex colours, tangents, instance colours) and map,
  normal map and ambient occlusion map on a physical material, on GLES and on
  a WebGPU compatibility-mode device: nothing skipped, no validation error,
  each instance its own colour, GL vs WebGPU within 8 per channel (4 on the
  same GPU). The control (white instances) must fail.
- `test/test_vertex_buffer_layout.mjs`: that program's layout is 7 buffers
  (the matrix in one), `programModel` refuses 9, and on Dawn (lavapipe) the
  pipeline builds while the control, one buffer per attribute (10), is
  refused for its vertex buffer count.

## v0.186.20 (2026-10-27)

Material names and KHR_materials factors from glTF, morph targets by name,
blend modes and texture sampling the same on WebGPU as on GLES.

### Added
- The glTF loader keeps each material's name (`t3_material.name`) and reads
  the factors of KHR_materials_sheen, clearcoat, specular, ior,
  transmission, volume, emissive_strength, iridescence and anisotropy into a
  MeshPhysicalMaterial, as r186's GLTFLoader. `test/test_gltf_materials.c`,
  with a control that renames the extensions.
- Morph targets by name: `t3_mesh.morph_target_names` (r186's
  `morphTargetDictionary`, from the glTF mesh's `extras.targetNames`) and
  `t3_mesh_get_morph_target_index`.

### Fixed
- WebGPU draws every blend mode: Subtractive, Multiply and CustomBlending
  (its factors and equations) drew as Normal before, and premultiplied alpha
  was ignored. Min and Max take factors One there, as WebGPU requires.
  GLES's premultiplied Subtractive and Multiply and straight Additive now set
  r186's functions (premultiplied Subtractive turned the colour black).
  `test/test_blend_modes.c` runs every mode on both backends; Normal is the
  control.
- WebGPU samplers take `texture.anisotropy` (it was always 1, so an
  anisotropic texture was blurrier at grazing angles than on GLES), and on
  GLES a texture's wrap, filters and anisotropy changed after its upload apply
  at the next bind, as the WebGPU sampler made at every draw does.
  `test/test_texture_parity.c` compares the two on a grazing mipmapped floor,
  with controls.
- A WebGPU `flip_y` draw (an embedder's bottom-up target) negates the
  fragment program's screen y derivatives: a normal map on geometry without
  tangents was lit from the wrong side against GLES. `test_wgpu_external`
  section I, with a control.
- A mesh with one morph target draws on a WebGPU compatibility-mode device
  (its morph texture now names its 2D-array binding when it is created; it
  was a validation error and nothing drew).


## v0.186.19 (2026-10-27)

A WebGPU viewport depth range for embedder passes, rgba vertex colours, and
the full program table's GL programs brought up to date with the capture.

### Added
- `t3_external_target.depth_min` / `depth_max`: the viewport depth range of a
  WebGPU pass into an external target (both 0 means 0..1). An embedder
  squeezes a pass into the near end of the range (0 to 0.02, say) to draw over
  a depth buffer it keeps, as a first person weapon drawn after the world
  does. GLES ignores the fields (`glDepthRangef` does the same there).
  `test/test_wgpu_external.c` checks the squeezed depths, with a control that
  keeps the full range.
- An rgba colour attribute (`COLOR_0` as glTF exporters write it by default)
  draws with vertex colours instead of the draw being skipped. The program
  reads its first three components; the alpha is ignored, as r186's
  `USE_COLOR_ALPHA` programs are not in the tables. `test/test_vertex_color_rgba.c`
  checks that it draws the same picture as rgb, with a control that a two
  component attribute is still refused.
- `material.alpha_to_coverage` (r186's `alphaToCoverage`) turns on GL's
  sample alpha-to-coverage for the material's draws. It does not soften an
  opaque alpha-tested material's edges yet: r186 gives such a material its
  own program (the alpha kept instead of written as 1, the alpha test
  smoothed), and the tables do not have those programs, so the coverage stays
  full and the picture is the plain alpha test's. WebGPU draws these
  materials as before.

### Changed
- An extension texture may be sampled up to 128 times in one program (was 64).

### Fixed
- The full and core program tables' GL programs of 87 states (shadow maps,
  environment maps, transmission, PMREM and the DFG lookup among them) fill
  every flipY flag of a texture sampled at several places. The capture has
  recorded those flags since 0.186.12, but the checked-in tables were not
  regenerated, so the flags stayed constant 0. Shader text is unchanged.
  `test_builder_parity` (the runtime builder against the tables, field for
  field) passes again.
- `GL_SAMPLE_ALPHA_TO_COVERAGE` is defined where a GL header lacks it (wasm
  carts).
