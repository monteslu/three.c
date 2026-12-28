/* three.c: the three.js API in C99, rendering with the programs three.js
 * r187 generates, on OpenGL ES 3.0 / WebGL2 or on WebGPU
 * (t3_renderer_use_wgpu).
 *
 * Naming follows three.js: THREE.Mesh is t3_mesh, mesh.position is
 * mesh->position, scene.add(m) is t3_object_add(scene, m),
 * renderer.render(scene, camera) is t3_renderer_render(r, scene, camera).
 *
 * Ownership is reference counting. Every *_new returns a reference the caller
 * owns; t3_release drops it. Containers retain what they hold: a parent its
 * children, a mesh its geometry and material, a material its textures. So the
 * usual pattern is
 *
 *     t3_mesh *m = t3_mesh_new(geo, mat);
 *     t3_object_add(scene, m);
 *     t3_release(m);            // the scene keeps it alive
 *
 * GL objects are created lazily by the renderer and freed when the owning
 * geometry / material / texture is released (three.js's dispose()).
 *
 * Fields are public and may be written directly, with one rule carried over
 * from three.js's onChange wiring: rotation and quaternion are two views of
 * one orientation, so set them with t3_object_set_rotation /
 * t3_object_set_quaternion (or call t3_object_rotation_changed after writing
 * rotation fields), and write material / geometry fields then bump
 * ->version (three.js's needsUpdate). */
#ifndef THREE_H
#define THREE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define T3_REVISION "187"   /* three.js 0.187.0 */
/* three.c's own version: 0.<three.js revision>.<three.c release> */
#define T3_VERSION "0.187.94"

/* ── math ─────────────────────────────────────────────────────────── */
typedef struct { float x, y; } t3_vec2;
typedef struct { float x, y, z; } t3_vec3;
typedef struct { float x, y, z, w; } t3_vec4;
typedef struct { float x, y, z, w; } t3_quat;
typedef struct { float r, g, b; } t3_color;
/* Column-major, like three.js Matrix4.elements. */
typedef struct { float e[16]; } t3_mat4;
typedef struct { float e[9]; } t3_mat3;
typedef enum { T3_XYZ, T3_YXZ, T3_ZXY, T3_ZYX, T3_YZX, T3_XZY } t3_euler_order;
typedef struct { float x, y, z; t3_euler_order order; } t3_euler;
typedef struct { t3_vec3 center; float radius; } t3_sphere;
typedef struct { t3_vec3 min, max; } t3_box3;
typedef struct { t3_vec3 normal; float constant; } t3_plane;
typedef struct { t3_plane planes[6]; } t3_frustum;

#define T3_DEG2RAD 0.017453292519943295f

static inline t3_vec3 t3_v3(float x, float y, float z) { t3_vec3 v = { x, y, z }; return v; }
t3_color t3_color_hex(uint32_t hex);
t3_color t3_color_hsl(float h, float s, float l); /* new Color().setHSL(h, s, l) */

/* sin and cos together; faster than sinf + cosf, same float results */
void t3_sincos(float x, float *s, float *c);
t3_vec3 t3_vec3_add(t3_vec3 a, t3_vec3 b);
t3_vec3 t3_vec3_sub(t3_vec3 a, t3_vec3 b);
t3_vec3 t3_vec3_scale(t3_vec3 a, float s);
float t3_vec3_dot(t3_vec3 a, t3_vec3 b);
t3_vec3 t3_vec3_cross(t3_vec3 a, t3_vec3 b);
float t3_vec3_length(t3_vec3 a);
float t3_vec3_length_sq(t3_vec3 a);
float t3_vec3_distance(t3_vec3 a, t3_vec3 b);
float t3_vec3_distance_sq(t3_vec3 a, t3_vec3 b);
t3_vec3 t3_vec3_lerp(t3_vec3 a, t3_vec3 b, float t);
t3_vec3 t3_vec3_normalize(t3_vec3 a);
t3_vec3 t3_vec3_apply_mat4(t3_vec3 v, const t3_mat4 *m);
t3_vec3 t3_vec3_apply_quat(t3_vec3 v, t3_quat q);
t3_vec3 t3_vec3_transform_direction(t3_vec3 v, const t3_mat4 *m);
t3_vec3 t3_mat4_get_position(const t3_mat4 *m);

t3_quat t3_quat_identity(void);
t3_quat t3_quat_from_euler(t3_euler e);
t3_quat t3_quat_from_axis_angle(t3_vec3 axis, float angle);
t3_quat t3_quat_from_rotation_matrix(const t3_mat4 *m);
t3_quat t3_quat_multiply(t3_quat a, t3_quat b);
t3_quat t3_quat_normalize(t3_quat q);
t3_quat t3_quat_slerp(t3_quat a, t3_quat b, float t);
/* Quaternion.slerpFlat on xyzw float arrays (dst may alias a source) */
void t3_quat_slerp_flat(float *dst, const float *a, const float *b, float t);
t3_euler t3_euler_from_quat(t3_quat q, t3_euler_order order);

void t3_mat4_identity(t3_mat4 *m);
void t3_mat4_multiply(t3_mat4 *out, const t3_mat4 *a, const t3_mat4 *b);
void t3_mat4_compose(t3_mat4 *m, t3_vec3 p, t3_quat q, t3_vec3 s);
/* compose from double-precision inputs (as three.js holds them), rounded
 * once into the float elements */
void t3_mat4_compose_d(t3_mat4 *m, const double p[3], const double q[4], const double s[3]);
/* Matrix4.compose / multiplyMatrices / invert on doubles (three.js's numbers) */
void t3_mat4d_compose(double out[16], const double p[3], const double q[4], const double s[3]);
void t3_mat4d_multiply(double out[16], const double a[16], const double b[16]);
void t3_mat4d_invert(double out[16], const double m[16]);
void t3_mat4_decompose(const t3_mat4 *m, t3_vec3 *p, t3_quat *q, t3_vec3 *s);
void t3_mat4_invert(t3_mat4 *out, const t3_mat4 *m);
void t3_mat4_look_at(t3_mat4 *m, t3_vec3 eye, t3_vec3 target, t3_vec3 up);
void t3_mat4_make_perspective(t3_mat4 *m, float left, float right, float top, float bottom, float near, float far);
void t3_mat4_make_orthographic(t3_mat4 *m, float left, float right, float top, float bottom, float near, float far);
float t3_mat4_max_scale_on_axis(const t3_mat4 *m);
void t3_mat3_normal_matrix(t3_mat3 *out, const t3_mat4 *m);

void t3_frustum_from_matrix(t3_frustum *f, const t3_mat4 *m);
bool t3_frustum_intersects_sphere(const t3_frustum *f, t3_sphere s);

/* ── memory ──────────────────────────────────────────────────────── */
/* Route every allocation three.c makes (cgltf's and stb_image's too) through
 * the embedder's functions, with libc's malloc / realloc / free semantics
 * (free(NULL) included). Call before anything else; NULLs restore libc.
 * Memory three.c frees that the embedder allocated (a t3_gltf_read_fn's
 * buffers) must come from the same allocator: t3_malloc / t3_free are it. */
void t3_set_allocator(void *(*malloc_fn)(size_t), void *(*realloc_fn)(void *, size_t), void (*free_fn)(void *));
void *t3_malloc(size_t n);
void t3_free(void *p);

/* ── reference counting ──────────────────────────────────────────── */
void *t3_retain(void *thing);
void t3_release(void *thing);

/* ── textures ────────────────────────────────────────────────────── */
/* texture.colorSpace and renderer.outputColorSpace: NoColorSpace (data),
 * SRGBColorSpace, LinearSRGBColorSpace */
typedef enum { T3_NO_COLOR_SPACE = 0, T3_SRGB_COLOR_SPACE = 1, T3_LINEAR_SRGB_COLOR_SPACE = 2 } t3_color_space;
/* texture.mapping */
typedef enum {
  T3_UV_MAPPING = 300, T3_CUBE_REFLECTION_MAPPING = 301, T3_CUBE_REFRACTION_MAPPING = 302,
  T3_EQUIRECTANGULAR_REFLECTION_MAPPING = 303, T3_EQUIRECTANGULAR_REFRACTION_MAPPING = 304,
} t3_mapping;
typedef enum { T3_REPEAT = 1000, T3_CLAMP_TO_EDGE = 1001, T3_MIRRORED_REPEAT = 1002 } t3_wrapping;
typedef enum {
  T3_NEAREST = 1003, T3_NEAREST_MIPMAP_NEAREST = 1004, T3_NEAREST_MIPMAP_LINEAR = 1005,
  T3_LINEAR = 1006, T3_LINEAR_MIPMAP_NEAREST = 1007, T3_LINEAR_MIPMAP_LINEAR = 1008
} t3_filter;

/* texture.type / texture.format */
typedef enum {
  T3_UNSIGNED_BYTE_TYPE = 1009, T3_BYTE_TYPE = 1010, T3_SHORT_TYPE = 1011, T3_UNSIGNED_SHORT_TYPE = 1012, T3_INT_TYPE = 1013,
  T3_UNSIGNED_INT_TYPE = 1014, T3_FLOAT_TYPE = 1015, T3_HALF_FLOAT_TYPE = 1016, T3_UNSIGNED_INT_248_TYPE = 1020
} t3_texture_type;
/* the integer formats (RedIntegerFormat, RGIntegerFormat, RGBAIntegerFormat)
 * hold unnormalised integers of the texture's type: R32UI is
 * T3_RED_INTEGER_FORMAT + T3_UNSIGNED_INT_TYPE, RG16UI T3_RG_INTEGER_FORMAT +
 * T3_UNSIGNED_SHORT_TYPE, a signed type gives the signed format. A program
 * reads them with r187's textureLoad (texelFetch / textureLoad), never
 * filtered: keep such a texture's filters T3_NEAREST, as DataTexture's are. */
typedef enum {
  T3_RGBA_FORMAT = 1023, T3_DEPTH_FORMAT = 1026, T3_DEPTH_STENCIL_FORMAT = 1027,
  T3_RED_INTEGER_FORMAT = 1029, T3_RG_INTEGER_FORMAT = 1031, T3_RGBA_INTEGER_FORMAT = 1033,
  /* block-compressed (a CompressedArrayTexture: t3_compressed_array_texture_new), three.js's constants: BC3, BC7,
   * BC4 and BC5, each block 4 x 4 texels */
  T3_RGBA_S3TC_DXT5_FORMAT = 33779, T3_RGBA_BPTC_FORMAT = 36492, T3_RED_RGTC1_FORMAT = 36283, T3_RED_GREEN_RGTC2_FORMAT = 36285
} t3_texture_format;

typedef struct t3_texture {
  uint32_t _kind; int _refs;
  uint32_t id;
  int width, height;
  /* RGBA texels, owned, row 0 = top (flipY applies): bytes for
   * T3_UNSIGNED_BYTE_TYPE, floats for T3_FLOAT_TYPE, halves (uint16) for
   * T3_HALF_FLOAT_TYPE. NULL for a texture whose contents the GPU makes (a
   * render target's texture, a DepthTexture). */
  uint8_t *pixels;
  t3_wrapping wrap_s, wrap_t;
  t3_filter mag_filter, min_filter;
  bool generate_mipmaps, flip_y;
  int unpack_alignment;     /* 4, or 1 for a DataTexture */
  float anisotropy;         /* texture.anisotropy (1) */
  t3_color_space color_space;   /* texture.colorSpace (NoColorSpace) */
  t3_vec2 offset, repeat, center;
  float rotation;
  uint32_t version;
  void *_gl;                /* renderer-private */
  t3_texture_type type;     /* T3_UNSIGNED_BYTE_TYPE */
  t3_texture_format format; /* T3_RGBA_FORMAT */
  t3_mapping mapping;       /* T3_UV_MAPPING; a CubeTexture's is T3_CUBE_REFLECTION_MAPPING */
  /* a CubeTexture: pixels hold the six faces (px, nx, py, ny, pz, nz) one
   * after another; needs_flip_env_map is CubeTexture._needsFlipEnvMap */
  bool is_cube, needs_flip_env_map;
  /* texture.channel: which UV set a material samples it with, 0 (uv) or 1 (uv1) */
  int channel;
  /* a PMREM (t3_pmrem_*: isPMREMTexture): the cube's prefiltered mip levels,
   * texture.mipmaps.length; 0 for any other texture */
  int mip_levels;
  /* the GPU makes its contents (a render target's texture, a DepthTexture):
   * r187's isRenderTargetTexture / isDepthTexture, which flip its sampling */
  bool gpu_made;
  void *_wgpu;              /* renderer-private: the WebGPU texture */
  /* DataArrayTexture: image.depth, its layer count (pixels hold the layers
   * one after another); a Data3DTexture (is_3d): its depth in texels (pixels
   * hold the slices one after another); 0 for any other texture */
  int depth;
  /* Data3DTexture (isData3DTexture): a volume of width x height x depth
   * texels, sampled with r187's texture3D(tex, uvw); wrap_r is its wrapR,
   * the third coordinate's (T3_CLAMP_TO_EDGE) */
  bool is_3d;
  t3_wrapping wrap_r;
  /* texture.onUpdate: called with the texture right after a renderer (GL or
   * WebGPU) uploaded its pixels, mip chain included; NULL for none. It may
   * drop pixels the GPU now holds (free them and set pixels NULL, as
   * three.js apps close an ImageBitmap there): the uploaded texture is drawn
   * as it is until new pixels and a version bump come, and wrap, filter and
   * anisotropy changes still apply. So does a colour space change of an
   * RGBA8 2D texture (sRGB or none), done on the GPU: the texels go to the
   * other format as they are and the mip chain is made again (with pixels
   * kept, a colour space change waits for a version bump, as in three.js).
   * A texture whose pixels are kept, a DataTexture an app writes into, must
   * not drop them. t3_renderer_init_texture uploads at once. */
  void (*on_update)(struct t3_texture *texture);
  /* a CompressedTexture or CompressedArrayTexture (format one of the block-compressed ones): its mip levels in pixels (texture.mipmaps.length,
   * each level's layers one after another, each layer its 4 x 4 blocks row by row, the next level after it); 0 for any
   * other texture */
  int compressed_levels;
  /* texture.updateRanges (t3_texture_add_update_range): up to T3_TEXTURE_UPDATE_RANGES ranges, in components */
  int update_range_n;
  struct { int start, count; } update_ranges[16];
  int update_rect_n, update_rects[16][4];
} t3_texture;
#define T3_TEXTURE_UPDATE_RANGES 16
/* Texture.addUpdateRange(start, count), in components of pixels (three.js counts the elements of image.data: four a
 * texel for RGBA): the next upload after a version bump sends only these texels, as r187's WebGLRenderer does for a
 * DataTexture (ranges sorted and merged, a range over several rows sent as its rows), on GLES and WebGPU, when the
 * GPU texture already holds the rest (a 2D texture of the same size and format, not flipped: otherwise, or with no
 * range, all of it). The mip chain, if any, is made again. The ranges are cleared by the upload (three.js
 * clearUpdateRanges); past T3_TEXTURE_UPDATE_RANGES ranges the last one grows to cover those added after it. */
void t3_texture_add_update_range(t3_texture *t, int start, int count);
/* Mark an atlas tile in texels after editing pixels. Returns false for an
 * empty or out-of-bounds rectangle. Bump version once after all edits.
 * More than 16 tiles before upload trigger a full refresh. */
bool t3_texture_add_update_rect(t3_texture *t, int x, int y, int width, int height);
static inline void t3_texture_clear_update_ranges(t3_texture *t) { t->update_range_n = t->update_rect_n = 0; }

/* Takes a copy of w*h RGBA8 pixels. three.js Texture defaults: flipY,
 * mipmaps, linear filtering, clamp. */
t3_texture *t3_texture_new(int w, int h, const uint8_t *rgba);
/* DataTexture (RGBAFormat): no flipY, no mipmaps, nearest filtering. */
t3_texture *t3_data_texture_new(int w, int h, const uint8_t *rgba);
/* Decodes PNG/JPEG/etc. with stb_image. NULL on failure. */
t3_texture *t3_texture_load(const char *path);
t3_texture *t3_texture_load_memory(const void *data, size_t len);
/* DataTexture(data, w, h, RGBAFormat, FloatType / HalfFloatType): takes a
 * copy of w*h RGBA floats (FloatType) or halves (HalfFloatType, uint16) */
t3_texture *t3_data_texture_new_typed(int w, int h, const void *rgba, t3_texture_type type);
/* DataTexture(data, w, h, format, type) in any format and type: takes a copy
 * of w*h texels (channels of the format, each the type's size; zeros for a
 * NULL data). Nearest filtered, no mipmaps, no flipY. */
t3_texture *t3_data_texture_new_format(int w, int h, const void *data, t3_texture_format format, t3_texture_type type);
/* DataArrayTexture(data, w, h, depth): depth layers of w*h texels, one after
 * another, in a format and type (T3_RGBA_FORMAT + T3_UNSIGNED_BYTE_TYPE is
 * three.js's default); sampled per layer by r187's texture(...).depth(layer).
 * Nearest filtered, no mipmaps, no flipY, as three.js makes it. */
t3_texture *t3_data_array_texture_new(int w, int h, int depth, const void *data, t3_texture_format format, t3_texture_type type);
/* CompressedTexture uses the same layout as one layer below, sampled as an ordinary 2D texture.
 * Both constructors return NULL for invalid dimensions, mip counts or short buffers. */
t3_texture *t3_compressed_texture_new(int w, int h, t3_texture_format format, int levels, const void *data, size_t bytes);
#define T3_COMPRESSED_TEXTURE 1
/* CompressedArrayTexture(mipmaps, w, h, depth, format): depth layers of w*h texels in a block-compressed format (BC3,
 * BC7, BC4 or BC5; w and h multiples of 4), with levels mip levels given (data: level 0's layers one after another,
 * then level 1's, each level half the size, at least one block; bytes in all). Sampled per layer as a DataArrayTexture
 * is (texture(...).depth(layer)); linear filtered with its mip levels (LinearMipmapLinear when levels > 1), never
 * flipped, no mipmaps generated. A device must have the format: t3_renderer_texture_format_supported. */
