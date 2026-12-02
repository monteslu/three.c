/* TSL cameraPosition (r187's render-group uniform: the camera's world position) in an extension program, on GLES and
 * WebGPU. test/extensions/campos.mjs (table campostab: basic+xcampos, lambert+xcampos, lambert+lmap+xcampos) colours
 * a plane filling the view by cameraPosition * 0.1 (Basic's colour; Lambert's emissive, in a scene with no light,
 * plain and with a black light map); the camera sits at (5, 2, 8) looking at the plane, so the picture is rgb (0.5,
 * 0.2, 0.8) in linear, (188, 124, 231) once encoded to sRGB, on all three. Before 0.187.27 the capture stopped ("render.cameraPosition ... have no
 * property") unless the state had transmission. The control (T3_TEST_CONTROL=1) expects the camera at (8, 2, 5) and
 * must fail.
 * GLES:   cc ... test/test_camera_position.c build/test/campostab/campostab_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm
 * WebGPU: cc -DT3_WGPU ... test/test_camera_position.c build/test/campostab/campostab_wgpu.c build/native-wgpu/libthree.a ...
 * Exits 0 on success, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"


#define W 16
#define H 16

#ifdef T3_WGPU
#include <webgpu/webgpu.h>
extern const t3_gen_table campostab_wgpu;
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
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower, .featureLevel = WGPUFeatureLevel_Compatibility };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) return 77;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) return 77;
  queue = wgpuDeviceGetQueue(dev);
  t3_register_program_table(NULL, &campostab_wgpu);
  return 0;
}
static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  return r;
}
static void read_frame(t3_renderer *r, uint8_t *px) { t3_renderer_wgpu_submit(r); t3_renderer_wgpu_read(r, px); }
/* the WebGPU canvas is stored top row first */
static int row(int y_up) { return H - 1 - y_up; }
#define BACKEND "webgpu"
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
extern const t3_gen_table campostab_gl;
static int setup(void) {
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
  t3_register_program_table(&campostab_gl, NULL);
  return 0;
}
static t3_renderer *renderer(void) { return t3_renderer_new(W, H); }
static void read_frame(t3_renderer *r, uint8_t *px) { (void)r; glBindFramebuffer(GL_FRAMEBUFFER, 0); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px); }
static int row(int y_up) { return y_up; }
#define BACKEND "gles"
#endif

static void fill(t3_extension_ctx *c, void *u) { (void)c; (void)u; }

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_camera_position (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  bool control = getenv("T3_TEST_CONTROL") != NULL;
  bool all_ok = true;
  /* Basic (the colour), Lambert and Lambert with a light map (the emissive: a lit program, unlit here) */
  static const char *kinds[3] = { "basic", "lambert", "lambert+lmap" };
  static const uint8_t black[4] = { 0, 0, 0, 255 };
  for (int k = 0; k < 3; k++) {
    t3_renderer *r = renderer();
    t3_renderer_set_extension(r, "campos", fill, NULL);
    t3_renderer_set_clear_color(r, 0x000000, 1);
    t3_camera *cam = t3_perspective_camera_new(30, 1, 0.1f, 100);
    t3_object_set_position(cam, 5, 2, 8);
    t3_object_look_at(cam, 5, 2, 0);
    t3_scene *scene = t3_scene_new();
    t3_material *m = k == 0 ? t3_mesh_basic_material_new(0xffffff) : t3_mesh_lambert_material_new(0xffffff);
    if (k > 0) m->emissive = (t3_color){ 1, 1, 1 };
    if (k == 2) m->light_map = t3_data_texture_new(1, 1, black);
    if (!t3_material_set_extension(m, "campos")) return fprintf(stderr, "no extension campos\n"), 2;
    t3_mesh *p = t3_mesh_new(t3_plane_geometry_new(40, 40, 1, 1), m);
    t3_object_set_position(p, 5, 2, 0);
    t3_object_add(&scene->base, p);
    static uint8_t px[W * H * 4];
    t3_renderer_render(r, scene, cam);
    read_frame(r, px);
    if (t3_renderer_info(r)->skipped) fprintf(stderr, "renderer skipped: %s\n", t3_renderer_last_error(r) ? t3_renderer_last_error(r) : "");
    const uint8_t *c = &px[(H / 2 * W + W / 2) * 4];
    /* linear (0.5, 0.2, 0.8) as sRGB bytes; the control: (0.8, 0.2, 0.5) */
    int want[3] = { 188, 124, 231 };
    if (control) { want[0] = 231; want[2] = 188; }
    bool ok = abs(c[0] - want[0]) < 6 && abs(c[1] - want[1]) < 6 && abs(c[2] - want[2]) < 6;
    printf("%s test_camera_position (" BACKEND ", %s): centre %d %d %d, want %d %d %d\n", ok ? "ok  " : "FAIL", kinds[k], c[0], c[1], c[2],
           want[0], want[1], want[2]);
    all_ok &= ok;
  }
  return all_ok ? 0 : 1;
}
