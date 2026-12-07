/* The GLES depth prepass's draws with no depth program of their own (t3_renderer_render_prepass): an alpha-tested
 * material keeps its colour program there, built with its colour reduced to its alpha (t3_gen_params.alpha_only), so
 * the driver leaves out the lighting it computed for nothing with colour writes off. A floor and a box cut by an
 * alpha-tested map (table pptab: the floor's standard program, the box's standard+map+atest one) under a sun. The prepass,
 * then the colour render over its depth (colour cleared, depth kept), must draw the picture of the colour render alone
 * byte for byte over three frames, with the box drawn by the alpha-only program (t3_render_info.prepass_alpha 1) and the
 * floor by its depth program. The control (T3_TEST_CONTROL=1, three.c's T3_TEST_PREPASS_ALPHA_WRONG) drops the discards
 * from the alpha-only program too: the prepass then writes the box's depth where its map cuts it out, the floor behind
 * those holes is lost, and the picture must change. T3_TEST_PREPASS_ALPHA_OFF=1 draws the box's prepass with its colour
 * program as before (prepass_alpha 0: the test fails). T3_TEST_STATES=1 prints the states the scene's draws lack.
 * GLES: cc ... -I include -I src test/test_prepass_alpha_gl.c build/test/pptab/pptab_gl.c build/native/libthree.a
 *       -lEGL -lGLESv2 -lz -lm */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "three.h"
#include "gen/programs.h"

#define W 160
#define H 120

extern const t3_gen_table pptab_gl;

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL: "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}
static void missing(void *user, const char *state, const t3_object *o, const t3_material *m) {
  (void)user; (void)o; (void)m;
  if (getenv("T3_TEST_STATES")) printf("%s\n", state);
  failures++;
}

int main(void) {
  if (getenv("T3_TEST_CONTROL")) setenv("T3_TEST_PREPASS_ALPHA_WRONG", "1", 1);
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
  t3_register_program_table(&pptab_gl, NULL);

  /* the box's map: a checker of opaque and cut-out squares */
  uint8_t cut[8 * 8 * 4];
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    cut[i * 4] = 220; cut[i * 4 + 1] = 160; cut[i * 4 + 2] = 90; cut[i * 4 + 3] = on ? 255 : 0;
  }
  t3_texture *holes = t3_data_texture_new(8, 8, cut);
  t3_scene *scene = t3_scene_new();
  t3_camera *cam = t3_perspective_camera_new(45, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0.5f, 3, 5);
  t3_object_look_at(cam, 0, 0.5f, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2);
  t3_object_set_position(sun, 3, 6, 2);
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(10, 10, 1, 1), t3_mesh_standard_material_new(0xb0b0b0));
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_release(floor);
  t3_material *cut_m = t3_mesh_standard_material_new(0xffffff);
  t3_material_set_map(cut_m, holes);
  cut_m->alpha_test = 0.5f;
  cut_m->roughness = 0.4f;
  t3_mesh *box = t3_mesh_new(t3_box_geometry_new(1.6f, 1.6f, 1.6f, 1, 1, 1), cut_m);
  t3_object_set_position(box, 0, 0.9f, 0);
  t3_object_set_rotation(box, 0, 0.5f, 0);
  t3_object_add(&scene->base, box);
  t3_release(box);

  static uint8_t ref[3][W * H * 4], pre[3][W * H * 4];
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_set_missing_hook(r, missing, NULL);
  t3_render_target *rt = t3_render_target_new(W, H, NULL);
  t3_renderer_set_render_target(r, rt);
  for (int f = 0; f < 3; f++) {
    t3_renderer_render(r, scene, cam);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, ref[f]);
  }
  for (int f = 0; f < 3; f++) {
    t3_renderer_render_prepass(r, scene, cam);
    unsigned alpha_draws = t3_renderer_info(r)->prepass_alpha, depth_draws = t3_renderer_info(r)->prepass_depth;
    t3_renderer_set_auto_clear(r, false);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    t3_renderer_set_prepass_loaded(r, true);
    t3_renderer_render(r, scene, cam);
    t3_renderer_set_prepass_loaded(r, false);
    t3_renderer_set_auto_clear(r, true);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pre[f]);
    int d = differ(pre[f], ref[f]);
    if (getenv("T3_TEST_VERBOSE")) fprintf(stderr, "frame %d: %d bytes apart, %u alpha-only and %u depth draws\n", f, d, alpha_draws, depth_draws);
    CHECK(d == 0, "frame %d: the prepass and the colour render over it draw %d bytes apart from the colour render alone", f, d);
    CHECK(alpha_draws == 1, "frame %d: the prepass drew %u meshes with an alpha-only program, 1 expected (the cut box)", f, alpha_draws);
    CHECK(depth_draws == 1, "frame %d: the prepass drew %u meshes with depth programs, 1 expected (the floor)", f, depth_draws);
  }
  /* the cut box shows its holes (the floor seen through them): a picture with no cut would pass the checks above */
  int floor_px = 0, box_px = 0;
  for (int i = 0; i < W * H; i++) {
    const uint8_t *p = ref[0] + i * 4;
    if (p[0] > 40 && abs(p[0] - p[2]) < 12) floor_px++;
    else if (p[0] > p[2] + 30) box_px++;
  }
  CHECK(floor_px > W * H / 6 && box_px > W * H / 20, "the reference lacks the floor or the box (%d floor, %d box pixels)", floor_px, box_px);
  CHECK(differ(ref[0], ref[1]) == 0, "the reference changes between frames");
  CHECK(glGetError() == GL_NO_ERROR, "a GL error");
  t3_renderer_set_render_target(r, NULL);
  t3_release(rt);
  t3_renderer_destroy(r);
  t3_release(cam); t3_release(scene); t3_release(holes);
  if (failures) fprintf(stderr, "%d failure(s)\n", failures);
  else printf("prepass alpha-only programs: ok\n");
  return failures ? 1 : 0;
}