t3_texture *t3_compressed_array_texture_new(int w, int h, int depth, t3_texture_format format, int levels, const void *data, size_t bytes);
/* the bytes of one 4 x 4 block of a block-compressed format (8 or 16), 0 for any other format */
size_t t3_texture_block_bytes(t3_texture_format format);
#define T3_COMPRESSED_ARRAY_TEXTURE 1
/* Data3DTexture(data, w, h, depth): a volume of depth slices of w*h texels,
 * one after another (slice 0 first, each row 0 first), in a format and type
 * (T3_RGBA_FORMAT with T3_UNSIGNED_BYTE_TYPE, T3_HALF_FLOAT_TYPE or
 * T3_FLOAT_TYPE; an integer format as for t3_data_texture_new_format);
 * sampled by r187's texture3D(tex, uvw), uvw from 0 to 1 across the volume
 * (u along w, v along h, w along depth). Nearest filtered, clamped on all
 * three axes (wrap_s, wrap_t, wrap_r), no mipmaps, no flipY, as three.js
 * makes it: set the filters to T3_LINEAR for a smooth volume. Write pixels
 * and bump version to change it. GLES TEXTURE_3D / WebGPU dimension 3d. A
 * T3_FLOAT_TYPE texture (any kind) filters linearly only where the device
 * can filter 32-bit floats: on WebGPU a device with float32-filterable, else
 * three.c reads it nearest (r187's unfilterable-float binding); on GLES the
 * driver's OES_texture_float_linear. Use T3_HALF_FLOAT_TYPE for a smooth
 * float volume everywhere. */
t3_texture *t3_data3d_texture_new(int w, int h, int depth, const void *data, t3_texture_format format, t3_texture_type type);
/* the bytes of one texel of a texture's format and type */
size_t t3_texture_texel_bytes(t3_texture_format format, t3_texture_type type);
/* DepthTexture(w, h, type): format DepthFormat (DepthStencilFormat for
 * T3_UNSIGNED_INT_248_TYPE), nearest filtered, no mipmaps; type 0 = the
 * default (UnsignedIntType). Attach it to a render target. */
t3_texture *t3_depth_texture_new(int w, int h, t3_texture_type type);
/* A texture whose GL object the embedder made and filled (a compressed
 * format, a video frame, another library's output): gl_name is a
 * GL_TEXTURE_2D (or, with is_cube, a GL_TEXTURE_CUBE_MAP) of width x height
 * with `levels` mip levels. three.c binds it as it is and never uploads to it
 * or sets its parameters: wrap, filters and mipmaps are whatever the embedder
 * gave the GL object (the t3_texture's own wrap / filter / flip_y fields are
 * ignored; offset / repeat / rotation / center still make the uv transform).
 * color_space: leave it T3_NO_COLOR_SPACE for an sRGB internal format (GL
 * decodes on sampling) or linear data, set T3_SRGB_COLOR_SPACE for sRGB data
 * in a linear format. owns_gl: true, three.c deletes the GL texture when the
 * t3_texture is released; false, the embedder deletes it, after releasing the
 * t3_texture (and after the last render that used it). Needs the GL context. */
t3_texture *t3_texture_from_gl(unsigned gl_name, int width, int height, int levels, bool is_cube, bool owns_gl);
/* the same, into an existing texture (materials using it see the new
 * image): its previous GL object is freed (if three.c owned it) and its
 * pixels dropped; other fields are kept */
void t3_texture_adopt_gl(t3_texture *t, unsigned gl_name, int width, int height, int levels, bool owns_gl);
/* exchange two textures' GL objects (with their sizes and pixels), e.g. to
 * hot-reload an image under the t3_texture materials already hold */
void t3_texture_swap_gl(t3_texture *a, t3_texture *b);
/* The WebGPU counterparts: an embedder's WGPUTexture (a 2D texture, or a cube
 * of 6 layers made with a cube textureBindingViewDimension for compatibility
 * mode) with `levels` mip levels, sampled by three.c and never written. view
 * is the WGPUTextureView to sample (a cube view for a cube), or NULL for
 * three.c to make one. Unlike GL, WebGPU samplers are separate objects: the
 * t3_texture's wrap and filter fields choose them (a texture with one level
 * gets T3_LINEAR minification). color_space as for t3_texture_from_gl. owns:
 * true, three.c releases the texture and view when the t3_texture is
 * released; false, the embedder releases them after that (and after the
 * last render that used it). Returns NULL from a build without T3_WGPU. A
 * cube adopted this way works as scene.background, envMap and as the source
 * of t3_pmrem_from_cubemap. */
t3_texture *t3_texture_from_wgpu(void *wgpu_texture, void *wgpu_view, int width, int height, int levels, bool is_cube, bool owns);
void t3_texture_adopt_wgpu(t3_texture *t, void *wgpu_texture, void *wgpu_view, int width, int height, int levels, bool owns);
/* CubeTexture from six size x size RGBA8 faces (px, nx, py, ny, pz, nz; each
 * row 0 = top, no flipY): mipmapped, linear */
t3_texture *t3_cube_texture_new(int size, const uint8_t *const faces[6]);

/* ── render targets ──────────────────────────────────────────────── */
/* RenderTarget's options, with three.js's defaults from
 * t3_render_target_options_default(): RGBA, UnsignedByteType, linear
 * filtering without mipmaps, clamp, a depth buffer, no stencil, one sample. */
typedef struct {
  t3_wrapping wrap_s, wrap_t;
  t3_filter mag_filter, min_filter;
  t3_texture_format format;
  t3_texture_type type;
  float anisotropy;
  t3_color_space color_space;
  bool generate_mipmaps, depth_buffer, stencil_buffer;
  t3_texture *depth_texture;  /* retained by the target; NULL = none */
  int samples;                /* > 1: multisampled (resolved after each render) */
  /* options.count = 0: no colour attachment, only depth_texture (required) is
   * drawn. rt->texture is never allocated and must not be read. */
  bool depth_only;
} t3_render_target_options;

typedef struct t3_render_target {
  uint32_t _kind; int _refs;
  int width, height;
  t3_texture *texture;        /* owned: read it as a material map */
  t3_texture *depth_texture;  /* retained, or NULL */
  bool depth_buffer, stencil_buffer;
  int samples;                /* 0, or MSAA samples (resolved after each render) */
  int viewport[4], scissor[4]; /* x, y, w, h (bottom left), as three.js */
  bool scissor_test;
  void *_gl;                  /* renderer-private */
  void *_wgpu;                /* renderer-private (WebGPU) */
  /* a CubeRenderTarget, and the face (0 to 5) and mip level the renderer draws
   * into (t3_renderer_set_render_target_ex) */
  bool is_cube;
  int active_face, active_mip;
  bool depth_only;            /* t3_render_target_options.depth_only */
} t3_render_target;

t3_render_target_options t3_render_target_options_default(void);
/* new RenderTarget(w, h, options); options NULL = the defaults */
t3_render_target *t3_render_target_new(int w, int h, const t3_render_target_options *options);
/* new CubeRenderTarget(size, options): six faces in one texture, usable as a
 * cube map (MeshStandardMaterial.envMap, a CubeCamera's target). Multisampling
 * is not supported on one. */
t3_render_target *t3_cube_render_target_new(int size, const t3_render_target_options *options);
/* RenderTarget.setSize: resizes (GPU storage is remade on next use) and
 * resets viewport and scissor */
void t3_render_target_set_size(t3_render_target *rt, int w, int h);

/* ── geometry ────────────────────────────────────────────────────── */
typedef enum { T3_FLOAT32, T3_UINT16, T3_UINT32 } t3_attr_type;
typedef enum { T3_STATIC_DRAW = 35044, T3_DYNAMIC_DRAW = 35048 } t3_usage;

typedef struct t3_attribute {
  uint32_t _kind; int _refs;
  t3_attr_type type;
  void *array;              /* owned */
  int item_size, count;
  bool normalized;
  t3_usage usage;
  uint32_t version;
  int update_start, update_count; /* items the next upload sends (BufferAttribute.updateRanges, merged
                                     into one): count 0 = the whole array; cleared by the upload */
  void *_gl;
  void *_wgpu;              /* renderer-private: the WebGPU buffer */
  /* InstancedBufferAttribute.meshPerAttribute: 0 for a BufferAttribute (one item per vertex), else one item per that
   * many instances of an InstancedMesh (a GL divisor; WebGPU steps per instance, so only 1 draws there) */
  int mesh_per_attribute;
  uint32_t id;              /* never another attribute's, a freed one's included (as t3_geometry.id) */
} t3_attribute;

t3_attribute *t3_attribute_new(t3_attr_type type, const void *data, int count, int item_size);
/* new InstancedBufferAttribute(data, itemSize, normalized = false, meshPerAttribute = 1): count items, one per
 * instance. Set it on an InstancedMesh's geometry by name (t3_geometry_set_named_attribute) and a program reads it
 * with TSL attribute( name ), as r187 does: the same program text as a per-vertex attribute, stepped per instance. */
t3_attribute *t3_instanced_buffer_attribute_new(t3_attr_type type, const void *data, int count, int item_size);
/* defined from 0.187.27: geometry attributes read by name, per vertex and per instance */
#define T3_HAS_INSTANCED_BUFFER_ATTRIBUTE 1
static inline float *t3_attribute_f32(t3_attribute *a) { return (float *)a->array; }
/* BufferAttribute.addUpdateRange, in items (three.js counts components): the
 * next upload after a version bump sends only these items (ranges added
 * before it are merged into the one span that covers them all) when the GPU
 * buffer already holds the rest; otherwise, or with no range, all of it.
 * An InstancedMesh's instance attributes on GLES ignore it: a change sends
 * the instances drawn, whole, into new buffer storage. */
void t3_attribute_add_update_range(t3_attribute *a, int start, int count);
/* BufferAttribute.clearUpdateRanges: the next upload sends the whole array. */
static inline void t3_attribute_clear_update_ranges(t3_attribute *a) { a->update_start = a->update_count = 0; }

typedef enum {
  T3_ATTR_POSITION, T3_ATTR_NORMAL, T3_ATTR_UV, T3_ATTR_COLOR, T3_ATTR_TANGENT, T3_ATTR_UV1,
  T3_ATTR_INSTANCE_MATRIX, T3_ATTR_INSTANCE_COLOR,
  T3_ATTR_SKIN_INDEX, T3_ATTR_SKIN_WEIGHT,
  T3_ATTR_BATCH_ID,   /* a BatchedMesh's own: the instance each vertex belongs to (one float) */
  T3_ATTR_COUNT
} t3_attr_slot;

typedef struct { int start, count, material_index; } t3_group;

typedef struct t3_geometry {
  uint32_t _kind; int _refs;
  uint32_t id;
  t3_attribute *attributes[T3_ATTR_COUNT];
  t3_attribute *index;
  t3_group *groups; int group_count;
  int draw_start, draw_count; /* draw range; count < 0 = all */
  bool has_bounding_sphere, has_bounding_box;
  t3_sphere bounding_sphere;
  t3_box3 bounding_box;
  /* geometry.morphAttributes.position / .normal (either may be NULL), and
   * morphTargetsRelative */
  t3_attribute **morph_position, **morph_normal;
  int morph_count;
  bool morph_relative;
  uint32_t version;
  void *_gl;
  void *_wgpu;              /* renderer-private (WebGPU) */
  /* attributes by name beyond the fixed slots, for ShaderMaterials
   * (geometry.setAttribute( 'size', ... )) */
  struct { char name[48]; t3_attribute *attribute; } *named; int named_count;
  /* internal: a wireframe material's index (r187's getWireframeIndex), kept for the index or positions it was made
   * from (their id and version) */
  t3_attribute *_wireframe; uint32_t _wireframe_src, _wireframe_ver;
} t3_geometry;

t3_geometry *t3_geometry_new(void);
/* Static geometry pages (docs/meshlets.md). Encode returns the byte count
 * (NULL destination: measure) or zero on failure. Decode owns its copy. */
size_t t3_geometry_page_encode(const t3_geometry *g, void *data, size_t capacity);
t3_geometry *t3_geometry_page_decode(const void *data, size_t size);

/* Surface elements from a signed scalar field (docs/density.md).
 * Samples are x-fastest on a (cells + 1)^3 lattice, negative inside.
 * Returns the total number of crossing cells, writing the first capacity
 * elements, or -1 for invalid input. NULL output counts only. */
typedef struct {
  t3_vec3 center; /* brick-local, in cell units */
  float radius;   /* support extent in the tangent plane */
  t3_vec3 normal; /* toward increasing field values */
  uint32_t cell;  /* x + cells * (y + cells * z) */
} t3_surfel;
int t3_density_surfels(const float *samples, size_t count, int cells, t3_surfel *out, size_t capacity);
/* Extract cell layers [first_z, end_z) in the same brick coordinates.
 * Supply the full lattice allocation. For a nonempty range only sample
 * planes first_z through end_z inclusive are read and validated. */
int t3_density_surfels_range(const float *samples, size_t count, int cells, int first_z, int end_z,
                             t3_surfel *out, size_t capacity);

void t3_geometry_set_attribute(t3_geometry *g, t3_attr_slot slot, t3_attribute *a);
void t3_geometry_set_index(t3_geometry *g, t3_attribute *index);
/* geometry.setAttribute(name, a) for a name outside the fixed slots (a
 * ShaderMaterial's own attribute); a NULL a deletes it */
void t3_geometry_set_named_attribute(t3_geometry *g, const char *name, t3_attribute *a);
t3_attribute *t3_geometry_get_named_attribute(const t3_geometry *g, const char *name);
void t3_geometry_add_group(t3_geometry *g, int start, int count, int material_index);
/* Takes references to count position (and normal, may be NULL) attributes. */
void t3_geometry_set_morph_attributes(t3_geometry *g, t3_attribute **position, t3_attribute **normal, int count,
                                      bool relative);
void t3_geometry_compute_bounding_box(t3_geometry *g);
void t3_geometry_compute_bounding_sphere(t3_geometry *g);
void t3_geometry_compute_vertex_normals(t3_geometry *g);
/* Static triangle lists, in draw order. first/count are index elements (vertices
 * for non-indexed draws). Build separately per material range. See docs/meshlets.md. */
#define T3_HAS_MESHLETS 1
typedef struct {
  t3_box3 bounds;
  uint32_t first, count, vertex_offset, vertex_count;
} t3_meshlet;
typedef struct {
  t3_box3 bounds;
  uint32_t first_meshlet, meshlet_count, escape; /* next node after this subtree */
} t3_meshlet_node;
typedef struct {
  uint32_t first, count, vertex_count, meshlet_count, node_count;
  uint32_t *vertices; /* local to source vertex */
  uint8_t *indices;   /* indexed relative to first */
  t3_meshlet *meshlets;
  t3_meshlet_node *nodes; /* preorder, root at 0 */
} t3_meshlet_set;
t3_meshlet_set *t3_meshlets_build(const t3_geometry *g, int first, int count);
void t3_meshlets_free(t3_meshlet_set *set);
/* Object-space frustum. Writes up to capacity visible meshlet IDs in order,
 * returns total visible even if truncated. Pass NULL, 0 to count. */
uint32_t t3_meshlets_visible(const t3_meshlet_set *set, const t3_frustum *f,
                             uint32_t *ids, uint32_t capacity);

t3_geometry *t3_box_geometry_new(float w, float h, float d, int ws, int hs, int ds);
t3_geometry *t3_plane_geometry_new(float w, float h, int ws, int hs);
t3_geometry *t3_sphere_geometry_new(float radius, int ws, int hs);
t3_geometry *t3_sphere_geometry_new_ex(float radius, int ws, int hs, float phi_start, float phi_length,
                                       float theta_start, float theta_length);
t3_geometry *t3_cylinder_geometry_new(float rtop, float rbottom, float h, int rs, int hs, bool open_ended);
t3_geometry *t3_torus_geometry_new(float radius, float tube, int rs, int ts, float arc);
t3_geometry *t3_circle_geometry_new(float radius, int segments);
t3_geometry *t3_polyhedron_geometry_new(const float *vertices, const int *indices, int index_count, float radius,
                                        int detail);
t3_geometry *t3_icosahedron_geometry_new(float radius, int detail);
t3_geometry *t3_octahedron_geometry_new(float radius, int detail);
t3_geometry *t3_tetrahedron_geometry_new(float radius, int detail);
t3_geometry *t3_dodecahedron_geometry_new(float radius, int detail);
/* LatheGeometry(points, segments, phiStart, phiLength) */
t3_geometry *t3_lathe_geometry_new(const t3_vec2 *points, int count, int segments, float phi_start, float phi_length);
t3_geometry *t3_torus_knot_geometry_new(float radius, float tube, int tubular_segments, int radial_segments, float p,
                                        float q);
/* A new geometry (or the same one, retained, if already non-indexed). */
t3_geometry *t3_geometry_to_non_indexed(const t3_geometry *g);
void t3_geometry_normalize_normals(t3_geometry *g);
t3_geometry *t3_cone_geometry_new(float radius, float h, int rs, int hs, bool open_ended);
t3_geometry *t3_ring_geometry_new(float inner, float outer, int theta_segments, int phi_segments);

/* ── materials ───────────────────────────────────────────────────── */
typedef enum {
  T3_MESH_BASIC_MATERIAL, T3_MESH_LAMBERT_MATERIAL, T3_MESH_PHONG_MATERIAL,
  T3_MESH_STANDARD_MATERIAL, T3_MESH_NORMAL_MATERIAL,
  T3_LINE_BASIC_MATERIAL, T3_SPRITE_MATERIAL, T3_POINTS_MATERIAL, T3_MESH_PHYSICAL_MATERIAL,
  T3_MESH_TOON_MATERIAL
} t3_material_type;
typedef enum { T3_FRONT_SIDE = 0, T3_BACK_SIDE = 1, T3_DOUBLE_SIDE = 2 } t3_side;
/* three.js's constants for material.blending, blendEquation, blendSrc /
 * blendDst and depthFunc (the material fields are ints; the alpha ones -1 = null) */
typedef enum {
  T3_NO_BLENDING = 0, T3_NORMAL_BLENDING = 1, T3_ADDITIVE_BLENDING = 2, T3_SUBTRACTIVE_BLENDING = 3,
  T3_MULTIPLY_BLENDING = 4, T3_CUSTOM_BLENDING = 5
} t3_blending;
typedef enum {
  T3_ADD_EQUATION = 100, T3_SUBTRACT_EQUATION = 101, T3_REVERSE_SUBTRACT_EQUATION = 102, T3_MIN_EQUATION = 103,
  T3_MAX_EQUATION = 104
} t3_blend_equation;
typedef enum {
  T3_ZERO_FACTOR = 200, T3_ONE_FACTOR = 201, T3_SRC_COLOR_FACTOR = 202, T3_ONE_MINUS_SRC_COLOR_FACTOR = 203,
  T3_SRC_ALPHA_FACTOR = 204, T3_ONE_MINUS_SRC_ALPHA_FACTOR = 205, T3_DST_ALPHA_FACTOR = 206,
  T3_ONE_MINUS_DST_ALPHA_FACTOR = 207, T3_DST_COLOR_FACTOR = 208, T3_ONE_MINUS_DST_COLOR_FACTOR = 209,
  T3_SRC_ALPHA_SATURATE_FACTOR = 210
} t3_blend_factor;
typedef enum {
  T3_NEVER_DEPTH = 0, T3_ALWAYS_DEPTH = 1, T3_LESS_DEPTH = 2, T3_LESS_EQUAL_DEPTH = 3, T3_EQUAL_DEPTH = 4,
  T3_GREATER_EQUAL_DEPTH = 5, T3_GREATER_DEPTH = 6, T3_NOT_EQUAL_DEPTH = 7
} t3_depth_func;

