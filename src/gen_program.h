/* A GLES program built from the GLSL three.js r187's node renderer generates
 * (src/gen/programs_gl.c), run with the manifest's uniform blocks.
 *
 * The program text is executed as captured, except for one mechanical edit:
 * the generated vertex shader numbers its attributes in its own order
 * (standard+map has uv at 0, normal at 1, position at 2), and three.c keeps
 * one VAO per geometry at fixed locations, so the `layout(location = N)` of
 * each attribute is rewritten to the fixed location of its name. Anything the
 * rewrite does not know fails the build loudly.
 *
 * Uniform data lives in std140 blocks, one per manifest group, each with a
 * CPU mirror: writers fill named property slots (the manifest's fingerprinted
 * byte ranges), t3_gen_gl_flush uploads the groups that changed. */
#ifndef T3_GEN_PROGRAM_H
#define T3_GEN_PROGRAM_H

#include "gl.h"
#include "internal.h"
#include "gen/programs.h"

/* Fixed attribute locations: one VAO per geometry serves every program
 * (the generated GLSL is renumbered to these, gen_program.c). */
enum {
  A_POSITION = 0, A_NORMAL = 1, A_UV = 2, A_COLOR = 3, A_TANGENT = 4, A_UV1 = 5,
  A_INSTANCE_MATRIX = 7, /* 7..10 */
  A_INSTANCE_COLOR = 11,
  A_SKIN_INDEX = 6, A_SKIN_WEIGHT = 15,
  A_BATCH_ID = 12   /* a BatchedMesh's t3_batchId (never skinned or instanced) */
};

#ifndef GL_UNIFORM_BUFFER
#define GL_UNIFORM_BUFFER 0x8A11
#endif
#ifndef GL_INVALID_INDEX
#define GL_INVALID_INDEX 0xFFFFFFFFu
#endif

#define T3_GEN_MAX_GROUPS 6
/* texture bindings a program may have, over all its groups: WebGPU's default
 * limits (maxSampledTexturesPerShaderStage, maxSamplersPerShaderStage: 16,
 * and a binding is visible to both stages), and 16 units on GLES 3. A
 * program with more fails to build and says so. */
#define T3_GEN_MAX_TEXTURES 16
/* flipY flags of one extension texture, one per sample of it: a splat terrain samples
 * each layer array 24 times (base and overlay, triplanar, near and far) */
#define T3_GEN_MAX_FLIPS 128

/* What a manifest property is: each path the generator fingerprinted maps to
 * one op the renderer knows how to fill; `idx` is the light index of
 * `directional[2].color`. A path with no op makes the program incomplete (the
 * renderer then does not use it, and says which path was missing). */
