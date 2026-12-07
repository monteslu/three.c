/* The background over a depth prepass (gen_background), GLES. A floor and four boxes in front of a cube background
 * (scene.background, a CubeTexture of six colours). The colour render over the prepass's depth
 * (t3_renderer_set_prepass_loaded) draws the background depth tested, only where the prepass drew nothing
 * (t3_render_info.background_tested), and must draw the picture of the colour render alone byte for byte over three
 * frames: where the prepass drew, the colour draws of the same meshes cover the background anyway. Shown to be left
 * out: with every mesh hidden from the colour render over the whole prepass's depth, the background is missing where
 * the prepass drew (more than a tenth of the bytes apart from the background alone).
 * A box whose colour draw writes no colour (colorWrite false) in the prepass: the background is drawn everywhere, as
 * without a prepass (background_tested 0), and the picture is the colour render's alone (the background shows
 * through the box).
 * The control (T3_TEST_CONTROL=1, three.c's T3_TEST_BG_DEPTH_OFF): the background drawn over every pixel, as before:
 * nothing counted, nothing missing, and the test fails.
 * GLES: cc ... -I include -I src test/test_background_prepass_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "three.h"

#define W 160
#define H 120

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL: "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static t3_scene *scene;
static t3_camera *cam;
static t3_mesh *ghost;   /* the box that writes no colour (hidden but for its own check) */
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}

static void build(void) {
  scene = t3_scene_new();
  static uint8_t face[6][4 * 4 * 4];
  const uint8_t rgb[6][3] = { { 200, 60, 60 }, { 60, 200, 60 }, { 60, 60, 200 }, { 200, 200, 60 }, { 60, 200, 200 }, { 200, 60, 200 } };
  const uint8_t *faces[6];
  for (int f = 0; f < 6; f++) {
    for (int i = 0; i < 16; i++) face[f][i * 4] = rgb[f][0], face[f][i * 4 + 1] = rgb[f][1], face[f][i * 4 + 2] = rgb[f][2], face[f][i * 4 + 3] = 255;
    faces[f] = face[f];
  }
  t3_texture *sky = t3_cube_texture_new(4, faces);
  t3_scene_set_background_texture(scene, sky);
  t3_release(sky);
  cam = t3_perspective_camera_new(45, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0.5f, 2.5f, 7);
  t3_object_look_at(cam, 0, 0.5f, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2);
  t3_object_set_position(sun, 3, 6, 2);
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(6, 6, 1, 1), t3_mesh_standard_material_new(0xb0b0b0));
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_release(floor);
  t3_geometry *g = t3_box_geometry_new(0.9f, 0.9f, 0.9f, 1, 1, 1);
  for (int i = 0; i < 4; i++) {
    t3_mesh *b = t3_mesh_new(g, t3_mesh_standard_material_new(0xffffff - (uint32_t)i * 0x182030));
    t3_object_set_position(b, -2.4f + 1.6f * (float)i, 0.5f + 0.6f * (float)(i & 1), -0.5f);
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  t3_material *gm = t3_mesh_standard_material_new(0xffffff);
  gm->color_write = false;
  ghost = t3_mesh_new(g, gm);
  t3_object_set_position(ghost, 1.2f, 2.4f, 0.5f);
  ghost->base.visible = false;
  t3_object_add(&scene->base, ghost);
  t3_release(ghost);
}

/* the prepass, then the colour render over its depth (colour cleared, depth kept); hide: every mesh hidden from the
 * colour render */
static unsigned over_prepass(t3_renderer *r, uint8_t *out, bool hide) {
  t3_renderer_render_prepass(r, scene, cam);
  t3_object **kids = scene->base.children;
  int nk = scene->base.child_count;
  bool was[16];
  for (int i = 0; i < nk && i < 16; i++) was[i] = kids[i]->visible;
  if (hide) for (int i = 0; i < nk; i++) if (kids[i]->type == T3_MESH) kids[i]->visible = false;
  t3_renderer_set_auto_clear(r, false);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  t3_renderer_set_prepass_loaded(r, true);
  t3_renderer_render(r, scene, cam);
  t3_renderer_set_prepass_loaded(r, false);
  t3_renderer_set_auto_clear(r, true);
  unsigned tested = t3_renderer_info(r)->background_tested;
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
  for (int i = 0; i < nk && i < 16; i++) kids[i]->visible = was[i];
  return tested;
}