typedef struct t3_material {
  uint32_t _kind; int _refs;
  uint32_t id;
  t3_material_type type;
  t3_color color, emissive, specular;
  float opacity, shininess, roughness, metalness, emissive_intensity;
  t3_texture *map;          /* retained; set with t3_material_set_map / t3_material_set_texture */
  t3_texture *normal_map, *ao_map, *emissive_map, *roughness_map, *metalness_map, *alpha_map;
  t3_vec2 normal_scale;
  float ao_map_intensity;
  t3_side side;
  bool transparent, depth_test, depth_write, vertex_colors, flat_shading, wireframe, visible, fog;
  float alpha_test;
  /* material.alphaToCoverage: on a multisampled target the fragment's alpha
   * becomes its sample coverage (soft alpha-tested edges: foliage cards), on
   * GLES and WebGPU (the pipeline's alphaToCoverageEnabled when the pass is
   * multisampled, as r187's WebGPUPipelineUtils). The program must write the
   * alpha it computes: r187's alphaToCoverage program (its alpha test as
   * smoothstep(alphaTest, alphaTest + fwidth(a), a), the alpha kept) is not a
   * table state of three.c's own; an extension sets it on its capture
   * material (test/extensions/a2c.mjs). With the plain alpha-test program the
   * alpha is 1 and every sample is covered. */
  bool alpha_to_coverage;
#define T3_ALPHA_TO_COVERAGE_WGPU 1 /* alpha_to_coverage reaches WebGPU pipelines (0.187.21) */
  /* material.forceSinglePass: a transparent double-sided material drawn once, its faces in
   * the index's order, instead of its back faces and then its front ones */
  bool force_single_pass;
  /* material.blending (NoBlending 0, NormalBlending 1, AdditiveBlending 2,
   * SubtractiveBlending 3, MultiplyBlending 4, CustomBlending 5),
   * premultipliedAlpha, the CustomBlending factors and equations (the alpha
   * ones -1 = null) and depthFunc (NeverDepth 0 .. NotEqualDepth 7,
   * LessEqualDepth 3). Explicit blend modes also apply when transparent
   * is false. NormalBlending then disables blending. */
  int blending;
  bool premultiplied_alpha;
  int blend_src, blend_dst, blend_equation, blend_src_alpha, blend_dst_alpha, blend_equation_alpha;
  int depth_func;
  int shadow_side;          /* -1 = null (the opposite of side) */
  uint32_t version;
  bool tone_mapped;         /* material.toneMapped (true) */
  bool shadow_dither;       /* Shadow passes only. Stochastic coverage from opacity, map alpha and alpha_map red. */
  bool color_write, dithering; /* material.colorWrite (true), material.dithering */
  /* PointsMaterial.size, sizeAttenuation (Points and Sprite, true) and
   * SpriteMaterial.rotation */
  float size;
  bool size_attenuation;
  float rotation;
  /* material.envMap (a CubeTexture or a PMREM target's texture; set with
   * t3_material_set_texture( T3_ENV_MAP )), envMapIntensity (Standard),
   * reflectivity, refractionRatio and combine (Basic / Lambert / Phong:
   * T3_MULTIPLY_OPERATION, T3_MIX_OPERATION, T3_ADD_OPERATION) */
  t3_texture *env_map;
  float env_map_intensity, reflectivity, refraction_ratio;
  int combine;
  t3_euler env_map_rotation;   /* material.envMapRotation */
  /* material.lightMap (retained; t3_material_set_texture( T3_LIGHT_MAP )) and
   * lightMapIntensity (1): irradiance added to the indirect diffuse light */
  t3_texture *light_map;
  float light_map_intensity;
  /* MeshToonMaterial.gradientMap (retained; t3_material_set_texture( T3_GRADIENT_MAP )): the
   * light ramp, read along x by the cosine between the normal and the light (its left end
   * faces away from the light) in its red channel. As three.js asks, it must be NearestFilter
   * for both filters. NULL: r187's two tones (0.7 and 1, split at a cosine of 0.4). */
  t3_texture *gradient_map;
  /* MeshPhysicalMaterial (T3_MESH_PHYSICAL_MATERIAL; the Standard fields
   * apply too). As in r187, clearcoat, sheen, diffuse_roughness, iridescence,
   * anisotropy and transmission each turn on when their strength is above 0. */
  float ior, specular_intensity;            /* 1.5, 1 */
  t3_color specular_color;                  /* (1, 1, 1) */
  float clearcoat, clearcoat_roughness;     /* 0, 0 */
  t3_texture *clearcoat_normal_map;         /* retained; t3_material_set_texture( T3_CLEARCOAT_NORMAL_MAP ) */
  t3_vec2 clearcoat_normal_scale;           /* (1, 1) */
  float diffuse_roughness;                  /* 0: Lambert; above 0: EON rough diffuse (dusty, flat at grazing angles), 1 the roughest */
  float sheen, sheen_roughness;             /* 0, 1 */
  t3_color sheen_color;                     /* (0, 0, 0) */
  float iridescence, iridescence_ior;       /* 0, 1.3 */
  float iridescence_thickness_range[2];     /* 100, 400 (nm); with no thickness map the maximum is used */
  float anisotropy, anisotropy_rotation;    /* 0, 0 */
  float transmission, thickness, attenuation_distance;   /* 0, 0, INFINITY */
  t3_color attenuation_color;               /* (1, 1, 1) */
  float dispersion;                         /* 0; with transmission, how far apart the glass bends each colour */
  /* The maps of the values above (retained; t3_material_set_texture), each multiplying its value by the channel
   * three.js reads: clearcoat r, its roughness g, sheen colour rgb, its roughness a, iridescence r, its thickness g
   * (between the range's ends), anisotropy rg its direction and b its strength, transmission r, thickness g, specular
   * intensity a, specular colour rgb, diffuse roughness r. One whose value is 0 is not read. */
  t3_texture *clearcoat_map, *clearcoat_roughness_map, *sheen_color_map, *sheen_roughness_map;
  t3_texture *iridescence_map, *iridescence_thickness_map, *anisotropy_map, *transmission_map, *thickness_map;
  t3_texture *specular_intensity_map, *specular_color_map, *diffuse_roughness_map;
  /* MeshPhongMaterial.specularMap (retained; T3_SPECULAR_MAP), its red channel; Basic's and Lambert's too, where it
   * scales the environment map */
  t3_texture *specular_map;
  /* the generator extension the material's program carries (an id from
   * t3_material_set_extension; 0 = none) */
  uint16_t extension;
  /* material.name (not owned; GLTFLoader sets the glTF material's name, owned
   * by the t3_gltf; Material.clone keeps it) */
  const char *name;
  /* internal: the renderer's signature of the material (all it holds and its textures' settings), taken once a frame
   * (_sig_epoch) for its render objects */
  uint32_t _sig_epoch;
  uint64_t _sig;
} t3_material;
enum { T3_MULTIPLY_OPERATION = 0, T3_MIX_OPERATION = 1, T3_ADD_OPERATION = 2 };

t3_material *t3_material_new(t3_material_type type);
t3_material *t3_mesh_basic_material_new(uint32_t color);
/* LineBasicMaterial; linewidth is always 1 */
t3_material *t3_line_basic_material_new(uint32_t color);
t3_material *t3_mesh_lambert_material_new(uint32_t color);
t3_material *t3_mesh_phong_material_new(uint32_t color);
t3_material *t3_mesh_standard_material_new(uint32_t color);
t3_material *t3_mesh_physical_material_new(uint32_t color);
/* MeshToonMaterial: color, map, gradient_map, emissive (and its map and intensity), normal_map,
 * ao_map, light_map, alpha_map; lit by every light type, receives shadows */
t3_material *t3_mesh_toon_material_new(uint32_t color);
t3_material *t3_mesh_normal_material_new(void);
void t3_material_set_map(t3_material *m, t3_texture *map);
typedef enum {
  T3_MAP, T3_NORMAL_MAP, T3_AO_MAP, T3_EMISSIVE_MAP, T3_ROUGHNESS_MAP, T3_METALNESS_MAP, T3_ALPHA_MAP,
  T3_ENV_MAP, T3_LIGHT_MAP, T3_CLEARCOAT_NORMAL_MAP, T3_GRADIENT_MAP, T3_SPECULAR_MAP,
  T3_CLEARCOAT_MAP, T3_CLEARCOAT_ROUGHNESS_MAP, T3_SHEEN_COLOR_MAP, T3_SHEEN_ROUGHNESS_MAP, T3_IRIDESCENCE_MAP,
  T3_IRIDESCENCE_THICKNESS_MAP, T3_ANISOTROPY_MAP, T3_TRANSMISSION_MAP, T3_THICKNESS_MAP, T3_SPECULAR_INTENSITY_MAP,
  T3_SPECULAR_COLOR_MAP, T3_DIFFUSE_ROUGHNESS_MAP
} t3_map_slot;
void t3_material_set_texture(t3_material *m, t3_map_slot slot, t3_texture *t);
t3_texture *t3_material_get_texture(const t3_material *m, t3_map_slot slot);
/* Material.clone: a new material with the same values, maps retained */
t3_material *t3_material_clone(const t3_material *m);

/* ── objects ─────────────────────────────────────────────────────── */
typedef enum {
  T3_OBJECT3D, T3_GROUP, T3_SCENE, T3_MESH, T3_INSTANCED_MESH, T3_SKINNED_MESH, T3_BONE,
  T3_PERSPECTIVE_CAMERA, T3_ORTHOGRAPHIC_CAMERA,
  T3_AMBIENT_LIGHT, T3_HEMISPHERE_LIGHT, T3_DIRECTIONAL_LIGHT, T3_POINT_LIGHT, T3_SPOT_LIGHT,
  T3_LINE, T3_LINE_SEGMENTS, T3_LINE_LOOP,
  T3_SPRITE, T3_POINTS, T3_LOD,
  T3_BATCHED_MESH, T3_ARRAY_CAMERA
} t3_object_type;

typedef struct t3_object t3_object;
struct t3_object {
  uint32_t _kind; int _refs;
  uint32_t id;
  t3_object_type type;
  const char *name;         /* not owned */
  t3_object *parent;
  t3_object **children; int child_count, _child_cap;
  t3_vec3 position, scale;
  t3_quat quaternion;
  /* what a world-matrix update (and a render's walk of the scene) reads of
   * every object, beside position, scale and quaternion: a walk of a large
   * scene touches a few cache lines an object instead of a dozen spread
   * over it */
  bool matrix_auto_update, matrix_world_needs_update;
  /* the embedder owns matrix_world (t3_object_set_matrix_world): three.c's
   * matrix updates leave it alone (its children still update from it) */
  bool matrix_world_external;
  bool _composed_valid, _world_computed;   /* internal (see _composed, _parent_wv) */
  bool visible, frustum_culled, cast_shadow, receive_shadow;
  uint32_t layers;          /* object.layers.mask (1): drawn when it shares a bit with the camera's */
  /* internal: bumped whenever matrix_world is recomputed; and the parent's
   * _world_version when matrix_world was last computed (_world_computed), so
   * a forced update skips what cannot have changed: the same local matrix
   * under the same parent world */
  uint32_t _world_version, _parent_wv;
  uint32_t _ws_world;       /* internal: the _world_version the cached world sphere (_ws) was taken at */
  uint32_t _flat_gen; int _flat_i;   /* internal: the renderer's flattened scene entry (src/internal.h t3__flat_moved) */
  uint32_t _ro_hint[4];     /* internal: where its last WebGPU render objects were (renderer_wgpu.inc ro_of), checked before use */
  /* a subclass's updateMatrixWorld override: runs first, then the default */
  void (*on_update_matrix_world)(t3_object *);
  /* internal: position, quaternion, scale as last composed into matrix by
   * the scene update (bitwise), so an unchanged object skips the work */
  float _composed[10];
  t3_vec3 up;
  t3_euler rotation;
  t3_mat4 matrix, matrix_world;
  t3_mat4 _model_view;       /* renderer scratch, like three's modelViewMatrix */
  t3_mat3 _normal_matrix;
  /* raycasting leaves this object to the embedder (its raycast is not
   * Mesh.raycast): t3_raycaster_intersect_objects_ex hands it back */
  bool raycast_custom;
  int render_order;
  void *user_data;
  void (*on_destroy)(t3_object *);
  /* internal: the world bounding sphere, cached against _world_version
   * (_ws_world; meshes; see t3__world_sphere) */
  uint32_t _ws_bounds;
  const void *_ws_geometry;
  float _ws[4];
  /* matrix and matrix_world in double precision, as three.js holds them
   * (T3_F64_MATH builds keep these; the float ones are their roundings) */
  double _md[16], _mwd[16];
};

typedef t3_object t3_group_object;

typedef enum { T3_FOG_NONE, T3_FOG_LINEAR, T3_FOG_EXP2 } t3_fog_type;
typedef struct { t3_fog_type type; t3_color color; float near, far, density; } t3_fog;

typedef struct t3_scene {
  t3_object base;
  bool has_background; t3_color background;
  t3_fog fog;               /* scene.fog: Fog (linear) or FogExp2 */
  bool auto_update;
  /* scene.background as a texture and scene.environment (retained; set them
   * with the calls below) */
  struct t3_texture *background_texture, *environment;
  /* r187: scene.backgroundIntensity (1), backgroundBlurriness (0: a cube
   * background drawn sharp; above 0 through its PMREM), backgroundRotation,
   * environmentIntensity (1), environmentRotation (the generated renderer) */
  float background_intensity, background_blurriness, environment_intensity;
  t3_euler background_rotation, environment_rotation;
} t3_scene;

static inline t3_fog t3_fog_linear(uint32_t color, float near, float far) {
  t3_fog f = { T3_FOG_LINEAR, t3_color_hex(color), near, far, 0 };
  return f;
}
static inline t3_fog t3_fog_exp2(uint32_t color, float density) {
  t3_fog f = { T3_FOG_EXP2, t3_color_hex(color), 0, 0, density };
  return f;
}

typedef struct t3_mesh {
  t3_object base;
  t3_geometry *geometry;          /* retained */
  t3_material **materials; int material_count; /* retained; one, or one per group */
  float *morph_influences;        /* mesh.morphTargetInfluences (t3_mesh_update_morph_targets) */
  int morph_influence_count;
  /* mesh.morphTargetDictionary as an array: the name of each morph target, by
   * index (GLTFLoader: the glTF mesh's extras.targetNames; owned by the
   * t3_gltf), or NULL. t3_mesh_get_morph_target_index looks one up. */
  const char *const *morph_target_names;
  /* the geometry the shadow maps draw this mesh with in place of geometry (retained; NULL: geometry; set with
   * t3_mesh_set_shadow_geometry). three.js has no such field: it is for an embedder whose meshes switch geometry by
   * distance from the camera (a level of detail) but whose shadow maps want a level of their own. */
  t3_geometry *shadow_geometry;
} t3_mesh;

/* Skeleton: bones (retained) with their inverse bind matrices; the bone
 * matrices go to the GPU as a uniform / storage buffer, as r187's skinning node. */
typedef struct t3_skeleton {
  uint32_t _kind; int _refs; void (*_destroy)(void *);   /* misc header (see core.c) */
  t3_object **bones;
  t3_mat4 *bone_inverses;
  int bone_count;
  float *bone_matrices;           /* bone_texture_size^2 * 4 floats */
  int bone_texture_size;
  unsigned frame;                 /* renderer frame of the last update */
  uint32_t version;
  void *_gl;
  /* internal: the world epoch (t3__world_epoch) and inverses the renderer's last update read, so a render that finds
   * no world matrix changed since (another render of the same frame: the prepass, the colour pass, the transparent
   * pass) keeps bone_matrices as they are; a bone's world matrix written directly, not through an update or
   * t3_object_set_matrix_world, and inverses changed in place are seen at the next world change of that bone. After a
   * world change elsewhere, each bone's world version (_world_version) and object as the last update read them
   * (_kept_wv, _kept_bone): a row whose bone and version are the same keeps its bone matrix */
  uint32_t _kept_epoch; const t3_mat4 *_kept_inv; int _kept_n; bool _kept;
  uint32_t *_kept_wv; const t3_object **_kept_bone; int _kept_cap;
} t3_skeleton;

typedef enum { T3_BIND_ATTACHED, T3_BIND_DETACHED } t3_bind_mode;

typedef struct t3_skinned_mesh {
  t3_mesh mesh;
  t3_skeleton *skeleton;          /* retained */
  t3_bind_mode bind_mode;
  t3_mat4 bind_matrix, bind_matrix_inverse;
} t3_skinned_mesh;

typedef struct t3_instanced_mesh {
  t3_mesh mesh;
  int count;
  t3_attribute *instance_matrix;  /* count x 16 floats */
  t3_attribute *instance_color;   /* NULL until a color is set */
  void *_gl;
  void *_cull;                    /* renderer-private: culled, sorted instances */
  /* internal: the instances' bounding sphere in the mesh's space (r187
   * InstancedMesh.computeBoundingSphere: the geometry's sphere through every
   * instance matrix, united), recomputed when instance_matrix's version, the
   * count, the geometry or bounds change. Culling tests it: an instanced mesh
   * is frustum culled as a whole, so chunk instances spatially (one mesh a
   * region) to cull the regions out of view. */
  float _isph[4];
  uint32_t _isph_ver, _isph_bounds, _isph_matrix;   /* (_isph_matrix and the like: the id of the instance_matrix it was made from) */
  int _isph_count;
  const void *_isph_geometry;
  bool _isph_fixed; /* set by t3_instanced_mesh_set_bounding_sphere */
  /* internal (WebGPU): the spheres of each block of T3__IBLOCK consecutive instances in the mesh's space, kept as
   * _isph is, so a draw of the mesh leaves out the runs of blocks out of view (t3__instance_runs) */
  float *_iblk;
  int _iblk_n, _iblk_count;
  uint32_t _iblk_ver, _iblk_bounds, _iblk_matrix;
  const void *_iblk_geometry;
  /* the blocks' spheres in the world (kept while the world matrix and the blocks are the same), and the runs found for
   * the last view (a key a render gives: its prepass and colour pass, and a mesh's groups, test once) */
  float *_iblkw;
  int _iblkw_n, _iblkw_count;
  uint32_t _iblkw_world, _iblkw_ver, _iblkw_bounds, _iblkw_matrix;
  const void *_iblkw_geometry;
  int *_iruns;
  int _iruns_nr, _iruns_count;
  uint32_t _iruns_key, _iruns_world, _iruns_ver, _iruns_matrix;
  const void *_iruns_geometry;
} t3_instanced_mesh;

typedef struct t3_camera {
  t3_object base;
  t3_mat4 matrix_world_inverse, projection_matrix, projection_matrix_inverse;
  double _mwid[16];         /* matrix_world_inverse in double (T3_F64_MATH) */
  float fov, aspect, near, far, zoom;          /* perspective */
  float left, right, top, bottom;              /* orthographic */
} t3_camera;

