/* The caster program a shadow pass draws an object with is looked up once per material extension and caster kind
 * (plain, instanced or a batch) and remembered, not looked up by name for every caster of every pass. What it remembers
 * must follow what the lookup depends on. The scene: a sphere whose material carries the example extension that moves
 * vertices (tools/extensions/swell.mjs, swell 0.4), out of view, casting a shadow onto a floor; an InstancedMesh of
 * the same material beside it (the instanced caster kind). The test links three.c's core table and registers the
 * full table (compiled in under another name) without depth+xswell, then depth+xswell alone later:
 *   1. without depth+xswell: the casters draw with the plain caster (unswollen shadows), nothing skipped;
 *   2. the table registered: the next render draws the sphere's caster with depth+xswell (the shadow grows), byte for
 *      byte the picture of a fresh renderer drawing with the table registered from its first render;
 *   3. the material's extension cleared: the plain caster again, the picture of step 1 byte for byte;
 *   4. set back: depth+xswell again, the picture of step 2.
 * The control (T3_TEST_CONTROL=1) leaves the table unregistered, so step 2 cannot grow the shadow and must fail.
 *
 * GLES: cc ... -I include -I src test/test_cast_memo.c full_gl.o build/native_core/libthree.a -lEGL -lGLESv2 -lz -lm
 *       (full_gl.o: src/gen/programs_gl.c built with -Dt3_gen_base_gl=t3_full_gl; test/run.sh builds it) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "three.h"
#include "gen/programs.h"

#define W 128
#define H 64

extern const t3_gen_table t3_full_gl;

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL: "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static int bx0, by0, bx1, by1, dmax;   /* the last differ's box and largest channel difference (a failure names them) */
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  bx0 = by0 = 1 << 30; bx1 = by1 = -1; dmax = 0;
  for (int i = 0; i < W * H; i++) {
    int d = 0;
    for (int c = 0; c < 3; c++) { int e = abs(a[i * 4 + c] - b[i * 4 + c]); if (e > d) d = e; }
    if (!d) continue;
    n++;
    if (d > dmax) dmax = d;
    int x = i % W, y = i / W;
    if (x < bx0) bx0 = x;
    if (x > bx1) bx1 = x;
    if (y < by0) by0 = y;
    if (y > by1) by1 = y;
  }
  return n;
}

/* T3_TEST_DUMP=<dir>: every picture written there as a PPM (to look at a failure on a machine of its own) */
static void dump(const char *name, const uint8_t *px) {
  const char *dir = getenv("T3_TEST_DUMP");
  if (!dir) return;
  char path[512];
  snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
  FILE *f = fopen(path, "wb");
  if (!f) return;
  fprintf(f, "P6 %d %d 255\n", W, H);
  for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(px + (y * W + x) * 4, 1, 3, f);
  fclose(f);
}

static float swell = 0.4f;
static void fill_swell(t3_extension_ctx *c, void *user) { (void)user; t3_extension_set_uniform(c, "swell", &swell, 1); }

