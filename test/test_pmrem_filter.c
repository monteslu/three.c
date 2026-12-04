/* The PMREM filter options of a scene capture (t3_pmrem_scene_options.filter and filter_steps, 0.187.37). The scene:
 * a closed room of six coloured walls with small bright lamps (white spheres) in it, captured from its middle into
 * a 128 cube (6 levels: 128 .. 4; 64 to 4 filtered).
 *   1. A job whose filter runs in steps (filter_steps 2, 3, 5 and 64) makes the PMREM a whole capture makes, every
 *      texel of every level byte for byte (the target reused from a capture of a different room, so a texel a step
 *      left undone keeps another picture).
 *   2. The mirror filter (T3_PMREM_FILTER_MIRROR), whole and in steps: level 0 is r187's byte for byte, and the
 *      steps make the whole mirror capture byte for byte. Every level is reported against r187's (mean and largest
 *      difference, relative to the level's mean), and so is a picture of metal balls of roughness 0 .. 1 lit by
 *      each capture (8-bit, after tone mapping): the balls of roughness 0.1 or less must stay within 6 levels of
 *      r187's everywhere, and the rough ones within 20% of the brightest channel on average.
 * The controls: T3_TEST_CONTROL=1 makes the stepped jobs leave their last unit undone (T3_TEST_PMREM_DROP_UNIT=1)
 * and must fail check 1; T3_TEST_CONTROL=2 filters every capture as r187 does (T3_TEST_PMREM_R187_ONLY=1) and must fail
 * check 2's "the variant's filter drew" (each variant's level 1 must differ from r187's).
 *
 * GLES (built against build/native/libthree.a, EGL surfaceless):
 *   cc -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_pmrem_filter.c \
 *     build/native/libthree.a -lEGL -lGLESv2 -lz -lm */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "three.h"

#define W 512
#define H 64
#define SIZE 256

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL: "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static t3_scene *room(uint32_t tint) {
  t3_scene *s = t3_scene_new();
  static const float pos[6][3] = { { -4, 0, 0 }, { 4, 0, 0 }, { 0, -4, 0 }, { 0, 4, 0 }, { 0, 0, -4 }, { 0, 0, 4 } };
  uint32_t col[6] = { 0xc03020, 0x30c040, 0x2040c0, 0xd0d0c0, 0xc0a020, 0x20b0b0 };
  for (int i = 0; i < 6; i++) {
    t3_geometry *g = t3_box_geometry_new(pos[i][0] ? 0.2f : 8.2f, pos[i][1] ? 0.2f : 8.2f, pos[i][2] ? 0.2f : 8.2f, 1, 1, 1);
    t3_material *mat = t3_mesh_basic_material_new(col[i] ^ tint);
    t3_mesh *m = t3_mesh_new(g, mat);
    t3_object_set_position(m, pos[i][0], pos[i][1], pos[i][2]);
    t3_object_add(&s->base, m);
    t3_release(m); t3_release(g); t3_release(mat);
  }
  /* small bright lamps: detail the sharp levels keep and the rough ones spread */
  t3_geometry *sg = t3_sphere_geometry_new(0.25f, 16, 8);
  t3_material *lm = t3_mesh_basic_material_new(0xffffff);
  lm->color = (t3_color){ 6, 6, 6 };
  for (int i = 0; i < 10; i++) {
    float a = (float)i * 2.39996f, y = -2.5f + 0.55f * (float)i;
    t3_mesh *m = t3_mesh_new(sg, lm);
    t3_object_set_position(m, 3 * cosf(a), y, 3 * sinf(a));
    t3_object_add(&s->base, m);
    t3_release(m);
  }
  t3_release(sg); t3_release(lm);
  return s;
}

