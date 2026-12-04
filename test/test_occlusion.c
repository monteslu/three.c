/* t3_renderer_set_occlusion: a render leaves out the objects whose sphere lies wholly behind the occlusion depth
 * where it falls on screen. A box 10 m in front of the camera (beside 200 still meshes out of view, so the culling
 * arrays are the batched path's): drawn with no occlusion; left out behind a wall of depth 5 m; drawn again when the
 * depth is empty (1e30), when the wall has a hole where the box falls, when the occlusion is for another camera, and
 * when the box is moved in front of the wall (3 m away). The control (T3_TEST_CONTROL=1) gives the wall to another
 * camera where the box must be culled, and must fail. A wide low slab (48 x 1 x 1 m, 100 m away) under the horizon, whose sphere
 * reaches up into texels with nothing drawn (sky): left out by its box behind the wall's lower half, drawn when it is
 * raised into the sky's half or when the lower half is farther than it; T3_TEST_OCCL_BOX=0 (spheres only) keeps it, and must fail. GLES (EGL surfaceless). */
#include <EGL/egl.h>
#include <stdio.h>
#include <stdlib.h>

#include "three.h"

#define S 64
#define D 32

static int fails;
static void check(int ok, const char *what) {
  if (!ok) { printf("test_occlusion: FAIL %s\n", what); fails++; }
}
static unsigned base_calls;
static unsigned draws(t3_renderer *r, t3_scene *s, t3_camera *cam) {
  t3_renderer_render(r, s, cam);
  return t3_renderer_info(r)->calls - base_calls;
}

int main(void) {
  int control = getenv("T3_TEST_CONTROL") != NULL;
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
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
  t3_camera *cam = t3_perspective_camera_new(50, 1, 0.1f, 100), *other = t3_perspective_camera_new(50, 1, 0.1f, 100);
  t3_object_set_position(cam, 0, 0, 10);
  t3_object_look_at(cam, 0, 0, 0);
  t3_object_update_matrix_world(cam, false);
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  t3_object *field = t3_group_new();
  t3_object_add(&s->base, field);
  for (int i = 0; i < 200; i++) {
    t3_mesh *b = t3_mesh_new(g, m);
    t3_object_set_position(b, 1000 + i, 0, 0);
    t3_object_add(field, b);
    t3_release(b);
  }
  t3_renderer_render(r, s, cam);
  base_calls = t3_renderer_info(r)->calls;
  t3_mesh *box = t3_mesh_new(g, m);
  t3_object_add(&s->base, box);
  check(draws(r, s, cam) == 1, "the box drawn with no occlusion");

  static float wall[D * D], empty[D * D], hole[D * D];
  for (int i = 0; i < D * D; i++) wall[i] = 5, empty[i] = 1e30f, hole[i] = 5;
  for (int y = D / 2 - 3; y <= D / 2 + 3; y++) for (int x = D / 2 - 3; x <= D / 2 + 3; x++) hole[y * D + x] = 1e30f;
  t3_occlusion oc = { .camera = cam, .depth = wall, .w = D, .h = D, .eye = { 0, 0, 10 }, .grow = 0.1f, .margin = 0.02f };
  t3_mat4_multiply(&oc.view_proj, &cam->projection_matrix, &cam->matrix_world_inverse);
  t3_renderer_set_occlusion(r, &oc);
  check(draws(r, s, cam) == 0, "behind a wall of depth 5 m: left out");
  unsigned tested, culled;
  t3_renderer_occlusion_stats(r, &tested, &culled);
  check(culled == 1, "the stats count it");
  oc.depth = empty;
  check(draws(r, s, cam) == 1, "an empty depth: drawn");
  oc.depth = hole;
  check(draws(r, s, cam) == 1, "a hole in the wall where it falls: drawn");
  oc.depth = wall;
  oc.camera = other;
  unsigned o = draws(r, s, cam);
  if (control) { oc.camera = cam; check(o == 0, "control: the occlusion of another camera culls the box"); }
  else check(o == 1, "the occlusion of another camera: not applied");
  oc.camera = cam;
  t3_object_set_position(box, 0, 0, 7);   /* 3 m from the eye, in front of the wall */
  check(draws(r, s, cam) == 1, "in front of the wall: drawn");
  /* the slab, 48 x 1 x 1 m and 100 m away (a sphere of 24 m: past the box test's 20), the box out of the way (behind
   * the eye); the camera's far plane moved out to it */
  t3_object_set_position(box, 0, 0, 20);
  cam->far = 1000;
  t3_camera_update_projection_matrix(cam);
  t3_mat4_multiply(&oc.view_proj, &cam->projection_matrix, &cam->matrix_world_inverse);
  static float half[D * D], deep[D * D];
  for (int y = 0; y < D; y++) for (int x = 0; x < D; x++) half[y * D + x] = y < D / 2 ? 1e30f : 5, deep[y * D + x] = y < D / 2 ? 1e30f : 200;
  t3_geometry *sg = t3_box_geometry_new(48, 1, 1, 1, 1, 1);
  t3_mesh *slab = t3_mesh_new(sg, m);
  t3_object_set_position(slab, 0, -10, -90);
  t3_object_add(&s->base, slab);
  oc.depth = half;
  check(draws(r, s, cam) == 0, "a wide low slab behind the lower half of the wall, its sphere in the sky: left out by its box");
  t3_object_set_position(slab, 0, 10, -90);
  check(draws(r, s, cam) == 1, "the slab raised into the sky's half: drawn");
  t3_object_set_position(slab, 0, -10, -90);
  oc.depth = deep;
  check(draws(r, s, cam) == 1, "the slab in front of a lower half 200 m away: drawn");
  t3_object_remove(&s->base, slab);
  t3_release(slab); t3_release(sg);
  t3_renderer_set_occlusion(r, NULL);
  t3_object_set_position(box, 0, 0, 0);
  check(draws(r, s, cam) == 1, "occlusion off: drawn");

  t3_release(box); t3_release(field); t3_release(g); t3_release(m); t3_release(cam); t3_release(other); t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_occlusion: ok");
  return fails ? 1 : 0;
}