typedef enum {
  GOP_UNSUPPORTED = 0,
  /* per frame: camera, lights, fog */
  GOP_CAM_PROJ, GOP_CAM_VIEW, GOP_AMBIENT,
  GOP_DIR_COLOR, GOP_DIR_POS, GOP_DIR_TARGET,
  GOP_POINT_COLOR, GOP_POINT_POS, GOP_POINT_DIST, GOP_POINT_DECAY,
  GOP_SPOT_COLOR, GOP_SPOT_POS, GOP_SPOT_WPOS, GOP_SPOT_TARGET, GOP_SPOT_DIST, GOP_SPOT_DECAY, GOP_SPOT_CONE, GOP_SPOT_PENUMBRA,
  GOP_HEMI_SKY, GOP_HEMI_GROUND, GOP_HEMI_POS,
  GOP_FOG_COLOR, GOP_FOG_NEAR, GOP_FOG_FAR, GOP_FOG_DENSITY,
  GOP_VIEWPORT_RECT, GOP_VIEWPORT_SIZE, GOP_DRAWBUF_SIZE, GOP_HALF_HEIGHT, GOP_CAM_WORLD, GOP_CAM_POS, GOP_TONE_EXPOSURE,
  GOP_SHADOW,      /* idx: light index, sub: type << 4 | field (gen_program.c) */
  GOP_FRAME_END,   /* ops after this are per draw */
  GOP_MODEL, GOP_OBJ_POS, GOP_NORMAL_MATRIX, GOP_SKIN_BIND, GOP_SKIN_BIND_INV, GOP_MORPH_BASE, GOP_MORPH_INFLUENCE,
  GOP_MAT_COLOR, GOP_MAT_OPACITY, GOP_MAT_EMISSIVE, GOP_MAT_EMISSIVE_I, GOP_MAT_ROUGH, GOP_MAT_METAL,
  GOP_MAT_SPECULAR, GOP_MAT_SHININESS, GOP_MAT_IOR, GOP_MAT_CLEARCOAT, GOP_MAT_CLEARCOAT_R,
  GOP_MAT_ROTATION, GOP_MAT_SIZE, GOP_MAT_ALPHATEST, GOP_SPRITE_CENTER,
  /* MeshPhysicalMaterial */
  GOP_MAT_SPEC_INTENSITY, GOP_MAT_SPEC_COLOR, GOP_MAT_CC_NORMAL_SCALE, GOP_MAT_SHEEN, GOP_MAT_SHEEN_COLOR, GOP_MAT_SHEEN_R, GOP_MAT_DIFFUSE_ROUGHNESS,
  GOP_MAT_IRID, GOP_MAT_IRID_IOR, GOP_MAT_IRID_THICK_MAX, GOP_MAT_IRID_THICK_MIN, GOP_MAT_ANISO_VEC,
  GOP_MAT_TRANSMISSION, GOP_MAT_THICKNESS, GOP_MAT_ATTEN_DIST, GOP_MAT_ATTEN_COLOR, GOP_MAT_DISPERSION,
  /* environments, backgrounds, the PMREM passes (values from the renderer's
   * aux block, renderer_gen.inc gen_aux) */
  GOP_ENV_INTENSITY, GOP_ENV_ROTATION, GOP_MAT_REFLECTIVITY, GOP_MAT_REFRACTION,
  GOP_PMREM_MAXLOD, GOP_PMREM_SIZE,
  GOP_BG_INTENSITY, GOP_BG_ROTATION, GOP_BG_BLUR, GOP_BG_MATRIX, GOP_BG_FLIPY,
  GOP_PMREM_ROUGH, GOP_PMREM_LODBIAS, GOP_PMREM_SOURCELOD, GOP_PMREM_SIGMA, GOP_PMREM_FLIPY, GOP_ENV_FLIPY,
  GOP_MAP_MATRIX, GOP_TEX_MATRIX /* idx: T3_GEN_TEX_* */, GOP_TEX_FLIPY /* idx: T3_GEN_TEX_*, or T3_GEN_TEX_COUNT for the DFG LUT */, GOP_NORMAL_SCALE, GOP_AO_INTENSITY, GOP_BUMP_SCALE, GOP_LIGHTMAP_INTENSITY,
  GOP_COUNT
} t3_gen_op_kind;

/* the textures a material binds, by the names the manifest uses */
enum { T3_GEN_TEX_MAP, T3_GEN_TEX_NORMAL, T3_GEN_TEX_AO, T3_GEN_TEX_EMISSIVE, T3_GEN_TEX_ROUGHNESS, T3_GEN_TEX_METALNESS,
       T3_GEN_TEX_ALPHA, T3_GEN_TEX_BUMP, T3_GEN_TEX_SPECULAR, T3_GEN_TEX_LIGHT, T3_GEN_TEX_CLEARCOAT_NORMAL, T3_GEN_TEX_GRADIENT,
       T3_GEN_TEX_CLEARCOAT, T3_GEN_TEX_CLEARCOAT_ROUGHNESS, T3_GEN_TEX_SHEEN_COLOR, T3_GEN_TEX_SHEEN_ROUGHNESS, T3_GEN_TEX_IRIDESCENCE, T3_GEN_TEX_IRIDESCENCE_THICKNESS, T3_GEN_TEX_ANISOTROPY, T3_GEN_TEX_TRANSMISSION, T3_GEN_TEX_THICKNESS, T3_GEN_TEX_SPECULAR_INTENSITY, T3_GEN_TEX_SPECULAR_COLOR, T3_GEN_TEX_DIFFUSE_ROUGHNESS, T3_GEN_TEX_COUNT };