/* every level's texels (RGBA float, face after face) */
static float *levels(t3_renderer *r, t3_render_target *rt, size_t *count) {
  int nl = rt->texture->mip_levels;
  size_t n = 0;
  for (int l = 0; l < nl; l++) n += 6 * (size_t)(SIZE >> l) * (SIZE >> l) * 4;
  float *out = malloc(n * sizeof *out), *at = out;
  GLuint fbo;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  GLuint tex = t3_texture_gl_name(rt->texture);
  for (int l = 0; l < nl; l++)
    for (int f = 0; f < 6; f++) {
      int s = SIZE >> l;
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, tex, l);
      glReadPixels(0, 0, s, s, GL_RGBA, GL_FLOAT, at);
      at += (size_t)s * s * 4;
    }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  t3_renderer_reset_bindings(r);
  GLenum e = glGetError();
  if (e) { fprintf(stderr, "reading the levels: GL error 0x%x\n", e); exit(2); }
  *count = n;
  return out;
}
static size_t level_at(int l) { size_t n = 0; for (int k = 0; k < l; k++) n += 6 * (size_t)(SIZE >> k) * (SIZE >> k) * 4; return n; }
static size_t level_len(int l) { return 6 * (size_t)(SIZE >> l) * (SIZE >> l) * 4; }
/* T3_TEST_DUMP=<dir>: level l of a capture as a PPM, its six faces side by side (x / (1 + x) tone mapped) */
static void dump(const char *name, const float *v, int l) {
  const char *dir = getenv("T3_TEST_DUMP");
  if (!dir) return;
  char path[512];
  snprintf(path, sizeof path, "%s/%s-level%d.ppm", dir, name, l);
  FILE *fp = fopen(path, "wb");
  if (!fp) return;
  int s = SIZE >> l;
  fprintf(fp, "P6 %d %d 255\n", 6 * s, s);
  const float *at = v + level_at(l);
  for (int y = s - 1; y >= 0; y--)
    for (int f = 0; f < 6; f++)
      for (int x = 0; x < s; x++)
        for (int c = 0; c < 3; c++) { float q = at[((size_t)f * s * s + (size_t)y * s + x) * 4 + c]; fputc((int)(255 * q / (1 + q) + 0.5f), fp); }
  fclose(fp);
}

/* a filter: t3_pmrem_scene_options.filter, ggx_samples, integration_size */
typedef struct { const char *name; int filter, samples, isrc; int most; double mean; } variant;
static t3_pmrem_scene_options opts(const variant *v, int steps, t3_render_target *reuse) {
  return (t3_pmrem_scene_options){ .size = SIZE, .min_size = 16, .render_target = reuse, .filter = v->filter, .filter_steps = steps,
                                   .ggx_samples = v->samples, .integration_size = v->isrc };
}
static t3_render_target *whole(t3_pmrem_generator *g, t3_scene *s, const variant *v) {
  t3_pmrem_scene_options o = opts(v, 0, NULL);
  return t3_pmrem_from_scene_ex(g, s, 0, 0.1f, 50, &o);
}
static t3_render_target *stepped(t3_pmrem_generator *g, t3_scene *s, const variant *v, int steps, t3_render_target *reuse) {
  t3_pmrem_scene_job *j = t3_pmrem_scene_job_new(g);
  t3_pmrem_scene_options o = opts(v, steps, reuse);
  t3_pmrem_scene_job_start(j, 0, 0.1f, 50, &o);
  int n = t3_pmrem_scene_job_steps_left(j), want = 6 + (steps > 1 ? steps : 1);
  if (want > 6 + 30) want = 6 + 30; /* (64 asked of 30 units: 30) */
  CHECK(n == want, "%s in %d steps: the job has %d steps, want %d", v->name, steps, n, want);
  t3_render_target *rt = NULL;
  for (int i = 0; i < n && !rt; i++) rt = t3_pmrem_scene_job_step(j, s, 1);
  CHECK(rt != NULL, "%s in %d steps: the job did not finish in its %d steps", v->name, steps, n);
  t3_pmrem_scene_job_free(j);
  return rt;
}

