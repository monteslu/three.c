/* Round-trip a binary between independent renderers and compare actual pixels. */
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "three.h"
#define W 64
#define H 64

typedef struct {
  char *vs, *fs;
  GLenum fmt;
  GLsizei len;
  void *bytes;
} entry;
typedef struct { entry entries[16]; int lookups, prepared, stored, hits; } cache;

static unsigned load(void *user, const char *vs, const char *fs) {
  cache *c = user;
  c->lookups++;
  for (int i = 0; i < c->stored; i++) {
    entry *e = &c->entries[i];
    if (strcmp(e->vs, vs) || strcmp(e->fs, fs)) continue;
    GLuint p = glCreateProgram();
    glProgramBinary(p, e->fmt, e->bytes, e->len);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    assert(ok);
    c->hits++;
    return p;
  }
  return 0;
}

static void prepare(void *user, unsigned p) {
  ((cache *)user)->prepared++;
  glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
}

static void store(void *user, const char *vs, const char *fs, unsigned p) {
  cache *c = user;
  assert(c->stored < 16);
  entry *e = &c->entries[c->stored++];
  e->vs = strdup(vs);
  e->fs = strdup(fs);
  GLint n = 0;
  glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &n);
  assert(n > 0);
  e->bytes = malloc(n);
  glGetProgramBinary(p, n, &e->len, &e->fmt, e->bytes);
  assert(e->len > 0);
}

static void draw(cache *c, unsigned char *pixels, bool disable) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_gl_program_cache callbacks = { c, load, prepare, store };
  t3_renderer_set_gl_program_cache(r, &callbacks);
  memset(&callbacks, 0, sizeof callbacks);
  if (disable) t3_renderer_set_gl_program_cache(r, NULL);
  t3_scene *s = t3_scene_new();
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xff1000);
  t3_mesh *box = t3_mesh_new(g, m);
  t3_object_add(&s->base, box);
  t3_camera *cam = t3_perspective_camera_new(50, 1, 0.1f, 20);
  t3_object_set_position(cam, 0, 0, 4);
  t3_renderer_render(r, s, cam);
  assert(!t3_renderer_last_error(r));
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  assert(glGetError() == GL_NO_ERROR);
  t3_release(box); t3_release(m); t3_release(g); t3_release(cam); t3_release(s);
  t3_renderer_destroy(r);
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
  GLint formats = 0;
  glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
  if (!formats) return puts("no GL program binary format, skipped"), 0;
  cache c = { 0 };
  unsigned char cold[W*H*4], warm[W*H*4];
  draw(&c, cold, false);
  assert(c.stored > 0 && c.prepared == c.stored);
  int stores = c.stored, calls = c.lookups, hits = c.hits;
  assert(cold[(H/2*W+W/2)*4] > 200 && cold[0] < 100);
  draw(&c, warm, false);
  assert(c.hits == hits + calls && c.stored == stores && c.prepared == stores);
  assert(!memcmp(cold, warm, sizeof cold));
  calls = c.lookups;
  draw(&c, warm, true);
  assert(c.lookups == calls && !memcmp(cold, warm, sizeof cold));
  for (int i = 0; i < c.stored; i++) {
    free(c.entries[i].vs); free(c.entries[i].fs); free(c.entries[i].bytes);
  }
  printf("test_gl_program_cache: %d binary hits, identical pixels\n", c.hits);
  return 0;
}
