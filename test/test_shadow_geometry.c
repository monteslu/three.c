/* t3_mesh_set_shadow_geometry: a mesh casts its shadow with a geometry of its own. A ground plane under a sun with a
 * shadow map; the caster sits on layer 2, which the camera does not see, so the picture is the ground and the shadow
 * alone (three.c's shadow pass casts whatever the camera's layers). Three scenes:
 *   REF    the caster's geometry a big sphere
 *   SG     the caster's geometry a small box, its shadow_geometry the big sphere
 *   PLAIN  the caster's geometry the small box, no shadow_geometry
 * Checks, over two frames each:
 *   1. the picture of SG is the picture of REF byte for byte (three.c's own shadow map draws the shadow_geometry), and
 *      differs from PLAIN's (a bigger shadow)
 *   2. a depth render into a target marked shadow_map (t3_external_target.shadow_map) of SG is REF's to the bit; one
 *      not marked (a depth prepass or any other depth render) is PLAIN's
 *   3. the shadow geometry set back to NULL: the picture of PLAIN again
 * The control (T3_TEST_SHADOW_GEOMETRY_OFF=1: shadow maps draw mesh->geometry) must fail.
 * GLES (EGL surfaceless; the depth renders read with NV_read_depth, skipped without it) or, built with -DT3_WGPU,
 * WebGPU (exit 77 without an adapter). */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"

#define W 160
#define H 120
#define D 64 /* the depth renders' target */

static int fails;
static void check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

