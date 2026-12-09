/* t3_renderer_cull_ahead: the camera's tests made on another thread while this one draws a shadow map give the render
 * the same lists. A field of 1,200 boxes in front of the camera (some under a hidden group, some on another layer,
 * three levels of an LOD) and four InstancedMeshes of 300 boxes (two of them moving every frame, so the depth render
 * takes their spheres again while the run reads them), behind an occlusion depth with a hole, with a shadow-casting sun;
 * over twelve frames the camera turns and moves, boxes move (some while the run reads them), one is removed and one
 * added, a group is hidden and shown, the depth is set again.
 * Each frame is rendered twice: with nothing ahead (the reference), then with a run on a thread of its own (on every
 * fourth frame kept off the CPU for 20 ms, so the render goes on without it; its tests in
 * parts on three more threads every other frame) started
 * before a depth render through the sun's camera (what the engine draws meanwhile) and waited for by the renderer.
 * The pictures (read back) and the draw and occlusion counts must be the same, and the run's answers must have been
 * read on most frames. The control (T3_TEST_CULL_AHEAD_WRONG=1: every sphere the depth keeps read as hidden) must
 * fail. GLES (EGL surfaceless). */
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "three.h"

#define S 96
#define D 24

static int fails;
static void check(int ok, const char *what, int frame) {
  if (!ok) { printf("test_cull_ahead: FAIL frame %d: %s\n", frame, what); fails++; }
}

static pthread_t th;
static int th_on;
static volatile int th_started, th_ended;
static volatile int th_late;
static void *th_run(void *r) {
  th_started = 1;
  if (th_late) { struct timespec ts = { 0, 20000000 }; nanosleep(&ts, NULL); }   /* (a thread kept off the CPU 20 ms) */
  t3_renderer_cull_ahead_run(r);
  th_ended = 1;
  return NULL;
}
static void th_wait(void *u) {
  (void)u;
  if (th_on) pthread_join(th, NULL);
  th_on = 0;
}

/* the run's tests in parts on three threads of their own (what an engine's job pool gives it) */
struct part { t3_cull_part_fn fn; void *ctx; int b, e; };
static void *part_run(void *p) { struct part *q = p; q->fn(q->b, q->e, q->ctx); return NULL; }
static void pfor(int count, int min, t3_cull_part_fn fn, void *ctx, void *user) {
  (void)min, (void)user;
  pthread_t t[3];
  struct part q[3];
  for (int i = 0; i < 3; i++) {
    q[i] = (struct part){ fn, ctx, count * i / 3, count * (i + 1) / 3 };
    pthread_create(&t[i], NULL, part_run, &q[i]);
  }
  for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
}

static unsigned char px_a[S * S * 4], px_b[S * S * 4];
static void grab(unsigned char *px) { glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, px); }

