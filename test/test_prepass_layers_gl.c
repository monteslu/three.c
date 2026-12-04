/* The depth prepass inside the colour render on GLES (t3_renderer_set_prepass_layers, T3_PREPASS_LAYERS_GL): the opaque
 * meshes on the prepass layers drawn depth-only before the opaque list, from the render's own sorted list. A floor, four
 * boxes (two on the prepass layer), an InstancedMesh of two and an alpha-tested box under a sun casting PCF shadows.
 * With the prepass on the picture must be the one without it byte for byte over three frames (the same programs write
 * the same depth, and the colour draws after them keep every pixel), and the prepass must have drawn the three meshes
 * on its layer (one draw each more than without it).
 * The control (T3_TEST_CONTROL=1, three.c's T3_TEST_PREPASS_NEAR) draws the prepass one unit nearer (glPolygonOffset):
 * the colour draws behind that depth are lost and the picture must change.
 * GLES: cc ... -I include -I src test/test_prepass_layers_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm */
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
  cam = t3_perspective_camera_new(45, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0.5f, 4, 7);
  t3_object_look_at(cam, 0, 0.5f, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_material *floor_m = t3_mesh_standard_material_new(0xb0b0b0);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(10, 10, 1, 1), floor_m);
  floor->base.receive_shadow = true;
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_geometry *g = t3_box_geometry_new(0.9f, 0.9f, 0.9f, 1, 1, 1);
  for (int i = 0; i < 4; i++) {
    t3_material *m = t3_mesh_standard_material_new(0xffffff - (uint32_t)i * 0x182030);
    m->roughness = 0.3f + 0.15f * (float)i;
    t3_mesh *b = t3_mesh_new(g, m);
    t3_object_set_position(b, -3 + 2 * (float)i, 0.5f, -0.5f * (float)(i & 1));
    t3_object_set_rotation(b, 0, 0.4f * (float)i, 0);
    b->base.cast_shadow = b->base.receive_shadow = true;
    if (i & 1) b->base.layers |= 2;   /* two boxes on the prepass layer */
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  t3_material *im_m = t3_mesh_standard_material_new(0x60a0e0);
  t3_instanced_mesh *im = t3_instanced_mesh_new(g, im_m, 2);
  for (int i = 0; i < 2; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = -1.2f + 2.6f * (float)i; m.e[13] = 0.5f; m.e[14] = 1.6f;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;
  im->mesh.base.layers |= 2;          /* and the InstancedMesh */
  t3_object_add(&scene->base, im);
  t3_release(im);
  t3_material *cut_m = t3_mesh_standard_material_new(0xffffff);
  t3_material_set_map(cut_m, holes);
  cut_m->alpha_test = 0.5f;
  cut_m->side = T3_DOUBLE_SIDE;
  t3_mesh *cb = t3_mesh_new(g, cut_m);
  t3_object_set_position(cb, 0.3f, 1.4f, 0.8f);
  t3_object_add(&scene->base, cb);
  t3_release(cb);
  /* (the camera sees layer 1 alone, as a game's camera does: the prepass layer is an extra bit) */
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
  for (int f = 0; f < 3; f++) { render(r, ref[f]); calls_ref[f] = t3_renderer_info(r)->calls; }
  t3_renderer_set_prepass_layers(r, 2);
  CHECK(t3_renderer_get_prepass_layers(r) == 2, "the layers read back as %u", t3_renderer_get_prepass_layers(r));
  for (int f = 0; f < 3; f++) {
    render(r, pre[f]);
    calls_pre[f] = t3_renderer_info(r)->calls;
    int d = differ(pre[f], ref[f]);
    CHECK(d == 0, "frame %d: the prepass draws %d bytes apart from no prepass", f, d);
    CHECK(calls_pre[f] == calls_ref[f] + 3, "frame %d: %u draws with the prepass, %u without (the two boxes and the InstancedMesh: 3 more)",
          f, calls_pre[f], calls_ref[f]);
  }
  CHECK(differ(ref[0], ref[1]) == 0, "the reference changes between frames");
  int lit = 0;
  for (int i = 0; i < W * H; i++) lit += ref[0][i * 4] > 40;
  CHECK(lit > W * H / 4, "the reference is nearly empty (%d lit pixels)", lit);
  CHECK(glGetError() == GL_NO_ERROR, "a GL error");
  t3_renderer_destroy(r);
  t3_release(cam); t3_release(scene);
  if (failures) { fprintf(stderr, "test_prepass_layers_gl: %d failure(s)\n", failures); return 1; }
  puts("ok test_prepass_layers_gl: the inline prepass draws the picture without it byte for byte");
  return 0;
}
