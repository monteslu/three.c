/* The flattened scene's walks skip subtrees with nothing they act on (inert: a skeleton's bones, empty groups, cameras;
 * no mesh, line, point, sprite, light or LOD below) and still find everything else:
 *  - a mesh held by a bone deep in a chain of 200 bones is drawn by the colour render and by a depth pass;
 *  - a point light under a bone lights the ground (its pixel is lit);
 *  - a skinned mesh whose bones sit under it draws and its skeleton updates;
 *  - 3000 empty groups and a camera with nothing under it change no draw count;
 *  - hiding the bone above the held mesh hides it (an inert-looking parent is still read when it holds something).
 * The control (T3_TEST_FLAT_INERT=2: every bone's subtree skipped, the meshes and lights a bone holds too) must fail.
 * GLES (EGL surfaceless). */
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>

#include "three.h"

#define W 64
#define H 64

static int fails;
static void check(int ok, const char *what) {
  if (!ok) { printf("test_flat_inert: FAIL %s\n", what); fails++; }
}
static void check_n(unsigned got, unsigned want, const char *what) {
  if (got != want) { printf("test_flat_inert: FAIL %s (%u draws, not %u)\n", what, got, want); fails++; }
}

/* (a render counts its own draws from 0) */
static unsigned draws(t3_renderer *r, t3_scene *s, t3_camera *cam) {
  t3_renderer_render(r, s, cam);
  return t3_renderer_info(r)->calls;
}
static unsigned depth_draws(t3_renderer *r, t3_scene *s, t3_camera *cam) {
  unsigned before = t3_renderer_info(r)->calls;
  t3_renderer_render_depth(r, s, cam);
  return t3_renderer_info(r)->calls - before;
}
/* the red channel at (x, y) of the last colour render */
static int red_at(int x, int y) {
  unsigned char px[4] = { 0, 0, 0, 0 };
  glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
  return px[0];
}

int main(void) {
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
  t3_geometry *box = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *white = t3_mesh_basic_material_new(0xffffff);

  /* the ground: lit only by the point light under the bones (no ambient), in the lower left quarter of the view */
  t3_geometry *plane = t3_plane_geometry_new(4, 4, 1, 1);
  t3_material *lambert = t3_mesh_lambert_material_new(0xffffff);
  t3_mesh *ground = t3_mesh_new(plane, lambert);
  t3_object_set_position(ground, -2.5f, -2.5f, 0);
  t3_object_add(&s->base, ground);
  t3_object_remove(&s->base, ground);
  unsigned none = draws(r, s, cam);   /* (the render's own draws: the output pass) */
  t3_object_add(&s->base, ground);
  unsigned base = draws(r, s, cam);
  check_n(base, none + 1, "the ground draws");
  check(red_at(W / 4, H / 4) == 0, "the ground is black with no light");

  /* inert subtrees: 3000 empty groups (a chain and a fan) and a camera with nothing under it */
  t3_object *empty = t3_group_new();
  t3_object_add(&s->base, empty);
  t3_object *at = empty;
  for (int i = 0; i < 1000; i++) {
    t3_object *g = t3_group_new();
    t3_object_add(at, g);
    t3_object *leaf = t3_group_new();
    t3_object_add(at, leaf);
    t3_object *leaf2 = t3_group_new();
    t3_object_add(leaf, leaf2);
    t3_release(leaf2);
    t3_release(leaf);
    t3_release(g);
    at = g;
  }
  t3_camera *other = t3_perspective_camera_new(40, 1, 0.1f, 10);
  t3_object_add(&s->base, other);
  check_n(draws(r, s, cam), base, "3000 empty groups and a camera draw nothing");

  /* a chain of 200 bones; bone 150 holds a box in view and bone 120 a point light over the ground */
  t3_object *rig = t3_group_new();
  t3_object_add(&s->base, rig);
  t3_object *bones[200];
  at = rig;
  for (int i = 0; i < 200; i++) {
    bones[i] = t3_bone_new();
    t3_object_add(at, bones[i]);
    at = bones[i];
  }
  t3_mesh *held = t3_mesh_new(box, white);
  held->base.cast_shadow = true;
  t3_object_set_position(held, 2, 2, 0);
  t3_object_add(bones[150], held);
  t3_light *lamp = t3_point_light_new(0xffffff, 40, 0, 2);
  t3_object_set_position(lamp, -2.5f, -2.5f, 1.5f);
  t3_object_add(bones[120], lamp);
  check_n(draws(r, s, cam), base + 1, "the mesh a bone 150 deep holds draws");
  check(red_at(W / 4, H / 4) > 0, "the light a bone holds lights the ground");
  check(depth_draws(r, s, cam) == 1, "a depth pass draws the caster a bone holds");
  bones[140]->visible = false;
  check_n(draws(r, s, cam), base, "a hidden bone above it hides it");
  bones[140]->visible = true;
  check_n(draws(r, s, cam), base + 1, "shown again");

  /* a skinned mesh with its bones under it: drawn, its skeleton updated by the render */
  t3_object *sb[3];
  for (int i = 0; i < 3; i++) sb[i] = t3_bone_new();
  t3_object_add(sb[0], sb[1]);
  t3_object_add(sb[1], sb[2]);
  t3_skeleton *sk = t3_skeleton_new(sb, 3, NULL);
  t3_material *m2 = t3_mesh_basic_material_new(0x00ff00);
  t3_skinned_mesh *sm = t3_skinned_mesh_new(box, m2);
  t3_object_set_position(sm, 2, -2, 0);
  t3_skinned_mesh_bind(sm, sk, NULL);
  t3_object_add(&s->base, sm);
  t3_object_add(&sm->mesh.base, sb[0]);
  unsigned f0 = sk->frame;
  check_n(draws(r, s, cam), base + 2, "the skinned mesh draws");
  check(sk->frame != f0, "its skeleton was updated by the render");

  for (int i = 0; i < 3; i++) t3_release(sb[i]);
  for (int i = 0; i < 200; i++) t3_release(bones[i]);
  t3_release(sm); t3_release(sk); t3_release(m2);
  t3_release(held); t3_release(lamp); t3_release(rig); t3_release(empty); t3_release(other);
  t3_release(ground); t3_release(plane); t3_release(lambert);
  t3_release(box); t3_release(white); t3_release(cam); t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_flat_inert: ok");
  return fails ? 1 : 0;
}