static t3_scene *scene;
static t3_camera *cam;
static t3_material *bm;
static void build(void) {
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, -1, 5, 0.01f);
  t3_object_look_at(cam, -1, 0, 0);
  t3_light *amb = t3_ambient_light_new(0x404040, 1), *sun = t3_directional_light_new(0xffffff, 1.5f);
  t3_object_set_position(sun, 8, 6, 0);
  sun->base.cast_shadow = true;
  sun->shadow->map_width = sun->shadow->map_height = 512;
  t3_object_add(&scene->base, amb); t3_object_add(&scene->base, sun);
  t3_release(amb); t3_release(sun);
  t3_geometry *fg = t3_plane_geometry_new(12, 12, 1, 1), *sg = t3_sphere_geometry_new(0.8f, 32, 16);
  t3_material *fm = t3_mesh_standard_material_new(0xc0c0c0);
  bm = t3_mesh_standard_material_new(0xe08040);
  t3_material_set_extension(bm, "swell");
  t3_mesh *floor = t3_mesh_new(fg, fm);
  t3_object_set_rotation(floor, -3.141592653589793f / 2, 0, 0);
  floor->base.receive_shadow = true;
  t3_mesh *ball = t3_mesh_new(sg, bm);
  t3_object_set_position(ball, 3, 3, 0);
  ball->base.cast_shadow = true;
  t3_instanced_mesh *im = t3_instanced_mesh_new(sg, bm, 2);
  for (int i = 0; i < 2; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = 4.5f; m.e[13] = 3; m.e[14] = -1 + 2 * i;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;
  t3_object_add(&scene->base, floor); t3_object_add(&scene->base, ball); t3_object_add(&scene->base, im);
  t3_release(floor); t3_release(ball); t3_release(im); t3_release(fg); t3_release(sg); t3_release(fm);
}
static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_extension(r, "swell", fill_swell, NULL);
  return r;
}
static void render(t3_renderer *r, uint8_t *px) {
  t3_renderer_render(r, scene, cam);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

static t3_gen_table project, rest;
static t3_gen_program picked[1];

int main(void) {
  EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(dpy, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(dpy, surf, surf, ctx)) return fprintf(stderr, "no GLES 3 context\n"), 2;
  bool control = getenv("T3_TEST_CONTROL") != NULL;

  t3_gen_program *others = calloc(t3_full_gl.count, sizeof *others);
  for (unsigned j = 0; j < t3_full_gl.count; j++)
    if (!strcmp(t3_full_gl.programs[j].state, "depth+xswell")) picked[0] = t3_full_gl.programs[j];
    else others[rest.count++] = t3_full_gl.programs[j];
  if (!picked[0].state) { fprintf(stderr, "the full table lacks depth+xswell\n"); return 2; }
  project.programs = picked;
  project.count = 1;
  rest.programs = others;
  t3_register_program_table(&rest, NULL);

  build();
  static uint8_t p1[W * H * 4], p2[W * H * 4], p3[W * H * 4], p4[W * H * 4], ref[W * H * 4];
  t3_renderer *r = renderer();
  render(r, p1);
  render(r, p1);   /* (the casters' programs remembered from the first) */
  { long lit = 0; for (int i = 0; i < W * H; i++) lit += p1[i * 4] > 8; CHECK(lit > W * H / 2, "the floor is not in the picture (%ld lit texels)", lit); }
  CHECK(t3_renderer_info(r)->skipped == 0, "without depth+xswell: %u draws skipped (%s)", t3_renderer_info(r)->skipped, t3_renderer_generated_missing(r));
  if (!control) t3_register_program_table(&project, NULL);
  t3_renderer_shadow_needs_update(r);   /* (no scene change: the shadow map would be kept) */
  render(r, p2);
  int d = differ(p1, p2);
  CHECK(d > 50, "the table registered: the shadow did not grow (%d texels changed; the remembered plain caster drew)", d);
  t3_material_set_extension(bm, NULL);
  render(r, p3);
  d = differ(p1, p3);
  CHECK(d == 0, "the extension cleared: %d texels differ from the plain caster's picture", d);
  t3_material_set_extension(bm, "swell");
  render(r, p4);
  d = differ(p2, p4);
  CHECK(d == 0, "the extension set back: %d texels differ from the swell caster's picture", d);
  t3_renderer_destroy(r);

  t3_renderer *f = renderer();   /* a fresh renderer, the table registered from its first render */
  render(f, ref);
  d = differ(p2, ref);
  CHECK(d == 0, "the table registered: %d texels differ from a fresh renderer's picture (box %d,%d-%d,%d, up to %d levels)", d, bx0, by0, bx1, by1, dmax);
  /* (its second frame too: a failure above with this one passing is the fresh renderer's first frame, not the memo) */
  static uint8_t ref2[W * H * 4];
  render(f, ref2);
  d = differ(p2, ref2);
  CHECK(d == 0, "the table registered: %d texels differ from a fresh renderer's second picture (box %d,%d-%d,%d, up to %d levels)", d, bx0, by0, bx1, by1, dmax);
  d = differ(ref, ref2);
  CHECK(d == 0, "a fresh renderer's first and second pictures of a still scene differ at %d texels (box %d,%d-%d,%d, up to %d levels)", d, bx0, by0, bx1, by1, dmax);
  dump("p1", p1); dump("p2", p2); dump("p3", p3); dump("p4", p4); dump("fresh1", ref); dump("fresh2", ref2);
  t3_renderer_destroy(f);
  t3_release(bm); t3_release(cam); t3_release(scene);
  free(others);
  if (!failures) puts("test_cast_memo: the plain caster, the registered table's swell caster, extension cleared and set back pass");
  return failures ? 1 : 0;
}