/* ArrayCamera: several cameras, each with a viewport, rendered by ONE t3_renderer_render call (split screen, a
 * map beside the main view, the two eyes of a headset). Pass it where a camera goes
 * (t3_renderer_render(r, scene, &array->base)). What the views share, done once: the scene's matrix update, the
 * light list, the shadow maps, the target's bind and clear, the per-draw uniform upload, and (WebGPU) the render
 * pass and (GLES) the output pass. What each view has of its own: its lists, culled against ITS frustum and
 * sorted by ITS depth, its lights in its view space, its viewport and scissor (x, y from the top left, in the
 * renderer's pixels, as t3_renderer_set_viewport). The renderer's own viewport and scissor are not used for the
 * views and are back in force after the render.
 *
 * r187 draws an ArrayCamera with programs of its own (camera matrices in arrays, indexed per draw) and loops
 * the cameras inside each object's draw; three.c draws each view's list in turn with the ordinary programs, which
 * gives the same picture and needs no extra program states. Up to T3_ARRAY_CAMERA_MAX views. Transmission's
 * framebuffer copy and the double-sided transmission back pass are not made under an ArrayCamera. The array
 * camera's own transform and projection are not used. */
enum { T3_ARRAY_CAMERA_MAX = 8 };
typedef struct t3_array_camera {
  t3_camera base;
  t3_camera *cameras[T3_ARRAY_CAMERA_MAX];   /* retained */
  int viewports[T3_ARRAY_CAMERA_MAX][4];     /* x, y, width, height */
  int count;
} t3_array_camera;
t3_array_camera *t3_array_camera_new(void);
/* cameras.push(camera) with camera.viewport = (x, y, w, h); false past T3_ARRAY_CAMERA_MAX */
bool t3_array_camera_add(t3_array_camera *a, t3_camera *camera, int x, int y, int w, int h);
#define T3_ARRAY_CAMERA_API 1

typedef struct t3_light_shadow {
  t3_camera *camera;            /* owned */
  float bias, normal_bias, radius, focus;
  int map_width, map_height;
  t3_mat4 matrix;
  void *_gl;
  float intensity;              /* LightShadow.intensity (1; r187): how dark the shadow is */
} t3_light_shadow;

typedef struct t3_light {
  t3_object base;
  t3_color color, ground_color;
  float intensity, distance, decay, angle, penumbra;
  t3_object *target;            /* owned; three.js's light.target */
  t3_light_shadow *shadow;      /* directional / spot / point */
  /* IESSpotLight.iesMap (a spot light; retained, t3_light_set_ies_map): the light's shape as a photometric
   * profile. With one, the profile replaces the cone (angle and penumbra): its x is the tilt off the light's
   * axis, 0 to 180 degrees, its y the twist around it (one row: the same all the way round). NULL: a SpotLight. */
  t3_texture *ies_map;
} t3_light;

/* BatchedMesh: many different geometries drawn with one material in few draws,
 * each instance with its own matrix and visibility. As in r187 the matrices
 * live in a float texture (matrices_texture, four texels an instance) read
 * through the indirect texture, and the program is r187's.
 *
 * What differs from r187, on purpose: r187 hands the program an instance's id
 * per draw (a uniform on WebGL2, the instance index on WebGPU: one draw call
 * an instance). three.c writes the id into a vertex attribute
 * (T3_ATTR_BATCH_ID), so every instance owns a copy of its geometry's
 * vertices in mesh.geometry and a run of visible instances that follow each
 * other in the buffer is ONE draw, on GLES and WebGPU alike. Add instances in
 * an order that keeps neighbours together (by region, say) and a view draws a
 * handful of runs. The price is memory: an instance of a geometry costs that
 * geometry's vertices again (an InstancedMesh is the tool for many copies of
 * one geometry; this is for many different ones).
 *
 * The counts given to t3_batched_mesh_new are reservations: storage grows as
 * needed. Every geometry needs the attributes the first one added has
 * (position always; normal, uv, color, tangent, uv1 as that one). Deleted
 * instances keep their storage (no optimize()). setColorAt, setGeometryAt
 * and raycasting are not there yet.
 *
 * per_object_frustum_culled (true, r187's perObjectFrustumCulled): each
 * instance is tested against the camera's frustum, and the light's in a
 * shadow pass. sort_objects (true): a TRANSPARENT material's instances are
 * drawn back to front, one draw each unless neighbours stay in order; opaque
 * ones are drawn in buffer order whatever it says (r187 sorts them front to
 * back, which costs it nothing since it draws one by one anyway). */
typedef struct t3_batched_mesh {
  t3_mesh mesh;
  bool per_object_frustum_culled, sort_objects;
  t3_texture *matrices_texture, *indirect_texture;   /* owned; replaced when the instance capacity grows */
  /* three.c's own (0): two runs with only out-of-view instances between them, at most this many indices' worth,
   * are drawn as one (the instances in the gap are drawn and clipped: vertex work for a draw call less). 0 keeps
   * each run exact. */
  int bridge_indices;
  uint32_t version;   /* moves when an instance is added, moved, shown, hidden or deleted (an embedder's shadow cache reads it) */
  void *_impl;
} t3_batched_mesh;
t3_batched_mesh *t3_batched_mesh_new(int max_instance_count, int max_vertex_count, int max_index_count, t3_material *m);
/* addGeometry: g is kept (retained) as the source of its instances. Returns its id, or -1 when its attributes do
 * not match the first geometry's. */
int t3_batched_mesh_add_geometry(t3_batched_mesh *b, t3_geometry *g);
/* addInstance: a new instance of that geometry at the identity, visible. Returns its id, or -1. */
int t3_batched_mesh_add_instance(t3_batched_mesh *b, int geometry_id);
void t3_batched_mesh_set_matrix_at(t3_batched_mesh *b, int instance_id, const t3_mat4 *m);
bool t3_batched_mesh_get_matrix_at(const t3_batched_mesh *b, int instance_id, t3_mat4 *out);
void t3_batched_mesh_set_visible_at(t3_batched_mesh *b, int instance_id, bool visible);
bool t3_batched_mesh_get_visible_at(const t3_batched_mesh *b, int instance_id);
/* deleteInstance: never drawn again; its id is not handed out again */
void t3_batched_mesh_delete_instance(t3_batched_mesh *b, int instance_id);
int t3_batched_mesh_instance_count(const t3_batched_mesh *b);   /* ids handed out so far */
/* the draws the last render (or shadow pass) of this mesh took, and the instances they covered */
void t3_batched_mesh_last_draws(const t3_batched_mesh *b, int *runs, int *instances);
#define T3_BATCHED_MESH_API 1

t3_object *t3_object_new(void);
t3_object *t3_group_new(void);
t3_scene *t3_scene_new(void);
/* scene.background = a CubeTexture (or a PMREM texture), or a 2D texture
 * drawn behind everything; NULL = the colour background (if any). */
void t3_scene_set_background_texture(t3_scene *s, t3_texture *t);
/* scene.environment: the envMap of every MeshStandardMaterial without its own */
void t3_scene_set_environment(t3_scene *s, t3_texture *t);
/* Line / LineSegments / LineLoop: a t3_mesh drawn as GL_LINE_STRIP / GL_LINES
 * / GL_LINE_LOOP */
t3_mesh *t3_line_new(t3_geometry *g, t3_material *m);
t3_mesh *t3_line_segments_new(t3_geometry *g, t3_material *m);
t3_mesh *t3_line_loop_new(t3_geometry *g, t3_material *m);
/* new THREE.Points(geometry, material): a t3_mesh drawn as GL_POINTS */
t3_mesh *t3_points_new(t3_geometry *g, t3_material *m);
/* PointsMaterial({ color }) (size 1, sizeAttenuation) and SpriteMaterial({
 * color }) (transparent, sizeAttenuation, rotation 0) */
t3_material *t3_points_material_new(uint32_t color);
t3_material *t3_sprite_material_new(uint32_t color);
/* new THREE.Sprite(material): a unit quad facing the camera, scaled by the
 * object's scale; center is sprite.center (0.5, 0.5) */
typedef struct t3_sprite {
  t3_mesh mesh;             /* the shared quad and the material */
  t3_vec2 center;
} t3_sprite;
t3_sprite *t3_sprite_new(t3_material *m);
/* THREE.LOD: levels sorted by distance; each render shows the level for the
 * camera's distance (lod.update) unless auto_update is off */
typedef struct t3_lod {
  t3_object base;
  struct { t3_object *object; float distance, error; } *levels; /* objects are children */
  int level_count, _level_cap;
  bool auto_update;         /* true */
  int current_level;        /* lod.getCurrentLevel() */
  bool screen_error;
  t3_sphere bounds;
  float budget_px, error_px;
} t3_lod;
typedef struct t3_lod_projection {
  float pixels;
  t3_vec3 forward;
  bool ortho;
} t3_lod_projection;
/* Pixels per world unit using a shared projection and a world sphere.
 * delta = centre - eye, distance = length(delta). Perspective spheres
 * crossing the eye return infinity, so keep the original geometry. */
t3_lod_projection t3_lod_lens(const t3_camera *camera, float viewport_height);
float t3_lod_pixels(const t3_lod_projection *lens, t3_vec3 delta, float radius, float distance);
/* Set after adding levels. Errors in local units start at zero and are
 * nondecreasing in distance order. NULL restores distance selection.
 * The local bounding sphere must enclose every level. */
bool t3_lod_set_errors(t3_lod *lod, t3_sphere bounds, const float *errors, int count, float budget_px);
void t3_lod_update_view(t3_lod *lod, const t3_camera *camera, float viewport_height);
#define T3_LOD_SCREEN_ERROR 1
t3_lod *t3_lod_new(void);
/* lod.addLevel(object, distance): adds object as a child */
void t3_lod_add_level(t3_lod *lod, void *object, float distance);
/* lod.getObjectForDistance and lod.update(camera) */
t3_object *t3_lod_get_object_for_distance(const t3_lod *lod, float distance);
void t3_lod_update(t3_lod *lod, const struct t3_camera *camera);
/* GridHelper(size, divisions, color1, color2): LineSegments on the XZ plane */
t3_mesh *t3_grid_helper_new(float size, int divisions, uint32_t color1, uint32_t color2);
/* SkeletonHelper(object): LineSegments from each bone (with a bone parent) to
 * its parent, recomputed in updateMatrixWorld as three.js does */
t3_mesh *t3_skeleton_helper_new(t3_object *object);
t3_mesh *t3_mesh_new(t3_geometry *g, t3_material *m);
t3_mesh *t3_mesh_new_multi(t3_geometry *g, t3_material **ms, int count);
/* mesh.material = [ ... ] on a mesh already made, of any kind (a SkinnedMesh too, whose constructor takes one): each
 * geometry group draws with the material its material_index names. Retained; replaces the ones before. */
void t3_mesh_set_materials(t3_mesh *m, t3_material *const *ms, int count);
/* The geometry the mesh casts its shadow with (NULL: its own geometry, as three.js): three.c's shadow maps and the
 * depth renders whose target says shadow_map (t3_external_target) draw it in place of mesh->geometry, with the same
 * material, groups, matrices and culling (by its own bounding sphere); colour renders, depth prepasses and other
 * depth renders draw mesh->geometry. It must carry the attributes the material's caster program reads (POSITION, and
 * skinning or morph attributes where the mesh has them). Retained; replaces the one before. A level of detail picked
 * for the camera may then cast the shadow of a level picked for the light. */
void t3_mesh_set_shadow_geometry(t3_mesh *m, t3_geometry *g);
#define T3_SHADOW_GEOMETRY 1 /* t3_mesh_set_shadow_geometry, t3_external_target.shadow_map (0.187.44) */
t3_instanced_mesh *t3_instanced_mesh_new(t3_geometry *g, t3_material *m, int count);
t3_skinned_mesh *t3_skinned_mesh_new(t3_geometry *g, t3_material *m);
/* SkinnedMesh.bind(skeleton, bindMatrix); bind_matrix NULL = the mesh's
 * current world matrix after posing the skeleton (three.js's default) */
void t3_skinned_mesh_bind(t3_skinned_mesh *sm, t3_skeleton *sk, const t3_mat4 *bind_matrix);
t3_object *t3_bone_new(void);
/* Skeleton(bones, boneInverses); inverses NULL = computed from the bones'
 * current world matrices (Skeleton.calculateInverses) */
t3_skeleton *t3_skeleton_new(t3_object *const *bones, int count, const t3_mat4 *inverses);
/* Skeleton.update: bone world x inverse into bone_matrices */
void t3_skeleton_update(t3_skeleton *sk);
/* Mesh.updateMorphTargets: one influence per morph target of the geometry */
void t3_mesh_update_morph_targets(t3_mesh *m);
/* mesh.morphTargetDictionary[name]: the morph target's index, or -1 when the
 * mesh has no target of that name */
int t3_mesh_get_morph_target_index(const t3_mesh *m, const char *name);
/* Object3D.getObjectByName, depth first */
t3_object *t3_object_get_by_name(t3_object *root, const char *name);
void t3_instanced_mesh_set_matrix_at(t3_instanced_mesh *im, int i, const t3_mat4 *m);
void t3_instanced_mesh_get_matrix_at(t3_instanced_mesh *im, int i, t3_mat4 *m);
void t3_instanced_mesh_set_color_at(t3_instanced_mesh *im, int i, t3_color c);
/* r187 InstancedMesh.boundingSphere, set by the caller (mesh space): culling
 * tests it instead of computing one from the instance matrices, so it must
 * cover every instance however they move (a chunk of swaying grass: its
 * region, raised by the sway). NULL returns to the computed sphere. */
void t3_instanced_mesh_set_bounding_sphere(t3_instanced_mesh *im, const t3_sphere *s);
t3_camera *t3_perspective_camera_new(float fov, float aspect, float near, float far);
t3_camera *t3_orthographic_camera_new(float left, float right, float top, float bottom, float near, float far);
void t3_camera_update_projection_matrix(t3_camera *c);
t3_light *t3_ambient_light_new(uint32_t color, float intensity);
t3_light *t3_hemisphere_light_new(uint32_t sky, uint32_t ground, float intensity);
t3_light *t3_directional_light_new(uint32_t color, float intensity);
t3_light *t3_point_light_new(uint32_t color, float intensity, float distance, float decay);
t3_light *t3_spot_light_new(uint32_t color, float intensity, float distance, float angle, float penumbra, float decay);
/* IESSpotLight: a SpotLight that takes an iesMap */
t3_light *t3_ies_spot_light_new(uint32_t color, float intensity, float distance, float angle, float penumbra, float decay);
/* light.iesMap = map (NULL: none) */
void t3_light_set_ies_map(t3_light *l, t3_texture *map);
/* IESLoader.parse: the text of an IES photometric file (IESNA LM-63) as the texture an IESSpotLight takes: 180
 * texels of tilt, one row for a profile measured at a single horizontal angle and 360 rows (one a degree of
 * twist, mirrored as the file's range asks) otherwise, half floats normalized to the brightest direction,
 * linear, the twist repeating. NULL when the text is not an IES file (no TILT line, counts that do not add up). */
t3_texture *t3_ies_texture_parse(const char *text, size_t len);
#define T3_IES 1

void t3_object_add(t3_object *parent, void *child);
void t3_object_remove(t3_object *parent, void *child);
/* A counter that moves whenever any object is added to or removed from a
 * parent (t3_object_add, t3_object_remove, in any scene) or an object's
 * layers or raycast override change through their setters. A cache of a
 * scene's structure (its lights, its meshes) built at one value holds while
 * the value is unchanged; moving objects, visibility and field writes do not
 * change it. (three.c's own; three.js has no such counter.) */
uint32_t t3_graph_version(void);
void t3_object_set_position(void *o, float x, float y, float z);
void t3_object_set_rotation(void *o, float x, float y, float z);
void t3_object_set_quaternion(void *o, t3_quat q);
void t3_object_rotation_changed(void *o);
void t3_object_set_scale(void *o, float x, float y, float z);
/* object.layers.mask, and whether raycasting is left to the embedder (set
 * these through here: raycasters cache their candidates against them) */
void t3_object_set_layers(void *o, uint32_t mask);
void t3_object_set_raycast_custom(void *o, bool custom);
/* The local transform from double-precision values (an embedder whose
 * numbers are doubles, as three.js's are): stores them, composes the local
 * matrix in double precision and records it as composed, so the scene update
 * keeps this matrix rather than recomposing from the float copies. */
void t3_object_set_trs_d(void *o, const double p[3], const double q[4], const double s[3]);
/* a hand-set local matrix (matrixAutoUpdate = false) in double precision */
void t3_object_set_matrix_d(void *o, const double e[16]);
/* An embedder that keeps its own world transforms writes them here: sets
 * matrix_world (and the double copy for T3_F64_MATH), marks it the
 * embedder's (matrix_world_external: no updateMatrixWorld recomputes it; clear
 * the flag to hand it back) and invalidates what depends on it: bounds,
 * culling, children's worlds, a camera's inverse. */
void t3_object_set_matrix_world(void *o, const t3_mat4 *m);
void t3_object_set_matrix_world_d(void *o, const double e[16]);
void t3_object_look_at(void *o, float x, float y, float z);
void t3_object_update_matrix(void *o);
void t3_object_update_matrix_world(void *o, bool force);
void t3_object_update_world_matrix(void *o, bool update_parents, bool update_children);
/* a counter bumped for every world matrix recomputed (by the calls above or
 * a render): unchanged across a call means no world matrix changed */
uint32_t t3_world_recompute_count(void);
t3_vec3 t3_object_get_world_position(void *o);
void t3_object_traverse(void *o, void (*fn)(t3_object *, void *), void *ctx);
#define T3_OBJ(p) ((t3_object *)(p))

/* ── curves ──────────────────────────────────────────────────────── */
typedef enum {
  T3_CENTRIPETAL, T3_CHORDAL, T3_CATMULLROM,   /* CatmullRomCurve3 curveType */
  T3_CUBIC_BEZIER_CURVE3, T3_ELLIPSE_CURVE
} t3_curve_kind;

typedef struct t3_curve {
  uint32_t _kind; int _refs;
  t3_curve_kind kind;
  t3_vec3 *points; int point_count; bool closed; float tension;   /* CatmullRom */
  t3_vec3 v[4];                                                     /* CubicBezier */
  float ax, ay, xr, yr, start, end, rotation; bool clockwise;       /* Ellipse */
  int arc_length_divisions;
  float *lengths; int lengths_n; bool needs_update;
} t3_curve;

t3_curve *t3_catmull_rom_curve3_new(const t3_vec3 *points, int n, bool closed, t3_curve_kind type, float tension);
t3_curve *t3_cubic_bezier_curve3_new(t3_vec3 v0, t3_vec3 v1, t3_vec3 v2, t3_vec3 v3);
t3_curve *t3_ellipse_curve_new(float ax, float ay, float xr, float yr, float start_angle, float end_angle,
                               bool clockwise, float rotation);
