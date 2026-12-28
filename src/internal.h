/* Shared between three.c's translation units; not part of the API. */
#ifndef T3_INTERNAL_H
#define T3_INTERNAL_H

#include <stdlib.h>

#include "three.h"

/* Every allocation three.c makes goes through the embedder's allocator
 * (t3_set_allocator), cgltf's and stb_image's included: these replace the
 * libc names in every translation unit that includes this header. */
void *t3__malloc(size_t n);
void *t3__calloc(size_t n, size_t size);
void *t3__realloc(void *p, size_t n);
void t3__free(void *p);
#define malloc(n) t3__malloc(n)
#define calloc(n, size) t3__calloc(n, size)
#define realloc(p, n) t3__realloc(p, n)
#define free(p) t3__free(p)

enum {
  T3_KIND_OBJECT = 0x74334f42,     /* 't3OB' */
  T3_KIND_GEOMETRY = 0x74334745,
  T3_KIND_MATERIAL = 0x74334d41,
  T3_KIND_TEXTURE = 0x74335458,
  T3_KIND_ATTRIBUTE = 0x74334154,
  T3_KIND_CURVE = 0x74334355,
  T3_KIND_MISC = 0x74334d53,       /* raycasters, clips, mixers: free() + their own cleanup */
  T3_KIND_RENDER_TARGET = 0x74335254,
};

uint32_t t3__next_id(void);
/* the index a mesh with a wireframe material draws as lines (r187's getWireframeIndex: each triangle's edges a-b,
 * b-c, c-a), made again when the geometry's index or positions change; NULL without positions or an index */
struct t3_attribute *t3__wireframe_index(struct t3_geometry *g);
/* texture update ranges (t3_texture_add_update_range) as rectangles of texels {x, y, w, h}: their count, 0 for the whole
 * texture; and a texture's components a texel (what the ranges count) */
struct t3_texture;
int t3__texture_range_rects(const struct t3_texture *t, int comps, int (*rect)[4], int cap);
int t3__texture_channels(const struct t3_texture *t);
extern unsigned t3__tex_range_uploads;   /* rectangles sent for update ranges, both backends (tests read it) */
/* T3_TEST_TEX_RANGES_OFF=1: every upload whole (a test's reference) */
static inline int t3__tex_ranges_off(void) { static int v = -1; if (v < 0) { v = getenv("T3_TEST_TEX_RANGES_OFF") != 0; } return v; }
void *t3__alloc(size_t size, uint32_t kind);

/* Set by the renderer so releasing a geometry / texture / attribute frees its
 * GL objects (three.js's 'dispose' event). */
extern void (*t3__gl_release)(uint32_t kind, void *thing);
extern void (*t3__wgpu_release)(uint32_t kind, void *thing);   /* set by t3_renderer_use_wgpu */

void t3__fatal(const char *what);

/* Bumped when any world matrix is recomputed or the scene graph changes
 * (t3__world_epoch), and when any geometry bounding sphere is computed
 * (t3__bounds_epoch): caches built from world-space bounds key on them. */
extern uint32_t t3__world_epoch, t3__bounds_epoch;
struct t3_skeleton;
void t3__skeleton_refresh(struct t3_skeleton *sk);   /* (renderer.c: a render's skeleton update, kept while no world moved) */
/* bumped when the scene graph's shape changes (an add or a remove) */
extern uint32_t t3__graph_epoch;
/* The renderer's flattened scene (renderer.c) numbers its entries: an object in it carries the list's generation
 * (_flat_gen) and its entry (_flat_i), and a world matrix recomputed notes the entry here (t3__flat_moved), so the
 * next render refreshes the culling spheres of the entries that moved instead of checking every entry. Past
 * T3__FLAT_MOVED_MAX notes the list overflows and every entry is checked. */
#define T3__FLAT_MOVED_MAX 8192
extern uint32_t t3__flat_gen;
/* bumped by t3_renderer_begin_frame (0: the embedder marks no frames, and what is checked once a frame is checked at
 * every render) */
