/* An InstancedMesh's culling sphere is checked once a frame when the embedder marks its frames
 * (t3_renderer_begin_frame), not at every render of the frame:
 *  - a change of the instances made between two renders of one frame is followed from the next frame (the second
 *    render keeps the frame's sphere), and at once with no frame marked (every render checks, as before);
 *  - a mesh hidden at the frame's first render and shown before a later render of the same frame is checked at that
 *    render (it was not checked with the others);
 *  - a count change and a new list (an add) are followed the same way;
 *  - the time of a frame of six renders of 3000 instanced meshes with and without frames marked (printed).
 * The control (T3_TEST_INST_PER_PASS=1: every render checks even with frames marked) must fail the in-frame check.
 * GLES (EGL surfaceless). */
#include <EGL/egl.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "three.h"

extern uint32_t t3__frame_mark; /* (src/internal.h: the bench sets frames unmarked again) */

#define W 64
#define H 64

static int fails;
static void check(int ok, const char *what) {
  if (!ok) { printf("test_inst_frame: FAIL %s\n", what); fails++; }
}
static void place(t3_instanced_mesh *im, int i, float x, float y, float z) {
  t3_mat4 m;
  t3_mat4_identity(&m);
  m.e[12] = x; m.e[13] = y; m.e[14] = z;
  t3_instanced_mesh_set_matrix_at(im, i, &m);
  im->instance_matrix->version++;
}
static unsigned base_calls;
static unsigned draws(t3_renderer *r, t3_scene *s, t3_camera *cam) {
  t3_renderer_render(r, s, cam);
  return t3_renderer_info(r)->calls - base_calls;
}
static double now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(void) {
  bool per_pass = getenv("T3_TEST_INST_PER_PASS") != NULL;
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(d, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(d, surf, surf, ctx)) return fprintf(stderr, "no context\n"), 2;

  t3_renderer *r = t3_renderer_new(W, H);
  t3_scene *s = t3_scene_new();
  t3_camera *cam = t3_perspective_camera_new(50, 1, 0.1f, 100);
  t3_object_set_position(cam, 0, 0, 10);
  t3_object_look_at(cam, 0, 0, 0);
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);

  t3_renderer_render(r, s, cam);
  base_calls = t3_renderer_info(r)->calls;
  t3_instanced_mesh *im = t3_instanced_mesh_new(g, m, 1);
  place(im, 0, 0, 0, 0);
  t3_object_add(&s->base, im);

  /* no frame marked: every render follows the instances (as before) */
  check(draws(r, s, cam) == 1, "the instanced mesh in view draws");
  place(im, 0, 500, 0, 0);
  check(draws(r, s, cam) == 0, "no frames marked: moved out of view, culled at the next render");
  place(im, 0, 0, 0, 0);
  check(draws(r, s, cam) == 1, "no frames marked: moved back, drawn at the next render");

  /* frames marked: the frame's first render checks, the others keep its sphere */
  t3_renderer_begin_frame(r);
  check(draws(r, s, cam) == 1, "frame 1: drawn");
  place(im, 0, 500, 0, 0);
  unsigned in_frame = draws(r, s, cam);
  if (per_pass) check(in_frame == 1, "control (every render checks): the in-frame move is culled at once");
  else check(in_frame == 1, "frame 1, second render: the frame's sphere is kept (the move is followed next frame)");
  t3_renderer_begin_frame(r);
  check(draws(r, s, cam) == 0, "frame 2: the move out of view is followed, culled");
  check(draws(r, s, cam) == 0, "frame 2, second render: still culled");
  place(im, 0, 0, 0, 0);
  t3_renderer_begin_frame(r);
  check(draws(r, s, cam) == 1, "frame 3: moved back, drawn");

  /* hidden at the frame's first render, moved and shown before a later render: checked at that render */
  t3_instanced_mesh *im2 = t3_instanced_mesh_new(g, m, 1);
  place(im2, 0, 500, 0, 0);
  t3_object_add(&s->base, im2);
  t3_renderer_begin_frame(r);
  check(draws(r, s, cam) == 1, "frame 4: the second mesh out of view (only the first draws)");
  im2->mesh.base.visible = false;
  t3_renderer_begin_frame(r);
  check(draws(r, s, cam) == 1, "frame 5: the second mesh hidden");
  place(im2, 0, 0, 1, 0);
  im2->mesh.base.visible = true;
  check(draws(r, s, cam) == 2, "frame 5, second render: shown after the frame's check and moved into view: checked, drawn");

  /* a count change within the frame: next frame */
  t3_instanced_mesh *im3 = t3_instanced_mesh_new(g, m, 2);
  place(im3, 0, 500, 0, 0);
  place(im3, 1, 0, -1, 0);
  im3->count = 1;
  t3_object_add(&s->base, im3); /* (a new list: its first render checks every instanced entry) */
  check(draws(r, s, cam) == 2, "the third mesh's counted instance out of view: culled");
  t3_renderer_begin_frame(r);
  check(draws(r, s, cam) == 2, "frame 6: still culled");
  im3->count = 2;
  check(draws(r, s, cam) == (per_pass ? 3u : 2u), "frame 6, second render: the count change is followed next frame");
  t3_renderer_begin_frame(r);
  check(draws(r, s, cam) == 3, "frame 7: the raised count draws the instance in view");

  /* the cost: 3000 instanced meshes out of view, a frame of six renders, frames marked against not */
  t3_object *grove = t3_group_new();
  t3_object_add(&s->base, grove);
  for (int i = 0; i < 3000; i++) {
    t3_instanced_mesh *k = t3_instanced_mesh_new(g, m, 4);
    for (int j = 0; j < 4; j++) place(k, j, 1000.0f + (float)i, (float)j, 0);
    t3_object_add(grove, k);
    t3_release(k);
  }
  /* alternate the two ways over several rounds and keep each one's best (other work on the machine only adds) */
  double ms[2] = { 1e9, 1e9 };
  for (int round = 0; round < 6; round++)
    for (int mode = 0; mode < 2; mode++) {
      t3_renderer_render(r, s, cam);
      double t0 = now_ms();
      for (int f = 0; f < 40; f++) {
        if (mode) t3_renderer_begin_frame(r);
        else t3__frame_mark = 0; /* (frames unmarked: as an embedder that never calls it) */
        for (int p = 0; p < 6; p++) t3_renderer_render(r, s, cam);
      }
      double t = (now_ms() - t0) / 40;
      if (t < ms[mode]) ms[mode] = t;
    }
  printf("test_inst_frame: a frame of 6 renders over 3000 instanced meshes: %.3f ms frames unmarked (every render "
         "checks), %.3f ms frames marked\n", ms[0], ms[1]);

  t3_release(im3);
  t3_release(im2);
  t3_release(im);
  t3_release(g);
  t3_release(m);
  t3_release(cam);
  t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_inst_frame: ok");
  return fails ? 1 : 0;
}