t3_vec3 t3_curve_get_point(const t3_curve *c, float t);
t3_vec3 t3_curve_get_point_at(t3_curve *c, float u);
float t3_curve_get_length(t3_curve *c);
const float *t3_curve_get_lengths(t3_curve *c, int *count);
void t3_curve_update_arc_lengths(t3_curve *c);
float t3_curve_u_to_t(t3_curve *c, float u);

/* ── shapes (extras/core: Path, Shape, ShapeUtils, Earcut; geometries ShapeGeometry, ExtrudeGeometry) ──
 * three.js r187's algorithms, computed in doubles as JS does (the geometries hold Float32 attributes): the vertices,
 * uvs, normals, index and groups three.js builds. The path calls take a t3_path or a t3_shape (a Shape is a Path).
 * Paths and shapes are reference counted (t3_release). */
typedef struct t3_path t3_path;
typedef struct t3_shape t3_shape;
/* new Path(points) / new Shape(points) (points NULL or n 0: empty) */
t3_path *t3_path_new(const t3_vec2 *points, int n);
t3_shape *t3_shape_new(const t3_vec2 *points, int n);
void t3_path_set_from_points(void *path, const t3_vec2 *points, int n);
void t3_path_move_to(void *path, float x, float y);
void t3_path_line_to(void *path, float x, float y);
void t3_path_quadratic_curve_to(void *path, float cpx, float cpy, float x, float y);
void t3_path_bezier_curve_to(void *path, float cp1x, float cp1y, float cp2x, float cp2y, float x, float y);
void t3_path_spline_thru(void *path, const t3_vec2 *points, int n);
void t3_path_arc(void *path, float x, float y, float radius, float start_angle, float end_angle, bool clockwise);
void t3_path_absarc(void *path, float x, float y, float radius, float start_angle, float end_angle, bool clockwise);
void t3_path_ellipse(void *path, float x, float y, float x_radius, float y_radius, float start_angle, float end_angle,
                     bool clockwise, float rotation);
void t3_path_absellipse(void *path, float x, float y, float x_radius, float y_radius, float start_angle, float end_angle,
                        bool clockwise, float rotation);
void t3_path_close_path(void *path);   /* CurvePath.closePath */
/* CurvePath.getPoints(divisions) / getSpacedPoints(divisions): malloc'd points to *out (free them), their count */
int t3_path_get_points(void *path, int divisions, t3_vec2 **out);
int t3_path_get_spaced_points(void *path, int divisions, t3_vec2 **out);
float t3_path_get_length(void *path);
/* shape.holes.push(hole): the shape keeps a copy of the hole as it is now */
void t3_shape_add_hole(t3_shape *shape, const t3_path *hole);
int t3_shape_hole_count(const t3_shape *shape);
/* ShapeUtils.area / isClockWise / triangulateShape: faces (3 indices each, into the contour then each hole in
 * order) malloc'd to *faces, their count returned; a closing point equal to the first is ignored, as three.js does */
float t3_shape_utils_area(const t3_vec2 *contour, int n);
bool t3_shape_utils_is_clock_wise(const t3_vec2 *points, int n);
int t3_shape_utils_triangulate_shape(const t3_vec2 *contour, int n, const t3_vec2 *const *holes, const int *hole_n,
                                     int hole_count, int **faces);
/* Earcut.triangulate(data, holeIndices, dim): n numbers in data; malloc'd vertex indices to *out, their count */
int t3_earcut_triangulate(const float *data, int n, const int *hole_indices, int hole_count, int dim, int **out);
/* new ShapeGeometry(shape, curveSegments = 12): indexed, normals (0, 0, 1), world uvs; no groups */
t3_geometry *t3_shape_geometry_new(const t3_shape *shape, int curve_segments);
/* new ShapeGeometry([shapes...], curveSegments): a group per shape (material index = its position) */
t3_geometry *t3_shape_geometry_new_multi(const t3_shape *const *shapes, int n, int curve_segments);
/* ExtrudeGeometry's options (three.js's defaults from t3_extrude_options_default; bevel_size NAN = bevelThickness -
 * 0.1, three.js's default). extrudePath is not supported yet. */
typedef struct {
  int curve_segments;       /* 12 */
  int steps;                /* 1 */
  float depth;              /* 1 */
  bool bevel_enabled;       /* true */
  float bevel_thickness;    /* 0.2 */
  float bevel_size;         /* NAN: bevel_thickness - 0.1 */
  float bevel_offset;       /* 0 */
  int bevel_segments;       /* 3 */
} t3_extrude_options;
t3_extrude_options t3_extrude_options_default(void);
/* new ExtrudeGeometry(shapes, options): non-indexed, position / uv (WorldUVGenerator) / normal
 * (computeVertexNormals), groups 0 (caps) and 1 (sides) per shape; options NULL = the defaults */
t3_geometry *t3_extrude_geometry_new(const t3_shape *const *shapes, int n, const t3_extrude_options *options);
/* new CapsuleGeometry(radius = 1, height = 1, capSegments = 4, radialSegments = 8, heightSegments = 1) */
t3_geometry *t3_capsule_geometry_new(float radius, float height, int cap_segments, int radial_segments,
                                     int height_segments);

/* ── loaders ───────────────────────────────────────────────────────── */
/* BufferGeometryLoader.parse on the JSON text; NULL if it is not a
 * BufferGeometry document with a position attribute. */
/* BufferGeometry.applyMatrix4 / scale: positions, normals (normal matrix), tangents */
void t3_geometry_apply_matrix4(t3_geometry *g, const t3_mat4 *m);
void t3_geometry_scale(t3_geometry *g, float x, float y, float z);
void t3_geometry_rotate_x(t3_geometry *g, float angle);
void t3_geometry_rotate_y(t3_geometry *g, float angle);
void t3_geometry_rotate_z(t3_geometry *g, float angle);
void t3_geometry_translate(t3_geometry *g, float x, float y, float z);
t3_geometry *t3_buffer_geometry_loader_parse(const char *json, size_t len);

/* GLTFLoader (glTF 2.0, .gltf or .glb). gltf->scene is three.js's gltf.scene
 * (a Group). A mesh with several triangle primitives becomes a group.
 * Repeated mesh nodes share geometry and materials. Each node owns its
 * transform, children and morph weights. gltf->animations holds the clips.
 * The objects use names the t3_gltf
 * owns: keep it alive (retained) while they are in use. read fetches an
 * external file (buffer or image) by its uri, returning malloc'd bytes, or
 * NULL; it may be NULL for a self-contained .glb. */
/* (the bytes returned are freed with t3_free: allocate them with t3_malloc) */
typedef void *(*t3_gltf_read_fn)(void *ctx, const char *uri, size_t *len);
typedef struct t3_gltf {
  uint32_t _kind; int _refs; void (*_destroy)(void *);
  t3_object *scene;
  struct t3_animation_clip **animations;
  int animation_count;
  char **names; int name_count;
  void **_owned; int _owned_count;   /* material names, morph target name lists */
} t3_gltf;
t3_gltf *t3_gltf_parse(const void *data, size_t len, t3_gltf_read_fn read, void *ctx);

/* ── raycasting ──────────────────────────────────────────────────── */
typedef struct { t3_vec3 origin, direction; } t3_ray;

typedef struct {
  float distance;
  t3_vec3 point;            /* world space */
  t3_object *object;
  int face_index;
  uint32_t a, b, c;         /* the face's vertex indices */
  int material_index;       /* face.materialIndex: the group's, else 0 */
} t3_intersection;

typedef struct t3_raycaster {
  uint32_t _kind; int _refs; void (*_destroy)(void *);
  t3_ray ray;
  float near, far;
  t3_intersection *hits; int hit_count, hit_cap;
  void *_batch;             /* internal: flattened candidates (raycaster.c) */
  uint32_t layers;          /* raycaster.layers.mask (1) */
} t3_raycaster;

t3_raycaster *t3_raycaster_new(void);
void t3_raycaster_set(t3_raycaster *rc, t3_vec3 origin, t3_vec3 direction);
void t3_raycaster_set_from_camera(t3_raycaster *rc, float ndc_x, float ndc_y, const t3_camera *camera);
/* Returns the number of hits, nearest first; *out points into the
 * raycaster's own array, valid until its next query. */
int t3_raycaster_intersect_objects(t3_raycaster *rc, t3_object *const *objects, int n, bool recursive,
                                   const t3_intersection **out);
int t3_raycaster_intersect_object(t3_raycaster *rc, t3_object *object, bool recursive, const t3_intersection **out);
/* intersectObjects, handing each object three.c does not raycast itself
 * (anything but a plain Mesh, or raycast_custom) to other(object, ctx) in
 * traversal order, for the embedder to test (its hits are its own to merge). */
int t3_raycaster_intersect_objects_ex(t3_raycaster *rc, t3_object *const *objects, int n, bool recursive,
                                      const t3_intersection **out, void (*other)(t3_object *, void *), void *ctx);

/* ── animation ───────────────────────────────────────────────────── */
typedef enum { T3_TRACK_VECTOR, T3_TRACK_QUATERNION, T3_TRACK_NUMBER } t3_track_type;
typedef enum {
  T3_PROP_POSITION, T3_PROP_QUATERNION, T3_PROP_SCALE, T3_PROP_RENDER_ORDER, T3_PROP_VISIBLE, T3_PROP_MORPH_INFLUENCES
} t3_track_property;
typedef enum { T3_INTERPOLATE_LINEAR, T3_INTERPOLATE_DISCRETE, T3_INTERPOLATE_CUBIC_SPLINE_GLTF } t3_interpolation;

typedef struct t3_keyframe_track {
  t3_track_type type;
  char name[128];         /* "nodeName.property", as three.js */
  float *times, *values;
  int count, value_size;  /* values per key (x3 in, value, out for glTF CUBICSPLINE) */
  t3_interpolation interpolation;
} t3_keyframe_track;

typedef struct t3_animation_clip {
  uint32_t _kind; int _refs; void (*_destroy)(void *);
  char name[64];
  float duration;
  t3_keyframe_track **tracks; int track_count;
} t3_animation_clip;

typedef struct { t3_object *target; t3_track_property property; } t3_track_binding;
const char *t3_property_binding_sanitize(const char *name, char *out, size_t cap);

typedef struct t3_animation_action {
  t3_animation_clip *clip;
  float time, time_scale, weight; /* action.time, .timeScale, .weight */
  int loop_count;
  bool playing, enabled, paused;  /* play()/stop(), .enabled, .paused */
  int *props;                     /* per track: its PropertyMixer in the mixer, -1 = unbound */
  int *cache;
} t3_animation_action;

/* PropertyMixer: one per animated (object, property), shared by every action
 * that animates it; renderer-independent mixer internals */
typedef struct t3_property_mixer t3_property_mixer;

typedef struct t3_animation_mixer {
  uint32_t _kind; int _refs; void (*_destroy)(void *);
  t3_object *root;
  t3_animation_action **actions; int action_count;
  t3_property_mixer *props; int prop_count;
  float time, time_scale;         /* mixer.time, mixer.timeScale */
} t3_animation_mixer;

/* Copies times / values. new VectorKeyframeTrack(name, times, values) etc. */
t3_keyframe_track *t3_keyframe_track_new(t3_track_type type, const char *name, const float *times, int n,
                                         const float *values);
/* any value size (a morphTargetInfluences track has one per target) and
 * interpolation; values hold n * value_size floats (x3 for CUBICSPLINE) */
t3_keyframe_track *t3_keyframe_track_new_ex(t3_track_type type, const char *name, const float *times, int n,
                                            const float *values, int value_size, t3_interpolation interp);
/* Takes the tracks; duration < 0 computes it from the tracks (three.js -1). */
t3_animation_clip *t3_animation_clip_new(const char *name, float duration, t3_keyframe_track **tracks, int n);
t3_animation_mixer *t3_animation_mixer_new(t3_object *root);
t3_animation_action *t3_animation_mixer_clip_action(t3_animation_mixer *m, t3_animation_clip *clip);
void t3_animation_action_play(t3_animation_action *a);
void t3_animation_action_stop(t3_animation_action *a);
/* setEffectiveWeight / setEffectiveTimeScale (fades and warps are not ported) */
void t3_animation_action_set_effective_weight(t3_animation_action *a, float weight);
void t3_animation_action_set_effective_time_scale(t3_animation_action *a, float time_scale);
float t3_animation_action_get_effective_weight(const t3_animation_action *a);
void t3_animation_mixer_update(t3_animation_mixer *m, float dt);

/* ── renderer ────────────────────────────────────────────────────── */
typedef enum { T3_BASIC_SHADOW_MAP = 0, T3_PCF_SHADOW_MAP = 1, T3_PCF_SOFT_SHADOW_MAP = 2 } t3_shadow_map_type;
typedef enum {
  T3_NO_TONE_MAPPING = 0, T3_LINEAR_TONE_MAPPING = 1, T3_REINHARD_TONE_MAPPING = 2, T3_CINEON_TONE_MAPPING = 3,
  T3_ACES_FILMIC_TONE_MAPPING = 4, T3_CUSTOM_TONE_MAPPING = 5,
  T3_AGX_TONE_MAPPING = 6, T3_NEUTRAL_TONE_MAPPING = 7 /* r187 (the generated renderer) */
} t3_tone_mapping;

/* A completed asynchronous timer query, identified by the render it measured. */
typedef struct t3_gpu_sample { unsigned frame; double ms; } t3_gpu_sample;
#define T3_GPU_SAMPLE_CAP 4

typedef struct t3_render_info {
  unsigned frame, calls, triangles, programs, geometries, textures;
  unsigned skipped;   /* draws of the last render that could not be made: a material state the program table lacks, an extension program with no hook */
  /* GPU timing (t3_renderer_set_gpu_timing): the GPU time of the latest
   * render whose timer query has a result (they arrive a frame or more
   * late), that render's frame number, and whether timer queries work here
   * (EXT_disjoint_timer_query; -1 = not asked yet) */
  double gpu_ms;
  unsigned gpu_frame;
  int gpu_timer_supported;
  /* draws of the last render's depth prepass made with a depth program (T3_PREPASS_DEPTH_PROGRAMS) */
  unsigned prepass_depth;
  /* colour draws of the last render made over the prepass's depth with no depth written (t3_renderer_set_prepass_loaded) */
  unsigned prepass_loaded;
  /* WebGPU: instances of InstancedMeshes partly in view that the last render left out, out of view (t3__instance_runs) */
  unsigned instances_culled;
  /* WebGPU: draws of the last render made from the triangles a compute pass kept (t3_renderer_set_triangle_culling) */
  unsigned triangle_cull_draws;
  /* WebGPU: the triangles the last render's culling pass tested */
  unsigned triangle_cull_tested;
  /* 1: the last render drew its background over a depth prepass's depth, depth tested: only where the prepass drew
   * nothing (t3_renderer_set_prepass_loaded; the same picture, the pixels the scene covers left unshaded) */
  unsigned background_tested;
  /* GLES: draws of the last render's depth prepass made with a colour program reduced to its alpha (a mesh with no
   * depth program for it: alpha tested, alpha to coverage, skinned; the lighting left out of what the prepass runs) */
  unsigned prepass_alpha;
  /* of those, the draws whose program discards, tested depth EQUAL (a mesh the prepass drew with the same program:
   * alpha tested, alpha to coverage; the same picture, its cut-out parts no longer shaded) */
  unsigned prepass_equal;
  unsigned meshlets_hiz;    /* meshlets submitted with a matching Hi-Z pyramid */
  unsigned meshlets_tested; /* variable-sized clusters submitted to WebGPU triangle culling */
  /* All valid timer results received during this render, in completion
   * polling order. Read indices [0,gpu_sample_count) before rendering again.
   * Results can arrive out of frame order. gpu_frame remains the newest. */
  unsigned gpu_sample_count;
  t3_gpu_sample gpu_samples[T3_GPU_SAMPLE_CAP];
} t3_render_info;

typedef struct t3_renderer t3_renderer;

/* A renderer on the current OpenGL ES 3.0 / WebGL2 context; for WebGPU call
 * t3_renderer_use_wgpu before the first render. */
t3_renderer *t3_renderer_new(int width, int height);

/* Optional GLES program cache, copied per renderer. load returns a fresh
 * linked GL program (ownership transfers to three.c) or 0 for a miss.
 * prepare runs before glLinkProgram, store after successful source linking.
 * The final GLSL strings and the store program are borrowed for the call.
 * Keys must include both sources and the driver. Pass NULL to disable.
 * Applies to future builds only. The caller owns user. */
typedef struct {
  void *user;
  unsigned (*load)(void *user, const char *vs, const char *fs);
  void (*prepare)(void *user, unsigned program);
  void (*store)(void *user, const char *vs, const char *fs, unsigned program);
} t3_gl_program_cache;
void t3_renderer_set_gl_program_cache(t3_renderer *r, const t3_gl_program_cache *cache);
void t3_renderer_destroy(t3_renderer *r);
void t3_renderer_set_size(t3_renderer *r, int width, int height);
/* renderer.setViewport / setScissor / setScissorTest: in pixels, y measured
 * from the top, as three.js r187 on both backends. */
void t3_renderer_set_viewport(t3_renderer *r, int x, int y, int w, int h);
void t3_renderer_set_scissor(t3_renderer *r, int x, int y, int w, int h);
void t3_renderer_set_scissor_test(t3_renderer *r, bool on);
/* renderer.autoClear (default true) and renderer.clear(color, depth, stencil) */
void t3_renderer_set_auto_clear(t3_renderer *r, bool on);
/* new WebGPURenderer({ antialias: true }): render multisampled (samples, e.g.
 * 4; 0 = off) and resolve into the default framebuffer after each render. A
 * WebGPU device in compatibility mode can do so only for linear output with no
 * tone mapping (it multisamples no RGBA16Float). */
void t3_renderer_set_antialias(t3_renderer *r, int samples);
/* The framebuffer the renderer draws to as "the screen" (default 0): an
 * embedder's own target, such as a 2D engine's canvas FBO. */
void t3_renderer_set_framebuffer(t3_renderer *r, unsigned fbo);
void t3_renderer_clear(t3_renderer *r, bool color, bool depth, bool stencil);
void t3_renderer_set_clear_color(t3_renderer *r, uint32_t hex, float alpha);
void t3_renderer_set_shadow_map(t3_renderer *r, bool enabled, t3_shadow_map_type type);
/* r187 shadowMap.autoUpdate (default true): off, a light's shadow map is
 * drawn once after each t3_renderer_shadow_needs_update (shadowMap.needsUpdate)
 * by the first render that uses it, so several renders of one scene in a
 * frame (a depth prepass, then the scene) draw it once */