#ifdef T3_WGPU
#include <webgpu/webgpu.h>
static WGPUInstance inst;
static WGPUDevice dev;
static WGPUQueue queue;
static int errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static void map_cb(WGPUMapAsyncStatus st, WGPUStringView m, void *u1, void *u2) { (void)m; (void)u2; *(int *)u1 = st == WGPUMapAsyncStatus_Success ? 1 : -1; }
static WGPUTexture dtex;
static WGPUTextureView dview;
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
  WGPUTextureDescriptor td = { .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc, .dimension = WGPUTextureDimension_2D,
                               .size = { D, D, 1 }, .format = WGPUTextureFormat_Depth32Float, .mipLevelCount = 1, .sampleCount = 1 };
  dtex = wgpuDeviceCreateTexture(dev, &td);
  dview = wgpuTextureCreateView(dtex, NULL);
  return 0;
}
static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  return r;
}
static void read_frame(t3_renderer *r, uint8_t *px) { t3_renderer_wgpu_submit(r); t3_renderer_wgpu_read(r, px); }
static bool depth_ok(void) { return true; }
static void depth_target(t3_external_target *et) {
  et->depth = (uintptr_t)dview;
  et->depth_format = WGPUTextureFormat_Depth32Float;
}
static void read_depth(t3_renderer *r, float *out) {
  t3_renderer_wgpu_submit(r);
  WGPUBufferDescriptor bd = { .usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead, .size = (uint64_t)D * 4 * D };
  WGPUBuffer b = wgpuDeviceCreateBuffer(dev, &bd);
  WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(dev, NULL);
  WGPUTexelCopyTextureInfo src = { .texture = dtex, .aspect = WGPUTextureAspect_DepthOnly };
  WGPUTexelCopyBufferInfo dst = { .buffer = b, .layout = { .bytesPerRow = D * 4, .rowsPerImage = D } };
  WGPUExtent3D ext = { D, D, 1 };
  wgpuCommandEncoderCopyTextureToBuffer(e, &src, &dst, &ext);
  WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
  wgpuQueueSubmit(queue, 1, &cb);
  int done = 0;
  WGPUBufferMapCallbackInfo mi = { .mode = WGPUCallbackMode_AllowProcessEvents, .callback = map_cb, .userdata1 = &done };
  wgpuBufferMapAsync(b, WGPUMapMode_Read, 0, (uint64_t)D * 4 * D, mi);
  while (!done) wgpuInstanceProcessEvents(inst);
  memcpy(out, wgpuBufferGetConstMappedRange(b, 0, (uint64_t)D * 4 * D), (size_t)D * 4 * D);
  wgpuBufferUnmap(b);
  wgpuBufferRelease(b);
  wgpuCommandBufferRelease(cb);
  wgpuCommandEncoderRelease(e);
}
#define BACKEND "webgpu"
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
static GLuint fbo, dtex;
static bool nv_depth;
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
  const char *exts = (const char *)glGetString(GL_EXTENSIONS);
  nv_depth = exts && strstr(exts, "GL_NV_read_depth");
  glGenTextures(1, &dtex);
  glBindTexture(GL_TEXTURE_2D, dtex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, D, D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, dtex, 0);
  GLenum none = GL_NONE;
  glDrawBuffers(1, &none);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return 0;
}
static t3_renderer *renderer(void) { return t3_renderer_new(W, H); }
static void read_frame(t3_renderer *r, uint8_t *px) {
  (void)r;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
}
static bool depth_ok(void) { return nv_depth; }
static void depth_target(t3_external_target *et) { et->color = fbo; }
static void read_depth(t3_renderer *r, float *out) {
  (void)r;
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glReadPixels(0, 0, D, D, GL_DEPTH_COMPONENT, GL_FLOAT, out);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
#define BACKEND "gles"
#endif

enum { REF, SG, PLAIN };
static t3_geometry *big, *small;
static t3_mesh *caster;

static t3_scene *scene_new(int mode) {
  t3_scene *s = t3_scene_new();
  t3_geometry *pg = t3_plane_geometry_new(20, 20, 1, 1);
  t3_material *gm = t3_mesh_standard_material_new(0xc0c0c0);
  t3_mesh *ground = t3_mesh_new(pg, gm);
  t3_release(pg), t3_release(gm);
  t3_object_set_rotation(ground, -1.5707963f, 0, 0);
  ground->base.receive_shadow = true;
  t3_object_add(&s->base, ground);
  t3_release(ground);
  t3_light *sun = t3_directional_light_new(0xffffff, 3);
  sun->base.cast_shadow = true;
  sun->shadow->map_width = sun->shadow->map_height = 512;
  t3_camera *sc = sun->shadow->camera;
  sc->left = sc->bottom = -8, sc->right = sc->top = 8, sc->near = 0.5f, sc->far = 40;
  t3_camera_update_projection_matrix(sc);
  t3_object_set_position(sun, 4, 12, 3);
  t3_object_add(&s->base, sun);
  t3_release(sun);
  t3_light *amb = t3_ambient_light_new(0xffffff, 0.3f);
  t3_object_add(&s->base, amb);
  t3_release(amb);
  t3_material *cm = t3_mesh_standard_material_new(0xff0000);
  caster = t3_mesh_new(mode == REF ? big : small, cm);
  t3_release(cm);
  if (mode == SG) t3_mesh_set_shadow_geometry(caster, big);
  caster->base.cast_shadow = true;
  t3_object_set_position(caster, 0, 3, 0);
  t3_object_set_layers(&caster->base, 2); /* (not on the camera's layer: the picture is the ground and its shadow) */
  t3_object_add(&s->base, caster);
  t3_release(caster);
  return s;
}

static t3_camera *view_cam(void) {
  t3_camera *cam = t3_perspective_camera_new(50, (float)W / H, 0.5f, 100);
  t3_object_set_position(cam, 0, 14, 9);
  t3_object_look_at(cam, 0, 0, 0);
  return cam;
}

/* the picture after two frames (the second's with the map drawn again) */
static void picture(int mode, uint8_t *px, bool unset_after) {
  t3_renderer *r = renderer();
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_scene *s = scene_new(mode);
  t3_camera *cam = view_cam();
  t3_renderer_render(r, s, cam);
  if (unset_after) t3_mesh_set_shadow_geometry(caster, NULL);
  t3_renderer_shadow_needs_update(r);
  t3_renderer_render(r, s, cam);
  read_frame(r, px);
  t3_release(cam);
  t3_release(s);
  t3_renderer_destroy(r);
}

/* a depth render of the scene from above, into a target marked shadow_map or not */
static void depth(int mode, bool shadow_map, float *out) {
  t3_renderer *r = renderer();
  t3_scene *s = scene_new(mode);
  t3_camera *oc = t3_orthographic_camera_new(-6, 6, 6, -6, 0.5f, 30);
  t3_object_set_position(oc, 0.3f, 15, 0.2f);
  t3_object_look_at(oc, 0.3f, 0, 0.21f);
  t3_object_update_matrix_world(oc, false);
  t3_external_target et;
  memset(&et, 0, sizeof et);
  et.w = et.h = D, et.samples = 1, et.clear_depth = 1;
  et.shadow_map = shadow_map;
  depth_target(&et);
  t3_camera *cam = view_cam();
  t3_renderer_render(r, s, cam); /* (GLES: a depth render before the renderer's first frame draws with no camera) */
  t3_renderer_render_depth_to(r, s, oc, &et);
  read_depth(r, out);
  t3_release(cam);
  t3_release(oc);
  t3_release(s);
  t3_renderer_destroy(r);
}

static int differing(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H; i++) n += memcmp(a + i * 4, b + i * 4, 3) != 0;
  return n;
}
static int shadowed(const uint8_t *a) {
  int n = 0;
  for (int i = 0; i < W * H; i++) n += a[i * 4 + 1] < 90;
  return n;
}
static int dz_differing(const float *a, const float *b) {
  int n = 0;
  for (int i = 0; i < D * D; i++) n += memcmp(&a[i], &b[i], 4) != 0;
  return n;
}
static int dz_written(const float *a) {
  int n = 0;
  for (int i = 0; i < D * D; i++) n += a[i] < 1;
  return n;
}

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_shadow_geometry (" BACKEND "): no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  big = t3_sphere_geometry_new(2.2f, 24, 16);
  small = t3_box_geometry_new(0.6f, 0.6f, 0.6f, 1, 1, 1);
  static uint8_t ref[W * H * 4], sg[W * H * 4], plain[W * H * 4], unset[W * H * 4];
  picture(REF, ref, false);
  picture(SG, sg, false);
  picture(PLAIN, plain, false);
  picture(SG, unset, true);
  char what[200];
  int dr = differing(sg, ref), dp = differing(sg, plain), du = differing(unset, plain);
  printf("      (" BACKEND ") shadowed texels: REF %d, SG %d, PLAIN %d; SG vs REF %d texels differ, vs PLAIN %d; set back to NULL vs PLAIN %d\n",
         shadowed(ref), shadowed(sg), shadowed(plain), dr, dp, du);
  check(shadowed(ref) > shadowed(plain) + 200, "the big sphere casts a bigger shadow than the small box (the scene works)");
  snprintf(what, sizeof what, "the shadow map draws the shadow_geometry: the picture is REF's byte for byte (%d texels differ)", dr);
  check(dr == 0, what);
  check(dp > 200, "and not PLAIN's");
  snprintf(what, sizeof what, "shadow_geometry set back to NULL: PLAIN's picture (%d texels differ)", du);
  check(du == 0, what);
  if (depth_ok()) {
    static float dref[D * D], dsg[D * D], dplain[D * D], dsgn[D * D];
    depth(REF, true, dref);
    depth(SG, true, dsg);
    depth(PLAIN, false, dplain);
    depth(SG, false, dsgn);
    int a = dz_differing(dsg, dref), b = dz_differing(dsgn, dplain);
    printf("      (" BACKEND ") depth renders: REF wrote %d texels, PLAIN %d; SG shadow_map vs REF %d differ; SG not shadow_map vs PLAIN %d differ\n",
           dz_written(dref), dz_written(dplain), a, b);
    check(dz_written(dref) > dz_written(dplain) + 100, "the depth renders drew the casters");
    check(a == 0, "a depth render marked shadow_map draws the shadow_geometry (REF's depth to the bit)");
    check(b == 0, "a depth render not marked draws the mesh's geometry (PLAIN's depth to the bit)");
  } else puts("skip  depth renders (no GL_NV_read_depth)");
#ifdef T3_WGPU
  check(errors == 0, "no WebGPU error");
#endif
  t3_release(big);
  t3_release(small);
  if (!fails) puts("test_shadow_geometry (" BACKEND "): ok");
  return fails ? 1 : 0;
}
