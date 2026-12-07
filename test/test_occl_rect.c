/* The occlusion tests' sphere rectangle (renderer.c sphere_box_rect) made 4 corners at a time gives the corner-by-corner
 * answer: the same corners reaching the eye, the same rectangle bit for bit (a signed zero may differ, which no texel
 * rectangle tells apart). Random view-projection matrices and spheres in front, around and behind the eye. The control
 * (T3_TEST_CONTROL=1: a rectangle off by one ulp) must disagree. */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "three.h"

bool t3__sphere_box_rect_test(const float *m, const float c[4], float out[4], int mode);

static unsigned seed = 4242;
static float rnd(void) { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; }

int main(void) {
  bool control = getenv("T3_TEST_CONTROL") && atoi(getenv("T3_TEST_CONTROL"));
  long tests = 0, differ = 0, inside = 0;
  for (int k = 0; k < 2000; k++) {
    t3_camera *cam = t3_perspective_camera_new(30 + 60 * rnd(), 0.5f + 2 * rnd(), 0.1f + rnd(), 500 + 2000 * rnd());
    cam->base.position = t3_v3(400 * rnd() - 200, 100 * rnd(), 400 * rnd() - 200);
    t3_object_look_at(&cam->base, 400 * rnd() - 200, 50 * rnd(), 400 * rnd() - 200);
    t3_object_update_matrix_world(&cam->base, true);
    t3_camera_update_projection_matrix(cam);
    t3_mat4 vp;
    t3_mat4_multiply(&vp, &cam->projection_matrix, &cam->matrix_world_inverse);
    for (int j = 0; j < 500; j++) {
      float c[4] = { 600 * rnd() - 300, 120 * rnd() - 20, 600 * rnd() - 300, rnd() < 0.1f ? 0 : 40 * rnd() * rnd() };
      float a[4], b[4];
      bool oa = t3__sphere_box_rect_test(vp.e, c, a, 0), ob = t3__sphere_box_rect_test(vp.e, c, b, control ? 2 : 1);
      tests++;
      inside += oa;
      bool same = oa == ob;
      for (int q = 0; same && oa && q < 4; q++) same = a[q] == b[q];
      if (!same) differ++;
    }
    t3_release(cam);
  }
  printf("sphere rectangles: %ld tests, %ld in front of the eye, %ld differ%s\n", tests, inside, differ, control ? " (control)" : "");
  return differ || inside < tests / 4 ? 1 : 0;
}
