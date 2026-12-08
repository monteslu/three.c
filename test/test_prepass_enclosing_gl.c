/* The depth prepass inside the colour render takes the opaque meshes whose world bounds hold the camera
 * (t3_renderer_set_prepass_enclosing, GLES). The camera stands inside a room (a box drawn from its back faces) above a
 * floor larger than the view; a rug lies on the floor at the floor's depth (no offset: which of the two shows is decided
 * by the draw order, as without the prepass), with four boxes, an alpha-tested box and a small box far off, under a sun
 * casting PCF shadows. With the enclosing meshes on the prepass the picture must be the one without it byte for byte over
 * three frames, and the prepass must have drawn exactly the room and the floor (two draws more; the rug, the boxes and
 * the alpha-tested box are not around the camera).
 * The control (T3_TEST_CONTROL=1, three.c's T3_TEST_PREPASS_NEAR) draws the prepass one unit nearer: the colour draws
 * behind that depth are lost and the picture must change.
 * GLES: cc ... -I include -I src test/test_prepass_enclosing_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm */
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
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}
static void render(t3_renderer *r, uint8_t *px) {
  t3_renderer_render(r, scene, cam);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

static void build(void) {
  uint8_t cut[8 * 8 * 4];
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    cut[i * 4] = 220; cut[i * 4 + 1] = 160; cut[i * 4 + 2] = 90; cut[i * 4 + 3] = on ? 255 : 0;
  }
  t3_texture *holes = t3_data_texture_new(8, 8, cut);
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(55, (float)W / H, 0.1f, 80);
  t3_object_set_position(cam, 0.5f, 2.5f, 6);
  t3_object_look_at(cam, 0, 0.5f, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  /* the room: a box around the camera seen from inside (its sphere holds the camera) */
  t3_material *room_m = t3_mesh_standard_material_new(0x8090a0);
  room_m->side = T3_BACK_SIDE;
  t3_mesh *room = t3_mesh_new(t3_box_geometry_new(30, 12, 30, 1, 1, 1), room_m);
  t3_object_set_position(room, 0, 5.9f, 0);
  t3_object_add(&scene->base, room);
  t3_release(room);
  /* the floor: larger than the view, the camera inside its sphere */
  t3_material *floor_m = t3_mesh_standard_material_new(0xb0b0b0);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(28, 28, 14, 14), floor_m);
  floor->base.receive_shadow = true;
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_release(floor);
  /* the rug: on the floor at its depth, a small sphere away from the camera. Its triangles are the floor's own (the
   * same 14 x 14 plane, drawn over five of its cells: row 7, columns 5 to 9, by its draw range), so the two depths are
   * equal to the bit on any rasterizer; a rug of its own triangles over the floor's interpolates other depths, and on
   * some GPUs the floor wins nearly every pixel. Its bounding sphere is the five cells' (the plane's whole would hold
   * the camera) */
  t3_material *rug_m = t3_mesh_standard_material_new(0xa03020);
  t3_geometry *rug_g = t3_plane_geometry_new(28, 28, 14, 14);
  rug_g->draw_start = (7 * 14 + 5) * 6;
  rug_g->draw_count = 5 * 6;
  rug_g->bounding_sphere = (t3_sphere){ { 1, -1, 0 }, 5.2f };
  rug_g->has_bounding_sphere = true;
  t3_mesh *rug = t3_mesh_new(rug_g, rug_m);
  rug->base.receive_shadow = true;
  t3_object_set_rotation(rug, -1.5707964f, 0, 0);
  rug->base.render_order = 1;   /* (after the floor: it wins the equal depths, as LessEqual gives the later draw) */
  t3_object_add(&scene->base, rug);
  t3_release(rug);
  t3_geometry *g = t3_box_geometry_new(0.9f, 0.9f, 0.9f, 1, 1, 1);
  for (int i = 0; i < 5; i++) {
    t3_material *m = t3_mesh_standard_material_new(0xffffff - (uint32_t)i * 0x182030);
    m->roughness = 0.3f + 0.15f * (float)i;
    t3_mesh *b = t3_mesh_new(g, m);
    if (i < 4) t3_object_set_position(b, -3 + 2 * (float)i, 0.5f, -0.5f * (float)(i & 1));
    else t3_object_set_position(b, 4, 0.5f, -12);   /* far off */
    t3_object_set_rotation(b, 0, 0.4f * (float)i, 0);
    b->base.cast_shadow = b->base.receive_shadow = true;
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  t3_material *cut_m = t3_mesh_standard_material_new(0xffffff);
  t3_material_set_map(cut_m, holes);
  cut_m->alpha_test = 0.5f;
  cut_m->side = T3_DOUBLE_SIDE;
  t3_mesh *cb = t3_mesh_new(g, cut_m);
  t3_object_set_position(cb, 0.3f, 1.4f, 0.8f);
  t3_object_add(&scene->base, cb);
  t3_release(cb);
}

int main(void) {
  if (getenv("T3_TEST_CONTROL")) setenv("T3_TEST_PREPASS_NEAR", "1", 1);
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

  build();
  static uint8_t ref[3][W * H * 4], pre[3][W * H * 4];
  unsigned calls_ref[3], calls_pre[3];
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_sort_bounds(r, true);
  for (int f = 0; f < 3; f++) { render(r, ref[f]); calls_ref[f] = t3_renderer_info(r)->calls; }
  t3_renderer_set_prepass_enclosing(r, 4096);
  for (int f = 0; f < 3; f++) {
    render(r, pre[f]);
    calls_pre[f] = t3_renderer_info(r)->calls;
    int d = differ(pre[f], ref[f]);
    CHECK(d == 0, "frame %d: the prepass draws %d bytes apart from no prepass", f, d);
    CHECK(calls_pre[f] == calls_ref[f] + 2, "frame %d: %u draws with the prepass, %u without (the room and the floor: 2 more)",
          f, calls_pre[f], calls_ref[f]);
  }
  /* the rug shows (it is drawn after the floor at the floor's depth), so the test sees an equal-depth pair */
  int rug = 0;
  for (int i = 0; i < W * H; i++) rug += ref[0][i * 4] > ref[0][i * 4 + 1] + 40 && ref[0][i * 4] > ref[0][i * 4 + 2] + 40;
  CHECK(rug > 50, "the rug is not in the picture (%d red pixels)", rug);
  CHECK(differ(ref[0], ref[1]) == 0, "the reference changes between frames");
  int lit = 0;
  for (int i = 0; i < W * H; i++) lit += ref[0][i * 4] > 40;
  CHECK(lit > W * H / 4, "the reference is nearly empty (%d lit pixels)", lit);
  CHECK(glGetError() == GL_NO_ERROR, "a GL error");
  t3_renderer_destroy(r);
  t3_release(cam); t3_release(scene);
  if (failures) { fprintf(stderr, "test_prepass_enclosing_gl: %d failure(s)\n", failures); return 1; }
  puts("ok test_prepass_enclosing_gl: the meshes around the camera on the prepass draw the picture without it byte for byte");
  return 0;
}
