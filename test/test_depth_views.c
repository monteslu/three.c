/* t3_renderer_render_depth_views: several depth views of one scene in one call (a light's cascades into the quarters
 * of an atlas) draw what one t3_renderer_render_depth_to a view draws, byte for byte, with the same draw counts and
 * the same material hook calls. The scene has every kind of caster: meshes that auto-instance (one material and
 * geometry), a two-material mesh with groups, an InstancedMesh, casters under a hidden parent (never drawn), a mesh
 * that does not cast, and casters only some views see (each view an orthographic camera over another part of the
 * scene, two views with a cull_projection). The views are drawn twice more after objects move, are hidden and shown.
 * The control (T3_TEST_DEPTH_VIEWS_STALE=1: the first view's walk keeps only the casters in its own view) must fail.
 * GLES (EGL surfaceless, the depth read with NV_read_depth) or, built with -DT3_WGPU, WebGPU (exit 77 without an
 * adapter). */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef T3_WGPU
#include <webgpu/webgpu.h>
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#endif

#include "three.h"

#define S 128   /* the atlas: four views of S/2 */
#define H (S / 2)

static int fails;
static void check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

#ifdef T3_WGPU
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
static WGPUTexture atlas;
static WGPUTextureView atlas_view;
/* the atlas's depth, row 0 first */
static void read_depth(float *out) {
  WGPUBufferDescriptor bd = { .usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead, .size = (uint64_t)S * 4 * S };
  WGPUBuffer b = wgpuDeviceCreateBuffer(dev, &bd);
  WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(dev, NULL);
  WGPUTexelCopyTextureInfo src = { .texture = atlas, .aspect = WGPUTextureAspect_DepthOnly };
  WGPUTexelCopyBufferInfo dst = { .buffer = b, .layout = { .bytesPerRow = S * 4, .rowsPerImage = S } };
  WGPUExtent3D ext = { S, S, 1 };
  wgpuCommandEncoderCopyTextureToBuffer(e, &src, &dst, &ext);
  WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
  wgpuQueueSubmit(queue, 1, &cb);
  int done = 0;
  WGPUBufferMapCallbackInfo mi = { .mode = WGPUCallbackMode_AllowProcessEvents, .callback = map_cb, .userdata1 = &done };
  wgpuBufferMapAsync(b, WGPUMapMode_Read, 0, (uint64_t)S * 4 * S, mi);
  while (!done) wgpuInstanceProcessEvents(inst);
  memcpy(out, wgpuBufferGetConstMappedRange(b, 0, (uint64_t)S * 4 * S), (size_t)S * 4 * S);
  wgpuBufferUnmap(b);
  wgpuBufferRelease(b);
  wgpuCommandBufferRelease(cb);
  wgpuCommandEncoderRelease(e);
}
/* the whole atlas cleared to 1 (a cleared pass of its own) */
static void clear_atlas(void) {
  WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(dev, NULL);
  WGPURenderPassDepthStencilAttachment da = { .view = atlas_view, .depthLoadOp = WGPULoadOp_Clear, .depthStoreOp = WGPUStoreOp_Store, .depthClearValue = 1 };
  WGPURenderPassDescriptor rp = { .depthStencilAttachment = &da };
  WGPURenderPassEncoder p = wgpuCommandEncoderBeginRenderPass(e, &rp);
  wgpuRenderPassEncoderEnd(p);
  wgpuRenderPassEncoderRelease(p);
  WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
  wgpuQueueSubmit(queue, 1, &cb);
  wgpuCommandBufferRelease(cb);
  wgpuCommandEncoderRelease(e);
}
#else
static GLuint fbo, atlas_tex;
static void read_depth(float *out) {
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glReadPixels(0, 0, S, S, GL_DEPTH_COMPONENT, GL_FLOAT, out);
}
static void clear_atlas(void) {
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glDisable(GL_SCISSOR_TEST);
  glDepthMask(GL_TRUE);
  glClearDepthf(1);
  glClear(GL_DEPTH_BUFFER_BIT);
}
#endif

static unsigned hook_calls;
static unsigned hook_sum;
static void hook(t3_material *m, t3_object *o, t3_material_pass pass, void *user) {
  (void)user;
  hook_calls++;
  hook_sum = hook_sum * 31u + (unsigned)o->id * 7u + (unsigned)m->id + (unsigned)pass;
}

