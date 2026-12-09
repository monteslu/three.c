/* The renderer's scissor box after the embedder moved it: an embedder that turns the GL scissor test itself says so
 * with T3_FORGET_SCISSOR, and may have moved the box while the test was off (a pass of its own that drew in another
 * rectangle and turned the test off again). The next render with the renderer's scissor on sets the renderer's box
 * again, so it draws in its own rectangle, not the embedder's.
 *
 *   EGL_PLATFORM=surfaceless ./build/test/test_scissor_forget   (test/run.sh builds it)
 *
 * Exits 0 when the second render fills the renderer's rectangle and nothing outside it. Control:
 * T3_TEST_SCISSOR_KEEP_BOX=1 trusts the box three.c set last (as before) and must fail. */
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"

#define W 64
#define H 64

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
  GLuint fbo, tex;
  glGenFramebuffers(1, &fbo), glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_set_output_color_space(r, T3_LINEAR_SRGB_COLOR_SPACE);
  t3_renderer_set_framebuffer(r, fbo);
  t3_renderer_set_clear_color(r, 0x000000, 1);
  t3_scene *s = t3_scene_new();
  t3_geometry *g = t3_plane_geometry_new(10, 10, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  t3_mesh *quad = t3_mesh_new(g, m);
  t3_object_add(&s->base, quad);
  t3_camera *cam = t3_orthographic_camera_new(-1, 1, 1, -1, 0.1f, 10);
  t3_object_set_position(cam, 0, 0, 2);
  /* the renderer's rectangle: the left half (y from the top, as setScissor) */
  t3_renderer_set_scissor(r, 0, 0, W / 2, H);
  t3_renderer_set_scissor_test(r, true);
  t3_renderer_render(r, s, cam);
  /* the embedder clears the whole target in a rectangle of its own and turns the test off again */
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glEnable(GL_SCISSOR_TEST);
  glScissor(W / 2, 0, W / 2, H);
  glDisable(GL_SCISSOR_TEST);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  t3_renderer_forget(r, T3_FORGET_SCISSOR);
  t3_renderer_render(r, s, cam);
  unsigned char px[W * H * 4];
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
  int inside = 0, outside = 0;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      bool lit = px[(y * W + x) * 4] > 128;
      if (x < W / 2) inside += lit;
      else outside += lit;
    }
  const char *err = t3_renderer_last_error(r);
  if (err) fprintf(stderr, "renderer: %s\n", err);
  printf("scissor after forget: %d of %d lit inside the renderer's rectangle, %d outside\n", inside, W / 2 * H, outside);
  return inside == W / 2 * H && outside == 0 ? 0 : 1;
}