extern const char *const t3_gen_tex_names[T3_GEN_TEX_COUNT];
/* the program tables to search for a backend, project tables first (gen_program.c) */
int t3_gen_tables(t3_gen_backend backend, const t3_gen_table *const **out);

/* the runtime builder (T3_BUILDER, builder.c): the program for a state no
 * table has, captured from r187 now; NULL with err set when it cannot be */
const t3_gen_program *t3_builder_build(const char *state, t3_gen_backend backend, char *err, size_t errcap);
/* the same from its model, made earlier or elsewhere (t3_program_builder_model); NULL with err when it is of another state */
const t3_gen_program *t3_builder_add_model(const char *state, t3_gen_backend backend, const char *model, char *err, size_t errcap);
/* keep a built program (takes the malloc'd struct, returns where it now
 * lives): searched after the project tables, before the base */
const t3_gen_program *t3_gen_add_built(const t3_gen_program *p);

enum { T3_GEN_LT_DIR, T3_GEN_LT_POINT, T3_GEN_LT_SPOT };
enum { T3_GEN_SH_BIAS, T3_GEN_SH_NORMAL_BIAS, T3_GEN_SH_RADIUS, T3_GEN_SH_INTENSITY, T3_GEN_SH_MAP_SIZE, T3_GEN_SH_MATRIX, T3_GEN_SH_NEAR, T3_GEN_SH_FAR };
struct t3_gen_op { uint8_t op, idx, sub; int8_t group; uint16_t off, len; };

/* an object's values for the program's template parameters (src->tpl) */
/* alpha_only (GLES): the fragment program's colour reduced to its alpha (t3_gen_gl_build), for a depth prepass draw
 * that has no depth program of its own. no_discard: the fragment program without its discards, for a colour draw
 * tested depth EQUAL over a prepass that drew the same discards (t3_gen_gl.discards) */
typedef struct { uint16_t bones, morphs, morph_width, inert, alpha_only, no_discard; } t3_gen_params;
/* t3_gen_params.bones of a pmremggx program: its sample count (0: r187's 256; the PMREM filter options) */
/* t3_gen_params.inert: values the program has and the draw must not see (a covering program, t3_renderer_set_cover) */
enum { T3_GEN_INERT_FOG = 1 };

#define T3_GEN_MAX_BUFFERS 4

/* What a manifest texture or buffer reads, resolved from its source name
 * once when the program is built (t3_gen_source_kind), so a draw binds by
 * kind instead of comparing names. T3_SRC_MAT's arg is the T3_GEN_TEX_*
 * slot; a shadow's is the light index. */
enum {
  T3_SRC_NONE, T3_SRC_MAT, T3_SRC_DFG, T3_SRC_VIEWPORT, T3_SRC_OUTPUT, T3_SRC_MORPH,
  T3_SRC_ENV, T3_SRC_BG, T3_SRC_PMREM,
  T3_SRC_SHADOW_DIR, T3_SRC_SHADOW_SPOT, T3_SRC_SHADOW_POINT, T3_SRC_SHADOW_NONE,
  T3_SRC_BONES, T3_SRC_MORPH_INFLUENCES,
  T3_SRC_BATCH_INDIRECT, T3_SRC_BATCH_MATRICES,   /* the drawn BatchedMesh's textures */
  T3_SRC_IES,  /* a spot light's iesMap ("ies:spot[i]"); arg: the light index */
  T3_SRC_EXT   /* an extension's own texture ("ext.<name>"); arg: its slot in t3_gen_gl.ext_tex */
};
uint8_t t3_gen_source_kind(const char *source, uint8_t *arg);
/* a WebGPU vertex input that is not a geometry slot (t3_gen_gl.attr_slot) */
enum { T3_ATTR_IN_UNKNOWN = -1, T3_ATTR_IN_INSTANCE = -2, T3_ATTR_IN_INSTANCE_DONE = -3, T3_ATTR_IN_INSTANCE_COLOR = -4,
       T3_ATTR_IN_NAMED = -5 /* a geometry attribute by name (TSL attribute( name ), t3_geometry_set_named_attribute) */ };

