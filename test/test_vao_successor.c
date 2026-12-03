/* A renderer made after another one was destroyed in the same GL context draws its first frame as its second and as
 * the first renderer did. Geometries (and InstancedMeshes) keep their VAOs for every renderer of the context, so the
 * second renderer draws from VAOs the first one's programs drew from, and those programs are deleted with it. GL
 * leaves nothing undefined there, but NVIDIA's driver (580.178, 595.112) drew nothing from such a VAO at the next
 * renderer's first frame: an InstancedMesh caster drawn after a plain mesh's lost its shadow (test_cast_memo failed
 * there, 917 texels). three.c makes those VAOs again at their next use (renderer.c vaos_stale).
 *
 * This test models that driver on any GL: it wraps the draw calls (the definitions below take the place of
 * libGLESv2's for libthree.a) and skips a draw from a VAO that was drawn with a program deleted since. The scene: a
 * floor, a sphere and an InstancedMesh of two spheres casting shadows onto it from a directional light.
 * The control (T3_TEST_CONTROL=1: T3_TEST_KEEP_VAOS=1, the VAOs kept as before) must fail.
 *
 * GLES: cc ... -I include -I src test/test_vao_successor.c build/native/libthree.a -lEGL -lGLESv2 -ldl -lz -lm */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "three.h"

#define W 128
#define H 64

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL: "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

/* ── the modelled driver: per VAO the programs drawn through it; a deleted one poisons the VAO ── */
#define MAXV 4096
static struct { GLuint progs[16]; int n; bool poisoned; } vaos[MAXV];
static GLuint cur_vao, cur_prog;
static unsigned skipped;
#define REAL(name, args) static void (*real) args = NULL; if (!real) real = (void (*) args)dlsym(RTLD_NEXT, name)
static void vao_reset(GLuint v) { if (v < MAXV) { vaos[v].n = 0; vaos[v].poisoned = false; } }
void GL_APIENTRY glGenVertexArrays(GLsizei n, GLuint *a) {
  REAL("glGenVertexArrays", (GLsizei, GLuint *));
  real(n, a);
  for (int i = 0; i < n; i++) vao_reset(a[i]);
}
void GL_APIENTRY glDeleteVertexArrays(GLsizei n, const GLuint *a) {
  REAL("glDeleteVertexArrays", (GLsizei, const GLuint *));
  for (int i = 0; i < n; i++) { vao_reset(a[i]); if (a[i] == cur_vao) cur_vao = 0; }
  real(n, a);
}
void GL_APIENTRY glBindVertexArray(GLuint v) {
  REAL("glBindVertexArray", (GLuint));
  cur_vao = v;
  real(v);
}
void GL_APIENTRY glUseProgram(GLuint p) {
  REAL("glUseProgram", (GLuint));
  cur_prog = p;
  real(p);
}
void GL_APIENTRY glDeleteProgram(GLuint p) {
  REAL("glDeleteProgram", (GLuint));
  for (int v = 0; v < MAXV; v++)
    for (int k = 0; k < vaos[v].n; k++) if (vaos[v].progs[k] == p) vaos[v].poisoned = true;
  real(p);
}
/* false: the modelled driver draws nothing */
static bool draws(void) {
  if (!cur_vao || cur_vao >= MAXV) return true;
  if (vaos[cur_vao].poisoned) { skipped++; return false; }
  int k = 0;
  while (k < vaos[cur_vao].n && vaos[cur_vao].progs[k] != cur_prog) k++;
  if (k == vaos[cur_vao].n && k < 16) vaos[cur_vao].progs[vaos[cur_vao].n++] = cur_prog;
  return true;
}
void GL_APIENTRY glDrawElements(GLenum m, GLsizei c, GLenum t, const void *i) {
  REAL("glDrawElements", (GLenum, GLsizei, GLenum, const void *));
  if (draws()) real(m, c, t, i);
}
void GL_APIENTRY glDrawElementsInstanced(GLenum m, GLsizei c, GLenum t, const void *i, GLsizei n) {
  REAL("glDrawElementsInstanced", (GLenum, GLsizei, GLenum, const void *, GLsizei));
  if (draws()) real(m, c, t, i, n);
}
void GL_APIENTRY glDrawArrays(GLenum m, GLint f, GLsizei c) {
  REAL("glDrawArrays", (GLenum, GLint, GLsizei));
  if (draws()) real(m, f, c);
}
void GL_APIENTRY glDrawArraysInstanced(GLenum m, GLint f, GLsizei c, GLsizei n) {
  REAL("glDrawArraysInstanced", (GLenum, GLint, GLsizei, GLsizei));
  if (draws()) real(m, f, c, n);
}