extern uint32_t t3__frame_mark;
extern int32_t t3__flat_moved_i[T3__FLAT_MOVED_MAX];
extern int t3__flat_moved_n;
static inline void t3__flat_moved(const struct t3_object *o) {
  if (o->_flat_gen != t3__flat_gen) return;
  if (t3__flat_moved_n < T3__FLAT_MOVED_MAX) t3__flat_moved_i[t3__flat_moved_n] = o->_flat_i;
  t3__flat_moved_n++;   /* (past the max: overflowed) */
}
/* A mesh's world-space bounding sphere (cx, cy, cz, r): the geometry's
 * sphere through matrix_world, as Mesh.raycast and Frustum.intersectsObject
 * compute it; cached until the world matrix or the geometry's bounds change. */
const float *t3__world_sphere(t3_object *o, t3_geometry *g);
/* a BatchedMesh's draws for a frustum (NULL: no culling) and, for a transparent material, a view matrix to sort by
 * (NULL: buffer order): index ranges as (start, count) pairs, consecutive visible instances merged. Returns how many. */
int t3__batched_runs(t3_batched_mesh *b, const t3_frustum *f, const t3_mat4 *sort_view, const int **ranges);
/* an InstancedMesh's instances in view of f, as runs of consecutive ones ((start, count) pairs in *runs, at most 32;
 * key: a nonzero key of the view, under which the runs are kept for the next call with it):
 * -1 when every instance is drawn (the mesh wholly in view, not frustum culled, a bounding sphere set by hand, or too
 * few instances), else the number of runs (0: none in view). Blocks of consecutive instances are tested by their
 * spheres (grown by a tenth), and by hidden (when given) for the ones in view; instances out of view between two runs
 * are drawn with them unless they hold more than 32,768 triangles (tris: a drawn instance's) */
int t3__instance_runs(t3_instanced_mesh *im, t3_geometry *g, const t3_frustum *f,
                      bool (*hidden)(void *user, const t3_instanced_mesh *im, int idx, const float c[3], float rad),
                      void *user, uint32_t key, int tris, const int **runs);
/* (renderer.c: hidden for t3__instance_runs, the renderer as user: a block the occlusion depth hides; idx the block, or
 * nb + the super-block, c and rad its sphere as tested) */
bool t3__occl_block_hidden(void *user, const t3_instanced_mesh *im, int idx, const float c[3], float rad);
/* (tests: the mode T3_TEST_INSTANCE_RUNS sets, 0 off, 1 on, 2 the control) */
void t3__instance_runs_test(int mode);
/* the mode itself (0 off, 1 on, 2 the control) */
int t3__instance_runs_mode(void);
/* the index of the item at it in the list items[0..n) of size-byte items, or -1 when it is not one of them (an item of
 * another list, or one made on the stack). A pointer subtraction between different arrays is undefined: compilers
 * divide the byte difference exactly by the item size, so an item of another list got any index, negative ones too.
 * T3_TEST_ITEM_INDEX_SUB=1: that subtraction as compiled before 0.187.69 (a test's control) */
int t3__item_index(const void *items, int n, size_t size, const void *it);
/* t3__instance_runs' blocks: instances a block (1, 8 or 32 by the count), the blocks' spheres in the mesh's space (nb * 4
 * floats), and through the mesh's world matrix followed by the super-blocks' spheres (t3__iblk_world_floats(nb) floats):
 * the very values t3__instance_runs tests (renderer.c's cull-ahead run makes its own copy) */
int t3__iblock_size(int n);
void t3__iblk_local(const t3_instanced_mesh *im, const t3_geometry *g, int n, float *out);
int t3__iblk_world_floats(int nb);
void t3__iblk_world(const t3_object *o, const float *blk, int nb, float *w);
#define T3__IRUNS_SUPER 8
#define T3__IRUNS_GROW 1.1f
/* A cull-ahead run (t3_renderer_cull_ahead) may be reading the flattened scene and its objects on another thread: what
 * changes the scene graph waits for it first (renderer.c) */
extern volatile int t3__ahead_pending;
extern void (*t3__ahead_settle_fn)(const char *why);   /* (set by the renderer: core.c never links the renderer in) */
#define t3__ahead_settle() do { if (t3__ahead_pending) t3__ahead_settle_fn(__func__); } while (0)
#define T3_CHECK_ALLOC(p) do { if (!(p)) t3__fatal("out of memory"); } while (0)
/* extension names (core.c): a process-wide id per name (1..), 0 for
 * NULL, for a name that is not [a-z0-9_]{1,31} or when the ids run out; and
 * the name of an id (NULL for 0) */
uint16_t t3__extension_id(const char *name);
const char *t3__extension_name(uint16_t id);

#endif
