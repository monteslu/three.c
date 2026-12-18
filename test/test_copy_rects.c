#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include "three.h"

enum { W = 8, H = 6 };
int main(void) {
  EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(dpy, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(dpy, surf, surf, ctx)) return fprintf(stderr, "no GLES 3 context\n"), 2;
  t3_renderer *r = t3_renderer_new(W, H);
  t3_render_target *src = t3_render_target_new(5, 4, NULL);
  t3_render_target *dst = t3_render_target_new(W, H, NULL);
  t3_renderer_set_render_target(r, dst);
  t3_renderer_set_clear_color(r, 0, 1);
  t3_renderer_clear(r, true, false, false);
  t3_renderer_set_render_target(r, src);
  t3_renderer_set_clear_color(r, 0xff0000, 1);
  t3_renderer_clear(r, true, false, false);
  src->scissor_test = true;
  src->scissor[3] = 1;
  t3_renderer_set_clear_color(r, 0x00ff00, 1);
  t3_renderer_clear(r, true, false, false);
  t3_copy_rect rects[] = { { 1, 0, 3, 2, 4, 3 }, { 0, 2, 0, 0, 2, 1 } };
  assert(t3_renderer_copy_rects(r, src, dst, rects, 2));
  assert(t3_renderer_get_render_target(r) == src);
  assert(!t3_renderer_copy_rects(r, src, src, rects, 1));
  rects[0].dx = 0;
  rects[1].dx = INT_MAX;
  assert(!t3_renderer_copy_rects(r, src, dst, rects, 2));
  t3_renderer_set_render_target(r, dst);
  t3_renderer_clear(r, false, true, false);
  unsigned char rgba[H][W][4];
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  assert(glGetError() == GL_NO_ERROR);
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
    unsigned char *c = rgba[H-1-y][x];
    bool patch = x >= 3 && x < 7 && y >= 2 && y < 5;
    assert(c[0] == ((patch && y > 2) || (y == 0 && x < 2) ? 255 : 0));
    assert(c[1] == (patch && y == 2 ? 255 : 0));
  }
  t3_renderer_set_render_target(r, NULL);
  t3_release(src);
  t3_release(dst);
  t3_renderer_destroy(r);
  eglTerminate(dpy);
  puts("ok   rectangular target copies");
}
