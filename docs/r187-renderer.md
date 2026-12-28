# The r187 renderer

three.js r187 does not ship shaders: its node renderer builds each program
from the material, the object and the scene at run time. three.c renders with
those same programs by capturing them from three.js itself and turning them
into C tables. This document covers how the tables are made, how the
renderer uses them, and what is specific to WebGPU.

## Shared glTF meshes

`t3_gltf_parse` uses the default scene or the first scene when the file
omits the default. A mesh with one triangle primitive becomes a mesh object.
Several triangle primitives become a group with one child mesh per primitive,
in source order. The loader converts triangle strips and fans to triangles
and skips point and line primitives. It also attaches the node's own children
after the primitive meshes.

Nodes that reference the same mesh share geometry and materials. Each node
starts with the mesh's default morph weights and applies its own overrides.
Moving one node or changing its weights leaves the other instances alone.
Changing a shared material affects all of them.

During import the loader indexes sanitized names and remembers the next
suffix to try for each base name. If an authored node already owns
`Part_1`, successive placements of `Part` are named `Part`, `Part_2`,
`Part_3` and so on. Animation bindings see the same names after import.
The temporary index is freed before the loader returns.

The [loader test](../test/test_gltf_materials.c) checks 1,500 repeated
placements with reserved suffixes. It also parses two placements of
a 70-primitive mesh. One has a child, a translation and a weight override.
It checks both hierarchies and the shared geometry without a GPU.

## Copy render target regions

Use `t3_renderer_copy_rects` between draws to move several rectangles
between two distinct 2D colour targets. For example, scrolling an atlas
one column left keeps the other columns intact.

```c
t3_copy_rect overlap = { 1, 0, 0, 0, width - 1, height };
bool copied = t3_renderer_copy_rects(renderer, previous, next, &overlap, 1);
```

The fields are source x and y, destination x and y, width and height in
texels from the top left. Clear the destination first if unused texels
should be black. Copies run in order and ignore the current scissor.
Both targets must be single-sample with matching colour format, type
and colour space. Only level zero changes. The selected render target
stays selected. Empty batches, aliases, incompatible targets and invalid
rectangles return false before any copy.

## Block-compressed textures

Use `t3_compressed_texture_new` for a regular 2D material map. Supply
pre-encoded BC3, BC4, BC5 or BC7 blocks and check device support first.
For example, a 4 × 4 BC7 texture with three mip levels uses 48 bytes.
Each of the 4 × 4, 2 × 2 and 1 × 1 levels takes one 16-byte block.

```c
if (t3_renderer_texture_format_supported(renderer, T3_RGBA_BPTC_FORMAT)) {
  t3_texture *map = t3_compressed_texture_new(4, 4, T3_RGBA_BPTC_FORMAT,
                                              3, blocks, sizeof blocks);
  if (map) {
    map->color_space = T3_SRGB_COLOR_SPACE;
    t3_material_set_map(material, map);
    t3_release(map);
  }
}
```

The constructor copies the bytes. Start with dimensions divisible by four.
Store each level in row-major block order, largest level first. The renderer
uses the supplied mips without flipping or generating more. For array
samplers use `t3_compressed_array_texture_new`, storing every layer of a
level before starting the next level. Both constructors return NULL on
short input or invalid dimensions, format or level count.

Set the color space before upload. To change it later, keep the blocks and
increment `version` after editing. On core WebGPU a 2D BC3 or BC7 texture
can also switch between linear and sRGB views after `on_update` frees and
clears `pixels`. Compatibility mode requires the original blocks for that
change. See `test/test_extension.c` for a comparison against RGBA8.

## GLES program cache

Call `t3_renderer_set_gl_program_cache(renderer, &cache)` before the first
render or prewarm. Each renderer copies the callbacks. Keep the user data
alive until you clear the callbacks with `NULL` or destroy the renderer.
Existing in-memory programs continue to work when the callbacks change.

1. In `load`, look up the final vertex and fragment strings with their
   lengths, GL vendor, renderer, GL version and shading language version.
   Return zero for a miss. For a hit, call `glProgramBinary` on a fresh
   program and check `GL_LINK_STATUS`. Delete a rejected program and return
   zero to let three.c compile from source.
2. In `prepare`, set `GL_PROGRAM_BINARY_RETRIEVABLE_HINT` on the program.
3. In `store`, use `glGetProgramBinary` and keep the returned bytes and
   format. Copy any strings you need before returning. three.c owns the
   program and repeats uniform block and sampler setup on both paths.

Use trusted local storage and skip the cache if the driver advertises no
binary formats. WebGL2 lacks these binary APIs. WebGPU uses a separate
pipeline path. The [round-trip test](../test/test_gl_program_cache.c) shows
the callbacks and compares frames across renderers.

## Shared instance matrices

Parts of a multipart mesh can share an instance matrix attribute while
each uses its own instance colours. A canopy can change colour with the
season while a trunk shares its position and keeps its bark colour.
When sharing a matrix, retain the shared attribute and release the original
attribute on each part. Set each part's count within its attribute capacity
and increment the attribute version after edits.

On WebGPU the renderer checks the colour attribute identity and version
when looking up an instance record within a frame. Up to four combinations of
colours and named instance attributes can stay cached per matrix attribute.
Further combinations use separate buffers. If a named instance
attribute uses a separate buffer, the renderer binds the record at its
offset and starts the draw at instance zero. This keeps the offset local
to the record buffer.

## Blending and draw order

With `transparent = false`, normal blending is off. Explicit additive,
subtractive, multiply and custom modes still combine colors in the
linear target on both backends. This keeps the opaque shader variant
and draw list. For example, to accumulate a constant per covered
fragment, use additive blending and disable depth testing and depth
writes. Use a linear output target to read back numeric values.

GLES skips its direct sRGB shortcut if an opaque draw blends.
`test/test_blend_modes.c` checks all modes with both values of
`transparent` against the same expected output bytes.

## Cutout shadows

For a leaf card or wire fence, set `mesh->base.cast_shadow = true` and
`material->alpha_test = 0.5f`. The shadow pass samples the alpha of `map`
and a grayscale `alpha_map`. With both present it multiplies the two
samples before testing against the threshold. Each map follows its own UV
transform. Use grayscale for a separate mask since the r187 shadow shader
reads its red channel. By default, with a zero threshold a transparent material still
casts a solid silhouette. This technique gives binary coverage and does
not simulate light transmission through tinted glass.

Both built-in tables include `depth+map+atest`, `depth+amap+atest` and
`depth+map+amap+atest` for the first UV set. Instanced, skinned, morphing
and batched meshes add `+instbig`, `+skin`, `+morph` or `+batch` after
`depth`. A second UV set adds `+c1map` or `+c1amap` after `+atest`.
Extensions go last, as in `depth+instbig+map+atest+xswell`. Capture
additional combinations in [the project table](#a-projects-own-table).
A missing variant is reported and falls back to the unmasked caster.
Use UVs on any separate shadow geometry too. With manual shadow updates,
call `t3_renderer_shadow_needs_update` after changing the mask.

## Fractional shadow coverage

For a gauze curtain or a fading object, enable `shadow_dither` on its
material. Visible blending and shadow coverage are independent.

```c
mesh->base.cast_shadow = true;
material->transparent = true;
material->opacity = 0.4f;
material->shadow_dither = true;
```

The caster multiplies opacity by the alpha of `map` and the red channel
of `alpha_map`, treating absent textures as 1. Values at or below
`alpha_test` cast no shadow. Above it, the product gives the fraction
of shadow samples that should block light. A deterministic hash of
world position chooses the samples. Camera depth targets are unaffected.
For an external depth pass set `t3_external_target.shadow_map` to true.

A filtered shadow map averages the coverage. A hard filter can show
individual dots. Moving a caster or shifting the light can introduce
shimmer. Use one face of a thin sheet to avoid counting it twice.
The result attenuates all channels equally and ignores physical
transmission and refraction. Request a refresh after changing opacity
if you manage shadow updates manually.

Both default tables include the `depth+trans` caster, with optional
`+map` and `+amap` before `+trans`. The same geometry prefixes and UV
suffixes as cutouts apply. For example, an instanced RGBA caster uses
`depth+instbig+map+trans`. Generate additional UV and deformation
variants in the project table. Rebuild consumers of `t3_material`
when upgrading.

## Capturing the programs

`tools/gen-programs.mjs` loads three.js 0.187.0 (downloaded from npm into
`build/three-r187` on first use) and, for each **state**, builds a small scene
that exercises it: one mesh with the material, the lights, the fog, the
shadows. It renders that scene once with `WebGPURenderer` on webgpu-node
(WGSL) and once with `forceWebGL` on webgl-node (GLSL ES 3.00), each in a
fresh Node process, and reads the program back from the mesh's own render
object.

Next to each program it writes a JSON manifest: the bind groups, every
uniform's name, type and byte offset, the textures (sample type and view
dimension) and samplers, the extra buffers (bone matrices, morph influences),
and the vertex attributes.

