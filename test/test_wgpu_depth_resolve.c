/* A four-sample colour target has an explicit single-sample depth
 * texture. A quad covers all of the left half and part of the next
 * column. The closest sample has to win, with either depth convention.
 * A clear, a colour-only clear and a resize must all update the same
 * texture the next draw samples. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"
#include "gen_wgpu.h"

static int errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (errors++ < 4) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static void map_cb(WGPUMapAsyncStatus st, WGPUStringView m, void *u1, void *u2) { (void)m; (void)u2; *(int *)u1 = st == WGPUMapAsyncStatus_Success ? 1 : -1; }

static int read_depth(WGPUInstance inst, WGPUDevice dev, WGPUQueue q, t3_texture *t,
                      unsigned width, unsigned height, bool reversed, bool clear, bool edge) {
  WGPUTexture tex = t3_wgpu_texture_handle(t);
  if (!tex || wgpuTextureGetWidth(tex) != width || wgpuTextureGetHeight(tex) != height ||
      wgpuTextureGetSampleCount(tex) != 1 || !(wgpuTextureGetUsage(tex) & WGPUTextureUsage_TextureBinding)) {
    fprintf(stderr, "missing or wrong depth target\n");
    return 1;
  }
  unsigned row = (width * 4 + 255) & ~255u;
  WGPUBufferDescriptor bd = { .usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = (uint64_t)row * height };
  WGPUBuffer buf = wgpuDeviceCreateBuffer(dev, &bd);
  WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(dev, NULL);
  WGPUTexelCopyTextureInfo src = { .texture = tex, .aspect = WGPUTextureAspect_DepthOnly };
  WGPUTexelCopyBufferInfo dst = { .buffer = buf, .layout = { .bytesPerRow = row, .rowsPerImage = height } };
  wgpuCommandEncoderCopyTextureToBuffer(enc, &src, &dst, &(WGPUExtent3D){ width, height, 1 });
  WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, NULL);
  wgpuQueueSubmit(q, 1, &cb);
  wgpuCommandBufferRelease(cb);
  wgpuCommandEncoderRelease(enc);
  int done = 0;
  wgpuBufferMapAsync(buf, WGPUMapMode_Read, 0, bd.size, (WGPUBufferMapCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = map_cb, .userdata1 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  int bad = 0;
  if (done > 0) {
    const float *z = wgpuBufferGetConstMappedRange(buf, 0, bd.size);
    for (unsigned y = 0; y < height; y++) for (unsigned x = 0; x < width; x++) {
      float want = !clear && x < width / 2 + edge ? .25f : 1.f;
      if (reversed) want = 1.f - want;
      float value = z[y * (row / 4) + x];
      if (!(fabsf(want - value) < 1e-5f) && !bad++)
        fprintf(stderr, "depth (%u,%u) %.8g, want %.8g (reversed=%d clear=%d edge=%d)\n",
                x, y, value, want, reversed, clear, edge);
    }
    wgpuBufferUnmap(buf);
  } else bad = 1;
  wgpuBufferRelease(buf);
  return !!bad;
}

int main(void) {
  WGPUInstance inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL;
  int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower, .featureLevel = WGPUFeatureLevel_Core };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) { puts("no WebGPU adapter"); return 77; }
  WGPUDevice dev = NULL;
  done = 0;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) { puts("no WebGPU device"); return 77; }
  WGPUQueue queue = wgpuDeviceGetQueue(dev);
  t3_renderer *r = t3_renderer_new(16, 16);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_scene *s = t3_scene_new();
  t3_geometry *g = t3_plane_geometry_new(1, 2, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  t3_mesh *quad = t3_mesh_new(g, m);
  t3_object_add(&s->base, quad);
  t3_camera *cam = t3_orthographic_camera_new(-1, 1, 1, -1, 1, 9);
  t3_object_set_position(cam, 0, 0, 3);
  int fails = 0;
  t3_render_target_options o = t3_render_target_options_default();
  o.samples = 4;
  o.type = T3_HALF_FLOAT_TYPE;
  o.depth_texture = t3_depth_texture_new(32, 8, T3_FLOAT_TYPE);
  t3_render_target *rt = t3_render_target_new(32, 8, &o);
  t3_release(o.depth_texture);
  for (int i = 0; i < 4; i++) {
    unsigned w = i < 2 ? 32 : 86, h = i < 2 ? 8 : 17;
    bool reverse = (i & 1) != 0;
    t3_renderer_set_reversed_depth(r, reverse);
    if (i == 2) t3_render_target_set_size(rt, w, h);
    t3_renderer_set_render_target(r, rt);
    /* The right edge is 3/8 of a pixel into the next column. */
    t3_object_set_position(quad, -.5f + .75f / w, 0, 0);
    t3_renderer_render(r, s, cam);
    t3_renderer_wgpu_submit(r);
    fails += read_depth(inst, dev, queue, rt->depth_texture, w, h, reverse, false, true);
    t3_renderer_clear(r, true, false, false);
    t3_renderer_wgpu_submit(r);
    fails += read_depth(inst, dev, queue, rt->depth_texture, w, h, reverse, false, true);
    t3_renderer_clear(r, false, true, false);
    t3_renderer_wgpu_submit(r);
    fails += read_depth(inst, dev, queue, rt->depth_texture, w, h, reverse, true, false);
    t3_renderer_set_render_target(r, NULL);
  }
  t3_release(rt);
  /* Depth24Plus cannot be copied to a buffer. Check the depth-only
   * input view, attachment format and sample count under validation. */
  const t3_texture_type types[] = { T3_UNSIGNED_SHORT_TYPE, T3_UNSIGNED_INT_TYPE, T3_UNSIGNED_INT_248_TYPE };
  const WGPUTextureFormat formats[] = { WGPUTextureFormat_Depth16Unorm, WGPUTextureFormat_Depth24Plus,
                                        WGPUTextureFormat_Depth24PlusStencil8 };
  for (int i = 0; i < 3; ++i) {
    o.depth_texture = t3_depth_texture_new(32, 8, types[i]);
    o.stencil_buffer = i == 2;
    rt = t3_render_target_new(32, 8, &o);
    t3_release(o.depth_texture);
    for (int z = 0; z < 2; ++z) {
      t3_renderer_set_reversed_depth(r, z != 0);
      t3_renderer_set_render_target(r, rt);
      t3_renderer_render(r, s, cam);
      t3_renderer_clear(r, false, true, i == 2);
      t3_renderer_wgpu_submit(r);
      WGPUTexture t = t3_wgpu_texture_handle(rt->depth_texture);
      if (!t || wgpuTextureGetSampleCount(t) != 1 || wgpuTextureGetFormat(t) != formats[i]) fails++;
      t3_renderer_set_render_target(r, NULL);
    }
    t3_release(rt);
  }
  t3_release(quad); t3_release(g); t3_release(m); t3_release(s); t3_release(cam);
  t3_renderer_destroy(r);
  wgpuQueueRelease(queue);
  wgpuDeviceRelease(dev);
  wgpuAdapterRelease(ad);
  wgpuInstanceRelease(inst);
  if (!errors && !fails) puts("ok    nearest MSAA depth, forward, reversed, colour and depth clears, resize");
  return errors || fails ? 1 : 0;
}
