/* Conventional instanced discs as a coverage reference for field renderers.
 * Compare with the analytic silhouette from different viewing directions. */
#include <math.h>
#include <stdio.h>
#include "three.h"
#define W 256
#define H 256
#include "frame_test.h"

static t3_instanced_mesh *sphere(void) {
  static float grid[33*33*33];
  static t3_surfel samples[32*32*32];
  for (int i=0; i<33*33*33; ++i) {
    t3_vec3 p=t3_v3(i%33-16,i/33%33-16,i/1089-16);
    grid[i]=t3_vec3_length(p)-12.5f;
  }
  int count=t3_density_surfels(grid,33*33*33,32,samples,32*32*32);
  t3_geometry *disc=t3_circle_geometry_new(1,20);
  t3_material *mat=t3_mesh_basic_material_new(0xffffff);
  t3_instanced_mesh *mesh=t3_instanced_mesh_new(disc,mat,count);
  t3_release(disc);
  t3_release(mat);
  for (int i=0; i<count; ++i) {
    t3_surfel s=samples[i];
    t3_vec3 n=s.normal, up=fabsf(n.y)<.9f?t3_v3(0,1,0):t3_v3(1,0,0);
    t3_vec3 u=t3_vec3_scale(t3_vec3_normalize(t3_vec3_cross(up,n)),s.radius);
    t3_vec3 v=t3_vec3_cross(n,u);
    t3_mat4 m={{u.x,u.y,u.z,0, v.x,v.y,v.z,0, n.x,n.y,n.z,0,
                s.center.x-16,s.center.y-16,s.center.z-16,1}};
    t3_instanced_mesh_set_matrix_at(mesh,i,&m);
  }
  return mesh;
}

int main(void) {
  int status=setup();
  if (status) return status;
  t3_renderer *r=renderer();
  t3_scene *scene=t3_scene_new();
  t3_camera *cam=t3_orthographic_camera_new(-16,16,16,-16,.1f,80);
  t3_instanced_mesh *mesh=sphere();
  t3_object_set_position(mesh,0,0,-32);
  t3_object_add(&scene->base,mesh);
  uint8_t pixels[W*H*4];
  int failed=0;
  for (int i=0; i<6; ++i) {
    t3_object_set_rotation(mesh,i*.23f,i*.37f,i*.11f);
    t3_renderer_render(r,scene,cam);
#ifdef T3_WGPU
    t3_renderer_wgpu_submit(r);
#endif
    read_frame(r,pixels);
    int holes=0, outside=0, diff=0;
    for (int p=0; p<W*H; ++p) {
      float x=p%W+.5f-W/2, y=p/W+.5f-H/2;
      float d=sqrtf(x*x+y*y);
      bool white=pixels[p*4]>128;
      holes+=!white && d<98;
      outside+=white && d>102;
      diff+=white!=(d<100);
    }
    printf("%s view %d holes %d outside %d different %d\n",BACKEND,i,holes,outside,diff);
    failed|=holes || outside || diff>630;
  }
#ifdef T3_WGPU
  failed|=wgpu_errors!=0;
#endif
  t3_renderer_destroy(r);
  return failed;
}