static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H; i++)
    for (int c = 0; c < 3; c++) if (a[i * 4 + c] != b[i * 4 + c]) { n++; break; }
  return n;
}

static t3_scene *scene;
static t3_camera *cam;
static void build(void) {
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, -1, 5, 0.01f);
  t3_object_look_at(cam, -1, 0, 0);
  t3_light *amb = t3_ambient_light_new(0x404040, 1), *sun = t3_directional_light_new(0xffffff, 1.5f);
  t3_object_set_position(sun, 8, 6, 0);
  sun->base.cast_shadow = true;
  sun->shadow->map_width = sun->shadow->map_height = 512;
  t3_object_add(&scene->base, amb); t3_object_add(&scene->base, sun);
  t3_release(amb); t3_release(sun);
  t3_geometry *fg = t3_plane_geometry_new(12, 12, 1, 1), *sg = t3_sphere_geometry_new(0.8f, 32, 16);
  t3_material *fm = t3_mesh_standard_material_new(0xc0c0c0), *bm = t3_mesh_standard_material_new(0xe08040);
  t3_mesh *floor = t3_mesh_new(fg, fm);
  t3_object_set_rotation(floor, -3.141592653589793f / 2, 0, 0);
  floor->base.receive_shadow = true;
  t3_mesh *ball = t3_mesh_new(sg, bm);
  t3_object_set_position(ball, 3, 3, 0);
  ball->base.cast_shadow = true;
  t3_instanced_mesh *im = t3_instanced_mesh_new(sg, bm, 2);
  for (int i = 0; i < 2; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = 4.5f; m.e[13] = 3; m.e[14] = -1 + 2 * i;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;
  t3_object_add(&scene->base, floor); t3_object_add(&scene->base, ball); t3_object_add(&scene->base, im);
  t3_release(floor); t3_release(ball); t3_release(im); t3_release(fg); t3_release(sg); t3_release(fm); t3_release(bm);
}
static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  return r;
}
static void render(t3_renderer *r, uint8_t *px) {
  t3_renderer_render(r, scene, cam);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

int main(void) {
  if (getenv("T3_TEST_CONTROL")) setenv("T3_TEST_KEEP_VAOS", "1", 1);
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

  build();
  static uint8_t a1[W * H * 4], a2[W * H * 4], b1[W * H * 4], b2[W * H * 4];
  t3_renderer *a = renderer();
  render(a, a1);
  render(a, a2);
  { long dark = 0; for (int i = 0; i < W * H; i++) dark += a1[i * 4] < 40; CHECK(dark > 200, "no shadow on the floor (%ld dark texels)", dark); }
  CHECK(differ(a1, a2) == 0, "the first renderer's two frames differ at %d texels", differ(a1, a2));
  t3_renderer_destroy(a);
  t3_renderer *b = renderer();   /* the successor, in the same context */
  render(b, b1);
  render(b, b2);
  int d1 = differ(a2, b1), d2 = differ(a2, b2);
  CHECK(d1 == 0, "the successor's first frame differs from the first renderer's at %d texels (%u draws from VAOs of deleted programs)", d1, skipped);
  CHECK(d2 == 0, "the successor's second frame differs from the first renderer's at %d texels", d2);
  CHECK(skipped == 0, "%u draws went through VAOs whose programs were deleted", skipped);
  t3_renderer_destroy(b);
  t3_release(cam); t3_release(scene);
  if (!failures) puts("test_vao_successor: a renderer after a destroyed one draws its first frame as the first renderer did");
  return failures ? 1 : 0;
}