void t3_renderer_set_shadow_auto_update(t3_renderer *r, bool auto_update);
void t3_renderer_shadow_needs_update(t3_renderer *r);
/* Renders made while held draw no shadow map that has been drawn before (at its size): they use it as it stands, and
 * a map due to be drawn again (needs_update) is still drawn by the first render after the hold. For extra views of a
 * scene within a frame (a reflection probe's faces) that should not pay for, or change, the frame's shadow maps. */
void t3_renderer_set_shadow_hold(t3_renderer *r, bool hold);
/* Whether the renderer holds its shadow maps now (t3_renderer_set_shadow_hold), so code that holds them for renders of
 * its own can put back what it found. Since T3_SHADOW_HOLD_GET. */
bool t3_renderer_get_shadow_hold(const t3_renderer *r);
#define T3_SHADOW_HOLD_GET 1
/* renderer.outputColorSpace (SRGBColorSpace) */
void t3_renderer_set_output_color_space(t3_renderer *r, t3_color_space cs);
/* renderer.toneMapping and renderer.toneMappingExposure (1), applied in the
 * output pass */
void t3_renderer_set_tone_mapping(t3_renderer *r, t3_tone_mapping tm, float exposure);
/* Draw opaque meshes that share geometry, material and group as one
 * instanced draw (default on). Same pixels, far fewer draw calls. */
void t3_renderer_set_auto_instancing(t3_renderer *r, bool on);
/* Opt-in opaque sorting by cached world bounds instead of object pivots.
 * Useful for merged world-space geometry and instanced scenery. Explicit
 * render_order and transparent/skinned object ordering are preserved. */
void t3_renderer_set_sort_bounds(t3_renderer *r, bool on);
/* Forget cached GL state (three.js renderer.resetState()): call after
 * issuing GL calls of your own between renders. */
void t3_renderer_reset_state(t3_renderer *r);
/* Forget only the context-wide state (bound framebuffer, program, VAO,
 * texture units, enables, viewport, clear colour), keeping what each of the
 * renderer's own programs holds: for an embedder whose GL calls never touch
 * three.c's programs, so their uniforms need not be re-sent. */
void t3_renderer_reset_bindings(t3_renderer *r);
/* What the renderer left GL in, from its own tracking (no glGet): for an
 * embedder that shares the context and puts back only what was changed.
 * -1 = unknown (not set since the last reset). Unpack alignment is always
 * left at 4, colour mask, stencil and polygon offset are never touched. */
typedef struct {
  int fbo;                    /* bound framebuffer */
  bool vp_known; int vp_x, vp_y, vp_w, vp_h;
  int active_unit;            /* glActiveTexture unit */
  int program, vao;           /* 0 = none bound by the renderer */
  int blend; bool blend_func_set;
  int depth_test, depth_write, cull, scissor;
  bool clear_set;             /* glClearColor issued */
  float clear[4];             /* ... with this colour */
} t3_gl_state;
void t3_renderer_gl_state(const t3_renderer *r, t3_gl_state *s);
/* Forget only some of the renderer's GL state (an embedder that knows what
 * its own GL calls changed since the renderer last ran). */
enum {
  T3_FORGET_FBO = 1, T3_FORGET_VIEWPORT = 2, T3_FORGET_PROGRAM = 4, T3_FORGET_VAO = 8,
  T3_FORGET_UNIT = 16,        /* the active texture unit (bindings kept) */
  T3_FORGET_TEXTURES = 32,    /* every unit's binding */
  T3_FORGET_CAPS = 64,        /* cull / depth test / depth mask / blend (and blend function) */
  T3_FORGET_SCISSOR = 128, T3_FORGET_CLEAR_COLOR = 256
};
void t3_renderer_forget(t3_renderer *r, unsigned what);
/* whether the next render clears the whole drawing buffer (autoClear, no
 * scissor, the viewport the whole buffer): an embedder can skip a clear of
 * its own that this one would overwrite */
bool t3_renderer_clears_target(const t3_renderer *r);
/* renderer.setRenderTarget: render (and clear) into rt until set back
 * to NULL (the screen). The renderer does not retain rt. */
/* Exact colour copies between distinct single-sample 2D targets of the same
 * format, level 0. Coordinates from the top left. Regions run in order.
 * Invalid batches return false before copying. No mip regeneration. */
typedef struct t3_copy_rect { int sx, sy, dx, dy, width, height; } t3_copy_rect;
bool t3_renderer_copy_rects(t3_renderer *r, t3_render_target *src, t3_render_target *dst,
                            const t3_copy_rect *rects, int count);
void t3_renderer_set_render_target(t3_renderer *r, t3_render_target *rt);
/* setRenderTarget(rt, activeCubeFace, activeMipmapLevel): which face and mip
 * level of a cube target to draw into; its viewport and scissor become that
 * level's. A cube target with generate_mipmaps builds its chain after a render
 * into face 5 at level 0 (the last face a CubeCamera draws). */
void t3_renderer_set_render_target_ex(t3_renderer *r, t3_render_target *rt, int face, int mip);
t3_render_target *t3_renderer_get_render_target(const t3_renderer *r);
void t3_renderer_render(t3_renderer *r, t3_scene *scene, t3_camera *camera);
/* A new frame begins (an embedder's frame of several renders: shadow maps, probes, the scene, ...). What the renderer
 * checks once a frame is then checked at the frame's first render, not at every render: an InstancedMesh's culling
 * sphere follows a change of its instances (instance_matrix->version, count) from the next frame; a mesh hidden at
 * the frame's first render and shown since is tested the scalar way (its sphere taken then) (r187 computes an InstancedMesh's bounding
 * sphere only when asked: computeBoundingSphere). Without calls to it, every render checks, as before.
 * T3_TEST_INST_PER_PASS=1 (read once) checks at every render even so. */
#define T3_BEGIN_FRAME 1
void t3_renderer_begin_frame(t3_renderer *r);
/* Render the opaque queue only, including alpha-tested cutouts. Transparent
 * and transmissive materials are excluded; shadows and normal scene setup
 * are preserved. Useful for an embedder's prepass; ordinary render calls
 * afterward include transparents again. Does not change material properties. */
void t3_renderer_render_opaque(t3_renderer *r, t3_scene *scene, t3_camera *camera);
/* Render the transparent queue only: the transparent and transmissive draws t3_renderer_render_opaque leaves
 * out (double-sided transmissive back faces first), sorted as a whole render sorts them, over what the target
 * holds. Nothing is cleared (no autoClear, no background colour, an external target's colour and depth are
 * loaded), no background is drawn, and the shadow maps the frame's opaque render drew are used as they stand
 * (as t3_renderer_set_shadow_hold). With nothing transparent in view it draws and binds nothing. Opaque then
 * transparent gives the picture one t3_renderer_render gives, with room for the embedder's own passes over the
 * opaque picture in between (fog applied from the opaque depth before the transparent surfaces blend over it). */
void t3_renderer_render_transparent(t3_renderer *r, t3_scene *scene, t3_camera *camera);
/* t3_renderer_render_transparent exists (an embedder can test for it) */
#define T3_RENDER_TRANSPARENT 1
/* Draw only these objects (meshes, each on its own: not its children) with the camera, as a render would draw
 * them, without walking the scene: an embedder's pass over a few meshes of a large scene (the meshes that moved,
 * into a motion target). Their world matrices are used as they are (the scene's auto update is not run), they are
 * culled against the camera's frustum, sorted and drawn as a render's opaque and transparent lists, into the
 * current target. No light is gathered (meant for unlit materials: a lit one draws as with no lights), the scene's
 * fog and background are not used, no shadow map is drawn (as t3_renderer_set_shadow_hold), and the
 * target is cleared only as a render with autoClear would (turn it off to draw over what is there). An ArrayCamera
 * is not taken (nothing is drawn). */
void t3_renderer_render_objects(t3_renderer *r, t3_scene *scene, t3_camera *camera, t3_object *const *objects, int count);
/* t3_renderer_render_objects exists */
#define T3_RENDER_OBJECTS 1
/* As t3_renderer_render_objects, lit as a render lights them: the scene's lights (visible, on the camera's layers),
 * its environment and its fog, and the shadow maps the last render drew (none is drawn). For a pass that draws a few
 * lit meshes after the rest of the frame (a surface that samples a copy of what was drawn under it, a decal over the
 * scene's colour), with the same light as had they been drawn in the scene's render. */
void t3_renderer_render_objects_lit(t3_renderer *r, t3_scene *scene, t3_camera *camera, t3_object *const *objects, int count);
/* t3_renderer_render_objects_lit exists */
#define T3_RENDER_OBJECTS_LIT 1
/* A depth prepass for an embedder's scene target. Opaque material shaders
 * preserve alpha discard/displacement, but write no colour. Skips sky/output
 * conversion; normal clearing/target rules apply. Restores colour writes on
 * return. GLES: into the bound framebuffer. WebGPU: into the external target
 * (its load ops; the same programs with a colour write mask of none, so the
 * depth is the colour pass's to the bit); the embedder's colour render after
 * it loads that depth. */
void t3_renderer_render_prepass(t3_renderer *r, t3_scene *scene, t3_camera *camera);
/* WebGPU: a depth prepass (t3_renderer_render_prepass, or the layers below) draws each opaque mesh with its depth
 * program (the shadow caster's state of its material) where that program draws the colour program's depth: no alpha
 * test, alpha to coverage, transmission, morph targets or skinning, and the exact caster state in a table. The colour
 * program with no colour written draws the others, as before. A mesh whose colour program cuts holes the caster does
 * not (a game's own graph that discards without alpha test) belongs off the prepass. */
#define T3_PREPASS_DEPTH_PROGRAMS 1
/* A depth prepass inside the colour render (WebGPU and GLES): before its opaque list, the opaque meshes on these layers are drawn
 * depth-only (their depth programs, as above) from the render's own sorted list, in its own pass; the colour draws
 * after them then shade each of their pixels once. No second walk, sort or pass of the scene, which a separate
 * t3_renderer_render_prepass costs on the CPU. 0 (the default): none. GLES draws it in the render's target before
 * its opaque list (not for an ArrayCamera's views, which draw as before) since T3_PREPASS_LAYERS_GL. */
void t3_renderer_set_prepass_layers(t3_renderer *r, uint32_t layers);
uint32_t t3_renderer_get_prepass_layers(const t3_renderer *r);
/* The prepass inside the colour render also takes the plain opaque meshes (no alpha test or alpha to coverage, no
 * InstancedMesh, whose bounds hold instances spread over the scene) of at most max_triangles triangles whose world
 * bounding sphere holds the camera: a sky box, a sea or
 * ground plane, a room around the view. The painter sort orders by a sphere's centre, which for such a mesh says
 * nothing of where its pixels are, so it is often drawn before the meshes in front of it and shades every pixel they
 * cover; with its depth laid first those pixels fail the depth test before they are shaded. The colour draws keep their
 * order, so the picture is the same (equal depths resolve as before). 0 (the default): none. */
void t3_renderer_set_prepass_enclosing(t3_renderer *r, int max_triangles);
#define T3_PREPASS_ENCLOSING 1
#define T3_PREPASS_LAYERS 1
#define T3_PREPASS_LAYERS_GL 1
/* The colour render after a depth prepass draws each opaque mesh the prepass drew (the same object, material and group)
 * with no depth written: the depth there is already the prepass's to the bit, so the picture and the depth are the same.
 * A draw that writes no depth may have its depth tested before its fragment program runs although that program
 * discards (an alpha-tested leaf card): the pixels behind the nearest surface are not shaded. Inside the colour render
 * (t3_renderer_set_prepass_layers) this is always so. For a prepass of its own (t3_renderer_render_prepass), the
 * embedder says which colour renders draw over that prepass's depth: on between the prepass and the render that loads
 * its depth, off after it (another render in between, into another target, must not set it). The prepass's list is
 * kept until the next prepass. T3_TEST_PREPASS_DEPTH_WRITE=1: the colour draws write depth as before (the control). */
void t3_renderer_set_prepass_loaded(t3_renderer *r, bool on);
#define T3_PREPASS_LOADED 1
/* Of those draws, one whose program discards (an alpha test, alpha to coverage, an extension's cut) and whose prepass
 * draw ran that same program (no depth program has its discards) is tested depth EQUAL instead of LessEqual: the depth
 * there is the mesh's exactly where its discards kept a fragment, so the same fragments are drawn, and the cut-out parts
 * of a card fail the depth test before the fragment program runs (LessEqual passed them, to be shaded and discarded).
 * Only over a material tested LessEqual (the default). t3_render_info.prepass_equal counts them.
 * T3_TEST_PREPASS_EQUAL=0: drawn as before; =3 (a timing experiment) also without the discards, which changes pixels
 * where a discarded fragment has the depth another one wrote; =2 the discards and alpha to coverage dropped under
 * LessEqual (a control). */
#define T3_PREPASS_EQUAL 1
/* WebGPU: a plain mesh drawn with min_triangles or more (its draw range or group) has its triangles that cannot draw
 * a sample left out before rasterisation: a compute pass before the render's pass tests each triangle against the
 * view (outside a clip plane, facing away under the material's side, covering no sample of the pass's pattern) with
 * a margin for rounding, and writes the others' indices in their order; the draw reads that list indirectly. The
 * same picture to the bit (a triangle near any test's edge is drawn). A Vulkan driver that culls no triangles in its
 * vertex stage (RADV on RDNA3) otherwise sets up every triangle. Opaque draws of a single camera's render whose
 * vertex program places the vertex as r187's standard transform does (no displacement, skinning or morphing);
 * an ArrayCamera's views draw as before. 0: off. The default: T3_TRIANGLE_CULL_DEFAULT (2,048) triangles a draw,
 * and only in a render whose draws of that size hold T3_TRIANGLE_CULL_RENDER_DEFAULT (524,288) triangles in all (the
 * pass is a cost of its own that fewer do not repay; T3_TRIANGLE_CULL_RENDER sets it); a threshold set here or by
 * the environment's T3_TRIANGLE_CULL (which wins: 0 turns it off for a test's reference) culls every render.
 * -1 sets the default back. GLES: no effect. */
void t3_renderer_set_triangle_culling(t3_renderer *r, int min_triangles);
/* Opt into variable meshlets for eligible full-range draws. Default false. */
void t3_renderer_set_meshlet_culling(t3_renderer *r, bool enabled);
/* WebGPU only. Test full-range meshlets against the matching camera's occlusion
 * pyramid. Off by default. Use only with conservative depth for static occluders. */
void t3_renderer_set_meshlet_occlusion(t3_renderer *r, bool enabled);
#define T3_HAS_MESHLET_OCCLUSION 1
#define T3_TRIANGLE_CULL 1
/* renderer.compile( scene, camera ): builds the programs the scene's
 * materials need, without drawing */
void t3_renderer_compile(t3_renderer *r, t3_scene *scene, t3_camera *camera);
/* renderer.initTexture( texture ): uploads the texture's pixels now (a new
 * version's), mip chain included, rather than at the first draw that samples
 * it, and runs its on_update. GLES: on texture unit 0, with the renderer's GL
 * context current. Nothing for a texture without pixels. */
void t3_renderer_init_texture(t3_renderer *r, t3_texture *t);
/* getters for what the setters above set (renderer.getClearColor,
 * .autoClear, .toneMapping, .toneMappingExposure, .outputColorSpace) */
t3_color t3_renderer_get_clear_color(const t3_renderer *r, float *alpha);
bool t3_renderer_get_auto_clear(const t3_renderer *r);
/* the viewport, scissor (returns the scissor test), drawing-buffer size,
 * shadow map (returns enabled) and antialias samples as set */
void t3_renderer_get_viewport(const t3_renderer *r, int *x, int *y, int *w, int *h);
bool t3_renderer_get_scissor(const t3_renderer *r, int *x, int *y, int *w, int *h);
void t3_renderer_get_size(const t3_renderer *r, int *w, int *h);
bool t3_renderer_get_shadow_map(const t3_renderer *r, t3_shadow_map_type *type);
int t3_renderer_get_antialias(const t3_renderer *r);
t3_tone_mapping t3_renderer_get_tone_mapping(const t3_renderer *r, float *exposure);
t3_color_space t3_renderer_get_output_color_space(const t3_renderer *r);

/* ── for embedders: depth passes, GL names (three.c, not three.js) ── */

/* Draw the scene's shadow casters (visible meshes with cast_shadow) depth
 * only into the bound framebuffer and viewport, seen from camera, with the
 * shadow pass's caster programs (skinned, morphed and instanced variants),
 * material.shadowSide (else the opposite of side), frustum culled against
 * camera. No clear, no framebuffer change; point an FBO with only a depth
 * attachment at it for a depth map. Updates world matrices
 * (scene.autoUpdate) first. For an embedder's own shadow maps (cascades,
 * atlases): needs t3_renderer_reset_bindings after the embedder's own GL,
 * like any render. GLES only. */
void t3_renderer_render_depth(t3_renderer *r, t3_scene *scene, t3_camera *camera);
/* The GL texture object behind a texture (a render target's colour or depth
 * texture after its first render, an uploaded texture after its first use),
 * 0 when there is none yet. For copying or sampling it outside three.c. */
unsigned t3_texture_gl_name(const t3_texture *t);

/* ── colour management, programs, WebGPU ──────────────────────────── */
/* ColorManagement.enabled (true): colours made from hex are sRGB, stored
 * linear */
void t3_set_color_management(bool on);
bool t3_get_color_management(void);
float t3_srgb_to_linear(float c);
float t3_linear_to_srgb(float c);
/* GLES: with nothing blended, no tone mapping and an sRGB output the
 * renderer encodes in each program and draws straight to the screen
 * (r187 draws into an RGBA16F target and encodes in an output pass; same
 * formula, ~0.07 ms of GPU time saved at 720p). The two differ only where
 * the driver's rounding of a different program changes a sparkle (specular
 * aliasing at grazing angles). exact: always r187's target and pass. */
void t3_renderer_set_exact_output(t3_renderer *r, bool on);
/* WebGPU: blend as WebGLRenderer does. Each program tone maps (where material.toneMapped) and encodes its own colour, and
 * draws into the output texture: translucent surfaces and multisampled edges mix the sRGB values, as on a WebGL canvas,
 * and the clear colour is not tone mapped. What transmissive materials let through is drawn first, as linear light, as
 * WebGLRenderer.renderTransmissionPass does. r187's node renderer (false, the default) mixes linear light in an RGBA16F
 * target and converts it in a last pass. A render into a target, in fog, by an ArrayCamera or in two halves
 * (t3_renderer_render_opaque) is drawn r187's way whatever this says. */
void t3_renderer_set_encoded_blending(t3_renderer *r, bool on);
/* A project's own table of r187 programs (tools/gen-project-table.mjs writes
 * <name>_gl.c and <name>_wgpu.c, each defining `const struct t3_gen_table
 * <name>_gl` / `_wgpu`): searched before three.c's own for every renderer.
 * Either may be NULL. Call before the first render. With a project table,
 * three.c can be built with only its core table (T3_TABLE=core) */
