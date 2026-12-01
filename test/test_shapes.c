/* Path, Shape, ShapeUtils, Earcut, ShapeGeometry, ExtrudeGeometry and CapsuleGeometry (src/shapes.inc) against
 * three.js r187: test/test_shapes.mjs writes the cases in a small line language, this program builds each with
 * three.c and prints one JSON line per case (the geometry's attributes, index and groups, or triangulateShape's
 * faces), and the script builds the same cases with three.js and diffs them.
 *
 *   node test/test_shapes.mjs build/test/test_shapes
 *
 * Case file, one statement per line:
 *   case <name> extrude <depth> <steps> <curveSegments> <bevelEnabled> <bevelThickness> <bevelSize> <bevelOffset> <bevelSegments>
 *                       (u = three.js's default for that option)
 *   case <name> shapegeo <curveSegments>      ShapeGeometry(shape)
 *   case <name> shapegeoarr <curveSegments>   ShapeGeometry([shapes])
 *   case <name> capsule <r> <h> <capSegments> <radialSegments> <heightSegments>
 *   case <name> tri, then "contour x y ..." and "hole_pts x y ..." lines (ShapeUtils.triangulateShape)
 *   shape [x y ...]      new Shape(points)          hole [x y ...]   shape.holes.push(new Path(points))
 *   M x y | L x y | Q cx cy x y | C c1x c1y c2x c2y x y | A x y r a0 a1 cw (absarc) | R x y r a0 a1 cw (arc)
 *   E x y rx ry a0 a1 cw rot (absellipse) | S x y ... (splineThru) | Z (closePath)       applied to the last shape/hole
 *   end */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "three.h"

#define MAXTOK 4096
static char *tok[MAXTOK];
static int ntok;
static double num(int i) { return strtod(tok[i], NULL); }

static void print_attr(const char *name, const t3_attribute *a) {
  printf(",\"%s\":", name);
  if (!a) { printf("null"); return; }
  printf("[");
  const float *f = (const float *)a->array;
  for (int i = 0; i < a->count * a->item_size; i++) printf(i ? ",%.9g" : "%.9g", (double)f[i]);
  printf("]");
}
static void print_geometry(const char *name, t3_geometry *g) {
  printf("{\"name\":\"%s\"", name);
  print_attr("position", g->attributes[T3_ATTR_POSITION]);
  print_attr("normal", g->attributes[T3_ATTR_NORMAL]);
  print_attr("uv", g->attributes[T3_ATTR_UV]);
  printf(",\"index\":");
  if (g->index) {
    printf("{\"type\":%d,\"array\":[", g->index->type == T3_UINT16 ? 16 : 32);
    for (int i = 0; i < g->index->count; i++) {
      const unsigned v = g->index->type == T3_UINT16 ? ((const uint16_t *)g->index->array)[i] : ((const uint32_t *)g->index->array)[i];
      printf(i ? ",%u" : "%u", v);
    }
    printf("]}");
  } else printf("null");
  printf(",\"groups\":[");
  for (int i = 0; i < g->group_count; i++)
    printf(i ? ",[%d,%d,%d]" : "[%d,%d,%d]", g->groups[i].start, g->groups[i].count, g->groups[i].material_index);
  printf("]}\n");
}