int main(void) {
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                  EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, S, EGL_HEIGHT, S, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(d, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(d, surf, surf, ctx)) return fprintf(stderr, "no context\n"), 2;

  t3_renderer *r = t3_renderer_new(S, S);
  t3_scene *s = t3_scene_new();
  t3_camera *cam = t3_perspective_camera_new(60, 1, 0.1f, 400);
  t3_camera *sun = t3_orthographic_camera_new(-60, 60, 60, -60, 0.1f, 400);
  t3_object_set_position(sun, 30, 120, 30);
  t3_object_look_at(sun, 0, 0, -40);
  t3_object_update_matrix_world(sun, false);
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *mats[4];
  for (int k = 0; k < 4; k++) mats[k] = t3_mesh_basic_material_new(0x203040u + 0x3f2010u * (unsigned)k);
  t3_object *field = t3_group_new(), *hidden = t3_group_new();
  t3_object_add(&s->base, field);
  t3_object_add(&s->base, hidden);
  t3_mesh *boxes[1200];
  for (int i = 0; i < 1200; i++) {
    t3_mesh *b = t3_mesh_new(g, mats[i & 3]);
    float x = (float)(i % 40) * 2.5f - 50, z = -(float)(i / 40) * 4 - 5, y = (float)((i * 7) % 5) - 2;
    t3_object_set_position(b, x, y, z);
    if (i % 97 == 5) t3_object_set_layers(b, 2);   /* on another layer: not the camera's */
    t3_object_add(i % 11 == 3 ? hidden : field, b);
    boxes[i] = b;
  }
  hidden->visible = false;
  t3_lod *lod = t3_lod_new();
  for (int l = 0; l < 3; l++) {
    t3_mesh *m = t3_mesh_new(g, mats[l]);
    t3_object_set_scale(m, 3, 3, 3);
    t3_lod_add_level(lod, m, 10.0f + 25.0f * (float)l);
    t3_release(m);
  }
  t3_object_set_position(lod, 6, 0, -30);
  t3_object_add(&s->base, lod);
  t3_instanced_mesh *ims[4];
  for (int q = 0; q < 4; q++) {
    ims[q] = t3_instanced_mesh_new(g, mats[q], 300);
    ims[q]->mesh.base.cast_shadow = true;
    for (int j = 0; j < 300; j++) {
      t3_mat4 m;
      t3_mat4_identity(&m);
      m.e[12] = (float)(j % 20) * 2 - 20 + (float)q * 3, m.e[13] = (float)q - 1, m.e[14] = -(float)(j / 20) * 3 - 10 - (float)q * 15;
      t3_instanced_mesh_set_matrix_at(ims[q], j, &m);
    }
    t3_object_add(&s->base, ims[q]);
  }
  /* the occlusion depth: a wall 30 m away with a hole in its middle, for the camera's first position */
  static float wall[D * D];
  for (int y = 0; y < D; y++)
    for (int x = 0; x < D; x++) wall[y * D + x] = (x > D / 3 && x < 2 * D / 3 && y > D / 3 && y < 2 * D / 3) ? 1e30f : 30;
  t3_occlusion oc = { .camera = cam, .depth = wall, .w = D, .h = D, .grow = 0.2f, .margin = 0.02f, .dilate = 1 };

  unsigned used_total = 0;
  int frames_used = 0;
  for (int f = 0; f < 12; f++) {
    /* the frame's changes */
    t3_object_set_position(cam, (float)f * 0.4f - 2, 1, 8 - (float)f * 0.3f);
    t3_object_look_at(cam, (float)f * 0.8f - 4, 0, -60);
    t3_object_update_matrix_world(cam, false);
    if (f == 0 || f == 7) {   /* (frame 7: a new depth while the run tests in parts on three threads) */
      t3_mat4_multiply(&oc.view_proj, &cam->projection_matrix, &cam->matrix_world_inverse);
      oc.eye = t3_v3((float)f * 0.4f - 2, 1, 8 - (float)f * 0.3f);
      t3_renderer_set_occlusion(r, &oc);
    }
    for (int i = f; i < 1200; i += 37) boxes[i]->base.position.y += 0.25f;
    for (int q = 0; q < 2; q++) {   /* two fleets drive on: their spheres are taken again by the next walk */
      for (int j = 0; j < 300; j += 3) ((float *)ims[q]->instance_matrix->array)[j * 16 + 12] += 0.7f;
      ims[q]->instance_matrix->version++;
    }
    if (f == 4) t3_object_remove(field, boxes[40]);
    if (f == 7) t3_object_add(field, boxes[40]);
    if (f == 5) hidden->visible = true;
    if (f == 9) hidden->visible = false;
    t3_object_update_matrix_world(s, false);

    /* the reference (with the boxes that move below where they will be) */
    if (f % 3 == 1) {
      for (int i = 3; i < 1200; i += 29) boxes[i]->base.position.x += 0.5f;
      t3_object_update_matrix_world(s, false);
    }
    t3_renderer_render_depth(r, s, sun);
    t3_renderer_render(r, s, cam);
    unsigned calls_a = t3_renderer_info(r)->calls, ta, ca2;
    t3_renderer_occlusion_stats(r, &ta, &ca2);
    grab(px_a);
    if (f % 3 == 1) {   /* (back where they were before the run starts) */
      for (int i = 3; i < 1200; i += 29) boxes[i]->base.position.x -= 0.5f;
      t3_object_update_matrix_world(s, false);
    }
    /* ahead: the run on a thread while this one draws the sun's depth */
    if (t3_renderer_cull_ahead(r, s, cam, th_wait, f % 2 ? pfor : NULL, NULL)) {
      th_on = 1;
      th_started = th_ended = 0;
      th_late = f % 4 == 2;   /* every fourth frame the run starts late: the render goes on without it, the same picture */
      pthread_create(&th, NULL, th_run, r);
      /* every fourth frame the run ends before this thread goes on (all its answers); else it races the depth render
       * and may be stopped part way by the camera's render (some answers): the same picture either way */
      while (!th_started) {}
      if (f % 4 == 0) while (!th_ended) {}
    }
    /* every third frame boxes move while the run reads them (what a pass between could do): their answers are
     * dropped, the render tests them */
    if (f % 3 == 1) {
      for (int i = 3; i < 1200; i += 29) boxes[i]->base.position.x += 0.5f;
      t3_object_update_matrix_world(s, false);
    }
    t3_renderer_render_depth(r, s, sun);
    t3_renderer_render(r, s, cam);
    unsigned calls_b = t3_renderer_info(r)->calls, tb, cb;
    t3_renderer_occlusion_stats(r, &tb, &cb);
    grab(px_b);
    unsigned st[8];
    t3_renderer_cull_ahead_stats(r, st);
    used_total += st[1];
    frames_used += st[1] > 0;
    check(calls_a == calls_b, "the same draws", f);
    check(ta == tb && ca2 == cb, "the same occlusion counts", f);
    check(!memcmp(px_a, px_b, sizeof px_a), "the same picture", f);
  }
  check(frames_used >= 3 && used_total > 1500, "the run's answers read (at least the frames it ran to its end)", -1);
  printf("test_cull_ahead: answers read %u over %d frames\n", used_total, frames_used);
  t3_renderer_cull_ahead_finish(r);
  for (int q = 0; q < 4; q++) t3_release(ims[q]);
  t3_release(lod); t3_release(field); t3_release(hidden); t3_release(g);
  for (int k = 0; k < 4; k++) t3_release(mats[k]);
  t3_release(cam); t3_release(sun); t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_cull_ahead: ok");
  return fails ? 1 : 0;
}