/* A program's own vertex attributes (TSL attribute( name ) on a name outside three.c's fixed slots): GLES puts each at a
 * location this program leaves free (gen_program.c custom_locations), so a draw binds them through a VAO made for the
 * program (renderer.c use_named_geometry). */
#define T3_GEN_MAX_NAMED 12

typedef struct t3_gen_gl {
  const t3_gen_program *src;
  t3_gen_params params;
  GLuint program;
  int n_groups;
  GLuint ubo[T3_GEN_MAX_GROUPS];
  uint8_t *mirror[T3_GEN_MAX_GROUPS];
  uint32_t bytes[T3_GEN_MAX_GROUPS];
  bool dirty[T3_GEN_MAX_GROUPS];
  struct t3_gen_op *ops;         /* frame ops first, then draw ops */
  int n_frame_ops, n_ops;
  char unsupported[128];         /* the first property path with no op (or binding nothing fills), or "" */
  bool complete;
  uint8_t encode;   /* what the program does to its colour last (t3_gen_encoding), 0: writes linear light */
  /* the fragment program discards (and writes no depth of its own); nd_twin: the same program built with no_discard
   * (kept once asked for, NULL until then) */
  bool discards;
  struct t3_gen_gl *nd_twin;
  int8_t pos_plain;   /* WebGPU: the vertex program places the vertex as r187's standard transform (1), not (-1), unknown (0) */
  /* the one group every per-draw op writes (and no frame op does), streamed
   * per draw from the renderer's frame buffer; -1 = per-draw upload instead */
  int draw_group;
  /* the groups' extra buffers (bone matrices, morph influences): their own
   * blocks at binding points T3_GEN_MAX_GROUPS + i, uploaded per draw */
  int n_buffers;
  /* (group, index: where the layout lists it; mirror: the bytes of a buffer an extension's hook fills, NULL for the
   * others, uploaded when dirty) */
  struct { GLuint ubo; uint32_t bytes; const char *source, *name; GLuint point; uint8_t kind, group, index; uint8_t *mirror; bool dirty; } buf[T3_GEN_MAX_BUFFERS];
  /* sampler uniforms by manifest texture, set to units 0.. at build */
  int n_textures;
  struct { GLint loc; const t3_bk_texture_layout *layout; uint8_t kind, arg, unit; } tex[T3_GEN_MAX_TEXTURES];   /* (unit: GLES, the texture unit its sampler reads) */
  /* the groups the frame ops and the draw ops write (bit per group) */
  uint8_t frame_groups, draw_groups;
  /* GLES: the buffer each group (but the draw group) is read from this render: its own, or another program's whose block
   * holds the same bytes (gen_group_share); the render it was decided for; whether its own buffer holds its bytes */
  GLuint share_ubo[T3_GEN_MAX_GROUPS];
  unsigned share_stamp[T3_GEN_MAX_GROUPS];
  bool own_clean[T3_GEN_MAX_GROUPS];
  /* WebGPU: each vertex input's geometry slot or T3_ATTR_IN_* (manifest order) */
  int8_t attr_slot[16];
  /* GLES: the program's own attributes (T3_GEN_MAX_NAMED) and the location each was given */
  int n_named;
  struct { const char *name; uint8_t location; } named[T3_GEN_MAX_NAMED];
  /* WebGPU: where each group's block was last streamed (t3_wgpu_stream_keep) */
  uint32_t wtok[T3_GEN_MAX_GROUPS], woff[T3_GEN_MAX_GROUPS];
  unsigned render_stamp;   /* the render the frame ops were last run for */
  bool ext_stamp_ran;
  unsigned ext_stamp;      /* the render the extension's render hook last ran for (t3_renderer_set_extension_render) */
  struct gen_wgpu_prog *wg;   /* the WebGPU half (gen_wgpu.c), NULL on GLES */
  /* WebGPU: each group's textures (manifest order) by kind */
  uint8_t wtex_kind[T3_GEN_MAX_GROUPS][T3_GEN_MAX_TEXTURES], wtex_arg[T3_GEN_MAX_GROUPS][T3_GEN_MAX_TEXTURES];
  /* an extension program's own values ("ext.<name>" in the manifest), filled
   * by the hook registered for its extension (t3_renderer_set_extension):
   * uniforms where the manifest put them, textures by slot (T3_SRC_EXT) with
   * the byte their flipY flag lives at (group -1: none). Last: a draw of any
   * other program reads none of it. */
  uint16_t ext_id;         /* t3__extension_id(src->extension), 0 = none */
  int n_ext, n_ext_tex;
  /* the extension's own uniforms: a stack of shading parts on one material has
   * dozens (a splat terrain under clustered lights and cascades: 21) */
  struct { const char *name; int8_t group, buf; uint16_t off, len; bool mat3; uint8_t nlen; } ext[64];   /* nlen: the name's length before any "#n" */
    /* (buf >= 0: in that buffer's mirror, not the group's) */
  /* an extension texture and its flipY flags: one per sample of it in the
   * program (a texture read at several places has several), n_flip of them */
  struct { const char *name; t3_texture *tex; uint8_t n_flip, dim /* t3_bk_tex_dim */; int8_t flip_group[T3_GEN_MAX_FLIPS]; uint16_t flip_off[T3_GEN_MAX_FLIPS]; } ext_tex[T3_GEN_MAX_TEXTURES];
  /* t3_extension_set_uniform / _set_texture's answers by the name's address (a hook
   * passes the same string every draw), checked against the name before use:
   * the uniform's first entry of that name and how many it has (0: none, the
   * program lacks it), open addressing over ext_ck (a hook sets dozens of
   * names on one program); the texture's entry (idx -1: none) */
  struct { const char *name; int8_t idx, n; } ext_ck[128];
  struct { const char *name; int16_t idx; } ext_tck[16];
  /* t3_extension_set_uniform_slot / _set_texture_slot: each slot asked of this program (t3_extension_slot), resolved on
   * its first use: the uniform's first entry and how many (as ext_ck), the texture's entry (-1: none); malloc'd, grown */
  struct t3_ext_slot_ent { int8_t idx, n, tex; bool done; } *ext_sl;
  int ext_sl_cap;
} t3_gen_gl;

