/* Extension values set by slot (t3_extension_slot, t3_extension_set_uniform_slot, t3_extension_set_texture_slot) draw
 * what the same values set by name draw. A table of the tests' own (build/test/exttab: the tint example, plain and
 * instanced, and many, 40 uniforms of its own): twelve boxes under tint with a scale of their own, two InstancedMeshes
 * under tint, and two boxes under many in a second scene; a hook sets every value by name on one renderer, by slot on
 * another, and the pictures must be the same byte for byte. Also: a slot is the same number for the same name and 0
 * for no name; a slot the draw's program lacks returns false and calls the miss hook as the name does, as often; an
 * unknown slot number returns false.
 * The control (T3_TEST_CONTROL=1) sets one box's scale by slot to another value and must fail.
 *
 * GLES: cc -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_extension_slots.c build/test/exttab/exttab_gl.c \
 *         build/native/libthree.a -lEGL -lGLESv2 -lz -lm
 * WebGPU: the same with -DT3_WGPU, build/test/exttab/exttab_wgpu.c too, against build/native-wgpu/libthree.a and Dawn.
 * Exits 0 on success, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"

#define W 128
#define H 96

extern const t3_gen_table exttab_gl;
#ifdef T3_WGPU
extern const t3_gen_table exttab_wgpu;
#include <webgpu/webgpu.h>
static WGPUInstance inst;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static int wgpu_errors;
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (wgpu_errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static WGPUDevice dev;
static WGPUQueue queue;
static int setup(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL; int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_HighPerformance };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) return 77;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) return 77;
  queue = wgpuDeviceGetQueue(dev);
  return 0;
}
static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  return r;
}
static void read_frame(t3_renderer *r, uint8_t *px) { t3_renderer_wgpu_read(r, px); }
#define BACKEND "webgpu"
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
static int setup(void) {
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_DEPTH_SIZE, 24, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(d, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(d, surf, surf, ctx)) return fprintf(stderr, "no context\n"), 2;
  return 0;
}
static t3_renderer *renderer(void) { return t3_renderer_new(W, H); }
static void read_frame(t3_renderer *r, uint8_t *px) { (void)r; glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px); }
#define BACKEND "gles"
#endif

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL (" BACKEND "): "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static const float tint[3] = { 1, 0.8f, 0.6f };
static t3_texture *tint_map;
static bool control;
static int misses, slot_misses, bad_slots;
static int s_tint, s_scale, s_map, s_many[40], s_absent;
/* each object's scale and many's values: from the object (its user data) */
static float scale_of(const t3_object *o) { return o && o->user_data ? *(const float *)o->user_data : 1; }
static float many_value(int i, const t3_object *o) { return i == 7 ? 0.6f + 0.2f * scale_of(o) : i % 9 == 3 ? 1.05f : 1; }
static void fill_names(t3_extension_ctx *c, void *user) {
  (void)user;
  const t3_object *o = t3_extension_object(c);
  float s = scale_of(o);
  t3_extension_set_uniform(c, "tint", tint, 3);
  t3_extension_set_uniform(c, "tintScale", &s, 1);
  t3_extension_set_texture(c, "tintMap", tint_map);
  if (!t3_extension_set_uniform(c, "absentValue", &s, 1)) misses++;
}
static void fill_slots(t3_extension_ctx *c, void *user) {
  (void)user;
  const t3_object *o = t3_extension_object(c);
  float s = scale_of(o);
  if (control && o && o->user_data && s > 1.25f && s < 1.35f) s *= 1.5f;   /* (the control: one box's scale is wrong) */
  t3_extension_set_uniform_slot(c, s_tint, tint, 3);
  t3_extension_set_uniform_slot(c, s_scale, &s, 1);
  t3_extension_set_texture_slot(c, s_map, tint_map);
  if (!t3_extension_set_uniform_slot(c, s_absent, &s, 1)) slot_misses++;
  /* slot numbers no name has */
  bad_slots += t3_extension_set_uniform_slot(c, 1000000, &s, 1) + t3_extension_set_uniform_slot(c, 0, &s, 1) +
               t3_extension_set_texture_slot(c, -3, tint_map);
}
static void many_names(t3_extension_ctx *c, void *user) {
  (void)user;
  for (int i = 0; i < 40; i++) {
    char name[16];
    snprintf(name, sizeof name, "many%d", i);
    float v = many_value(i, t3_extension_object(c));
    t3_extension_set_uniform(c, name, &v, 1);
  }
  t3_extension_set_texture(c, "manyMap", tint_map);
}
static void many_slots(t3_extension_ctx *c, void *user) {
  (void)user;
  for (int i = 0; i < 40; i++) {
    float v = many_value(i, t3_extension_object(c));
    t3_extension_set_uniform_slot(c, s_many[i], &v, 1);
  }
  t3_extension_set_texture_slot(c, t3_extension_slot("manyMap"), tint_map);
}
static int hook_misses;
static void miss(void *user, const char *state, const char *name, bool texture) {
  (void)user; (void)state;
  if (!texture && !strcmp(name, "absentValue")) hook_misses++;
}