int main(void) {
  if (getenv("T3_TEST_CONTROL")) setenv("T3_TEST_BG_DEPTH_OFF", "1", 1);
  EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(dpy, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_DEPTH_SIZE, 24, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(dpy, surf, surf, ctx)) return fprintf(stderr, "no GLES 3 context\n"), 2;
  bool verbose = getenv("T3_TEST_VERBOSE") != NULL;

  build();
  static uint8_t ref[3][W * H * 4], pre[W * H * 4], sky_only[W * H * 4], sky_pre[W * H * 4];
  t3_renderer *r = t3_renderer_new(W, H);
  /* into a render target with its own depth, as an embedder's scene target */
  t3_render_target *rt = t3_render_target_new(W, H, NULL);
  t3_renderer_set_render_target(r, rt);
  for (int f = 0; f < 3; f++) {
    t3_renderer_render(r, scene, cam);
    CHECK(t3_renderer_info(r)->background_tested == 0, "frame %d: a render with no prepass drew its background depth tested", f);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, ref[f]);
  }
  for (int f = 0; f < 3; f++) {
    unsigned tested = over_prepass(r, pre, false);
    int d = differ(pre, ref[f]);
    if (verbose) fprintf(stderr, "frame %d: %d bytes apart, background tested %u\n", f, d, tested);
    CHECK(d == 0, "frame %d: the colour render over the prepass draws %d bytes apart from the colour render alone", f, d);
    CHECK(tested == 1, "frame %d: the background over the prepass was not depth tested", f);
  }
  /* left out where the prepass drew: the background alone, against the background over the whole prepass's depth */
  {
    t3_object **kids = scene->base.children;
    int nk = scene->base.child_count;
    for (int i = 0; i < nk; i++) if (kids[i]->type == T3_MESH) kids[i]->visible = false;
    t3_renderer_render(r, scene, cam);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, sky_only);
    for (int i = 0; i < nk; i++) if (kids[i]->type == T3_MESH) kids[i]->visible = kids[i] != &ghost->base;
    over_prepass(r, sky_pre, true);
    int missing = differ(sky_only, sky_pre);
    if (verbose) fprintf(stderr, "the background over the whole prepass's depth: %d bytes missing\n", missing);
    CHECK(missing > W * H * 4 / 10, "the background over the whole prepass's depth missed only %d bytes: it was drawn under the scene", missing);
  }
  /* a prepass mesh that writes no colour: the background everywhere, as without a prepass */
  {
    static uint8_t gref[W * H * 4], gpre[W * H * 4];
    ghost->base.visible = true;
    t3_renderer_render(r, scene, cam);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, gref);
    unsigned tested = over_prepass(r, gpre, false);
    ghost->base.visible = false;
    int d = differ(gpre, gref);
    if (verbose) fprintf(stderr, "a box writing no colour: %d bytes apart, background tested %u\n", d, tested);
    CHECK(d == 0, "with a box that writes no colour the colour render over the prepass draws %d bytes apart", d);
    CHECK(tested == 0, "with a box that writes no colour in the prepass the background was depth tested");
  }
  CHECK(differ(ref[0], ref[1]) == 0, "the reference changes between frames");
  CHECK(glGetError() == GL_NO_ERROR, "a GL error");
  t3_renderer_set_render_target(r, NULL);
  t3_release(rt);
  t3_renderer_destroy(r);
  t3_release(cam); t3_release(scene);
  if (failures) { fprintf(stderr, "test_background_prepass_gl: %d failure(s)\n", failures); return 1; }
  puts("ok test_background_prepass_gl: the background over a depth prepass is drawn only where it shows, the picture byte for byte the same");
  return 0;
}