static t3_vec2 *read_pts(int from, int *n) {
  *n = (ntok - from) / 2;
  t3_vec2 *p = malloc(sizeof(t3_vec2) * (size_t)(*n ? *n : 1));
  for (int i = 0; i < *n; i++) p[i] = (t3_vec2){ num(from + i * 2), num(from + i * 2 + 1) };
  return p;
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s <cases.txt>\n", argv[0]); return 2; }
  FILE *f = fopen(argv[1], "r");
  if (!f) { perror(argv[1]); return 2; }
  static char line[1 << 20];
  char name[256] = "", kind[32] = "";
  char *case_args[16]; int case_nargs = 0;
  static char case_buf[4096];
  t3_shape *shapes[64]; int nshapes = 0;
  void *cur = NULL;
  t3_vec2 *contour = NULL; int contour_n = 0;
  t3_vec2 *holes[64]; int hole_n[64]; int nholes = 0;
  t3_path *pending = NULL; /* a hole the case is still drawing: three.js pushes the Path itself, three.c copies it */
#define FLUSH() do { if (pending) { t3_shape_add_hole(shapes[nshapes - 1], pending); t3_release(pending); pending = NULL; } } while (0)
  while (fgets(line, sizeof line, f)) {
    ntok = 0;
    for (char *s = strtok(line, " \t\r\n"); s && ntok < MAXTOK; s = strtok(NULL, " \t\r\n")) tok[ntok++] = s;
    if (!ntok) continue;
    const char *op = tok[0];
    if (!strcmp(op, "case")) {
      snprintf(name, sizeof name, "%s", tok[1]);
      snprintf(kind, sizeof kind, "%s", tok[2]);
      /* keep the arguments: strtok's buffer is reused by later lines */
      size_t at = 0; case_nargs = 0;
      for (int i = 3; i < ntok && case_nargs < 16; i++) {
        const size_t l = strlen(tok[i]) + 1;
        memcpy(case_buf + at, tok[i], l);
        case_args[case_nargs++] = case_buf + at;
        at += l;
      }
      nshapes = 0; cur = NULL; nholes = 0;
      free(contour); contour = NULL; contour_n = 0;
    } else if (!strcmp(op, "shape")) {
      FLUSH();
      int n; t3_vec2 *p = read_pts(1, &n);
      shapes[nshapes++] = t3_shape_new(n ? p : NULL, n);
      cur = shapes[nshapes - 1];
      free(p);
    } else if (!strcmp(op, "hole")) {
      int n; t3_vec2 *p = read_pts(1, &n);
      FLUSH();
      cur = pending = t3_path_new(n ? p : NULL, n);
      free(p);
    } else if (!strcmp(op, "M")) t3_path_move_to(cur, num(1), num(2));
    else if (!strcmp(op, "L")) t3_path_line_to(cur, num(1), num(2));
    else if (!strcmp(op, "Q")) t3_path_quadratic_curve_to(cur, num(1), num(2), num(3), num(4));
    else if (!strcmp(op, "C")) t3_path_bezier_curve_to(cur, num(1), num(2), num(3), num(4), num(5), num(6));
    else if (!strcmp(op, "A")) t3_path_absarc(cur, num(1), num(2), num(3), num(4), num(5), num(6) != 0);
    else if (!strcmp(op, "R")) t3_path_arc(cur, num(1), num(2), num(3), num(4), num(5), num(6) != 0);
    else if (!strcmp(op, "E")) t3_path_absellipse(cur, num(1), num(2), num(3), num(4), num(5), num(6), num(7) != 0, num(8));
    else if (!strcmp(op, "S")) { int n; t3_vec2 *p = read_pts(1, &n); t3_path_spline_thru(cur, p, n); free(p); }
    else if (!strcmp(op, "Z")) t3_path_close_path(cur);
     else if (!strcmp(op, "contour")) contour = read_pts(1, &contour_n);
    else if (!strcmp(op, "hole_pts")) { holes[nholes] = read_pts(1, &hole_n[nholes]); nholes++; }
    else if (!strcmp(op, "end")) {
      FLUSH();
      t3_geometry *g = NULL;
#define ARG(i) ((i) < case_nargs && strcmp(case_args[i], "u") ? strtod(case_args[i], NULL) : NAN)
      if (!strcmp(kind, "extrude")) {
        t3_extrude_options o = t3_extrude_options_default();
        if (!isnan(ARG(0))) o.depth = ARG(0);
        if (!isnan(ARG(1))) o.steps = (int)ARG(1);
        if (!isnan(ARG(2))) o.curve_segments = (int)ARG(2);
        if (!isnan(ARG(3))) o.bevel_enabled = ARG(3) != 0;
        if (!isnan(ARG(4))) o.bevel_thickness = ARG(4);
        if (!isnan(ARG(5))) o.bevel_size = ARG(5);
        if (!isnan(ARG(6))) o.bevel_offset = ARG(6);
        if (!isnan(ARG(7))) o.bevel_segments = (int)ARG(7);
        g = t3_extrude_geometry_new((const t3_shape *const *)shapes, nshapes, &o);
      } else if (!strcmp(kind, "shapegeo")) {
        g = t3_shape_geometry_new(shapes[0], (int)ARG(0));
      } else if (!strcmp(kind, "shapegeoarr")) {
        g = t3_shape_geometry_new_multi((const t3_shape *const *)shapes, nshapes, (int)ARG(0));
      } else if (!strcmp(kind, "capsule")) {
        g = t3_capsule_geometry_new(ARG(0), ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4));
      } else if (!strcmp(kind, "tri")) {
        int *faces = NULL;
        const int nf = t3_shape_utils_triangulate_shape(contour, contour_n, (const t3_vec2 *const *)holes, hole_n,
                                                         nholes, &faces);
        printf("{\"name\":\"%s\",\"faces\":[", name);
        for (int i = 0; i < nf * 3; i++) printf(i ? ",%d" : "%d", faces[i]);
        printf("]}\n");
        free(faces);
        for (int i = 0; i < nholes; i++) free(holes[i]);
        nholes = 0;
      }
      if (g) { print_geometry(name, g); t3_release(g); }
      for (int i = 0; i < nshapes; i++) t3_release(shapes[i]);
      nshapes = 0;
    }
  }
  fclose(f);
  return 0;
}