static t3_camera *cams[4];
static t3_external_target ets[4];
static float cullp[2][16];

/* the four views: n calls (views = false) or one t3_renderer_render_depth_views; the draws made and the depth read */
static unsigned draw(t3_renderer *r, t3_scene *s, bool views, float *depth) {
  clear_atlas();
  unsigned before = t3_renderer_info(r)->calls;
  hook_calls = hook_sum = 0;
  if (views) t3_renderer_render_depth_views(r, s, cams, ets, 4);
  else for (int v = 0; v < 4; v++) t3_renderer_render_depth_to(r, s, cams[v], &ets[v]);
#ifdef T3_WGPU
  t3_renderer_wgpu_submit(r);
#endif
  read_depth(depth);
  return t3_renderer_info(r)->calls - before;
}
static int differing(const float *a, const float *b) {
  int n = 0;
  for (int i = 0; i < S * S; i++) n += memcmp(&a[i], &b[i], 4) != 0;
  return n;
}
static int written(const float *a, int view) {
  int n = 0, x0 = (view & 1) * H, y0 = (view >> 1) * H;
  for (int y = y0; y < y0 + H; y++)
    for (int x = x0; x < x0 + H; x++) n += a[y * S + x] < 1;
  return n;
}

int main(void) {
#ifdef T3_WGPU
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL; int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_HighPerformance };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) { puts("test_depth_views: no WebGPU adapter, skipped"); return 77; }
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) { puts("test_depth_views: no WebGPU device, skipped"); return 77; }
  queue = wgpuDeviceGetQueue(dev);
  WGPUTextureDescriptor td = { .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc, .dimension = WGPUTextureDimension_2D,
                               .size = { S, S, 1 }, .format = WGPUTextureFormat_Depth32Float, .mipLevelCount = 1, .sampleCount = 1 };
  atlas = wgpuDeviceCreateTexture(dev, &td);
  atlas_view = wgpuTextureCreateView(atlas, NULL);
  t3_renderer *r = t3_renderer_new(S, S);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
#else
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
  const char *exts = (const char *)glGetString(GL_EXTENSIONS);
  if (!exts || !strstr(exts, "GL_NV_read_depth")) { puts("test_depth_views: no GL_NV_read_depth, skipped"); return 77; }
  t3_renderer *r = t3_renderer_new(S, S);
  glGenTextures(1, &atlas_tex);
  glBindTexture(GL_TEXTURE_2D, atlas_tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, S, S, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, atlas_tex, 0);
  GLenum none = GL_NONE;
  glDrawBuffers(1, &none);
  check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "the depth atlas framebuffer is complete");
