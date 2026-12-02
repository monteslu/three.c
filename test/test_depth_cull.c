/* t3_external_target.cull_projection: a depth render (t3_renderer_render_depth_to) culls its casters by the
 * caller's smaller box (that projection with the camera's view) instead of the camera's own projection. An
 * orthographic camera sees two casters, one each side of its axis: with no cull projection both are drawn; with a
 * box over the right half only the right one; with a box past both, none. The control (T3_TEST_CONTROL=1) passes no cull projection where
 * the box is expected and must fail. GLES (EGL surfaceless). */
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"

#define S 64

static int fails;
static void check(int ok, const char *what) {
  if (!ok) { printf("test_depth_cull: FAIL %s\n", what); fails++; }
}

static unsigned depth_to(t3_renderer *r, t3_scene *s, t3_camera *cam, GLuint fbo, const float *cull) {
  t3_external_target et = { 0 };
  et.color = fbo, et.samples = 1, et.clear_depth = 1, et.w = et.h = S;
  et.cull_projection = cull;
  unsigned before = t3_renderer_info(r)->calls;
  t3_renderer_render_depth_to(r, s, cam, &et);
  return t3_renderer_info(r)->calls - before;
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
  GLuint tex, fbo;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, S, S, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, tex, 0);
  GLenum none = GL_NONE;
  glDrawBuffers(1, &none);
  check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "the depth framebuffer is complete");

  t3_scene *s = t3_scene_new();
  /* an orthographic camera 20 m wide looking down -z from z = 10 */
  t3_camera *cam = t3_orthographic_camera_new(-10, 10, 10, -10, 0.5f, 50);
  t3_object_set_position(cam, 0, 0, 10);
  t3_object_look_at(cam, 0, 0, 0);
  t3_object_update_matrix_world(cam, false);
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *ml = t3_mesh_basic_material_new(0xff0000), *mr = t3_mesh_basic_material_new(0x00ff00);
  t3_mesh *left = t3_mesh_new(g, ml), *right = t3_mesh_new(g, mr);   /* (materials of their own: never one batch) */
  left->base.cast_shadow = right->base.cast_shadow = true;
  t3_object_set_position(left, -5, 0, 0);
  t3_object_set_position(right, 5, 0, 0);
  t3_object_add(&s->base, left);
  t3_object_add(&s->base, right);

  t3_mat4 half, past;
  t3_mat4_make_orthographic(&half, 2, 10, 10, -10, 0.5f, 50);     /* the right half of the camera's view */
  t3_mat4_make_orthographic(&past, -10, 10, 10, -10, 0.5f, 5);     /* the near 5 m: both casters are 10 m away */
  check(depth_to(r, s, cam, fbo, NULL) == 2, "no cull projection: both casters drawn");
  unsigned h = depth_to(r, s, cam, fbo, control ? NULL : half.e);
  check(h == 1, "a box over the right half: only the right caster drawn");
  check(depth_to(r, s, cam, fbo, past.e) == 0, "a box ending before both casters: none drawn");
  check(depth_to(r, s, cam, fbo, NULL) == 2, "the next render without one: both again (the box is per render)");
  /* t3_renderer_render_depth (no target) is unaffected by a cull projection given to an earlier render */
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  unsigned before = t3_renderer_info(r)->calls;
  t3_renderer_render_depth(r, s, cam);
  check(t3_renderer_info(r)->calls - before == 2, "a plain depth render culls by the camera's own projection");

  t3_release(left); t3_release(right); t3_release(g); t3_release(ml); t3_release(mr); t3_release(cam); t3_release(s);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &tex);
  t3_renderer_destroy(r);
  if (!fails) puts("test_depth_cull: ok");
  return fails ? 1 : 0;
}
