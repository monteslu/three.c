/* Different skeleton lengths, same skin program. Drive the final bone
 * of each skeleton, alternate its translation and compare the two images
 * across array sizes. Check colour and caster program reuse. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

#define W 128
#define H 96

static WGPUInstance inst;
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

int main(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL;
  int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower, .featureLevel = WGPUFeatureLevel_Compatibility };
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

  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_camera *cam = t3_perspective_camera_new(50, (float)W / H, .1f, 100);
  t3_object_set_position(cam, 0, 0, 4);
  t3_scene *s = t3_scene_new();
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_light *sun = t3_directional_light_new(0xffffff, 1);
  t3_object_set_position(sun, 2, 4, 3);
  sun->base.cast_shadow = true;
  t3_object_add(&s->base, sun);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  static uint8_t ref[2][W * H * 4], px[W * H * 4];
  /* Each new group adds a colour and a depth program. Include both
   * edges of the bands and the maximum uniform size of 16 KiB. */
  const struct { int count; bool new_group; } rigs[] = {
    {33,true}, {38,false}, {48,false}, {58,false}, {64,false},
    {65,true}, {96,false}, {225,true}, {256,false},
    {17,true}, {32,false}, {16,true}, {1,true}
  };
  unsigned programs = 0;
  int fail = 0;
  for (unsigned i = 0; i < sizeof rigs / sizeof rigs[0]; i++) {
    int n = rigs[i].count;
    t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
    int nv = g->attributes[T3_ATTR_POSITION]->count;
    t3_attribute *idx = t3_attribute_new(T3_FLOAT32, NULL, nv, 4);
    t3_attribute *wt = t3_attribute_new(T3_FLOAT32, NULL, nv, 4);
    for (int j = 0; j < nv; j++) {
      ((float *)idx->array)[4*j] = (float)(n-1);
      ((float *)wt->array)[4*j] = 1;
    }
    t3_geometry_set_attribute(g, T3_ATTR_SKIN_INDEX, idx);
    t3_geometry_set_attribute(g, T3_ATTR_SKIN_WEIGHT, wt);
    t3_skinned_mesh *sm = t3_skinned_mesh_new(g, m);
    sm->mesh.base.cast_shadow = true;
    t3_object_add(&s->base, sm);
    t3_object *bones[256];
    for (int j = 0; j < n; j++) {
      bones[j] = t3_bone_new();
      t3_object_add(&sm->mesh.base, bones[j]);
    }
    t3_skeleton *sk = t3_skeleton_new(bones, n, NULL);
    t3_skinned_mesh_bind(sm, sk, NULL);
    for (int side = 0; side < 2; side++) {
      t3_object_set_position(bones[n-1], side ? .75f : -.75f, 0, 0);
      t3_renderer_render(r, s, cam);
      t3_renderer_wgpu_submit(r);
      if (!t3_renderer_wgpu_read(r, px) || t3_renderer_info(r)->skipped) return 1;
      if (!i) memcpy(ref[side], px, sizeof px);
      else if (memcmp(ref[side], px, sizeof px)) { printf("FAIL picture at %d bones\n", n); fail++; }
    }
    unsigned now = t3_renderer_info(r)->programs;
    printf("%d bones, %u programs\n", n, now);
    if (i && now != programs + (rigs[i].new_group ? 2u : 0u)) {
      printf("FAIL program count at %d bones\n", n);
      fail++;
    }
    programs = now;
    t3_object_remove(&s->base, sm);
    for (int j = 0; j < n; j++) t3_release(bones[j]);
    t3_release(sk); t3_release(sm); t3_release(idx); t3_release(wt); t3_release(g);
  }
  if (!memcmp(ref[0], ref[1], sizeof px)) { puts("FAIL final bone did not move the box"); fail++; }
  /* Exercise the last three positions. The last triangle crosses a
   * texture row at 4097 texels, or 2049 vertices with normals. */
  for (int normals=0; normals<=1; normals++) {
    const int row = normals ? 2048 : 4096;
    const int sizes[] = {80,128,row-1,row,row+1,row+3};
    t3_material *mat = normals ? t3_mesh_standard_material_new(0xffffff) : t3_mesh_basic_material_new(0xffffff);
    sun->base.cast_shadow = !normals;
    for (unsigned i=0;i<sizeof sizes / sizeof sizes[0];i++) {
      int n=sizes[i];
      t3_geometry *g=t3_geometry_new();
      t3_attribute *pos=t3_attribute_new(T3_FLOAT32,NULL,n,3);
      t3_attribute *nor=t3_attribute_new(T3_FLOAT32,NULL,n,3);
      t3_attribute *delta=t3_attribute_new(T3_FLOAT32,NULL,n,3);
      t3_attribute *tilt=t3_attribute_new(T3_FLOAT32,NULL,n,3);
      uint16_t last[] = {n-3,n-2,n-1};
      t3_attribute *index=t3_attribute_new(T3_UINT16,last,3,1);
      const float points[]={-.6f,-.6f,0, .6f,-.6f,0, 0,.6f,0};
      memcpy((float *)pos->array+3*(n-3),points,sizeof points);
      for(int j=n-3;j<n;j++) {
        ((float *)nor->array)[3*j+2]=1;
        ((float *)delta->array)[3*j]=.72f;
        ((float *)tilt->array)[3*j+1]=.45f;
      }
      t3_geometry_set_attribute(g,T3_ATTR_POSITION,pos);
      t3_geometry_set_attribute(g,T3_ATTR_NORMAL,nor);
      t3_geometry_set_index(g,index);
      t3_geometry_set_morph_attributes(g,&delta,normals ? &tilt : NULL,1,true);
      t3_mesh *mesh=t3_mesh_new(g,mat);
      t3_mesh_update_morph_targets(mesh);
      mesh->base.cast_shadow=!normals;
      t3_object_add(&s->base,mesh);
      for(int side=0;side<2;side++) {
        mesh->morph_influences[0]=(float)side;
        t3_renderer_render(r,s,cam);
        t3_renderer_wgpu_submit(r);
        if(!t3_renderer_wgpu_read(r,px) || t3_renderer_info(r)->skipped) return 1;
        if (!i) memcpy(ref[side],px,sizeof px);
        else if(memcmp(ref[side],px,sizeof px)) { printf("FAIL morph picture at %d vertices\n",n); fail++; }
      }
      unsigned now=t3_renderer_info(r)->programs;
      printf("%d vertices, %d normals, %u programs\n",n,normals,now);
      if(i && now!=programs) { puts("FAIL morph program count"); fail++; }
      programs=now;
      t3_object_remove(&s->base,mesh);
      t3_release(mesh); t3_release(g); t3_release(pos); t3_release(nor);
      t3_release(delta); t3_release(tilt); t3_release(index);
    }
    if(!memcmp(ref[0],ref[1],sizeof px)) { puts("FAIL morph stayed still"); fail++; }
    t3_release(mat);
  }
  t3_release(sun); t3_release(m); t3_release(cam); t3_release(s);
  t3_renderer_destroy(r);
  wgpuQueueRelease(queue); wgpuDeviceRelease(dev); wgpuAdapterRelease(ad); wgpuInstanceRelease(inst);
  return fail || errors;
}