/* NULL with err set when the driver rejects the program or a name is unknown */
/* encode: write the output colour space (sRGB) in the fragment shader itself,
 * for frames drawn straight to the screen with no output pass */
t3_gen_gl *t3_gen_gl_build(const t3_gen_program *src, bool encode, t3_gen_params params, const t3_gl_program_cache *cache, char *err, size_t errcap);
void t3_gen_gl_free(t3_gen_gl *g);
/* T3_TEST_GL_CALLS_OLD=1: the GLES calls a frame made before 0.187.58 (texture units in manifest order, a program's frame
 * blocks in its own buffers, ...): the controls of test/test_gl_calls.c */
bool t3__gl_calls_old(void);
/* a program's texture bindings over all its groups (at most T3_GEN_MAX_TEXTURES build) */
uint32_t t3_gen_texture_count(const t3_gen_program *src);
/* the WebGPU vertex buffers the program binds (gen_wgpu.c t3_wgpu_pipeline): one per geometry attribute, the instance
 * matrix columns (nodeAttribute0..3) together in one instance-step buffer, the instance colour in its own. WebGPU devices
 * guarantee 8 (maxVertexBuffers, core and compatibility mode); tools/program-model.mjs vertexBufferLayout is the same */
uint32_t t3_gen_vertex_buffer_count(const t3_gen_program *src);
/* backend-neutral part of a build (ops, draw group, constants) */
void t3_gen_common(t3_gen_gl *g);
/* the program text with the object's template values (gen_program.c) */
/* every "discard;" of a program text dropped (the text is taken; NULL when out of memory); *n counts them */
char *t3_gen_drop_discards(char *text, int *n);
/* What a program does to its colour before writing it: 0 nothing (linear light, for r187's output pass), else encode it
 * as sRGB, after the renderer's tone mapping (t3_tone_mapping, 0 none) for a material that takes it */