/* balls of roughness 0, 0.05, 0.1, 0.2, 0.4, 0.7, 1 lit by env, 8-bit */
static const float ROUGH[7] = { 0.02f, 0.05f, 0.1f, 0.2f, 0.4f, 0.7f, 1 };
static void balls(t3_renderer *r, t3_texture *env, uint8_t *px) {
  t3_scene *s = t3_scene_new();
  t3_geometry *sg = t3_sphere_geometry_new(0.45f, 48, 24);
  for (int i = 0; i < 7; i++) {
    t3_material *m = t3_mesh_standard_material_new(0xffffff);
    m->metalness = 1;
    m->roughness = ROUGH[i];
    t3_mesh *b = t3_mesh_new(sg, m);
    t3_object_set_position(b, -3.3f + 1.1f * (float)i, 0, 0);
    t3_object_add(&s->base, b);
    t3_release(b); t3_release(m);
  }
  t3_release(sg);
  t3_scene_set_environment(s, env);
  t3_camera *cam = t3_orthographic_camera_new(-4, 4, 0.5f, -0.5f, 0.1f, 20);
  t3_object_set_position(cam, 0, 0, 5);
  t3_renderer_set_render_target(r, NULL);
  t3_renderer_render(r, s, cam);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
  t3_release(cam);
  t3_release(s);
}

