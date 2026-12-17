/* A 100 px view must keep red, a 40 px view may use green. */
#include <stdio.h>
#include "three.h"
#define W 160
#define H 100
#include "frame_test.h"

int main(void) {
  int status = setup();
  if (status) return status;
  t3_renderer *r = renderer();
  t3_scene *s = t3_scene_new();
  t3_lod *l = t3_lod_new();
  t3_object_add(&s->base, l);
  t3_object_set_position(l,0,0,-5);
  for (int i=0; i<2; i++) {
    t3_mesh *m = t3_mesh_new(t3_plane_geometry_new(2,2,1,1), t3_mesh_basic_material_new(i ? 0x00ff00 : 0xff0000));
    t3_lod_add_level(l,m,i*100);
  }
  if (!t3_lod_set_errors(l, (t3_sphere){{0,0,0},1.5f}, (float[]){0,0.08f},2,1)) return 1;
  t3_array_camera *ac = t3_array_camera_new();
  t3_camera *a = t3_orthographic_camera_new(-2,2,2,-2,0.1f,100);
  t3_camera *b = t3_orthographic_camera_new(-2,2,2,-2,0.1f,100);
  t3_array_camera_add(ac,a,0,0,80,100);
  t3_array_camera_add(ac,b,80,30,80,40);
  uint8_t pixels[4*W*H];
  for (int pass=0; pass<3; pass++) {
    if (pass == 2) { l->auto_update = false; t3_lod_update(l,a); }
    t3_renderer_render(r,s,&ac->base);
#ifdef T3_WGPU
    t3_renderer_wgpu_submit(r);
    if (wgpu_errors) return 1;
#endif
    read_frame(r,pixels);
    const uint8_t *left = pixels + 4*(50*W+40), *right = left + 4*80;
    printf("%s pass %d left %d %d right %d %d\n",BACKEND,pass,left[0],left[1],right[0],right[1]);
    if (left[0]<240 || left[1]>10 || right[pass==2 ? 0 : 1]<240 || right[pass==2 ? 1 : 0]>10) return 1;
  }
  t3_renderer_destroy(r);
  return 0;
}