struct t3_gen_table;
void t3_register_program_table(const struct t3_gen_table *gl_table, const struct t3_gen_table *wgpu_table);
/* The renderer draws with the programs three.js r187's node renderer
 * generates (src/gen). A draw whose material state the table lacks is
 * skipped; this names those states, one per line, in the generator's syntax:
 * add them to tools/gen-states.txt and regenerate. */
const char *t3_renderer_generated_missing(const t3_renderer *r);

/* ── extension programs ───────────────────────────────────────────────
 * A generator extension (tools/extensions/<name>.mjs, or a project's own
 * module through --extend) adds r187 TSL to a material before its program is
 * captured: uniform() and texture() nodes, colorNode and the rest, as a
 * three.js application writes them. The state carries x<name>
 * ("standard+map+xtint"), and the captured program lands in a table like any
 * other (three.c's own carries xtint; a project's come from
 * tools/gen-project-table.mjs --extend and t3_register_program_table).
 *
 * The values the extension declared as "ext.<name>" are filled at run time,
 * on GLES and WebGPU alike, by a hook the application registers for the
 * extension's name. The hook runs for each draw of a program with that
 * extension, as r187's onObjectUpdate does (and may run more than once for one
 * draw, so it should only set values): it sets each uniform and texture by
 * its name. A uniform the extension put in a group of its own
 * (sharedUniformGroup) is uploaded only when its bytes change; one in r187's
 * default object group travels with the draw. A draw whose extension has no
 * hook, or whose hook left one of its textures unset, is skipped and noted
 * in the renderer's error. Meshes with an extension are not auto-instanced
 * (t3_renderer_set_auto_instancing) unless t3_renderer_set_extension_batching
 * says the hook reads nothing of the object. As in r187,
 * a shadow caster draws with the material's extension too (state
 * depth+x<name>), and the same hook fills it. */
/* the extension a material's program carries: name as in the state's x<name>
 * ([a-z0-9_], up to 63 characters), or NULL for none; false for a bad name.
 * Names are kept for the life of the process (up to 4096 of them). */
bool t3_material_set_extension(t3_material *m, const char *name);
const char *t3_material_get_extension(const t3_material *m);
typedef struct t3_extension_ctx t3_extension_ctx;
typedef void (*t3_extension_fill)(t3_extension_ctx *ctx, void *user);
/* the renderer's hook for an extension; fill NULL removes it */
void t3_renderer_set_extension(t3_renderer *r, const char *name, t3_extension_fill fill, void *user);
/* on: the extension's hook reads nothing of the object it fills for (no
 * t3_extension_object; per-frame values, and values auto-instancing keeps
 * equal across a batch: render order, receive_shadow), so meshes whose
 * material carries it are auto-instanced as any other (the hook runs once a
 * batch, with its first mesh). Off by default. three.c's own (three.js
 * renders each mesh on its own). */
void t3_renderer_set_extension_batching(t3_renderer *r, const char *name, bool on);
/* the extension's render hook (r187's onRenderUpdate, beside the draw hook's onObjectUpdate): called once a render (a
 * t3_renderer_render, a depth render, each view of t3_renderer_render_depth_views, a shadow map's pass) for each
 * program with the extension, before the draw hook of the program's first draw in it, for the values that are the same
 * for every draw of the render (a light's matrices, a time). What it sets holds for every draw of the render that the
 * draw hook does not set again, and a texture it sets stays set for them (with a render hook the draw hook's textures
 * are not cleared between draws). t3_extension_object and t3_extension_material are NULL in it, t3_extension_camera
 * the render's. The draw hook (t3_renderer_set_extension) is still needed for the program to draw. fill NULL removes it. */
void t3_renderer_set_extension_render(t3_renderer *r, const char *name, t3_extension_fill fill, void *user);
#define T3_EXTENSION_RENDER 1 /* t3_renderer_set_extension_render (0.187.32) */
/* what the draw being filled draws */
const t3_object *t3_extension_object(const t3_extension_ctx *c);
const t3_material *t3_extension_material(const t3_extension_ctx *c);
/* the camera the draw is drawn from: the render's camera, a view of an ArrayCamera, a shadow pass's light camera,
 * a cube face's camera in a PMREM scene capture (r187: a node reads the camera of the render it is built for, as
 * LightsNode lights in the render camera's view). Values a hook derives from a camera follow it. */
const t3_camera *t3_extension_camera(const t3_extension_ctx *c);
#define T3_EXTENSION_CAMERA 1
/* the program being filled, its renderer and that renderer's render: a draw hook whose values for a program depend only
 * on inputs it can compare may keep, per (renderer, render stamp, program), what it set for that program's last draw
 * and skip setting the same again (the program keeps what was set: uniforms until set again, and with a render hook
 * the textures until the render ends). The program pointer is the program's while it lives; the stamp changes with
 * every render of the renderer (a render, a depth render, each shadow map). */
const void *t3_extension_program(const t3_extension_ctx *c);
const t3_renderer *t3_extension_renderer(const t3_extension_ctx *c);
uint32_t t3_extension_render_stamp(const t3_extension_ctx *c);
#define T3_EXTENSION_PROGRAM 1
/* uniform "ext.<name>" from n floats: 1 to 4 for a float or vector, 9 for a
 * mat3 (column-major), 16 for a mat4. false when the program has no such
 * uniform (also when the driver optimised it out) or n does not fit it */
bool t3_extension_set_uniform(t3_extension_ctx *c, const char *name, const float *v, int n);
/* texture "ext.<name>", sampled as the extension's texture() node samples it
 * (a DepthTexture the extension samples with compare, r187's
 * texture(depth).compare(ref), gets a LessEqual comparison sampler on WebGPU,
 * linear unless the texture is nearest filtered; on GLES the GL texture's own
 * compare mode applies); false when the program has no such texture */
bool t3_extension_set_texture(t3_extension_ctx *c, const char *name, t3_texture *t);
/* The same by a slot resolved once: t3_extension_slot(name) gives a number for the name (above 0, the same for every
 * call with that name, for every renderer and program; 0 when name is NULL, empty or longer than 63 characters), and
 * the _slot calls set what the name would, with no name lookup on the draw (a program finds its entries for a slot
 * the first time it is asked, and keeps them). A hook that sets dozens of values a draw resolves its names at setup.
 * Their answers, and the miss hook's calls, are the name calls'. */
int t3_extension_slot(const char *name);
bool t3_extension_set_uniform_slot(t3_extension_ctx *c, int slot, const float *v, int n);
bool t3_extension_set_texture_slot(t3_extension_ctx *c, int slot, t3_texture *t);
#define T3_EXTENSION_SLOTS 1
/* Called when a hook sets a uniform or texture the draw's program does not have (t3_extension_set_uniform or
 * t3_extension_set_texture about to return false for want of the name): state is the program's state, name the
 * uniform's or texture's name, texture which of the two. A program table generated before an extension gained a
 * value lacks it, and the value is otherwise dropped without a word. Called on every such call; NULL removes it. */
typedef void (*t3_extension_miss_hook)(void *user, const char *state, const char *name, bool texture);
void t3_renderer_set_extension_miss_hook(t3_renderer *r, t3_extension_miss_hook fn, void *user);
#define T3_EXTENSION_MISS_HOOK 1
/* A material hook: called for each draw a render collects (an object and one of its materials) before anything of the
 * material is read for it: before its visibility, its program and pipeline state, its list, sort and batching, and
 * the WebGPU render object it draws with. It may change the material (its extension with t3_material_set_extension,
 * any field), as onBeforeRender may in three.js; the draw is made with the material as the hook leaves it. pass says
 * which pass collects the draw: the colour lists (T3_MATERIAL_PASS_COLOR; a depth prepass of them,
 * T3_MATERIAL_PASS_PREPASS, draws with the colour programs), a light's shadow map (T3_MATERIAL_PASS_SHADOW), or a depth
 * render (t3_renderer_render_depth / _to: T3_MATERIAL_PASS_DEPTH). A render collects its colour lists before it draws
 * its shadow maps: when the shadow passes called the hook, it is called again for each colour draw (with the draw's
 * object; a batch of meshes names its first) before the colour pass, so each pass draws with what the hook gave for
 * it. A material shared by several objects is one material: within a pass the hook's last call for it holds. GLES and
 * WebGPU. NULL removes it. */
typedef enum { T3_MATERIAL_PASS_COLOR = 0, T3_MATERIAL_PASS_PREPASS = 1, T3_MATERIAL_PASS_SHADOW = 2, T3_MATERIAL_PASS_DEPTH = 3 } t3_material_pass;
typedef void (*t3_material_hook)(t3_material *m, t3_object *o, t3_material_pass pass, void *user);
void t3_renderer_set_material_hook(t3_renderer *r, t3_material_hook fn, void *user);
#define T3_MATERIAL_HOOK 1
/* Render with WebGPU instead of GLES (three.c built with T3_WGPU): device and
 * queue are a WGPUDevice and its WGPUQueue (core webgpu.h), out_format the
 * WGPUTextureFormat of the output texture. */
void t3_renderer_use_wgpu(t3_renderer *r, void *device, void *queue, int out_format);
/* the last render's output texture as RGBA8 rows (top row first), blocking */
bool t3_renderer_wgpu_read(t3_renderer *r, uint8_t *rgba);
/* WebGPU submits: by default each render (and clear) submits its own command
 * buffer, as r187 does. Deferred: renders record into one open command
 * buffer and t3_renderer_wgpu_submit sends it (one queue submit per frame;
 * Dawn's submit costs ~25 us). An embedder's encoder (WGPUCommandEncoder):
 * renders record into it and never submit; the embedder submits it and then
 * calls t3_renderer_wgpu_submit, which only closes three.c's frame. */
void t3_renderer_wgpu_defer(t3_renderer *r, bool on);
void t3_renderer_wgpu_submit(t3_renderer *r);
void t3_renderer_wgpu_set_encoder(t3_renderer *r, void *encoder);
/* draw the final image into the embedder's view (a WGPUTextureView of the
 * renderer's size, WGPUTextureFormat format: a swapchain texture) instead of
 * three.c's own output texture; NULL = back to that texture */
void t3_renderer_wgpu_set_output(t3_renderer *r, void *view, int format);

/* ── backend-neutral embedder hooks ── */

/* The clip-space z convention of the depth the renderer writes, stable per
 * backend: [-1, 1] on GLES, [0, 1] on WebGPU. The projection matrix the
 * renderer used for its last render (16 floats, column-major) is readable so
 * an embedder reconstructing linear depth / world positions from that depth
 * uses exactly it. */
typedef enum { T3_CLIP_Z_NEG1_1 = 0, T3_CLIP_Z_0_1 = 1 } t3_clip_z;
t3_clip_z t3_renderer_clip_z(const t3_renderer *r);
const float *t3_renderer_last_projection(const t3_renderer *r);

/* An embedder's own target: the whole attachment set plus the rect to draw
 * in. GLES: color is the framebuffer object (its attachments carry the
 * formats; color_resolve, depth and the formats are ignored). WebGPU: color
 * is a WGPUTextureView (0 for a depth-only target), color_resolve the
 * resolve view when samples > 1, depth a WGPUTextureView, the formats
 * WGPUTextureFormat values. load_color / load_depth keep what an earlier
 * pass drew (LOAD) instead of clearing to the clear values. x, y, w, h is
 * the viewport and the scissor inside the attachments (an atlas tile, or
 * the whole target). */
typedef struct t3_external_target {
  uintptr_t color, color_resolve, depth;
  int color_format, depth_format;
  int samples;
  bool load_color, load_depth;
  float clear_rgba[4]; float clear_depth; int clear_stencil;
  int x, y, w, h;
  /* WebGPU: the attachments hold rows bottom-up, as GL (an embedder whose
   * passes are GL ports): the renderer negates clip y and swaps the front
   * face for every draw into them, and x, y, w, h count y from the bottom
   * row, as on GLES. GLES: ignored. */
  bool flip_y;
  /* WebGPU: the viewport's depth range; both 0 = 0..1. An embedder squeezes a pass into the near end
   * (0, 0.02, say) to draw something over a depth buffer it keeps (a first person weapon). GLES: ignored
   * (glDepthRangef does it). */
  float depth_min, depth_max;
  /* WebGPU, samples > 1: the colour stays multisampled when the render's pass ends (no resolve into
   * color_resolve), for an embedder whose next pass draws more into the same multisampled colour and
   * resolves at its end: one resolve where each pass would make its own. A transmission copy inside the
   * render still resolves first (it reads color_resolve). GLES: ignored (the embedder blits). */
  bool keep_multisampled;
  /* MRT (r187's mrt(): a program generated with an extension's MRT outputs writes locations 1.. besides the colour,
   * t3_gen_program.outputs): mrt_count extra colour attachments, WebGPU views mrt[k] in mrt_format[k] (multisampled
   * with samples, resolving into mrt_resolve[k] at the pass's end, keep_multisampled or not), cleared to 0 unless
   * load_color. A draw writes attachment k + 1 only when its program has that output and it does not blend (blended
   * draws too with mrt_blended): every other draw leaves it as it is (a WebGPU write mask of none). GLES: ignored
   * (see t3_renderer_set_mrt). */
  int mrt_count;
  uintptr_t mrt[3], mrt_resolve[3];
  int mrt_format[3];
  bool mrt_blended;
  /* t3_renderer_render_depth_to: the casters are culled by this projection (16 floats, column-major) with the
   * camera's view instead of the camera's own projection: a smaller box inside the camera's, the part of the map
   * the caller reads. The map is drawn through the camera's projection as always, so what is drawn is unchanged;
   * a caster wholly outside the box is not drawn. NULL: the camera's projection. Other renders: ignored. */
  const float *cull_projection;
  /* WebGPU, samples > 1, not keep_multisampled: the multisampled colour (and MRT) samples are not stored when the
   * render's pass ends, only resolved (r187 RenderTarget storeMultisampledColorBuffer = false): the embedder reads the
   * resolve views only and loads none of the multisampled ones later. A render that copies its colour mid-pass (a
   * transmissive material) stores them all the same (its pass goes on loading them). GLES: ignored. */
  bool discard_multisampled;
  /* t3_renderer_render_depth_to / _views: the render is a shadow map, so a mesh with a shadow_geometry
   * (t3_mesh_set_shadow_geometry) draws that geometry. Other renders: ignored. */
  bool shadow_map;
} t3_external_target;
/* t3_external_target has the MRT attachments and t3_renderer_set_mrt exists (an embedder can test for it) */
#define T3_EXTERNAL_TARGET_MRT 1
/* t3_external_target has keep_multisampled (an embedder can test for it) */
#define T3_EXTERNAL_TARGET_KEEP_MULTISAMPLED 1
/* t3_external_target has cull_projection (an embedder can test for it) */
#define T3_EXTERNAL_TARGET_CULL_PROJECTION 1
/* t3_external_target has discard_multisampled (an embedder can test for it) */
#define T3_EXTERNAL_TARGET_DISCARD_MULTISAMPLED 1
/* t3_renderer_render_prepass draws on WebGPU too (an embedder can test for it) */
#define T3_WGPU_DEPTH_PREPASS 1
/* Occlusion culling from an earlier frame's depth (an embedder's hierarchical depth, read back from the GPU).
 * While set, a render through `camera` (t3_renderer_render and the renders that build the same lists: prepass,
 * opaque) leaves out every object whose bounding sphere lies wholly behind what that depth held where the sphere
 * falls on its screen: the sphere, grown by `grow` metres, projected with `view_proj` (the frame the depth is of)
 * to a rectangle of the depth's texels, and its nearest depth farther than the farthest depth in that rectangle by
 * more than `margin` (a share of that depth). Depths are along that camera's axis (view z, a perspective clip w).
 * A sphere reaching behind the eye, not wholly inside the depth's view, or over more than a quarter of it is kept.
 * A plain mesh (T3_MESH) of a sphere of 20 m or more that its sphere keeps is tested again the same way by its world
 * box (its geometry's box through its world matrix, grown by `grow` and 2% of the radius): a large low mesh's sphere
 * reaches up into texels with nothing drawn.
 * Only objects culled by their sphere are tested (frustum_culled, the flattened scene's spheres); shadow and depth passes (t3_renderer_render_depth_to) ignore it.
 *   depth  w x h floats, rows top-down: per texel the FARTHEST view depth (metres along the camera's axis) drawn
 *          there, >= 1e30 where nothing was drawn
 *   eye    that frame's camera position (informative; the test reads view_proj)
 * NULL: off. The renderer keeps the pointer: the data must live until it is set again. */
typedef struct t3_occlusion {
  const t3_camera *camera;
  const float *depth;
  int w, h;
  t3_mat4 view_proj;
  t3_vec3 eye;
  float grow, margin;
  int dilate;   /* texels the rectangle is widened by on each side, at least */
  /* the eye's travel since that frame (metres) times the depth grid's focal length (texels per unit of the view's
   * tangent): an occluder at depth z in the rectangle shifts by up to sweep / z texels across what is behind it, so the
   * rectangle is widened by that for the nearest depth it holds */
  float sweep;
} t3_occlusion;
void t3_renderer_set_occlusion(t3_renderer *r, const t3_occlusion *o);
/* objects the last render left out by occlusion (t3_renderer_set_occlusion), and the ones it tested */
void t3_renderer_occlusion_stats(const t3_renderer *r, unsigned *tested, unsigned *occluded);
/* t3_renderer_set_occlusion exists (an embedder can test for it) */
#define T3_OCCLUSION 1
/* The tests a render through cam makes of the scene (its frustum, and the occlusion depth set above for that camera),
 * made ahead on another thread while this one goes on (drawing the shadow maps, say). t3_renderer_cull_ahead (on the
 * thread that renders) brings the flattened scene up to date and takes the camera's frustum and the occlusion depth;
 * when it returns true the embedder runs t3_renderer_cull_ahead_run(r) once, on any thread, and wait(user) must return
 * only once that run has returned. The renderer calls wait before anything that reads what the run writes or changes
 * what it reads: the next render that builds lists (through any camera), a refresh of the flattened scene (something
 * moved), a change of the scene graph, t3_renderer_set_occlusion, an attribute freed. A render through cam then reads
 * the run's answers in place of making those tests: the same arithmetic on the same values, so the same lists, the
 * same instances drawn, the same counts in t3_renderer_occlusion_stats. Plain meshes' spheres are tested ahead, and
 * the occlusion tests of the blocks of instances an InstancedMesh draws in runs; an InstancedMesh's own sphere is left
 * to the render. Answers of an object that moved since are dropped; all of them when the camera's frustum, the
 * occlusion depth, the scene graph or any bounds changed. false: nothing to run (wait is never called). Not with an
 * ArrayCamera. */
typedef void (*t3_cull_wait_fn)(void *user);
/* the embedder's parallel for (optional): part(begin, end, ctx) over [0, count) in parts of at least min items, on any
 * threads, returning once every part ran. NULL: the run tests everything on its own thread */
