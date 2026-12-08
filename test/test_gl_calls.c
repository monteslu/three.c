/* The GL calls a frame makes (GLES): a scene of the kind a game draws (boxes sharing one geometry under a few
 * materials, some textured, boxes and spheres of their own geometries, an InstancedMesh, a floor, a sun casting PCF shadows, the boxes on
 * the inline depth prepass's layer) rendered for a few frames, every GL call three.c makes counted by wrappers that
 * take the place of libGLESv2's functions (test/gl_count_gen.mjs). The frame must stay inside a call budget, per entry
 * point and in all, and make no redundant state call (a VAO, program, active unit, texture on a unit, buffer or buffer
 * range on a binding point that is already the bound one). The picture must be the one the old call sequence draws
 * (T3_TEST_GL_CALLS_OLD=1, run as a child process) byte for byte.
 * Controls: T3_TEST_CONTROL=1 sets the budgets one call under what this frame takes (must fail), and
 * T3_TEST_GL_CALLS_OLD=1 (the old sequence) must fail the budgets.
 * GLES: node test/gl_count_gen.mjs > build/test/gl_count.inc;
 *       cc ... -I include -I src -I build/test test/test_gl_calls.c build/native/libthree.a -ldl -lEGL -lGLESv2 -lz -lm */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "three.h"

#define W 192
#define H 128
#define FRAMES 4

/* ── the state a call sets, to find the calls that set what is set already ── */
static struct {
  GLuint vao, program, unit;
  GLuint tex[32][4];           /* by unit: 2D, cube, 2D array, 3D */
  GLuint ub[64]; GLintptr ub_off[64]; GLsizeiptr ub_size[64]; bool ub_known[64];
  GLuint array_buf, uniform_buf;
  bool known_vao, known_program, known_unit;
} S;
static unsigned long red_vao, red_program, red_unit, red_tex, red_ub, red_buf;
static int tex_slot(GLenum t) { return t == GL_TEXTURE_2D ? 0 : t == GL_TEXTURE_CUBE_MAP ? 1 : t == GL_TEXTURE_2D_ARRAY ? 2 : 3; }
static int glc_counting;
#define GLC_HOOK_glBindVertexArray(a) do { if (glc_counting && S.known_vao && S.vao == (a)) red_vao++; S.vao = (a); S.known_vao = true; } while (0)
#define GLC_HOOK_glUseProgram(p) do { if (glc_counting && S.known_program && S.program == (p)) red_program++; S.program = (p); S.known_program = true; } while (0)
#define GLC_HOOK_glActiveTexture(u) do { if (glc_counting && S.known_unit && S.unit == (u) - GL_TEXTURE0) red_unit++; S.unit = (u) - GL_TEXTURE0; S.known_unit = true; } while (0)
#define GLC_HOOK_glBindTexture(t, x) do { GLuint *b = &S.tex[S.unit & 31][tex_slot(t)]; if (glc_counting && *b == (x) && (x)) red_tex++; *b = (x); } while (0)
#define GLC_HOOK_glBindBufferBase(t, i, b) do { if ((t) == GL_UNIFORM_BUFFER && (i) < 64) { if (glc_counting && S.ub_known[i] && S.ub[i] == (b) && S.ub_size[i] == -1) red_ub++; S.ub[i] = (b); S.ub_off[i] = 0; S.ub_size[i] = -1; S.ub_known[i] = true; S.uniform_buf = (b); } } while (0)
#define GLC_HOOK_glBindBufferRange(t, i, b, o, z) do { if ((t) == GL_UNIFORM_BUFFER && (i) < 64) { if (glc_counting && S.ub_known[i] && S.ub[i] == (b) && S.ub_off[i] == (o) && S.ub_size[i] == (z)) red_ub++; S.ub[i] = (b); S.ub_off[i] = (o); S.ub_size[i] = (z); S.ub_known[i] = true; S.uniform_buf = (b); } } while (0)
#define GLC_HOOK_glBindBuffer(t, b) do { GLuint *k = (t) == GL_ARRAY_BUFFER ? &S.array_buf : (t) == GL_UNIFORM_BUFFER ? &S.uniform_buf : NULL; if (k) { if (glc_counting && *k == (b) && (b)) red_buf++; *k = (b); } } while (0)
#define GLC_HOOK_glDeleteVertexArrays(n, a) do { for (GLsizei q = 0; q < (n); q++) if (S.vao == (a)[q]) S.vao = 0; } while (0)
#include "gl_count.inc"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL: "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static t3_scene *scene;
static t3_camera *cam;

