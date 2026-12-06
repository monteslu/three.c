/* Occlusion tests decided by the depth's max and min pyramids (renderer.c occl_hidden) give the answer the texel loops
 * give, every time: random depth grids (walls, sky, noise), random rectangles of every size, nearest depths around
 * the grid's, with and without the sweep. The control (T3_TEST_CONTROL=1: the pyramids' bound without the sweep's
 * widening) must disagree somewhere. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include "three.h"

bool t3__occl_hidden_test(const t3_occlusion *oc, float x0, float y0, float x1, float y1, float zmin, int mode, bool changed);

static unsigned seed = 12345;
static float rnd(void) { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; }

int main(void) {
  bool control = getenv("T3_TEST_CONTROL") && atoi(getenv("T3_TEST_CONTROL"));
  int W = 160, H = 90;
  float *depth = malloc(sizeof(float) * (size_t)(W * H));
  long tests = 0, differ = 0, hidden = 0, fast = 0;
  for (int grid = 0; grid < 40; grid++) {
    /* walls at a few depths, sky above a horizon, noise */
    int horizon = (int)(rnd() * H * 0.6f);
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        float z = y < horizon ? 1e30f : 20.0f + 400.0f * rnd() * rnd();
        if ((x / 17 + y / 11 + grid) % 3 == 0 && y >= horizon / 2) z = 5.0f + 30.0f * (float)((x / 17) % 4);
        depth[y * W + x] = z;
      }
    t3_occlusion oc = { 0 };
    oc.depth = depth; oc.w = W; oc.h = H; oc.margin = 0.02f; oc.dilate = 1;
    oc.sweep = grid % 2 ? 0 : 40.0f * rnd();
    bool changed = true;
    for (int k = 0; k < 20000; k++) {
      float cx = rnd() * 2 - 1, cy = rnd() * 2 - 1, sx = rnd() * rnd() * 0.6f, sy = rnd() * rnd() * 0.6f;
      float x0 = cx - sx, x1 = cx + sx, y0 = cy - sy, y1 = cy + sy;
      float zmin = 2.0f + 500.0f * rnd() * rnd();
      bool a = t3__occl_hidden_test(&oc, x0, y0, x1, y1, zmin, 0, changed);
      changed = false;
      bool b = t3__occl_hidden_test(&oc, x0, y0, x1, y1, zmin, control ? 2 : 1, false);
      tests++; hidden += a; differ += a != b;
    }
  }
  (void)fast;
  printf("%ld tests, %ld hidden, %ld answers differ\n", tests, hidden, differ);
  free(depth);
  if (differ || hidden < tests / 100) { puts("FAIL test_occl_pyramid"); return 1; }
  puts("ok test_occl_pyramid: the pyramids answer every occlusion test as the texel loops do");
  return 0;
}