static inline uint8_t t3_gen_encoding(int tone_mapping) { return (uint8_t)(1 | tone_mapping << 1); }
static inline int t3_gen_encoding_tone(uint8_t encode) { return encode >> 1; }
/* A WGSL fragment program (the text is taken) writing its colour as `encode` says, as WebGLRenderer's materials end
 * (tonemapping_fragment, colorspace_fragment). Tone mapping reads its exposure from the render group's struct,
 * T3_GEN_EXPOSURE_BYTES longer in such a program; a fragment stage without that struct gets the vertex stage's.
 * NULL with err set when the text does not end in one write of its colour */
char *t3_gen_wgsl_encode(char *frag, const char *vert, uint8_t encode, const char *state, char *err, size_t errcap);
#define T3_GEN_EXPOSURE_BYTES 16
/* a fragment program text that discards and writes no depth of its own */
bool t3_gen_frag_discards(const char *ft);
char *t3_gen_apply_templates(const char *text, const t3_gen_program *src, t3_gen_params p, char *err, size_t errcap);
/* A WGSL vertex program with its clip position declared @invariant (malloc'd; NULL with err set when the text does not
 * declare it exactly once, as every r187 vertex program does). A depth prepass and the colour pass draw the same
 * vertices through two pipelines, and the colour pass keeps a pixel only where its depth is not behind the one the
 * prepass wrote. Without @invariant a compiler may evaluate the same position differently in each pipeline: Metal
 * schedules it with whatever the fragment stage reads, and the prepass writes no colour; a last-bit difference then
 * fails about half the pixels of a distant surface (holes through which the background shows). */
char *t3_gen_wgsl_invariant_position(const char *text, const char *state, char *err, size_t errcap);
/* The same for a GLSL vertex program: `invariant gl_Position;` at global scope, just before its one `void main`
 * (after every #extension and declaration). GL has the prepass too, and WebGL in a browser on a Mac runs on Metal
 * through ANGLE. NULL with err set when the text has no single `void main` at the start of a line. */
char *t3_gen_glsl_invariant_position(const char *text, const char *state, char *err, size_t errcap);
/* A fragment program with the statements of its main moved past the blocks (loops, ifs) that do not need them, to just
 * after them (src/gen_sink.inc): r187 computes values where their nodes are built, so the lighting model's indirect
 * terms are computed before the lights' loop and held in registers through it. A statement moves only when nothing
 * it passes depends on it or is depended on by it, and only when every value it reads is either written by a
 * statement that moves with it or still needed after the block: the same operations on the same operands, with fewer
 * values held across the blocks. Never into or out of a block, never across discard, return, break, continue or a case
 * label; a statement that takes derivatives stays. malloc'd (NULL only when out of memory); moved, if not NULL, gets
 * how many statement moves it made. wgsl: WGSL, else GLSL ES 3.00. T3_TEST_SINK_OFF=1 returns the text unchanged.
 * The WebGPU backend builds every fragment program through it (gen_wgpu.c); the picture is the same to the bit there,
 * as WGSL goes to the driver as a graph of operations. The GLES backend does not: Mesa's GLSL compiler grafts a value
 * into its one use within a basic block and then folds constants and rebalances the expression it made (inexact), so
 * a value moved next to its use rounds differently (a few pixels of a city's frame, up to 60/255, on radeonsi). */
char *t3_gen_sink_statements(const char *text, bool wgsl, int *moved);
/* how many programs t3_gen_sink_statements has changed in this process (tests) */
extern unsigned t3_gen_sink_programs;
/* an op's bytes in its group mirror (marks the group dirty) */
static inline uint8_t *t3_gen_gl_op(t3_gen_gl *g, const struct t3_gen_op *op) {
  g->dirty[op->group] = true;
  return g->mirror[op->group] + op->off;
}
/* bumped whenever the program tables change (a table registered, a program
 * built at runtime): a renderer's cached lookups are stale then */
unsigned t3_gen_tables_serial(void);
/* bind and upload what changed: the frame groups (and the draw group too when
 * draw_group < 0) */
void t3_gen_gl_flush(t3_gen_gl *g);

#endif