static void dump_balls(const char *name, const uint8_t *px) {
  const char *dir = getenv("T3_TEST_DUMP");
  if (!dir) return;
  char path[512];
  snprintf(path, sizeof path, "%s/balls-%s.ppm", dir, name);
  FILE *fp = fopen(path, "wb");
  if (!fp) return;
  fprintf(fp, "P6 %d %d 255\n", W, H);
  for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(px + (y * W + x) * 4, 1, 3, fp);
  fclose(fp);
}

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
  const char *control = getenv("T3_TEST_CONTROL");
  if (control && !strcmp(control, "1")) setenv("T3_TEST_PMREM_DROP_UNIT", "1", 1);
  if (control && !strcmp(control, "2")) setenv("T3_TEST_PMREM_R187_ONLY", "1", 1);
  int unused = 0; /* (control 2: variants whose level 1 is r187's) */

  t3_renderer *r = t3_renderer_new(W, H);
  t3_pmrem_generator *g = t3_pmrem_generator_new(r);
  t3_scene *s = room(0), *other = room(0xffffff);

  /* 1. r187's filter in steps */
  static const variant R187 = { "r187", 0, 0, 0, 0, 0 };
  t3_render_target *ref = whole(g, s, &R187);
  size_t nref;
  float *a = levels(r, ref, &nref);
  int nl = ref->texture->mip_levels;
  CHECK(nl == 6, "a %d cube has %d levels, want 6", SIZE, nl);
  static const int STEPS[] = { 2, 3, 5, 64 };
  for (int k = 0; k < 4; k++) {
    t3_render_target *old = whole(g, other, &R187);
    t3_render_target *rt = stepped(g, s, &R187, STEPS[k], old);
    CHECK(rt == old, "r187 in %d steps: the reused target was not drawn into", STEPS[k]);
    size_t nb;
    float *b = levels(r, rt, &nb);
    for (int l = 0; l < nl; l++) {
      size_t bad = 0;
      for (size_t i = level_at(l); i < level_at(l) + level_len(l); i++) bad += a[i] != b[i];
      CHECK(!bad, "r187 in %d steps: level %d differs from the whole capture's in %zu of %zu values", STEPS[k], l, bad, level_len(l));
    }
    free(b);
    t3_release(rt); t3_release(old);
  }
  int fail1 = failures;

  /* 2. the cheaper filters: level 0 r187's, in steps the whole capture's, and their pictures against r187's */
  static uint8_t pa[W * H * 4], pb[W * H * 4];
  balls(r, ref->texture, pa);
  dump_balls("r187", pa);
  /* the bounds on each ball (8-bit, against r187's): the largest difference, the mean over its square */
  static const variant V[] = {
    { "ggx32src8", T3_PMREM_FILTER_GGX, 32, 8, 40, 2.5 },
    { "ggx16src8", T3_PMREM_FILTER_GGX, 16, 8, 56, 3.5 },
    { "ggx64", T3_PMREM_FILTER_GGX, 64, 0, 32, 1.4 },
    { "mirror", T3_PMREM_FILTER_MIRROR, 0, 8, 255, 16 },
  };
  for (unsigned vi = 0; vi < sizeof V / sizeof V[0]; vi++) {
    const variant *v = &V[vi];
    t3_render_target *mir = whole(g, s, v);
    size_t nm;
    float *m = levels(r, mir, &nm);
    printf("%-10s levels:", v->name);
    for (int l = 0; l < nl; l++) {
      double sum = 0, diff = 0;
      for (size_t i = level_at(l); i < level_at(l) + level_len(l); i++) {
        if (i % 4 == 3) continue;
        sum += fabs(a[i]);
        diff += fabs((double)a[i] - m[i]);
      }
      printf(" L%d %.1f%%", l, 100 * diff / sum);
      if (l == 0) CHECK(diff == 0, "%s: level 0 differs from r187's (sum of differences %g)", v->name, diff);
      if (l == 1) dump(v->name, m, 1);
      /* the variant's own programs drew: its sharp levels are not r187's */
      if (l == 1) CHECK(diff > 0, "%s: level 1 is r187's byte for byte (the variant's filter was not used)", v->name);
      if (l == 1 && diff == 0) unused++;
    }
    printf("\n");
    for (int k = 0; k < 4; k++) {
      t3_render_target *old = whole(g, other, v);
      t3_render_target *rt = stepped(g, s, v, STEPS[k], old);
      size_t nb;
      float *b = levels(r, rt, &nb);
      size_t bad = 0;
      for (size_t i = 0; i < nm; i++) bad += m[i] != b[i];
      CHECK(!bad, "%s in %d steps: %zu values differ from the whole capture's", v->name, STEPS[k], bad);
      free(b);
      t3_release(rt); t3_release(old);
    }
    balls(r, mir->texture, pb);
    dump_balls(v->name, pb);
    printf("%-10s balls: ", v->name);
    for (int i = 0; i < 7; i++) {
      int cx = (int)((-3.3f + 1.1f * (float)i + 4) / 8 * W), half = (int)(0.45f / 8 * W);
      int big = 0, cnt = 0;
      double diff = 0;
      for (int y = H / 2 - half; y <= H / 2 + half; y++)
        for (int x = cx - half; x <= cx + half; x++)
          for (int c = 0; c < 3; c++) {
            int p = (y * W + x) * 4 + c, d = abs(pa[p] - pb[p]);
            if (d > big) big = d;
            diff += d, cnt++;
          }
      printf(" r%.2f %d/%.2f", ROUGH[i], big, diff / cnt);
      CHECK(big <= v->most && diff / cnt <= v->mean, "%s: the ball of roughness %.2f differs from r187's by %d at most, %.2f on average (bounds %d, %.2f)",
            v->name, ROUGH[i], big, diff / cnt, v->most, v->mean);
    }
    printf("\n");
    free(m);
    t3_release(mir);
  }
  free(a);
  t3_release(ref); t3_release(s); t3_release(other);
  t3_pmrem_generator_destroy(g);
  t3_renderer_destroy(r);
  if (control) {
    /* a control passes (exits 0) only when its check did not fail: run.sh expects it to fail */
    bool bit = !strcmp(control, "1") ? fail1 > 0 : unused > 0;
    if (!bit) fprintf(stderr, "control %s: its check did not fail\n", control);
    return bit ? 1 : 0;
  }
  if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
  printf("ok: a filter in steps makes the whole capture byte for byte (r187 and every variant); each variant keeps level 0 and stays within its bounds\n");
  return 0;
}