**Which property feeds which bytes** is found by fingerprinting. Before the
render, every supported property gets a value nothing else in the scene has
(`material.color`, `material.roughness`, each light's colour and position,
the camera matrices and so on). After the render, the uploaded uniform
buffers are searched for each value. Then:

- **Coverage:** every uniform byte must be explained by a property. A uniform
  nothing explains is captured a second time in a different world (another
  buffer size, viewport and seed). If its bytes are the same both times it is
  a constant and recorded with its bytes; if not, the capture fails.
- **Copies:** a value found in more than one place is recorded at each place.
- **Ambiguity:** two properties that claim overlapping bytes fail the
  capture, unless one is optional and smaller than the other.
- **Templates:** a few counts are baked into the program text instead of
  uniforms (bone count, morph target count, the morph texture's width). They
  are captured at values that occur nowhere else, recorded, and substituted
  for the object at hand when the program is built.

`--check` captures every state twice in fresh processes and fails if
anything differs. For mock devices, generation defaults to the smaller
of four jobs or the available parallelism. Each job processes one state
and backend at a time. Set `T3_CAPTURE_JOBS` to an integer from 1 to 32
to control concurrency per generator. Count each generator separately
when building several project tables at once. Device recordings and real
GPU captures run serially. Log lines stay in state and backend order.

`tools/emit-programs.mjs` turns the captures into `src/gen/programs_gl.c`,
`src/gen/programs_wgpu.c` and `src/gen/programs.h`, plus r187's DFG lookup
table (`src/gen/programs_dfg.c`). The tables are checked in, so building
three.c needs neither Node nor three.js.

A backend's shaders differ by a few lines per feature, so a table stores its
distinct lines once and each shader as the list of its lines, deflated
together (about 0.2 MB per backend for the full table's 413 states). The
first program built from a table inflates its text (kept for the table's
other programs) with stb_image's inflater, which three.c already carries for
PNG. A full-table wasm cart is about 1.25 MB (0.9 MB with the core table).

## State names

A state is a material kind, then features, then optional counts, joined
with `+`:

    standard+map+nmap+shadow+l1101+s100

- **Kind:** `basic`, `lambert`, `phong`, `toon`, `standard`, `physical`, `normal`,
  `points`, `psprite`, `line`, `sprite`; `depth` (the shadow caster);
  `output` (the output pass); `bg*` (scene backgrounds); `pmrem*` (the PMREM
  generator's passes).
- **Features:** the material, object and scene properties that change the
  program text. Examples: `map`, `nmap`, `vcol`, `fog`, `fog2`, `trans`,
  `atest`, `inst`, `instbig`, `icol` (instance colours), `skin`, `morph`,
  `gmap` (a Toon material's gradientMap, NearestFilter and clamped as three.js asks),
  `shadow`, `env`, `senv`, `cenv`, `ds` (double sided), `bs` (back side),
  `tm*` (tone mappings), `lin` (linear output). The full list is `FEATURES` in
  `tools/gen-programs.mjs`.
- **`lDPSH`:** the number of directional, point, spot and hemisphere lights.
  Lit kinds default to `l1100` and always have an ambient light.
- **`sDPS`:** how many directional, point and spot lights cast shadows.
- **`ies<hex>`:** which spot lights are IESSpotLights with an iesMap, as a bit mask over the vector's
  spot lights in id order (`standard+l0030+ies3`: the first two of three). Such a light's cone comes from its
  profile texture, so its program differs; a state without the token has none. A draw takes a program whose mask
  equals the frame's (a program's extra spot lights, covering a smaller vector, are plain ones).
- **`x<name>`:** an extension module (`tools/extensions/<name>.mjs`) that
  adds TSL nodes and uniforms of its own before the capture (see
  "Extension programs").

`allStates()` in `tools/gen-programs.mjs` is the base table.
`tools/gen-states.txt` adds the states three.c's own scenes and tests draw;
`tools/emit-programs.mjs` emits exactly those two lists.

## Adding a state

When a scene draws a material state the table lacks, the renderer records
it. `t3_renderer_generated_missing(r)` returns the names, one per line. Then:

    echo "standard+fog+l1001" >> tools/gen-states.txt
    node tools/gen-programs.mjs --states standard+fog+l1001
    node tools/emit-programs.mjs
    ./build.sh

## A project's own table

three.c's own table covers its tests and common states. An application that
draws other combinations, or wants a smaller binary, builds its own:

    node tools/gen-project-table.mjs --name mygame --out gen/ --states mygame-states.txt \
        [--missing missing.log ...] [--cache build/t3-captures] [--check]

- `mygame-states.txt` lists the states the project draws, one per line. The
  same list serves both backends.
- `--missing` merges logs of states a run could not draw into the list. A
  native build writes that log with `T3_MISSING_LOG=<file>`; a cart can collect
  `t3_renderer_generated_missing`.
- With `--check`, each new state gets two independent captures per backend.
  Only a successful batch enters the cache. A failed comparison leaves
  previous cache entries intact and the new states eligible for retry.
- Captures are cached, so a rerun only captures new states. Capturing needs
  Node and three.c's `npm install`, but no GPU: it runs on a mock device that
  answers three.js's capability queries the way the recorded real devices did
  (`tools/mock-gpu.mjs`, `tools/gpu-answers.json`), and every capture of the
  full table comes out byte-identical to one on real devices. `--real-gpu`
  captures on webgl-node and webgpu-node instead. The generated C needs none
  of this, so it is usually checked in.

The tool writes `gen/mygame_gl.c` and `gen/mygame_wgpu.c`. Compile them with
three.c's `src/` on the include path and register them before the first
render:

    extern const struct t3_gen_table mygame_gl, mygame_wgpu;
    t3_register_program_table(&mygame_gl, &mygame_wgpu);

Registered tables are searched before three.c's own. Built with
`T3_TABLE=core`, three.c keeps only the programs the renderer draws with
itself (output pass, backgrounds, PMREM, shadow casters: about 0.1 MB per
backend instead of the full table's 0.5 MB), so the project's table is
the only source of material programs.

An embedder that compiles every file in `src/` and `src/gen/` itself (rather
than through `build.sh`) gets the full table; `-DT3_TABLE_CORE` picks the core
one instead. `src/builder.c` compiles to nothing without `-DT3_BUILDER`.

## Covering a state no table has

A table is only as complete as the runs that listed its states. With
`t3_renderer_set_cover(r, true, ext, hook, user)`, a draw whose state no table
has (after the light vectors that cover it, and the runtime builder in a
`T3_BUILDER` build) draws with the nearest program of the same material kind
that covers it instead of being skipped:

| The program differs by | Cover |
| --- | --- |
| more lights of each kind | exact (as for any draw: the extra lights are inert) |
| fog the draw has none of | exact: a range fog from 1e30 to 2e30 or a density of 0, a factor of exactly 0 |
| no fog, no received shadow (nor reversed depth), no scene environment | approximate: drawn without it |
| another extension | as `ext(user, want, have, caster)` says: 0 exact, more a cost, less than 0 never |
| anything else (maps, deformations, alpha test, side, blending, instancing...) | never: the program would read what the draw does not bind |

Exact covers win, then the fewest approximations, then the fewest lights. A
shadow caster whose `depth+x<name>` no table has takes the depth program of the
same deformations that `ext` accepts at the lowest cost (none: the plain caster,
if it accepts dropping the extension). Each covered state is listed once in
`t3_renderer_generated_covered` (`<state> <program state>` a line), passed to
`hook` with the draw's object and material and whether the cover is exact, and
written to `T3_MISSING_LOG`, since it still belongs in the table; it is not in
`t3_renderer_generated_missing`. A program with an extension other than the
material's runs that extension's fill hook, so an embedder that accepts one
installs its hook (`t3_renderer_set_extension`) from `hook`, which runs before
the draw. Off by default: three.js r187 builds every program and has no such
lookup. `test/test_cover.c` checks each row on GLES and WebGPU, with a control.

## Building states at run time

Built with `T3_BUILDER=1` (`./build.sh` or `wasm/build.sh`), three.c carries
three.js r187 itself, in an embedded QuickJS (quickjs-ng), and a draw whose
state no table has gets its program built on first use: the same capture
`tools/gen-programs.mjs` runs (`tools/capture-core.mjs` on the mock GPU),
turned into a program by the same code the emitter uses
(`tools/program-model.mjs`), kept for the rest of the process.
`tools/fetch-builder-deps.sh` fetches QuickJS and the three.js package
(checked against their SHA-256); the build embeds them.

    T3_BUILDER=1 T3_TABLE=core ./build.sh

- A built program equals the one the emitter writes for that state, field
  for field (`test/test_builder_parity.c` builds every state of the full
  table both ways), and draws the same pixels.
- Building costs a few hundred milliseconds per state on first use (each
  capture runs in a fresh JS runtime, since three.js numbers its nodes per
  process), so it suits development and the long tail. Built states are
  still listed by `t3_renderer_generated_missing` and `T3_MISSING_LOG`:
  feeding that list to `tools/gen-project-table.mjs` moves them into the
  project's table, where they cost nothing.
- QuickJS and three.js's 3.7 MB of JS add about 4.7 MB to the binary (a
  core-table cart grows from 0.9 MB to 5.6 MB of wasm, more than the 1.25 MB
  of a full-table cart). The thread that renders needs a little over 1 MB of stack for a
  build (QuickJS's own bound); `wasm/build.sh` gives a builder cart 4 MB.
- A build needn't happen on the frame, or twice. A host's program source
  (`t3_renderer_set_program_source`) is asked for each state first, and may
  give the program's model (JSON text), or say it isn't ready: that draw is
  left out and asked for again at the next one. A
  `t3_program_builder` makes models on whatever thread has it, and the text
  can be kept in a file for the next run, beside
  `t3_program_builder_version`.
- A state with an extension (`x<name>`) is built with the extension module
  among the builder's files as `ext-<name>.mjs`: `T3_EXTEND="ext/glow.mjs
  ..." T3_BUILDER=1 ./build.sh` embeds each (`tools/embed-builder.mjs` takes
  them after its output), and an embedder with its own `t3_builder_files`
  adds them there. An x-state whose module isn't embedded fails to build and
  is listed as missing. The extension's hook is still the application's
  (`t3_renderer_set_extension`).

## Extension programs

An application's own shading is written the way a three.js r187 application
writes it: TSL on the material. A generator extension is a module that
exports `name` and `apply()`; `apply` gets the capture scene (`THREE`,
`TSL`, `mat`, `mesh`, `props`, `sentinel`, ...) and changes the material
before the capture, for example:

    const tint = uniform(new THREE.Color()).setName('tint');
    tint.setGroup(sharedUniformGroup('tintFrame', 0, THREE.NodeUpdateType.RENDER));
    mat.colorNode = materialColor.mul(tint).mul(texture(map, uv()).rgb).mul(scale);

- A uniform the application fills at run time gets a sentinel value and is
  registered as `props['ext.<name>']`, so the fingerprint finds its bytes.
- A texture the application binds is named `ext.<name>` (`texture.name`),
  which becomes the binding's source in the manifest.
- A uniform in the default object group travels with each draw; one in a
  group of its own (`sharedUniformGroup`, with an update type, as r187's own
  `renderGroup`) is uploaded only when its bytes change. r187 names a GLSL
  uniform block after its group, so a group needs a name none of its
  uniforms has.

The state takes `x<name>` (`standard+map+xtint`) and is captured and emitted
like any other. three.c's own table carries only `xtint`
(`tools/extensions/tint.mjs`, which its tests draw). A project keeps its
modules and states in its own tree:

    node tools/gen-project-table.mjs --name mygame --out gen/ --states mygame-states.txt \
        --extend path/to/terrain.mjs

At run time a material picks the extension and a renderer registers the hook
that fills it:

    static void fill_tint(t3_extension_ctx *c, void *user) {
      const struct game *g = user;
      float scale = object_scale(g, t3_extension_object(c));
      t3_extension_set_uniform(c, "tint", g->tint, 3);
      t3_extension_set_uniform(c, "tintScale", &scale, 1);
      t3_extension_set_texture(c, "tintMap", g->tint_map);
    }
    t3_material_set_extension(m, "tint");
    t3_renderer_set_extension(r, "tint", fill_tint, game);

- The material's extension is part of its program key: the renderer picks the
  table program whose state has the same kind, features, lights and `x<name>`.
- The hook runs for each draw of an extension program, as r187's
  `onObjectUpdate` does, on GLES and WebGPU alike; it may run more than once
  for a draw (GLES fills the frame's per-draw blocks before drawing), so it
  only sets values. Uniforms land where the manifest put them; textures bind
  with the program's other textures, and a texture's `flipY` flag follows
  the texture (`gpu_made`). r187 gives each sample of a texture its own
  `flipY` flag on GLES, and every one is filled.
- `t3_renderer_set_material_hook(r, fn, user)` calls `fn(material, object, pass, user)` for each draw a render
  collects (colour lists, a depth prepass, a light's shadow map, a depth render), before anything of the material is
  read for it, so the hook may set the material's extension (or any field) per pass; after the shadow passes the
  colour draws are called again. A shared material holds the hook's last call within a pass.
- A hook that sets many values a draw can resolve each name once:
  `t3_extension_slot("tintScale")` gives a number for the name (the same for
  every renderer and program), and `t3_extension_set_uniform_slot(c, slot, v, n)`
  and `t3_extension_set_texture_slot(c, slot, t)` set what the name calls set,
  with the same answers and miss-hook calls; each program finds its entries
  for a slot the first time it is asked, so a draw does no name lookup.
- A DepthTexture the extension samples with compare (r187's
  `texture(depth).compare(ref)`) gets a LessEqual comparison sampler on
  WebGPU, linear unless the texture is nearest filtered; on GLES the GL
  texture's own compare mode applies.
- TSL that reads a second UV set (`uv(1)`) reads the geometry's `T3_ATTR_UV1`
  attribute, at its own fixed location on GLES.
- Limits: an extension program holds up to 64 uniforms of its own, and an
  extension texture may be sampled up to 128 times in it; a renderer holds
  hooks for up to 64 extensions. A program past a limit is refused as
  incomplete: its draws are skipped and the renderer's error says which
  ("too many extension uniforms", "sampled too many times").
- A draw whose extension has no hook, or whose hook left a texture unset, is
  skipped, counted in `info.skipped` and named in the renderer's error.
- Values that are the same for every draw of a render (a light's matrices,
  a time: r187's `onRenderUpdate` beside the draw hook's `onObjectUpdate`)
  can go in the extension's render hook,
  `t3_renderer_set_extension_render(r, name, fill, user)`: it runs once a
  render (a render, a depth render, a shadow map's pass, each view of an
  ArrayCamera) for each program with the extension, before the draw hook of
  the program's first draw in it, with no object or material
  (`t3_extension_camera` is the render's). What it sets holds for the
  render's draws the draw hook does not set again, so the draw hook sets
  only what differs between objects. The draw hook is still needed.
- A draw hook whose values for a program follow from a key it can name (the
  material, a flag of the object) and from state that holds for a whole
  render can set them once for each key a program meets in a render:
  `t3_extension_program(c)`, `t3_extension_renderer(c)` and
  `t3_extension_render_stamp(c)` (0.187.52) name the program, its renderer
  and that renderer's render, and a program keeps what was set (uniforms
  until set again; with a render hook, textures until the render ends), so a
  hook that remembers the key of each program's last fill may return at once
  when it meets it again.
- Meshes with an extension are not auto-instanced: each object is its own
  draw, so its values are its own. `t3_renderer_set_extension_batching(r,
  name, true)` says the extension's hook reads nothing of the object (only
  per-frame values): its meshes are then auto-instanced like any other (the
  table needs the `+instbig` state too), and the hook runs once a batch,
  with the batch's first mesh. Batching is off by default; it is three.c's
  own (three.js renders each mesh on its own).
- Shadow casters: r187 draws the shadow pass with the material's
  `positionNode` (and its `colorNode`'s alpha), so an extension material
  casts with `depth+x<name>` (`depth+instbig+x<name>` and so on for the
  object's deformations), filled by the same hook. A table without that
  state lists it as missing and the plain caster draws.
  `tools/extensions/swell.mjs` (vertices pushed along their normals) and the
  `e2-extension-shadow` scene check it.
- A mesh's shadow geometry (three.c's own, three.js has none): `t3_mesh_set_shadow_geometry`
  gives a mesh a geometry its shadow maps draw in place of `geometry` (three.c's
  shadow pass, and the depth renders whose `t3_external_target` says
  `shadow_map`), with the same material, matrices and culling by its own sphere;
  colour renders, depth prepasses and other depth renders draw `geometry`. An
  embedder that switches a mesh's geometry by distance from the camera (a level
  of detail) keeps its shadows at a level of their own. `test/test_shadow_geometry.c`.
- MRT outputs, as r187's `mrt()`: an extension's `apply` may return
  `{ mrt: { name: node, ... } }`, outputs written beside the colour. The
  capture sets `renderer.setMRT( mrt( { output, ...those } ) )` and draws into a
  render target with a texture for each, so the program writes the colour at
  location 0 and the outputs at locations 1.. in their order
  (`t3_gen_program.outputs` counts them). An embedder gives the attachments:
  on WebGPU in `t3_external_target` (`mrt_count`, `mrt`, `mrt_resolve`,
  `mrt_format`; resolved at the pass's end with MSAA), on GLES with
  `t3_renderer_set_mrt(r, count, blended)` over the framebuffer it binds
  (COLOR_ATTACHMENT1..). An opaque draw of such a program writes them; a draw
  of a program without the outputs, and a blended one (unless `blended`),
  leaves them as they are (a WebGPU write mask of none, a GL_NONE draw
  buffer). The renders must draw straight into the embedder's target (a
  linear output and no tone mapping). A WebGPU device in compatibility mode
  cannot mask one target and write another, so there the attachments are
  ignored and the colour alone is drawn: `t3_renderer_mrt_supported` says
  which. `test/test_mrt.c` (table from `test/extensions/mrt.mjs`) checks
  both backends and 4x MSAA.

- Array and integer textures, as r187 has them: `t3_data_array_texture_new`
  (DataArrayTexture, sampled with `texture(map, uv).depth(layer)`) and
  `t3_data_texture_new_format` with `T3_RED_INTEGER_FORMAT`,
  `T3_RG_INTEGER_FORMAT` or `T3_RGBA_INTEGER_FORMAT` (read with
  `textureLoad`, texelFetch on GLES). r187's TSL types an integer texture as
  one only for a 32-bit type (`UnsignedIntType` / `IntType`: R32UI, RG32UI,
  RGBA32UI and the signed ones); with a smaller type it declares a float
  texture, which the integer data cannot bind to. Pack 16-bit values into a
  32-bit texture instead. `tools/extensions/layers.mjs` and the
  `e3-extension-textures` scene check both.
- 3D textures: `t3_data3d_texture_new` (Data3DTexture: a volume of width x
  height x depth texels, `wrap_r` its wrapR) in RGBA with 8-bit, half or
  32-bit float texels (or an integer format), sampled by an extension with
  TSL `texture3D(tex, uvw)`. GLES TEXTURE_3D, WebGPU dimension 3d; pixels
  rewritten and `version` bumped upload again. An extension texture whose
  dimension is not the program's (a 2D texture where it samples texture3D,
  or a volume where it samples a 2D texture) skips the draw with a note.
- 32-bit float textures (`T3_FLOAT_TYPE`: data textures, data array and 3D
  textures, render targets read as maps) on WebGPU, as r187's
  WebGPUBindingUtils binds them: on a device with `float32-filterable` a
  program's filterable slot takes them as they are; on one without, the slot
  is bound as `unfilterable-float` with a non-filtering (nearest) sampler
  (a bind group layout and pipeline layout variant of the program, chosen by
  the formats a draw binds), so they are read nearest and the draw is not lost
  to an invalid bind group; they get no mipmaps there (the generator's linear
  pass cannot read them). `test/test_wgpu_float_filter.c` checks a data
  texture and a render target on devices with and without the feature
  (`T3_TEST_WGPU_F32_OLD=1`, the bind before, is its control). An embedder's
  texture adopted with `t3_texture_from_wgpu` is bound as its program
  declares.
- A program may have up to 16 texture bindings over all its groups (WebGPU's
  default per-stage limits for textures and samplers, and GLES 3's units).
  r187 binds a texture that both stages read twice. A program over the
  limit (or the device's, if lower) does not build: its draws are skipped
  and the renderer's error names it. `tools/extensions/mosaic.mjs` and the
  `e4-extension-many-textures` scene draw thirteen.
- A texture's sampling settings are part of the program (r187 reads a
  nearest-filtered texture with `textureLoad` and bakes wrap modes into the
  code), so an extension's textures at run time need the filters and
  wrapping its module captured them with.

`test/test_extension.c` (both backends) and the `e1-extension`,
`e2-extension-shadow`, `e3-extension-textures` and
`e4-extension-many-textures` scenes (under `tools/parity-r187.mjs`, against r187
running the same TSL) check it.

## ArrayCamera

`t3_array_camera_new` and `t3_array_camera_add(array, camera, x, y, w, h)`: several cameras, each with a
viewport, drawn by one `t3_renderer_render(r, scene, &array->base)`. Done once for all the views: the scene's
matrix update, the light list, the shadow maps, the target's bind and clear, the upload of the instance stream
and of the per-draw uniform blocks, on WebGPU the render pass and on GLES the output pass. Each view has its own
lists, culled against its own frustum and sorted by its own depth (they follow each other in the renderer's
lists), its lights in its own view space, and its viewport and scissor; the programs' per-frame values are
refilled as each view starts.

r187 draws an ArrayCamera with programs of its own (the camera matrices in uniform arrays, indexed by a camera
index set per draw) and loops over the cameras inside each object's draw. three.c draws view after view with the
ordinary programs: the same picture (the parity scene `c1-array-camera` matches r187's on both backends) and
no extra program states. Not made under an ArrayCamera: transmission's framebuffer copy and the back-face pass
of double-sided transmission. test/test_array_camera.c compares two and four views with the same views rendered
one by one, checks that a view which looks away adds no draws, and prints the time of both ways.

## BatchedMesh

A BatchedMesh (`t3_batched_mesh_new`, state feature `batch`, caster `depth+batch`) draws with r187's
BatchedMesh programs: each vertex's instance matrix is read from the matrices texture (four RGBA32F texels an
instance) through the indirect texture (R32UI), both r187's layouts. What three.c changes is where the program
gets the id it looks up. r187 feeds it per draw: a uniform (`nodeUniformDrawId`) set before each instance's
draw on WebGL2 without WEBGL_multi_draw, the instance index on WebGPU (one `drawIndexed` an instance, its
number as firstInstance). Either way that is a draw call an instance. three.c feeds the id from a vertex attribute,
`t3_batchId` (`T3_ATTR_BATCH_ID`, GL location 12): tools/program-model.mjs turns the uniform's declaration
into the attribute's (`#define nodeUniformDrawId uint( t3_batchId )`) and the WGSL builtin parameter into a
vertex input, and checks a batch program has exactly the one it expects. Each instance therefore owns a copy of
its geometry's vertices, and the instances that are visible and follow each other in the buffer are one draw: 48
instances with one hidden and one deleted are three draws, not 46. The indirect texture is the identity (the id
is the instance's own), so culling uploads nothing.

Per render the instances are tested against the camera's frustum (the light's in a shadow pass) by their
bounding spheres, and the runs are built from the survivors (`t3_batched_mesh_last_draws` reports them). A
transparent material's instances are sorted back to front first, so they are separate draws unless neighbours
stay in order. On WebGPU a batch program binds one vertex buffer an attribute plus the id: seven with normals, uv,
vertex colours, tangents and a second uv set, inside the eight every device has; a program over the limit is
refused by name, as for any other.

The parity scene `b1-batched` (four geometries, 48 instances, shadows cast and received) matches r187's own
BatchedMesh on both backends; test/test_batched.c compares a batch with the same meshes drawn one by one and
counts the draws, with a control.

## renderer.info

`t3_renderer_info` counts what r187's `renderer.info.render` counts, including
r187's output pass: one draw and one triangle whenever a render to the screen
has an sRGB output or tone mapping, also when three.c encoded in each program
and drew no output pass itself.

## Drawing with the tables

For each draw the renderer works out the state from the material, the
object, the scene and the light counts, and looks it up. If there is no exact
light vector, a captured program whose counts cover the scene's is used and
the unused light slots are left empty.

Draws are sorted as r187 sorts them: render order, then opaque front to back
and transparent back to front by the projected depth of the object's origin.
`t3_renderer_set_sort_bounds(r, true)` (three.c's own, off by default) sorts
opaque meshes and instanced meshes by the centre of their cached world
bounding sphere instead, which is what geometry built far from its object's
origin (merged world-space chunks, instanced scenery) needs for front to
back order to hold. Render order, transparent objects and skinned meshes keep
r187's order. `test/test_scene_sort.c` checks it.

When a WebGPU program is built, its fragment program goes through
`t3_gen_sink_statements` (`src/gen_sink.inc`, since 0.187.43).
r187 writes each value where the node that makes it is first built, not where
it is used: a lit program computes its indirect terms (the dielectric single
and multiple scattering, the ambient and hemisphere irradiance) before its
lights and only reads them after, so a loop over lights (an extension's
clustered lights) or a shadow branch runs with them held in registers. The
pass moves a statement of `main` to just after a block (a loop or an if)
when nothing it passes, the block included, reads what it writes or writes
what it reads, and only when every variable it reads is written by a
statement that moves with it or is needed after the block anyway, so the
move holds nothing else longer. It does the same inside every block's
bodies, never moves a statement into or out of a block or across a
`discard`, `return`, `break` or `continue`, and leaves a statement that
takes derivatives (`textureSample`, `dpdx`, `fwidth`, `texture`, `dFdx`, or
a function that does) where it is. The same operations on the same operands
run, so the picture is the same to the bit; the tables keep r187's text. On
an RX 7600 (RDNA3) a clustered-lights road program went from 96 registers
(10 waves a SIMD) to 80 (12). GLES keeps r187's order: Mesa's GLSL compiler
grafts a value into its one use inside a basic block, then folds constants
and rebalances the expression it made, so a value moved next to its use can
round differently there (WGSL reaches the driver as a graph of operations,
where the order of statements does not change the arithmetic).
`test/test_sink.c` checks known programs, every fragment program of the
base tables (the same lines, the text outside `main` unchanged; on WebGPU
every changed one still compiling) and a lit scene on WebGPU byte for byte
against r187's programs (`T3_TEST_SINK_OFF=1`); its control
`T3_TEST_SINK_WRONG=1` must fail.

`src/gen_program.c` reads the manifest into a list of fill operations, one
per property, and splits them into per-frame operations (camera, lights, fog)
and per-draw ones (matrices, material values). Per-draw uniform blocks for
the whole frame are packed into one buffer:

- on GLES, written as one slice of a ring buffer and bound with `glBindBufferRange`;
- on WebGPU, streamed and bound with dynamic offsets.

The GLES ring is one uniform buffer that every render call's per-draw blocks
and every shadow caster pass's go into, slice after slice, wrapping at the
end. Nothing is orphaned: before the ring, each render call and each caster
pass gave its buffer new storage (`glBufferData` with no data), which made
the driver find a store and rebind it every call. A slice is written with an
unsynchronized `glMapBufferRange` once the fence put after the draws that
read the slices before it has signalled (frames later, in practice); a slice
that would land on one still in use, or that does not fit, makes a new store
twice the size instead of waiting, up to 16 MB, past which it waits for the
oldest slice in the way. The store is a `GL_DYNAMIC_DRAW` buffer: radeonsi
keeps a `GL_STREAM_DRAW` one in system memory, so on a discrete card every
block was read over the bus. Each draw's bone matrices and morph influences
are packed into the same slice, after the per-draw blocks of the render call
or caster pass, and bound by range: one write a render call, where a write a
skinned draw (each a map, an unmap and a fence poll, and with Mesa's glthread
each of those waits for the driver thread) cost a crowd of figures about a
millisecond of the main thread a frame. A draw outside the prepared lists
writes its own to a second ring. In a cart (the wasmcart `gl` module has no
unsynchronized map) the slices go up with `glBufferSubData`, which GL orders
against the draws that read them, and no fence is kept.
`test/test_ubo_ring.c` checks it: 300 frames of three render calls with
shadows, 240 boxes of a material each and six skinned walkers make 9 uniform
buffer stores in all where the orphaning made 7210, at most a few writes a
frame (not one a skinned draw), every store `GL_DYNAMIC_DRAW`, and the frames
match a fresh renderer's.

`t3_renderer_render_objects` draws a list of meshes with a camera as a render
would, without walking the scene (an embedder's pass over the few meshes that
moved, into a motion target): their world matrices as they are, culled,
sorted and drawn as the opaque and transparent lists, with no lights, fog,
background or shadow maps. `test/test_render_objects.c` holds it to the
picture of a whole-scene render with everything else hidden, byte for byte.

On GLES the GLSL is compiled with fixed attribute locations. In the default
fast path the program also gets an epilogue that encodes sRGB, so it can
draw straight to the screen. `t3_renderer_set_exact_output` turns that off.

On WebGPU `t3_renderer_set_encoded_blending` does the same with translucent
surfaces and tone mapping too, for a picture that blends as WebGLRenderer's
does: r187's WGSL gets a function that tone maps (the exposure is a value past
the render group's own) and encodes its colour before it returns
(`t3_gen_wgsl_encode`; `test/test_wgsl_encode.c` runs it over the base table).
What transmissive materials let through can't be read back from such a picture,
so it is drawn on its own first, as WebGLRenderer.renderTransmissionPass does.
Renders into a target, in fog, by an ArrayCamera or in two halves keep the
linear target and the output pass.

On GLES an InstancedMesh's instance matrices and colours are uploaded when
their version changes or more instances are drawn than were sent: the drawn
instances (the first `count`) go into new storage for the buffer
(`glBufferData`), not into the old storage in place, which could wait for
the GPU to finish the previous frame's reads. Drawing fewer instances, with
nothing changed, uploads nothing. `test/test_instance_stream.c` checks it.

## Embedder passes

For an embedder that composes three.c's drawing with its own:

- `t3_renderer_render_opaque(r, scene, camera)` renders the opaque queue
  only, alpha-tested cutouts included; transparent and transmissive
  materials are left out. Shadows and the rest of the scene setup run as in
  `t3_renderer_render`, and no material is changed, so the next ordinary
  render draws the transparents again.
- `t3_renderer_render_prepass(r, scene, camera)` (GLES and, since
  0.186.22, WebGPU) is a depth prepass into the embedder's scene framebuffer: the
  opaque queue with colour writes off whatever the materials say, alpha
  discard and vertex displacement kept, and no background or output pass.
  The usual clearing and render target rules apply, and colour writes are
  back on when it returns. `test/test_prepass_mask.c` checks that no
  material turns colour writes back on during it. On WebGPU every vertex
  program declares its clip position `@invariant`, so the prepass's
  pipeline and the colour pass's compute the same depth for a vertex (Metal
  otherwise schedules the position with whatever the fragment stage
  reads, and the colour pass then failed its depth test on about half the
  pixels of distant ground); `test/test_invariant_position.c` checks every
  vertex program of the WebGPU table.
  Since 0.187.32 a WebGPU prepass draws each opaque mesh whose exact caster
  state (`depth+<instancing>+x<extension>`) a table holds with that depth
  program instead of its colour program (no alpha test, alpha to coverage,
  transmission, morph targets or skinning): the same depth, none of the colour
  program's fragment work. `t3_render_info.prepass_depth` counts them.
- `t3_renderer_set_prepass_layers(r, layers)` (WebGPU, 0.187.32) draws the
  prepass inside the colour render: the opaque meshes on those layers drawn
  depth-only first, from the render's own sorted list and in its own pass, so
  there is no second walk, sort or pass of the scene. A game's big occluders
  (a city's buildings) on a layer of their own give most of a prepass's saving
  in shading for little of its cost. `test/test_prepass_depth.c`. GLES does
  the same since 0.187.38 (`T3_PREPASS_LAYERS_GL`), with the colour programs
  and colour writes off, except for an ArrayCamera's views;
  `test/test_prepass_layers_gl.c`. A GLES prepass of its own
  (`t3_renderer_render_prepass`) draws with the depth programs too since
  0.187.42.
- Since 0.187.42 the colour draws over a prepass write no depth for the meshes
  the prepass drew (the same object, material and group): the depth there is
  the prepass's to the bit, and a draw that writes no depth may be depth tested
  before its fragment program runs even when that program discards (an
  alpha-tested leaf card), so what lies behind the nearest surface is not
  shaded. Inside the colour render this is automatic; after a prepass of its
  own, the embedder brackets the colour render that loads its depth with
  `t3_renderer_set_prepass_loaded(r, true)` and `(r, false)`
  (`T3_PREPASS_LOADED`). `t3_render_info.prepass_loaded` counts those draws.
  `T3_TEST_PREPASS_DEPTH_WRITE=1` writes depth from every colour draw, as
  before.
- Since 0.187.60 such a colour draw whose program discards (an alpha test,
  alpha to coverage, an extension's cut), for a mesh the prepass drew with that
  same program, is tested depth EQUAL instead of LessEqual (materials tested
  LessEqual only). The depth is the mesh's exactly where its discards kept a
  fragment, so the same fragments are drawn, and the cut-out parts of a card
  fail the depth test before the fragment program runs (LessEqual passed them:
  nothing nearer was drawn there). The discards stay: where two cards cross or
  lie in one plane, a fragment one card drops can have the depth the other
  wrote. `t3_render_info.prepass_equal` counts these draws;
  `T3_TEST_PREPASS_EQUAL=0` draws as before. `test/test_prepass_equal.c`.
- Since 0.187.50 a colour render over a prepass of its own
  (`t3_renderer_set_prepass_loaded`) draws the scene's background texture depth
  tested: only where the prepass drew nothing, since the colour draws of the
  meshes it drew cover the rest. The same picture, without shading the
  background (r187 draws it with no depth test) behind the whole scene. Not
  when the prepass drew a mesh with colorWrite off, nor with reversed depth.
  `t3_render_info.background_tested` says it was; `T3_TEST_BG_DEPTH_OFF=1`
  draws it everywhere as before. `test/test_background_prepass_gl.c`.
- Since 0.187.53 a GLES prepass draw that has no depth program of its own (an
  alpha-tested or alpha-to-coverage material, a skinned mesh) draws its colour
  program built with its colour reduced to its alpha (`fragColor = vec4( 0.0,
  0.0, 0.0, ( <its value> ).w )`): the discard, its alpha test, a
  `gl_FragDepth` and the alpha that alpha to coverage reads are the same
  statements, and the compiler drops the lighting that only fed the colour
  (Mesa's radeonsi compiled all of it even with colour writes off; WebGPU
  drivers drop it on their own from the colour target's write mask).
  `t3_render_info.prepass_alpha` counts those draws;
  `T3_TEST_PREPASS_ALPHA_OFF=1` draws the colour program as before.
  `test/test_prepass_alpha_gl.c`.
- Since 0.187.56 `t3_renderer_set_prepass_enclosing(r, max_triangles)`
  adds to the prepass inside the colour render the plain opaque meshes (no
  alpha test or alpha to coverage, not an InstancedMesh) of at most that many
  triangles whose world bounding sphere holds the camera (a sky box, a sea or
  ground plane, a room). The painter sort has no meaningful place for such a
  mesh, so it was shaded before what lies in front of it covered it; with its
  depth laid first those pixels fail the depth test. The colour draws keep
  their order, so the picture is the same. 0 (the default): none.
  `test/test_prepass_enclosing_gl.c`.
- GLES calls a draw (since 0.187.58; `T3_TEST_GL_CALLS_OLD=1` makes the calls
  as before, for comparison). A sampler that reads a texture from a source every
  program shares (the DFG table, a light's shadow map, the environment, an
  extension texture of one name) has one texture unit for every program (units
  17 to 30, given out as programs are built; the material's own textures take
  units from 0), so a program change leaves it bound. A group block (but the
  per-draw one) is read from the buffer of any program whose block there holds
  the same bytes this render: camera, lights and fog, and an extension's
  render-hook values, are uploaded once and stay bound across program changes.
  Culling is enabled only from off and its face set only when it changes; 2D
  array and 3D bindings are cached as 2D and cube ones are. In a browser each
  WebGL call is validated and sent to the GPU process, so on a scene of about a
  thousand draws these calls were most of the frame's main thread on GL.
  `test/test_gl_calls.c` counts every GL call of a frame (wrappers over the
  GLES 3.0 entry points) and pins a budget.
- Texture update ranges (`t3_texture_add_update_range`, r187's
  `Texture.addUpdateRange`, in components): the next upload after a version
  bump sends only the texels they cover, on GLES and WebGPU, when the GPU
  texture already holds the rest (2D, same size and format, not flipped).
- `t3_renderer_render_depth` (GLES) and `t3_renderer_render_depth_to` (both
  backends, into a rect of a depth-only target) draw the shadow caster pass
  from any camera, for the embedder's own shadow maps.
  `t3_renderer_render_depth_views` draws several of them in one call (a
  light's cascades into an atlas): each view draws what its own
  `render_depth_to` draws, but the scene is walked for its casters once, by
  the first view, and the others draw from the casters it found, each culled
  by its own frustum.
- `t3_renderer_begin_frame(r)` (0.187.34) marks the start of an embedder's
  frame of several renders: an InstancedMesh's culling sphere is then checked
  against its instances once a frame (at the frame's first render, and for a
  mesh hidden then, at the render that finds it shown) instead of at every
  render. r187 recomputes it only on `computeBoundingSphere`. Since 0.187.51 a
  mesh is checked when a render's walk first reaches it shown in the frame,
  not all of them at the frame's first render: a mesh under a hidden group
  (a city's tree cells out of range) is not read at all. The walk also tests
  the occlusion depth (`t3_renderer_set_occlusion`) only for the meshes it
  reaches shown and on the camera's layers, the ones whose answer is read
  (`T3_TEST_INST_EAGER=1` and `T3_TEST_OCCL_BULK=1`: every mesh, as before).
  The views of `t3_renderer_render_depth_views` after the first test only the
  casters the first view listed and leave one out by its sphere without
  reading it (`T3_TEST_CAST_SKIP_OFF=1`: read every one). Since 0.187.52 a
  walk's frustum tests are made a block of 4 spheres at a time as it first
  reads a block, not over every sphere of the scene before it: the same
  answers for the few thousand entries a city's walk reaches, without testing
  the tens of thousands under hidden groups (`T3_TEST_CULL_EAGER=1`: every
  sphere first, as before).

Several pieces follow r187's own code:

- **Output pass:** r187's generated output program (tone mapping and colour
  space).
- **Environment maps:** r187's PMREM generator (`src/renderer_env.inc`). It
  draws a cube or equirectangular map, or a scene, into a mipmapped source
  cube, blurs scene captures, and fills a cube render target's mip levels: GGX
  sampling on the sharp ones, integration over a small source mip on the rough
  ones, all with r187's own generated programs. The filtered levels (1 and
  down) are drawn side by side into one 2D target, a level a row and its six
  faces along it, and copied into the cube's faces (glBlitFramebuffer, WebGPU
  copyTextureToTexture); level 0 is the source's faces, copied. r187 draws each
  face of each level into the cube on its own, and each of those passes waited
  for the one before it. A PMREM is the cube texture with
  `mip_levels` set (`t3_cube_render_target_new`, drawn by face and level with
  `t3_renderer_set_render_target_ex`). On WebGPU a cube target's mip chain goes
  through a 2D texture per level and a copy, since compatibility mode samples a
  cube only as a whole cube.
  fromScene takes r187's options (`t3_pmrem_from_scene_ex`: the face size,
  the position the cube camera renders from, and a target to draw into
  again), and `t3_pmrem_from_cubemap_into` / `_equirectangular_into` are
  fromCubemap / fromEquirectangular's target argument, so a reflection probe
  refreshed every few frames keeps one target. `min_size` lets a capture be
  smaller than r187's 256 (16 at least), and `t3_pmrem_scene_job_*` spreads one
  over several calls (a face of the scene a step, then the levels). The
  `r11-pmrem-probe` scene checks it. Beyond r187 (0.187.37, `T3_PMREM_FILTER_OPTIONS`):
  `filter_steps` splits a job's filter into steps of about equal work (whole faces
  of levels, each copied into the target in its step), the same PMREM byte for
  byte; `ggx_samples` gives the sharp levels fewer GGX samples (a program of its
  own per count, the loop bound and the Hammersley divisor substituted in r187's
  text, the lodBias following the count) and `integration_size` the rough
  levels a smaller source (r187's `sourceSize` uniform, set in the program's
  block); `T3_PMREM_FILTER_MIRROR` copies the source's mip chain into the sharp
  levels. `test/test_pmrem_filter.c` measures each against r187's.
- **Shadows:** depth maps drawn with the captured caster programs.
  Point lights use a cube map with r187's face directions for each backend.
  A renderer keeps depth maps for up to 16 shadow-casting lights at a time.
  The map of a light that no longer casts in the render (removed or
  destroyed) is reused by the next new caster, so a scene that adds and
  removes lights does not run out of maps. A map belongs to a light by
  address and id together, so a new light that a reused allocation puts at
  a destroyed light's address never gets that light's stale map.
  `test/test_shadow_cache.c` checks both.

## WebGPU

`t3_renderer_use_wgpu(r, device, queue, format)` takes any `webgpu.h`
device: Dawn natively (native-dawn), emdawnwebgpu in a wasm cart.
`src/gen_wgpu.c` builds the following from the manifests:

- shader modules;
- bind group layouts;
- pipelines, cached per render state;
- bind groups, cached per texture set.

What else it does:

- **Uniform stream:** one buffer per frame, written with a single queue
  write.
- **Submits:** by default each render submits, as r187 does. With
  `t3_renderer_wgpu_defer` the frame's renders share one command buffer, and
  `t3_renderer_wgpu_submit` sends it.
- **Embedder hooks:** an embedder can pass its own command encoder
  (`t3_renderer_wgpu_set_encoder`) and swapchain view
  (`t3_renderer_wgpu_set_output`). An external target
  (`t3_renderer_set_external_target`) may set a viewport depth range
  (`depth_min`, `depth_max`; both 0 means 0..1): a pass squeezed into the
  near end (0 to 0.02, say) draws over a depth buffer the embedder keeps,
  as a first person weapon drawn after the world does. GLES ignores the
  fields (`glDepthRangef` does the same there).
- **Vertex buffers:** one per geometry attribute, the instance matrix's four
  columns in one instance-step buffer (64 bytes an instance; a batch's record
  is 80, the matrix and a colour), as r187's `InstancedInterleavedBuffer`,
  and the instance colour in one of its own. The most any program needs is
  7 (an InstancedMesh with position, normal, uv, colour and tangent, and
  instance colours), inside the 8 every WebGPU device has (`maxVertexBuffers`,
  core and compatibility mode). A program over the device's limit does not
  build: its draws are skipped and the renderer's error names it, where a
  pipeline would be a validation error. `tools/program-model.mjs`
  `vertexBufferLayout` gives the same layout to tools that compile a captured
  program as a host draws it (a tool that gave each matrix column a buffer of
  its own counted 10 for that program and refused it), and `programModel`
  refuses a WebGPU program over 8. `test/test_vertex_buffers.c` and
  `test/test_vertex_buffer_layout.mjs` check both.
- **Blending:** a pipeline's blend state is the material's, as GLES sets it
  (r187's WebGLState.setBlending): Normal, Additive, Subtractive and Multiply,
  straight or premultiplied alpha, and CustomBlending with its own factors and
  equations (Add, Subtract, ReverseSubtract, Min, Max; Min and Max take
  factors One, as WebGPU requires).
- **Samplers:** a texture's sampler takes its anisotropy (when every filter
  is linear, as r187's WebGPUTextureUtils), so a grazing floor is as sharp as
  on GLES. On GLES, a texture's wrap, filters and anisotropy changed after its
  upload apply at the next bind.
- **Instances in view:** an InstancedMesh partly in view draws only the runs
  of its instances in view (`t3__instance_runs`), the colour, prepass and
  shadow passes alike, each run a draw whose first instance is the run's
  start, so every instance keeps its place and its `instance_index`. The
  instances are tested in blocks of consecutive ones (one instance when the
  mesh holds fewer than 128, 8 up to 2,047, 32 past that) by a sphere around
  their spheres (the geometry's sphere through each instance matrix) grown by
  a tenth, against the view's frustum (a shadow or depth render's: its cull
  box), and blocks of 8 or more also against the occlusion depth
  (`t3_renderer_set_occlusion`) for the camera it was drawn from. A block out
  of view between two runs is drawn with them unless it holds more than 32,768
  triangles (a draw costs more to submit than that many triangles cost the
  GPU), so a mesh partly in view is nearly always one draw; a mesh wholly in
  view is one draw, and a mesh with `frustum_culled` off or a bounding sphere
  set by hand is drawn whole. The runs a render finds for a mesh are kept for
  its other passes and groups in that render, and a block covering more than
  16 x 16 texels of the occlusion depth is not tested against it. Since
  0.187.51 every 8 blocks are bounded by one sphere too, tested first: a run
  of blocks wholly out of view, wholly in view or hidden is decided once
  (`T3_TEST_IRUNS_FLAT=1`: each block on its own). Since 0.187.61 an embedder can have a
  camera's tests made on other threads while its own goes on (`t3_renderer_cull_ahead`, three.h): the meshes' spheres
  against the frustum and the occlusion depth and these blocks against the depth, read by the render only for the very
  sphere values tested, so the same lists and runs to the bit. Instances out of view draw nothing, so the picture is the
  same to the bit; what goes is their vertex work, which RDNA3's Vulkan driver
  does not cull in the shader as its GL driver does (a city's trees and
  buildings seen from above: about a fifth of the triangles of a 1080p frame).
  `renderer.info.instances_culled` counts the instances left out.
  `test/test_instance_runs.c` holds the picture to the one every instance
  draws; `T3_TEST_INSTANCE_RUNS=0` draws every instance (the reference), `=2`
  shrinks the spheres (the control, which must fail). GLES draws every
  instance as before (GLES 3.0 has no first instance for a draw).
- **Triangles culled before rasterisation:** on WebGPU a plain mesh drawn
  with many triangles (`t3_renderer_set_triangle_culling`, by default 2,048 or
  more in its draw range or group) gets, before the render's pass, a compute
  pass that leaves out its triangles that cannot draw a sample: outside a clip
  plane, facing away under the material's side, or covering no sample of the
  pass's pattern (the pixel centre, or the standard four). Each test keeps a
  margin for rounding (the vertex program's float matrices against a
  model-view-projection made in double, the rasteriser's sub-pixel snapping),
  and a triangle within it is drawn. The kept triangles keep their order and
  their indices (count, scan, write), and the draw reads them with
  `drawIndexedIndirect`, so the picture is the same to the bit. The pass reads
  the positions from a copy of four floats a vertex and skips a tile of 128
  triangles whose sphere is wholly outside a clip plane. It serves the colour
  pass and the depth prepass inside the render, for opaque draws of a single
  camera whose vertex program places vertices as r187's standard transform
  does (no displacement, skinning or morphing). A Vulkan driver that does not
  cull triangles in its vertex stage (RADV on RDNA3) otherwise sets up every
  one. By default a render culls only when its draws of that size hold
  524,288 triangles in all (`T3_TRIANGLE_CULL_RENDER` sets it): the pass, its
  job table and the indirect draws cost something of their own that a few
  hundred thousand triangles do not repay. A threshold set with
  `t3_renderer_set_triangle_culling` or `T3_TRIANGLE_CULL` culls every
  render. The culling's cached bind groups hold a reference to each of their
  buffers, so a buffer's handle never comes back as another buffer while one
  is cached (a cart's handles are addresses in its memory, reused as soon as
  an object is let go). `renderer.info.triangle_cull_draws` and
  `triangle_cull_tested` count them. `test/test_triangle_cull.c` holds the picture to the one every
  triangle draws (one and four samples, with and without the prepass, a
  BackSide and a double-sided mesh, a mirrored one, 16-bit, 32-bit and no
  indices, groups and a draw range, a camera 6 km from the origin);
  `T3_TRIANGLE_CULL=0` turns it off, `T3_TEST_TRICULL_WRONG=1` culls the
  faces the pipeline keeps (the control, which must fail). GLES is unchanged.
- **Bottom-up targets:** a `flip_y` draw (an embedder's bottom-up target)
  negates the fragment program's screen y derivatives (`dpdy`), so a normal
  map on geometry without tangents is lit as on GLES.
- **Projection:** three.js builds WebGPU's projection z row from near and far.
  three.c does that for the usual projection, and a projection the
  application edited (an oblique near plane, as r187's Reflector and
  Refractor set to clip at the mirror plane) keeps its edit, its z row
  remapped to WebGPU's clip space (z' = 0.5 z + 0.5 w).

**Compatibility mode** (no `core-features-and-limits`, which is what
wasmcart gives carts) needs a few things, and the renderer handles them:

- Cube textures declare their cube binding dimension when created.
- A mesh's morph texture is created to bind as a 2D array, so a mesh with a
  single morph target draws.
- Cube mipmaps are built on the CPU, because a GPU pass cannot sample one
  face.
- A DepthTexture used as a map takes r187's compatibility program (`cm`),
  which reads it as `texture_2d<f32>`.
- A DataArrayTexture is created to bind as a 2D array, and its mipmaps are
  drawn from the level above bound that way, the layer picked per draw
  (r187's `main_2d_array` mipmap pass).

## Checking against three.js

`tools/parity-r187.mjs` renders every scene with three.c (`bench-native`,
GLES, or WebGPU with `--wgpu`) and with unmodified three.js r187 on the same
backend (`tools/ref-r187.mjs`, webgl-node or webgpu-node), then compares the
two images. `tools/ref-r187-browser.mjs` is the same reference in Chromium.
Measured three.js defects that three.c does not copy are listed in the tool
and reported apart from failures.

## Atlas tiles

For a 2D data texture with `flip_y` disabled, edit a rectangle of
`texture->pixels` and mark it in texels. Include the border texels used for
filtering. For example, a 128 by 128 tile with a one-texel border at slot
(2, 1) has its top-left texel at (260, 130).

```c
if (t3_texture_add_update_rect(texture, 260, 130, 130, 130))
  texture->version++;
```

The call rejects empty and out-of-bounds rectangles. Batch up to 16 tiles
before incrementing the version once. GLES and WebGPU read each tile with
the source stride of the full image. The first upload, a change of storage,
flipped pixels or too many rectangles triggers a full upload. Use a
non-mipmapped filter for an atlas with independently managed levels.

You may mix rectangles with component ranges. The upload consumes both.
Use `t3_texture_clear_update_ranges` to clear both lists manually.

## glTF texture transforms

`t3_gltf_parse` reads `KHR_texture_transform` on the texture slots the
loader supports. For example, this base color map samples the upper right
quarter of an atlas using the second UV set.

```json
{
  "baseColorTexture": {
    "index": 0,
    "extensions": {
      "KHR_texture_transform": {
        "texCoord": 1, "offset": [0.5, 0], "scale": [0.5, 0.5]
      }
    }
  }
}
```

As in r187's GLTFLoader, the transform sets `t3_texture.offset`,
`repeat` (from scale) and `rotation` in radians about the UV origin.
The extension's `texCoord` overrides the slot's selection. Set 1 selects
UV1. Other values use UV0. Export the chosen coordinates on the mesh.

The loader decodes each texture once. Slots with the same texture index,
UV channel and transform share a texture object. A distinct view copies
the pixels and sampler settings, so budget for an additional texture.
The original texture stays unchanged when another slot selects a different
atlas region. See `test/test_gltf_materials.c` for the shared-image test.

## Clearcoat normals on UV1

When the clearcoat and base material use different layouts, supply both
`T3_ATTR_UV` and `T3_ATTR_UV1` on the geometry. Select the second set on
the coat texture before binding it.

```c
material->clearcoat = 1.0f;
coat_normal->channel = 1;
t3_material_set_texture(material, T3_CLEARCOAT_NORMAL_MAP, coat_normal);
```

The generated renderer selects `physical+cc+ccn+c1ccn` for this case.
For project tables, capture the appropriate light and mesh variants with
`c1ccn` after `ccn`. UV0 uses the original `physical+cc+ccn` program.
The [readback test](../test/test_clearcoat_uv.c) moves UV1 by half a
texture and compares the highlight to a UV0 render with the same offset.
It switches back to UV0 on the same material to check cache invalidation.