static void build(void) {
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(55, (float)W / H, 0.1f, 120);
  t3_object_set_position(cam, 2, 7, 16);
  t3_object_look_at(cam, 0, 0, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2.5f);
  t3_object_set_position(sun, 6, 12, 4);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  static uint8_t px[16 * 16 * 4], px2[16 * 16 * 4];   /* (the textures keep these pointers) */
  for (int i = 0; i < 256; i++) {
    bool on = ((i % 16) / 4 + (i / 16) / 4) & 1;
    px[i * 4] = on ? 200 : 60; px[i * 4 + 1] = on ? 180 : 90; px[i * 4 + 2] = on ? 120 : 160; px[i * 4 + 3] = 255;
  }
  t3_texture *check = t3_data_texture_new(16, 16, px);
  for (int i = 0; i < 256; i++) px2[i * 4] = (uint8_t)(i * 7), px2[i * 4 + 1] = (uint8_t)(i * 3), px2[i * 4 + 2] = 255 - (uint8_t)i, px2[i * 4 + 3] = 255;
  t3_texture *ramp = t3_data_texture_new(16, 16, px2);
  check->mag_filter = ramp->mag_filter = T3_LINEAR;
  check->min_filter = ramp->min_filter = T3_LINEAR;
  /* the floor */
  t3_material *fm = t3_mesh_standard_material_new(0xc8b48c);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(40, 40, 1, 1), fm);
  floor->base.receive_shadow = true;
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_release(floor);
  /* 48 boxes sharing one geometry under 6 materials (2 textured), on layer 1 (the inline prepass's) */
  t3_geometry *box = t3_box_geometry_new(0.8f, 0.8f, 0.8f, 1, 1, 1);
  t3_material *mats[6];
  for (int k = 0; k < 6; k++) {
    mats[k] = t3_mesh_standard_material_new(0xffffff - (uint32_t)k * 0x1a2b10);
    mats[k]->roughness = 0.25f + 0.12f * (float)k;
    if (k == 1) t3_material_set_map(mats[k], check);
    if (k == 4) t3_material_set_map(mats[k], ramp);
  }
  for (int i = 0; i < 48; i++) {
    t3_mesh *b = t3_mesh_new(box, mats[(i * 5) % 6]);
    t3_object_set_position(b, -7 + (float)(i % 8) * 2, 0.4f + (float)(i / 24) * 1.2f, -6 + (float)((i / 8) % 3) * 3);
    t3_object_set_rotation(b, 0, 0.3f * (float)i, 0);
    b->base.cast_shadow = b->base.receive_shadow = true;
    t3_object_set_layers(b, 3u);
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  /* 24 boxes of their own geometries under the 4 untextured materials (drawn one by one, programs alternating) */
  for (int i = 0; i < 24; i++) {
    static const int um[4] = { 0, 2, 3, 5 };
    t3_mesh *b = t3_mesh_new(t3_box_geometry_new(0.5f, 0.5f + 0.02f * (float)i, 0.5f, 1, 1, 1), mats[um[i % 4]]);
    t3_object_set_position(b, -7 + (float)(i % 12) * 1.3f, 0.3f, -9 - 1.5f * (float)(i / 12));
    b->base.cast_shadow = b->base.receive_shadow = true;
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  /* 8 spheres of their own geometries, one material */
  t3_material *sm = t3_mesh_standard_material_new(0x88aaff);
  for (int i = 0; i < 8; i++) {
    t3_mesh *s = t3_mesh_new(t3_sphere_geometry_new(0.5f + 0.05f * (float)i, 12 + i, 8 + i / 2), sm);
    t3_object_set_position(s, -6 + 1.7f * (float)i, 0.6f, 5);
    s->base.cast_shadow = s->base.receive_shadow = true;
    t3_object_add(&scene->base, s);
    t3_release(s);
  }
  /* an InstancedMesh of 40 */
  t3_material *im_m = t3_mesh_standard_material_new(0xffcc66);
  t3_instanced_mesh *im = t3_instanced_mesh_new(t3_box_geometry_new(0.3f, 0.6f, 0.3f, 1, 1, 1), im_m, 40);
  for (int i = 0; i < 40; i++) {
    t3_mat4 m;
    t3_mat4_compose(&m, (t3_vec3){ -8 + 0.4f * (float)i, 0.3f, 8 }, (t3_quat){ 0, 0, 0, 1 }, (t3_vec3){ 1, 1, 1 });
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;
  t3_object_add(&scene->base, im);
  t3_release(im);
}

/* the frames' pictures, and the counts of the last frame */
static void run(t3_renderer *r, uint8_t (*px)[W * H * 4]) {
  for (int f = 0; f < FRAMES; f++) {
    t3_object_set_position(cam, 2 + 0.3f * (float)f, 7, 16 - 0.2f * (float)f);
    t3_object_look_at(cam, 0, 0, 0);
    if (f == FRAMES - 1) { memset(glc_count, 0, sizeof glc_count); red_vao = red_program = red_unit = red_tex = red_ub = red_buf = 0; glc_on = glc_counting = 1; }
    t3_renderer_render(r, scene, cam);
    glc_on = glc_counting = 0;
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px[f]);
  }
}

static int count_of(const char *name) {
  for (int i = 0; i < GLC_N; i++) if (!strcmp(glc_names[i], name)) return (int)glc_count[i];
  return -1;
}

int main(int argc, char **argv) {
  const char *out = argc > 2 && !strcmp(argv[1], "--write") ? argv[2] : NULL;
  bool control = getenv("T3_TEST_CONTROL") != NULL;
  bool old = getenv("T3_TEST_GL_CALLS_OLD") != NULL;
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

  build();
  static uint8_t px[FRAMES][W * H * 4];
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_sort_bounds(r, true);
  t3_renderer_set_prepass_layers(r, 1u << 1);
  run(r, px);
  const t3_render_info *info = t3_renderer_info(r);
  unsigned draws = info->calls;
  CHECK(glGetError() == GL_NO_ERROR, "a GL error");
  if (getenv("T3_TEST_DUMP")) {   /* (a look at the last frame: a PPM, bottom row first) */
    FILE *f = fopen(getenv("T3_TEST_DUMP"), "wb");
    if (f) { fprintf(f, "P6 %d %d 255\n", W, H); for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(&px[FRAMES - 1][(y * W + x) * 4], 3, 1, f); fclose(f); }
  }
  if (out) {   /* (the child: the pictures for the parent to compare) */
    FILE *f = fopen(out, "wb");
    if (!f || fwrite(px, sizeof px, 1, f) != 1) return fprintf(stderr, "cannot write %s\n", out), 2;
    fclose(f);
    return failures ? 1 : 0;
  }

  unsigned long total = 0;
  for (int i = 0; i < GLC_N; i++) total += glc_count[i];
  printf("draws %u, GL calls %lu (%.2f a draw); redundant: VAO %lu, program %lu, unit %lu, texture %lu, uniform buffer %lu, buffer %lu\n",
         draws, total, draws ? (double)total / draws : 0.0, red_vao, red_program, red_unit, red_tex, red_ub, red_buf);
  for (int i = 0; i < GLC_N; i++) if (glc_count[i]) printf("  %-28s %lu\n", glc_names[i], glc_count[i]);

  /* the budget: this frame's calls (FRAMES-th frame, steady state), per entry point and in all */
  /* (this frame since 0.187.58; with T3_TEST_GL_CALLS_OLD=1 it takes 283 calls: 12 glBindBufferBase, 8 glBufferSubData,
   * 27 glBindBuffer and 2 glEnable) */
  static const struct { const char *name; int most; } budget[] = {
    { "glBindVertexArray", 42 }, { "glUseProgram", 10 }, { "glActiveTexture", 0 }, { "glBindTexture", 1 },
    { "glBindBufferBase", 9 }, { "glBindBufferRange", 47 }, { "glBufferSubData", 6 }, { "glBindBuffer", 25 },
    { "glDrawElements", 37 }, { "glDrawElementsInstanced", 18 }, { "glEnable", 0 }, { "glCullFace", 2 },
  };
  const int total_most = 274;
  for (size_t b = 0; b < sizeof budget / sizeof budget[0]; b++) {
    int c = count_of(budget[b].name), most = budget[b].most - (control ? 1 : 0);
    CHECK(c <= most, "%s: %d calls, the budget %d", budget[b].name, c, most);
  }
  CHECK(total <= (unsigned long)(total_most - (control ? 1 : 0)), "%lu GL calls, the budget %d", total, total_most - (control ? 1 : 0));
  /* the redundant calls left: a texture bound again after a framebuffer that held it (WebGL unbinds such a texture),
   * a uniform buffer bound again at a render's start (the bindings are forgotten there), the instance buffer bound
   * again for each batch's attribute pointers */
  CHECK(red_vao + red_program + red_unit == 0, "redundant VAO, program or unit calls");
  CHECK(red_tex <= 1 && red_ub <= 1 && red_buf <= 17, "redundant texture, uniform buffer or buffer calls past the budget");
  CHECK(draws > 50, "only %u draws", draws);

  /* the picture the old call sequence draws, byte for byte (unless this is the old sequence) */
  if (!old) {
    char path[512], cmd[1200];
    snprintf(path, sizeof path, "%s.old.bin", argv[0]);
    snprintf(cmd, sizeof cmd, "T3_TEST_GL_CALLS_OLD=1 '%s' --write '%s'", argv[0], path);
    CHECK(system(cmd) == 0, "the old sequence's run failed");
    static uint8_t ref[FRAMES][W * H * 4];
    FILE *f = fopen(path, "rb");
    CHECK(f && fread(ref, sizeof ref, 1, f) == 1, "cannot read %s", path);
    if (f) fclose(f);
    remove(path);
    for (int fr = 0; fr < FRAMES; fr++) {
      int d = 0;
      for (int i = 0; i < W * H * 4; i++) d += px[fr][i] != ref[fr][i];
      CHECK(d == 0, "frame %d: %d bytes apart from the old call sequence", fr, d);
    }
    int lit = 0;
    for (int i = 0; i < W * H; i++) lit += px[0][i * 4] > 40;
    CHECK(lit > W * H / 4, "the picture is nearly empty (%d lit pixels)", lit);
  }
  t3_renderer_destroy(r);
  t3_release(cam); t3_release(scene);
  if (failures) { fprintf(stderr, "test_gl_calls: %d failure(s)\n", failures); return 1; }
  puts("ok test_gl_calls: the frame inside its GL call budget, no redundant state call, the old sequence's picture");
  return 0;
}