typedef void (*t3_cull_part_fn)(int begin, int end, void *ctx);
typedef void (*t3_cull_for_fn)(int count, int min, t3_cull_part_fn part, void *ctx, void *user);
bool t3_renderer_cull_ahead(t3_renderer *r, t3_scene *scene, t3_camera *cam, t3_cull_wait_fn wait, t3_cull_for_fn pfor, void *user);
void t3_renderer_cull_ahead_run(t3_renderer *r);
/* waits (wait) for a run still out, if any: before the embedder changes what it reads behind the renderer's back (the
 * occlusion depth's values in place) */
void t3_renderer_cull_ahead_finish(t3_renderer *r);
/* the last run's counts: [0] spheres answered, [1] answers a render read, [2] instance blocks answered, [3] block
 * answers read, [4] runs dropped (since the start), [5] 1 when it ran to its end (a render that comes first stops it:
 * the rest is tested by the render), [6] its microseconds, [7] runs stopped early (since the start; a run that did not
 * stop within 50 us of the render's asking, its thread off the CPU, is left to end on its own and none of its answers
 * read: counted here too) */
void t3_renderer_cull_ahead_stats(const t3_renderer *r, unsigned out[8]);
#define T3_CULL_AHEAD 1
/* Render into t until set back with NULL (the renderer's own screen target,
 * framebuffer 0 on GLES). On GLES this is t3_renderer_set_framebuffer plus the
 * viewport, scissor and the clear the descriptor asks for (autoClear of only
 * what is not loaded, to its clear values); the two calls set the same
 * state, the last one wins. On WebGPU the renders draw straight into the
 * views with no output pass, so the output colour space should be linear
 * and tone mapping off (the embedder converts in its own pass); the
 * renderer's shadow maps and other internal targets are its own. */
void t3_renderer_set_external_target(t3_renderer *r, const t3_external_target *t);
/* GLES: the framebuffer the renders draw into (t3_renderer_set_framebuffer) has count extra colour attachments
 * (COLOR_ATTACHMENT1..), the MRT outputs of t3_external_target: each draw's glDrawBuffers lists the ones its program
 * writes (opaque draws only, unless blended), GL_NONE for the rest, and the renders end with COLOR_ATTACHMENT0
 * alone. 0 (the default) leaves the draw buffers alone. WebGPU: ignored (t3_external_target's mrt fields). */
void t3_renderer_set_mrt(t3_renderer *r, int count, bool blended);
/* MRT attachments can be drawn here: GLES 3, or a core WebGPU device. A WebGPU device in compatibility mode cannot
 * (its colour targets must share one write mask, and draws without the MRT outputs mask them): there the MRT fields
 * of t3_external_target are ignored and the colour alone is drawn. The MRT outputs reach an embedder's attachments
 * only when the renders draw straight into its target (a linear output colour space and no tone mapping), not
 * through the renderer's own output pass. */
/* whether the renderer's device samples a texture format (the block-compressed ones: WebGPU texture-compression-bc,
 * GLES the format's extension; true for every other format) */
bool t3_renderer_texture_format_supported(const t3_renderer *r, t3_texture_format format);
bool t3_renderer_mrt_supported(const t3_renderer *r);
/* WebGPU: record every pass of the next renders on the embedder's
 * WGPUCommandEncoder and never submit (0 = the renderer owns encoding and
 * submit). GLES: accepted and ignored. */
void t3_renderer_set_external_encoder(t3_renderer *r, uintptr_t wgpu_command_encoder);
/* WebGPU: fn(user, encoder, false) right after the renderer opens a
 * WGPUCommandEncoder of its own (not an embedder's) and fn(user, encoder,
 * true) right before it finishes it, so an embedder can write timestamps
 * into the renderer's own command buffers (a PMREM capture, mip chains)
 * and time their GPU work without the gaps between submits. NULL removes
 * it. GLES: accepted and ignored. */
typedef void (*t3_encoder_hook)(void *user, uintptr_t wgpu_command_encoder, bool end);
void t3_renderer_set_encoder_hook(t3_renderer *r, t3_encoder_hook fn, void *user);
/* t3_renderer_set_encoder_hook exists (an embedder can test for it) */
#define T3_ENCODER_HOOK 1
/* fn(user, state, object, material) once for each program state the tables
 * lack (t3_renderer_generated_missing), when a draw first asks for it: the
 * object and material of that draw (either may be NULL: a state the renderer
 * asks for on its own behalf), valid only during the call, so an embedder can
 * say which of its objects is not drawn. The draw is skipped as before. NULL
 * removes it. */
typedef void (*t3_missing_hook)(void *user, const char *state, const t3_object *object, const t3_material *material);
void t3_renderer_set_missing_hook(t3_renderer *r, t3_missing_hook fn, void *user);
#define T3_MISSING_HOOK 1
/* Where the programs no table has come from, in a T3_BUILDER build. Without a
 * source each is built where it is first drawn, a tenth to a third of a second
 * of that frame. With one, the renderer asks it first, for every draw of such a
 * state until it has the program, and it answers:
 *   T3_PROGRAM_BUILD    build it here and now, as without a source;
 *   T3_PROGRAM_GIVEN    *model is its model (t3_program_builder_model), kept
 *                       from an earlier run or made on another thread. three.c
 *                       has read it when the next call of any kind comes. One
 *                       of another state, or that isn't a model, is built;
 *   T3_PROGRAM_PENDING  not yet. What needs it is left out of this draw, and
 *                       isn't counted in info.skipped or listed as missing.
 * NULL removes it. */
typedef enum { T3_PROGRAM_BUILD, T3_PROGRAM_GIVEN, T3_PROGRAM_PENDING } t3_program_answer;
typedef t3_program_answer (*t3_program_source_fn)(void *user, const char *state, bool wgpu, const char **model);
void t3_renderer_set_program_source(t3_renderer *r, t3_program_source_fn source, void *user);
/* On WebGPU, whether a mesh's pipeline is made with
 * wgpuDeviceCreateRenderPipelineAsync, as three.js's compileAsync makes them: a
 * driver that has not seen a shader takes 40 to 100 ms to compile it, on the
 * frame otherwise. What needs a pipeline not made yet is left out, as for a
 * pending program. Off by default. */
void t3_renderer_set_async_pipelines(t3_renderer *r, bool on);
/* How many draws were left out for a pending program or pipeline since this
 * was last asked: more than 0, and the picture drawn since isn't whole. */
int t3_renderer_take_pending(t3_renderer *r);
/* The builder itself, for a source to run: a program's model as text (JSON),
 * from three.js r187. A builder is one thread's at a time and shares nothing,
 * so several threads may each have one. It keeps three.js parsed: the first
 * model costs the most. The thread needs a little over 1 MB of stack. The model
 * is NULL with err set when it can't be built, else t3_program_model_free's. */
typedef struct t3_program_builder t3_program_builder;
t3_program_builder *t3_program_builder_new(void);
void t3_program_builder_free(t3_program_builder *b);
char *t3_program_builder_model(t3_program_builder *b, const char *state, bool wgpu, char *err, size_t errcap);
void t3_program_model_free(char *model);
/* A number for the models this build makes: another three.js, capture or
 * extension, another number. A model kept is good only with the same one. */
uint64_t t3_program_builder_version(void);
#define T3_PROGRAM_SOURCE 1
/* Covering a state no table has. With on, a draw whose program state is in
 * none of the tables (after the light vectors that cover it, and the runtime
 * builder in a T3_BUILDER build) draws with the nearest program of the same
 * material kind that covers it instead of being skipped:
 *   - exact, the same pixels: more lights of each kind, and fog the draw has
 *     none of (filled with values that make its factor exactly 0);
 *   - approximate: fog, received shadows (with reversed depth) and the scene's
 *     environment map that the program lacks are drawn without; and an
 *     extension other than the material's when ext(user, want, have, caster)
 *     returns 0 (the same pixels) or more (a cost; less than 0: it cannot).
 *     want and have are extension names, "" for none; caster is true for a
 *     shadow caster's depth program (which keeps only what shapes the
 *     geometry). NULL ext: the extension must be the material's.
 * Every other feature must be the draw's own. The exact covers win, then the
 * fewest approximations, then the fewest lights. Each covered state is listed
 * once in t3_renderer_generated_covered ("<state> <program state>" a line),
 * written to T3_MISSING_LOG like a skipped state (it still belongs in the
 * table), and passed to hook(user, state, program state, exact, object,
 * material) once, with the draw that asked (either may be NULL). It is not in
 * t3_renderer_generated_missing. Off by default (three.js r187 has no such
 * lookup: its renderer builds every program). The hook installs nothing: an
 * extension program needs its fill hook (t3_renderer_set_extension) before the
 * draw, so an embedder that accepts another extension installs it from hook. */
typedef int (*t3_cover_extension_fn)(void *user, const char *want, const char *have, bool caster);
typedef void (*t3_cover_hook)(void *user, const char *state, const char *program_state, bool exact, const t3_object *object, const t3_material *material);
void t3_renderer_set_cover(t3_renderer *r, bool on, t3_cover_extension_fn ext, t3_cover_hook hook, void *user);
const char *t3_renderer_generated_covered(const t3_renderer *r);
#define T3_COVER 1 /* t3_renderer_set_cover (0.187.22) */
/* t3_pmrem_scene_options.min_size and t3_pmrem_scene_job_* (v0.187.6) */
#define T3_PMREM_SCENE_JOB 1
/* t3_renderer_render_depth into a caller's depth-only target rect: color is
 * the depth-only framebuffer on GLES (depth the view, depth_format its
 * format, on WebGPU; the only depth render there), LOAD unless
 * load_depth is false (then the rect is cleared to clear_depth first; on
 * WebGPU a render pass clears its whole attachment, so there the whole view
 * is cleared: clear a tile with a draw of your own and render it with
 * load_depth true), the rect as viewport and scissor, so many tiles of one
 * shadow atlas survive each other. Leaves the framebuffer, viewport and scissor as it set them,
 * like t3_renderer_render_depth leaves the caller's. */
void t3_renderer_render_depth_to(t3_renderer *r, t3_scene *scene, t3_camera *camera, const t3_external_target *depth_only);
/* count t3_renderer_render_depth_to calls of one scene in one (a light's shadow cascades, an atlas of tiles): view v
 * is cameras[v] into targets[v], in order, and draws what its own call draws. The scene is walked once, by the first
 * view (its world matrices brought up to date then, as each call does), and the other views draw from the casters
 * that walk found, each culled by its own frustum: nothing of the scene may change between the views (none can: the
 * views are one call), the material hook is still called for each view's draws. */
void t3_renderer_render_depth_views(t3_renderer *r, t3_scene *scene, t3_camera *const *cameras, const t3_external_target *targets, int count);
#define T3_RENDER_DEPTH_VIEWS 1 /* t3_renderer_render_depth_views (0.187.32) */

/* ── PMREMGenerator ──────────────────────────────────────────────── */
/* three.js r187's PMREMGenerator: prefiltered radiance environment maps as a
 * half-float cube render target whose mip levels hold GGX-filtered radiance
 * from a mirror at level 0 to roughness 1 (the texture's mip_levels says how
 * many), for MeshStandardMaterial.envMap, scene.environment or
 * scene.background. A cube or equirectangular envMap
 * gets one made automatically, as PMREMNode does. The targets returned are
 * the caller's (t3_release them). */
typedef struct t3_pmrem_generator t3_pmrem_generator;
t3_pmrem_generator *t3_pmrem_generator_new(t3_renderer *r);
void t3_pmrem_generator_destroy(t3_pmrem_generator *g);
t3_render_target *t3_pmrem_from_cubemap(t3_pmrem_generator *g, t3_texture *cube);
t3_render_target *t3_pmrem_from_equirectangular(t3_pmrem_generator *g, t3_texture *equirect);
/* fromScene(scene, sigma, near, far): renders the scene from the origin into
 * the six faces, a 256 cube */
t3_render_target *t3_pmrem_from_scene(t3_pmrem_generator *g, t3_scene *scene, float sigma, float near, float far);
/* fromScene's options (r187): size (the cube's face size; 0 = 256; rounded
 * down to a power of two, at least 256 unless min_size says less), position (where the cube camera
 * renders from) and render_target: a target an earlier call returned, drawn
 * into again instead of a new one being made (when it is the size `size`
 * allocates; otherwise a new target is returned). Either way the result is a
 * new reference the caller releases, so a probe refreshed every few frames
 * keeps one target: rt = t3_pmrem_from_scene_ex(.., &(t3_pmrem_scene_options){
 * .size = 64, .position = p, .render_target = old }); t3_release(old).
 * Costs six renders of the scene at size x size, the blur when sigma > 0, and
 * the GGX filter over the mip levels (256 samples a texel on the sharp
 * levels, 768 on the rough ones); every filtered level's six faces are drawn
 * into one 2D target side by side and copied into the cube, so they run
 * together on the GPU, and level 0 is the scene's own faces, copied. */
typedef struct t3_pmrem_scene_options {
  int size;
  t3_vec3 position;
  t3_render_target *render_target;
  /* the smallest cube made (0: r187's 256); 16 at least. A probe that asks for a 64 cube gets one: below 256 r187
   * still makes 256 */
  int min_size;
  /* (0.187.37, T3_PMREM_FILTER_OPTIONS) how the mip levels are made, all three 0 for r187's filter. Level 0 is the
   * faces themselves either way. r187 GGX-samples the sharp levels (256 samples a texel, each from the source mip
   * that matches its solid angle) and integrates the three roughest over every texel of a 16-texel source mip (768
   * reads a texel): those three cost the same at any cube size, so a small cube saves little.
   *   filter            T3_PMREM_FILTER_GGX (0) or T3_PMREM_FILTER_MIRROR: the sharp levels are the faces' own mip
   *                     chain copied (a box filter, no sampling at all), for a capture only near-mirror surfaces read:
   *                     their slightly rough pixels see a sharper reflection, without GGX's soft glow round bright
   *                     spots (the rough levels as below)
   *   ggx_samples       the sharp levels' GGX samples (0: 256); fewer read coarser source mips (r187's lodBias
   *                     follows the count), so the level stays smooth, a little blurrier and blotchier; a program of
   *                     its own per count, built at its first use
   *   integration_size  the rough levels' source mip (0: 16; 8 reads 192 texels a texel, 4 reads 48), blockier
   * test/test_pmrem_filter.c measures each against r187's. */
  int filter;
  /* (0.187.37) a job's filter in this many steps (0 or 1: one, as before; at most 64), split by its work (texel
   * reads: the GGX levels' 256 a texel, the integration levels' sources, a copy's one) so each step does about the
   * same; each step draws whole faces of levels and copies them into the target, so a step's work is done when it
   * returns. Every texel is drawn as in one step: the PMREM is the same, byte for byte. from_scene_ex ignores it. */
  int filter_steps;
  int ggx_samples, integration_size;
} t3_pmrem_scene_options;
#define T3_PMREM_FILTER_GGX 0
#define T3_PMREM_FILTER_MIRROR 1
#define T3_PMREM_FILTER_OPTIONS 1 /* t3_pmrem_scene_options.filter, filter_steps, ggx_samples, integration_size (0.187.37) */
t3_render_target *t3_pmrem_from_scene_ex(t3_pmrem_generator *g, t3_scene *scene, float sigma, float near, float far,
                                         const t3_pmrem_scene_options *options);
/* fromScene over several calls, for a capture that would be one frame's spike: t3_pmrem_scene_job_start takes
 * from_scene_ex's arguments, then each t3_pmrem_scene_job_step(job, scene, n) does n of its steps (a face of the
 * scene each, the blur when sigma > 0, then every filtered level in one step (or filter_steps of them): 7 or 8 in all by default,
 * t3_pmrem_scene_job_steps_left) and returns the PMREM (a new reference, as from_scene_ex's) from the call that
 * finishes it, else NULL. The faces are drawn at the times of their own steps. A job keeps a source cube of its own
 * (other PMREMs made between its steps leave it alone); free it before its generator. */
typedef struct t3_pmrem_scene_job t3_pmrem_scene_job;
t3_pmrem_scene_job *t3_pmrem_scene_job_new(t3_pmrem_generator *g);
void t3_pmrem_scene_job_free(t3_pmrem_scene_job *job);
void t3_pmrem_scene_job_start(t3_pmrem_scene_job *job, float sigma, float near, float far, const t3_pmrem_scene_options *options);
int t3_pmrem_scene_job_steps_left(const t3_pmrem_scene_job *job);
t3_render_target *t3_pmrem_scene_job_step(t3_pmrem_scene_job *job, t3_scene *scene, int steps);
/* fromCubemap / fromEquirectangular(texture, renderTarget): the same, drawn
 * into rt when it is the right size (a new target otherwise); a new
 * reference either way */
t3_render_target *t3_pmrem_from_cubemap_into(t3_pmrem_generator *g, t3_texture *cube, t3_render_target *rt);
t3_render_target *t3_pmrem_from_equirectangular_into(t3_pmrem_generator *g, t3_texture *equirect, t3_render_target *rt);
const t3_render_info *t3_renderer_info(t3_renderer *r);
/* Request per-render GPU times without waiting. Pair gpu_ms with gpu_frame.
 * Disabled by default. WebGPU needs TimestampQuery enabled on the device.
 * With an external encoder call t3_renderer_wgpu_submit after queue submission.
 * WebGL needs EXT_disjoint_timer_query_webgl2 enabled by the host. */
void t3_renderer_set_gpu_timing(t3_renderer *r, bool on);
/* new WebGPURenderer({ reversedDepthBuffer }): depth runs from 1 at the near
 * plane to 0 at the far plane in a 32-bit float buffer, which spreads precision
 * evenly out to the horizon (no z-fighting far away, and a much farther far
 * plane). Set it before the first render. WebGPU always has it; GLES needs
 * EXT_clip_control, and without it (a cart's GL, Windows and macOS have no such call here) the call notes
 * that and leaves it off, as three.js does on a context without the extension.
 * On GLES it sets the context's clip control, and the default framebuffer keeps
 * whatever depth format it was made with. An external target's depth clear value
 * and format stay the embedder's: clear to 0 and use a 32-bit float format.
 * Shadow states take programs of their own (+rdepth in a table). */
void t3_renderer_set_reversed_depth(t3_renderer *r, bool on);
/* Keep the renderer's shadow maps on forward depth under a reversed depth buffer
 * (three.c's own: three.js reverses them too). A light's short range needs no extra
 * precision, and every program then is the one it is with forward depth: no +rdepth
 * states, so a project's tables need nothing new. Set it before the first render. */
void t3_renderer_set_forward_shadows(t3_renderer *r, bool on);
#define T3_FORWARD_SHADOWS 1
/* The last shader compile / link error, or NULL. */
const char *t3_renderer_last_error(t3_renderer *r);

#ifdef __cplusplus
}
#endif
#endif