#endif
  t3_renderer_set_material_hook(r, hook, NULL);

  t3_scene *s = t3_scene_new();
  t3_geometry *box = t3_box_geometry_new(1, 1, 1, 1, 1, 1), *sphere = t3_sphere_geometry_new(0.7f, 12, 8);
  t3_material *grey = t3_mesh_standard_material_new(0x808080), *red = t3_mesh_standard_material_new(0xff0000);
  red->side = T3_DOUBLE_SIDE;
  /* a field of boxes of one material and geometry (auto-instanced casters), heights by place */
  t3_mesh *field[60];
  for (int i = 0; i < 60; i++) {
    field[i] = t3_mesh_new(box, grey);
    field[i]->base.cast_shadow = true;
    t3_object_set_position(field[i], (float)(i % 10) * 2.2f - 10, (float)(i / 10) * 0.4f, (float)(i / 10) * 2.2f - 6);
    t3_object_set_scale(field[i], 1, 1 + (float)(i % 7) * 0.5f, 1);
    t3_object_add(&s->base, field[i]);
  }
  /* a two-material box (groups) */
  t3_geometry *grouped = t3_box_geometry_new(2, 2, 2, 1, 1, 1);
  t3_material *pair[2] = { grey, red };
  t3_mesh *two = t3_mesh_new_multi(grouped, pair, 2);
  two->base.cast_shadow = true;
  t3_object_set_position(two, 3, 1, 4);
  t3_object_add(&s->base, two);
  /* an InstancedMesh of spheres */
  t3_instanced_mesh *im = t3_instanced_mesh_new(sphere, red, 8);
  im->mesh.base.cast_shadow = true;
  for (int i = 0; i < 8; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m); m.e[12] = -8 + (float)i * 2.3f; m.e[13] = 3; m.e[14] = 7;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  t3_object_add(&s->base, im);
  /* casters under a hidden parent, and a mesh that does not cast */
  t3_object *hidden = t3_group_new();
  hidden->visible = false;
  t3_mesh *under = t3_mesh_new(sphere, grey);
  under->base.cast_shadow = true;
  t3_object_set_position(under, 0, 2, 0);
  t3_object_add(hidden, under);
  t3_object_add(&s->base, hidden);
  t3_mesh *nocast = t3_mesh_new(sphere, grey);
  t3_object_set_position(nocast, -3, 2, -3);
  t3_object_add(&s->base, nocast);

  /* four orthographic views looking down onto four parts of the scene, each into a quarter of the atlas */
  for (int v = 0; v < 4; v++) {
    float cx = v & 1 ? 5 : -5, cz = v & 2 ? 5 : -5;
    cams[v] = t3_orthographic_camera_new(-7, 7, 7, -7, 0.5f, 30);
    t3_object_set_position(cams[v], cx, 15, cz);
    t3_object_look_at(cams[v], cx, 0, cz + 0.01f);
    t3_object_update_matrix_world(cams[v], false);
    t3_external_target *et = &ets[v];
    memset(et, 0, sizeof *et);
    et->x = (v & 1) * H, et->y = (v >> 1) * H, et->w = et->h = H;
    et->samples = 1, et->clear_depth = 1, et->load_depth = true;
#ifdef T3_WGPU
    et->depth = (uintptr_t)atlas_view;
    et->depth_format = WGPUTextureFormat_Depth32Float;
#else
    et->color = fbo;
#endif
  }
  /* two views culled to a part of their box */
  t3_mat4 p;
  t3_mat4_make_orthographic(&p, -7, 1, 7, -2, 0.5f, 30); memcpy(cullp[0], p.e, sizeof p.e);
  t3_mat4_make_orthographic(&p, 0, 7, 3, -7, 0.5f, 30); memcpy(cullp[1], p.e, sizeof p.e);
  ets[1].cull_projection = cullp[0];
  ets[2].cull_projection = cullp[1];

  static float a[S * S], b[S * S];
  draw(r, s, false, a);   /* (GLES: a depth render before the renderer's first frame data draws with no camera; not compared) */
  for (int round = 0; round < 3; round++) {
    if (round == 1) {   /* moves, a hidden caster, a caster shown again, an instance moved */
      t3_object_set_position(field[3], 6, 0, 6);
      field[11]->base.visible = false;
      hidden->visible = true;
      t3_mat4 m;
      t3_mat4_identity(&m); m.e[12] = 4; m.e[13] = 3; m.e[14] = -4;
      t3_instanced_mesh_set_matrix_at(im, 2, &m);
      im->instance_matrix->version++;
    }
    if (round == 2) {
      field[11]->base.visible = true;
      two->base.cast_shadow = false;
      t3_object_set_position(two, -6, 1, 5);
    }
    unsigned na = draw(r, s, false, a), ha = hook_calls, sa_ = hook_sum;
    unsigned nb = draw(r, s, true, b), hb = hook_calls, sb = hook_sum;
    int nd = differing(a, b);
    char what[160];
    printf("      round %d: %u draws, %u hook calls; one call: %u draws, %u hook calls; %d texels differ; views wrote %d %d %d %d texels\n",
           round, na, ha, nb, hb, nd, written(a, 0), written(a, 1), written(a, 2), written(a, 3));
    snprintf(what, sizeof what, "round %d: every view wrote depth", round);
    check(written(a, 0) > 50 && written(a, 1) > 50 && written(a, 2) > 50 && written(a, 3) > 50, what);
    snprintf(what, sizeof what, "round %d: the views in one call draw the depth of a call each, byte for byte", round);
    check(nd == 0, what);
    snprintf(what, sizeof what, "round %d: the same draws and the same material hook calls", round);
    check(na == nb && ha == hb && sa_ == sb, what);
  }
#ifdef T3_WGPU
  check(errors == 0, "no WebGPU error");
#endif
  t3_renderer_destroy(r);
  if (!fails) puts("test_depth_views: ok");
  return fails ? 1 : 0;
}