static t3_scene *scene, *scene2;
static t3_camera *cam;
static void render(t3_renderer *r, t3_scene *s, uint8_t *px) {
  t3_renderer_render(r, s, cam);
#ifdef T3_WGPU
  t3_renderer_wgpu_submit(r);
#endif
  read_frame(r, px);
}
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}

int main(void) {
  control = getenv("T3_TEST_CONTROL") && atoi(getenv("T3_TEST_CONTROL"));
  int st = setup();
  if (st == 77) { puts("test_extension_slots (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
#ifdef T3_WGPU
  t3_register_program_table(&exttab_gl, &exttab_wgpu);
#else
  t3_register_program_table(&exttab_gl, NULL);
#endif
  /* slots: one number a name, 0 for none */
  s_tint = t3_extension_slot("tint");
  s_scale = t3_extension_slot("tintScale");
  s_map = t3_extension_slot("tintMap");
  s_absent = t3_extension_slot("absentValue");
  for (int i = 0; i < 40; i++) { char name[16]; snprintf(name, sizeof name, "many%d", i); s_many[i] = t3_extension_slot(name); }
  CHECK(s_tint > 0 && s_scale > 0 && s_map > 0 && s_tint != s_scale && s_scale != s_map, "slots %d %d %d", s_tint, s_scale, s_map);
  char again[16] = "tintScale";
  CHECK(t3_extension_slot(again) == s_scale, "the same name gave another slot");
  CHECK(t3_extension_slot(NULL) == 0 && t3_extension_slot("") == 0, "a slot for no name");
  CHECK(t3_extension_slot("a_name_far_too_long_for_a_slot_of_an_extension_uniform_value_0123") == 0, "a slot for a 64-character name");
  for (int i = 1; i < 40; i++) CHECK(s_many[i] == s_many[i - 1] + 1 || s_many[i] > 0, "slot many%d", i);

  uint8_t white[4 * 4 * 4], checker[8 * 8 * 4];
  memset(white, 255, sizeof white);
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    checker[i * 4] = on ? 230 : 40; checker[i * 4 + 1] = on ? 200 : 90; checker[i * 4 + 2] = on ? 120 : 220; checker[i * 4 + 3] = 255;
  }
  tint_map = t3_data_texture_new(4, 4, white);
  t3_texture *map = t3_data_texture_new(8, 8, checker);
  t3_texture *texs[2] = { tint_map, map };
  for (int i = 0; i < 2; i++) { texs[i]->mag_filter = T3_LINEAR; texs[i]->min_filter = T3_LINEAR_MIPMAP_LINEAR; texs[i]->generate_mipmaps = true; }

  scene = t3_scene_new();
  cam = t3_perspective_camera_new(40, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0, 4, 9);
  t3_object_look_at(cam, 0, 0, 0);
  t3_light *amb = t3_ambient_light_new(0x404040, 1), *sun = t3_directional_light_new(0xffffff, 1.5f);
  t3_object_set_position(sun, 2, 4, 3);
  t3_object_add(&scene->base, amb); t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_material *mat = t3_mesh_standard_material_new(0xffffff);
  mat->roughness = 0.6f;
  t3_material_set_map(mat, map);
  CHECK(t3_material_set_extension(mat, "tint"), "set_extension(tint)");
  t3_geometry *g = t3_box_geometry_new(0.8f, 0.8f, 0.8f, 1, 1, 1);
  static float scales[16];
  for (int i = 0; i < 12; i++) {
    t3_mesh *b = t3_mesh_new(g, mat);
    scales[i] = 0.5f + 0.1f * (float)i;
    b->base.user_data = &scales[i];
    t3_object_set_position(b, (float)(i % 4) * 1.6f - 2.4f, 0, (float)(i / 4) * 1.6f - 2.4f);
    t3_object_set_rotation(b, 0.3f * (float)i, 0.5f, 0);
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  for (int k = 0; k < 2; k++) {
    t3_instanced_mesh *im = t3_instanced_mesh_new(g, mat, 3);
    scales[12 + k] = 0.7f + 0.4f * (float)k;
    im->mesh.base.user_data = &scales[12 + k];
    for (int i = 0; i < 3; i++) {
      t3_mat4 m;
      t3_mat4_identity(&m);
      m.e[12] = (float)i * 1.2f - 1.2f; m.e[13] = 1.2f + (float)k; m.e[14] = 1;
      t3_instanced_mesh_set_matrix_at(im, i, &m);
    }
    t3_object_add(&scene->base, im);
    t3_release(im);
  }
  scene2 = t3_scene_new();
  t3_object_add(&scene2->base, amb);
  t3_release(amb);
  t3_material *many = t3_mesh_standard_material_new(0xc0d0e0);
  CHECK(t3_material_set_extension(many, "many"), "set_extension(many)");
  for (int i = 0; i < 2; i++) {
    t3_mesh *b = t3_mesh_new(g, many);
    scales[14 + i] = 0.4f + 0.8f * (float)i;
    b->base.user_data = &scales[14 + i];
    t3_object_set_position(b, (float)i * 2 - 1, 0, 2);
    t3_object_add(&scene2->base, b);
    t3_release(b);
  }

  static uint8_t names_a[W * H * 4], names_b[W * H * 4], slots_a[W * H * 4], slots_b[W * H * 4];
  t3_renderer *rn = renderer(), *rs = renderer();
  t3_renderer_set_extension(rn, "tint", fill_names, NULL);
  t3_renderer_set_extension(rn, "many", many_names, NULL);
  t3_renderer_set_extension(rs, "tint", fill_slots, NULL);
  t3_renderer_set_extension(rs, "many", many_slots, NULL);
  t3_renderer_set_extension_miss_hook(rn, miss, NULL);
  t3_renderer_set_extension_miss_hook(rs, miss, NULL);
  for (int f = 0; f < 2; f++) {   /* (twice: the second time each program's slots are already found) */
    render(rn, scene, names_a);
    render(rs, scene, slots_a);
    render(rn, scene2, names_b);
    render(rs, scene2, slots_b);
    CHECK(t3_renderer_info(rn)->skipped == 0 && t3_renderer_info(rs)->skipped == 0, "draws skipped (%s)", t3_renderer_last_error(rs) ? t3_renderer_last_error(rs) : "");
    int d = differ(names_a, slots_a), d2 = differ(names_b, slots_b);
    CHECK(d == 0, "frame %d: tint by slot differs from by name at %d bytes", f, d);
    CHECK(d2 == 0, "frame %d: many by slot differs from by name at %d bytes", f, d2);
  }
  CHECK(misses > 0 && misses == slot_misses, "a value the program lacks: %d false answers by name, %d by slot", misses, slot_misses);
  CHECK(hook_misses == misses + slot_misses, "the miss hook ran %d times for %d misses", hook_misses, misses + slot_misses);
  CHECK(bad_slots == 0, "%d answers for a slot number no name has were not false", bad_slots);
  printf("test_extension_slots (" BACKEND "): %d draws a picture, by name and by slot%s\n", (int)t3_renderer_info(rs)->calls,
         failures ? "" : ", the same pictures, ok");
  return failures ? 1 : 0;
}
