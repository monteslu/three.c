/* CylinderGeometry with a zero radius (a cone, or one standing on its tip): r187's generateTorso pushes the a,b,d
 * triangle of a segment only when radiusTop > 0 or the row is not the top one, and b,c,d only when radiusBottom > 0
 * or the row is not the bottom one, so a cone has no zero-area tip triangles. The index buffers and groups below are
 * three.js's own (CylinderGeometry(rt, rb, 2, 3, 2) and (0, 0, 1, 3, 1)). Before 0.187.27 three.c kept the tip
 * triangles (a 12-segment cone was 36 triangles, three.js's 24). The control (T3_TEST_CONTROL=1) expects the old
 * counts and must fail.
 *   cc -std=c99 -O2 -I include test/test_cylinder_tips.c build/native/libthree.a -lz -lm */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "three.h"

static const struct { float rt, rb, h; int rs, hs; int n_index; int index[64]; int n_groups; int groups[3][3]; } CASES[] = {
  { 0, 1, 2, 3, 2, 36, { 4,5,1,4,8,5,8,9,5,5,6,2,5,9,6,9,10,6,6,7,3,6,10,7,10,11,7,16,15,12,17,16,13,18,17,14 }, 2, { { 0, 27, 0 }, { 27, 9, 2 } } },
  { 1, 0, 2, 3, 2, 36, { 0,4,1,4,5,1,4,8,5,1,5,2,5,6,2,5,9,6,2,6,3,6,7,3,6,10,7,15,16,12,16,17,13,17,18,14 }, 2, { { 0, 27, 0 }, { 27, 9, 1 } } },
  { 0, 0, 1, 3, 1, 0, { 0 }, 1, { { 0, 0, 0 } } },
};

int main(void) {
  bool control = getenv("T3_TEST_CONTROL") != NULL;
  int fails = 0;
  for (size_t k = 0; k < sizeof CASES / sizeof CASES[0]; k++) {
    t3_geometry *g = t3_cylinder_geometry_new(CASES[k].rt, CASES[k].rb, CASES[k].h, CASES[k].rs, CASES[k].hs, false);
    const t3_attribute *ix = g->index;
    int n = ix ? ix->count : 0;
    /* the control: the old torso, every segment's two triangles (6 * rs * hs indices) */
    int want_n = control ? 6 * CASES[k].rs * CASES[k].hs + (CASES[k].rt > 0 ? 3 * CASES[k].rs : 0) + (CASES[k].rb > 0 ? 3 * CASES[k].rs : 0) : CASES[k].n_index;
    bool ok = n == want_n;
    for (int i = 0; ok && !control && i < n; i++) {
      unsigned v = ix->type == T3_UINT16 ? ((const uint16_t *)ix->array)[i] : ((const uint32_t *)ix->array)[i];
      if ((int)v != CASES[k].index[i]) { ok = false; printf("  index[%d] %u, three.js %d\n", i, v, CASES[k].index[i]); }
    }
    if (!control) {
      if (g->group_count != CASES[k].n_groups) ok = false;
      for (int i = 0; ok && i < g->group_count; i++)
        if (g->groups[i].start != CASES[k].groups[i][0] || g->groups[i].count != CASES[k].groups[i][1] || g->groups[i].material_index != CASES[k].groups[i][2]) {
          ok = false;
          printf("  group %d: %d %d %d, three.js %d %d %d\n", i, g->groups[i].start, g->groups[i].count, g->groups[i].material_index,
                 CASES[k].groups[i][0], CASES[k].groups[i][1], CASES[k].groups[i][2]);
        }
    }
    printf("%s cylinder(%g, %g, %g, %d, %d): %d indices (want %d)\n", ok ? "ok  " : "FAIL", CASES[k].rt, CASES[k].rb, CASES[k].h,
           CASES[k].rs, CASES[k].hs, n, want_n);
    fails += !ok;
    t3_release(g);
  }
  /* a 12-segment cone: three.js's 24 triangles */
  t3_geometry *cone = t3_cone_geometry_new(1, 2, 12, 1, false);
  int tris = cone->index->count / 3;
  bool ok = tris == (control ? 36 : 24);
  printf("%s cone(1, 2, 12): %d triangles (want %d)\n", ok ? "ok  " : "FAIL", tris, control ? 36 : 24);
  fails += !ok;
  t3_release(cone);
  return fails ? 1 : 0;
}
