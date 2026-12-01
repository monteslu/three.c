/* Path, Shape, ShapeUtils, Earcut, ShapeGeometry, ExtrudeGeometry and CapsuleGeometry (three.js r187 extras/core and
 * geometries), function by function as three.js writes them, in doubles as JS computes. Included by curves.c. */
typedef struct { double x, y; } dvec2;
typedef struct { double x, y, z; } dvec3;

/* ── Earcut ──
 * Earcut.triangulate(data, holeIndices, dim = 2): data holds n_coords numbers (dim per vertex), hole_indices the
 * vertex index each hole starts at. Writes a malloc'd array of vertex indices (3 per triangle) to *out (free it)
 * and returns how many indices it holds. */
static int sp_earcut_triangulate(const double *data, int n_coords, const int *hole_indices, int hole_count, int dim,
                           int **out);

/* ── ShapeUtils ── */
static double sp_shape_utils_area(const dvec2 *contour, int n);
static bool sp_shape_utils_is_clock_wise(const dvec2 *pts, int n);
/* ShapeUtils.triangulateShape(contour, holes): faces as vertex indices into contour followed by every hole in
 * order. As three.js does, a closing point equal to the first is dropped from the contour and from each hole first:
 * *contour_n and hole_n[i] are updated when that happens. Writes malloc'd faces (3 ints per face) to *faces and
 * returns the face count. */
static int sp_shape_utils_triangulate_shape(const dvec2 *contour, int *contour_n, const dvec2 *const *holes,
                                      int *hole_n, int hole_count, int **faces);

/* ── Curves (2D) as Path holds them ── */
typedef enum {
  SC_LINE_CURVE, SC_QUADRATIC_BEZIER_CURVE, SC_CUBIC_BEZIER_CURVE, SC_ELLIPSE_CURVE, SC_SPLINE_CURVE
} shape_curve_type;

typedef struct shape_curve {
  shape_curve_type type;
  dvec2 v0, v1, v2, v3; /* Line: v1 -> v2. Quadratic: v0 v1 v2. Cubic: v0 v1 v2 v3 */
  /* EllipseCurve */
  double a_x, a_y, x_radius, y_radius, a_start_angle, a_end_angle, a_rotation;
  bool a_clockwise;
  /* SplineCurve */
  dvec2 *points; int point_count;
  /* Curve.arcLengthDivisions (200) and the getLengths() cache */
  int arc_length_divisions;
  double *cache_arc_lengths; int cache_count;
} shape_curve;

/* curve.getPoint(t) */
static dvec2 shape_curve_get_point(const shape_curve *c, double t);
/* curve.getPointAt(u) (arc-length parameter; Line maps u straight to t as three.js does) */
static dvec2 shape_curve_get_point_at(shape_curve *c, double u);
/* curve.getLength() */
static double shape_curve_get_length(shape_curve *c);

/* ── Path (CurvePath) ── */
typedef struct sp_path {
  shape_curve *curves; int curve_count, curve_cap;
  dvec2 current_point;
  bool auto_close;
  double *cache_lengths; int cache_lengths_count;
} sp_path;

/* new THREE.Path(points): points may be NULL / n 0 for an empty path (setFromPoints otherwise) */
static void sp_path_init(sp_path *p);         /* an empty path in caller storage */
static void sp_path_dispose(sp_path *p);      /* frees what a sp_path_init'd path holds */
static void sp_path_copy(sp_path *dst, const sp_path *src); /* dst = src.clone() into an init'd/empty dst */
static void sp_path_set_from_points(sp_path *p, const dvec2 *points, int n);
static void sp_path_move_to(sp_path *p, double x, double y);
static void sp_path_line_to(sp_path *p, double x, double y);
static void sp_path_quadratic_curve_to(sp_path *p, double cpx, double cpy, double x, double y);
static void sp_path_bezier_curve_to(sp_path *p, double cp1x, double cp1y, double cp2x, double cp2y, double x, double y);
static void sp_path_spline_thru(sp_path *p, const dvec2 *pts, int n);
static void sp_path_arc(sp_path *p, double x, double y, double radius, double start_angle, double end_angle,
                  bool clockwise);
static void sp_path_absarc(sp_path *p, double x, double y, double radius, double start_angle, double end_angle,
                     bool clockwise);
static void sp_path_ellipse(sp_path *p, double x, double y, double x_radius, double y_radius, double start_angle,
                      double end_angle, bool clockwise, double rotation);
static void sp_path_absellipse(sp_path *p, double x, double y, double x_radius, double y_radius, double start_angle,
                         double end_angle, bool clockwise, double rotation);
/* CurvePath.closePath() */
static void sp_path_close_path(sp_path *p);
/* CurvePath.getPoints(divisions = 12): malloc'd points to *out, returns the count */
static int sp_path_get_points(const sp_path *p, int divisions, dvec2 **out);
/* CurvePath.getSpacedPoints(divisions = 40) */
static int sp_path_get_spaced_points(sp_path *p, int divisions, dvec2 **out);
/* CurvePath.getPoint(t) / getLength() */
static dvec2 sp_path_get_point(sp_path *p, double t);
static double sp_path_get_length(sp_path *p);

/* ── Shape ── a Path (its first member, so &shape->path works with every sp_path_* call) plus holes */
typedef struct sp_shape {
  sp_path path;
  sp_path *holes; int hole_count, hole_cap;
} sp_shape;

/* new THREE.Shape(points) (points may be NULL / n 0) */
/* shape.holes.push(hole): the shape keeps its own copy (free yours) */
static void sp_shape_add_hole(sp_shape *s, const sp_path *hole);
/* shape.holes.push(new THREE.Path(points)) and returns the new hole (owned by the shape) */

/* shape.extractPoints(divisions) */
typedef struct {
  dvec2 *shape; int shape_count;
  dvec2 **holes; int *hole_counts; int hole_count;
} shape_points;
static void sp_shape_extract_points(const sp_shape *s, int divisions, shape_points *out);
static void shape_points_free(shape_points *sp);

/* ── ShapeGeometry ──
 * new ShapeGeometry(shape, curveSegments = 12): indexed, position / normal (0,0,1) / uv (world xy); no groups */
static t3_geometry *sp_shape_geometry_new(const sp_shape *shape, int curve_segments);
/* new ShapeGeometry([shapes...], curveSegments): one group per shape (material index = shape index) */
static t3_geometry *sp_shape_geometry_new_array(const sp_shape *const *shapes, int n, int curve_segments);

/* ── ExtrudeGeometry ── */
typedef struct {
  int curve_segments;     /* 12 */
  int steps;              /* 1 */
  double depth;           /* 1 */
  bool bevel_enabled;     /* true */
  double bevel_thickness; /* 0.2 */
  double bevel_size;      /* NAN = three.js's default, bevelThickness - 0.1 */
  double bevel_offset;    /* 0 */
  int bevel_segments;     /* 3 */
} sp_extrude_options;
/* three.js's defaults; set the fields an options object names */
static sp_extrude_options sp_extrude_options_default(void);
/* new ExtrudeGeometry(shapes, options): non-indexed, position / uv (WorldUVGenerator) / normal
 * (computeVertexNormals), groups 0 (caps) and 1 (sides) per shape. opts NULL = defaults. */
static t3_geometry *sp_extrude_geometry_new(const sp_shape *const *shapes, int n, const sp_extrude_options *opts);

/* ── CapsuleGeometry(radius = 1, height = 1, capSegments = 4, radialSegments = 8, heightSegments = 1) ── */
static t3_geometry *sp_capsule_geometry_new(double radius, double height, int cap_segments, int radial_segments,
                                      int height_segments);

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EPS DBL_EPSILON /* Number.EPSILON */
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ── small growable arrays ── */
typedef struct { double *a; int n, cap; } dbuf;
typedef struct { int *a; int n, cap; } ibuf;
typedef struct { dvec2 *a; int n, cap; } vbuf;
static void *grow(void *p, int *cap, int need, size_t el) {
  if (need <= *cap) return p;
  int c = *cap ? *cap : 16;
  while (c < need) c *= 2;
  *cap = c;
  return realloc(p, (size_t)c * el);
}
static void dpush(dbuf *b, double x) { b->a = grow(b->a, &b->cap, b->n + 1, sizeof(double)); b->a[b->n++] = x; }
static void ipush(ibuf *b, int x) { b->a = grow(b->a, &b->cap, b->n + 1, sizeof(int)); b->a[b->n++] = x; }
static void vpush(vbuf *b, dvec2 x) { b->a = grow(b->a, &b->cap, b->n + 1, sizeof(dvec2)); b->a[b->n++] = x; }
static bool veq(dvec2 a, dvec2 b) { return a.x == b.x && a.y == b.y; }
static void vreverse(dvec2 *a, int n) {
  for (int i = 0, j = n - 1; i < j; i++, j--) { dvec2 t = a[i]; a[i] = a[j]; a[j] = t; }
}

/* ════════════════════════════ Earcut ════════════════════════════ */

typedef struct ec_node {
  int i;
  double x, y;
  struct ec_node *prev, *next;
  int32_t z;
  struct ec_node *prev_z, *next_z;
  bool steiner;
} ec_node;

typedef struct {
  ec_node **blocks; int nblocks, cap_blocks, used; /* node pool, 1024 per block */
  ibuf *tri;
} ec_ctx;

static ec_node *create_node(ec_ctx *c, int i, double x, double y) {
  if (c->nblocks == 0 || c->used == 1024) {
    c->blocks = grow(c->blocks, &c->cap_blocks, c->nblocks + 1, sizeof(ec_node *));
    c->blocks[c->nblocks++] = malloc(sizeof(ec_node) * 1024);
    c->used = 0;
  }
  ec_node *p = &c->blocks[c->nblocks - 1][c->used++];
  *p = (ec_node){ .i = i, .x = x, .y = y };
  return p;
}
static ec_node *insert_node(ec_ctx *c, int i, double x, double y, ec_node *last) {
  ec_node *p = create_node(c, i, x, y);
  if (!last) {
    p->prev = p;
    p->next = p;
  } else {
    p->next = last->next;
    p->prev = last;
    last->next->prev = p;
    last->next = p;
  }
  return p;
}
static void remove_node(ec_node *p) {
  p->next->prev = p->prev;
  p->prev->next = p->next;
  if (p->prev_z) p->prev_z->next_z = p->next_z;
  if (p->next_z) p->next_z->prev_z = p->prev_z;
}
static double signed_area(const double *data, int start, int end, int dim) {
  double sum = 0;
  for (int i = start, j = end - dim; i < end; i += dim) {
    sum += (data[j] - data[i]) * (data[i + 1] + data[j + 1]);
    j = i;
  }
  return sum;
}
/* signed area of a triangle */
static double area(const ec_node *p, const ec_node *q, const ec_node *r) {
  return (q->y - p->y) * (r->x - q->x) - (q->x - p->x) * (r->y - q->y);
}
static bool equals(const ec_node *p1, const ec_node *p2) { return p1->x == p2->x && p1->y == p2->y; }

/* create a circular doubly linked list from polygon points in the specified winding order */
static ec_node *linked_list(ec_ctx *c, const double *data, int start, int end, int dim, bool clockwise) {
  ec_node *last = NULL;
  if (clockwise == (signed_area(data, start, end, dim) > 0)) {
    for (int i = start; i < end; i += dim) last = insert_node(c, i / dim, data[i], data[i + 1], last);
  } else {
    for (int i = end - dim; i >= start; i -= dim) last = insert_node(c, i / dim, data[i], data[i + 1], last);
  }
  if (last && equals(last, last->next)) {
    remove_node(last);
    last = last->next;
  }
  return last;
}
/* eliminate colinear or duplicate points */
static ec_node *filter_points(ec_node *start, ec_node *end) {
  if (!start) return start;
  if (!end) end = start;
  ec_node *p = start;
  bool again;
  do {
    again = false;
    if (!p->steiner && (equals(p, p->next) || area(p->prev, p, p->next) == 0)) {
      remove_node(p);
      p = end = p->prev;
      if (p == p->next) break;
      again = true;
    } else {
      p = p->next;
    }
  } while (again || p != end);
  return end;
}
static int32_t z_order(double x, double y, double min_x, double min_y, double inv_size) {
  /* coords are transformed into non-negative 15-bit integer range */
  int32_t xi = (int32_t)((x - min_x) * inv_size);
  int32_t yi = (int32_t)((y - min_y) * inv_size);
  xi = (xi | (xi << 8)) & 0x00FF00FF;
  xi = (xi | (xi << 4)) & 0x0F0F0F0F;
  xi = (xi | (xi << 2)) & 0x33333333;
  xi = (xi | (xi << 1)) & 0x55555555;
  yi = (yi | (yi << 8)) & 0x00FF00FF;
  yi = (yi | (yi << 4)) & 0x0F0F0F0F;
  yi = (yi | (yi << 2)) & 0x33333333;
  yi = (yi | (yi << 1)) & 0x55555555;
  return xi | (yi << 1);
}
static bool point_in_triangle(double ax, double ay, double bx, double by, double cx, double cy, double px, double py) {
  return (cx - px) * (ay - py) >= (ax - px) * (cy - py) &&
         (ax - px) * (by - py) >= (bx - px) * (ay - py) &&
         (bx - px) * (cy - py) >= (cx - px) * (by - py);
}
static bool point_in_triangle_except_first(double ax, double ay, double bx, double by, double cx, double cy, double px,
                                           double py) {
  return !(ax == px && ay == py) && point_in_triangle(ax, ay, bx, by, cx, cy, px, py);
}
static double dmin3(double a, double b, double c) { double m = a < b ? a : b; return m < c ? m : c; }
static double dmax3(double a, double b, double c) { double m = a > b ? a : b; return m > c ? m : c; }

/* check whether a polygon node forms a valid ear with adjacent nodes */
static bool is_ear(const ec_node *ear) {
  const ec_node *a = ear->prev, *b = ear, *c = ear->next;
  if (area(a, b, c) >= 0) return false; /* reflex, can't be an ear */
  const double ax = a->x, bx = b->x, cx = c->x, ay = a->y, by = b->y, cy = c->y;
  const double x0 = dmin3(ax, bx, cx), y0 = dmin3(ay, by, cy), x1 = dmax3(ax, bx, cx), y1 = dmax3(ay, by, cy);
  const ec_node *p = c->next;
  while (p != a) {
    if (p->x >= x0 && p->x <= x1 && p->y >= y0 && p->y <= y1 &&
        point_in_triangle_except_first(ax, ay, bx, by, cx, cy, p->x, p->y) && area(p->prev, p, p->next) >= 0)
      return false;
    p = p->next;
  }
  return true;
}
static bool is_ear_hashed(const ec_node *ear, double min_x, double min_y, double inv_size) {
  const ec_node *a = ear->prev, *b = ear, *c = ear->next;
  if (area(a, b, c) >= 0) return false;
  const double ax = a->x, bx = b->x, cx = c->x, ay = a->y, by = b->y, cy = c->y;
  const double x0 = dmin3(ax, bx, cx), y0 = dmin3(ay, by, cy), x1 = dmax3(ax, bx, cx), y1 = dmax3(ay, by, cy);
  const int32_t min_z = z_order(x0, y0, min_x, min_y, inv_size), max_z = z_order(x1, y1, min_x, min_y, inv_size);
  const ec_node *p = ear->prev_z, *n = ear->next_z;
  /* look for points inside the triangle in both directions */
  while (p && p->z >= min_z && n && n->z <= max_z) {
    if (p->x >= x0 && p->x <= x1 && p->y >= y0 && p->y <= y1 && p != a && p != c &&
        point_in_triangle_except_first(ax, ay, bx, by, cx, cy, p->x, p->y) && area(p->prev, p, p->next) >= 0)
      return false;
    p = p->prev_z;
    if (n->x >= x0 && n->x <= x1 && n->y >= y0 && n->y <= y1 && n != a && n != c &&
        point_in_triangle_except_first(ax, ay, bx, by, cx, cy, n->x, n->y) && area(n->prev, n, n->next) >= 0)
      return false;
    n = n->next_z;
  }
  /* look for remaining points in decreasing z-order */
  while (p && p->z >= min_z) {
    if (p->x >= x0 && p->x <= x1 && p->y >= y0 && p->y <= y1 && p != a && p != c &&
        point_in_triangle_except_first(ax, ay, bx, by, cx, cy, p->x, p->y) && area(p->prev, p, p->next) >= 0)
      return false;
    p = p->prev_z;
  }
  /* look for remaining points in increasing z-order */
  while (n && n->z <= max_z) {
    if (n->x >= x0 && n->x <= x1 && n->y >= y0 && n->y <= y1 && n != a && n != c &&
        point_in_triangle_except_first(ax, ay, bx, by, cx, cy, n->x, n->y) && area(n->prev, n, n->next) >= 0)
      return false;
    n = n->next_z;
  }
  return true;
}
static int sign(double v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }
static bool on_segment(const ec_node *p, const ec_node *q, const ec_node *r) {
  return q->x <= fmax(p->x, r->x) && q->x >= fmin(p->x, r->x) && q->y <= fmax(p->y, r->y) && q->y >= fmin(p->y, r->y);
}
/* check if two segments intersect */
static bool intersects(const ec_node *p1, const ec_node *q1, const ec_node *p2, const ec_node *q2) {
  const int o1 = sign(area(p1, q1, p2));
  const int o2 = sign(area(p1, q1, q2));
  const int o3 = sign(area(p2, q2, p1));
  const int o4 = sign(area(p2, q2, q1));
  if (o1 != o2 && o3 != o4) return true; /* general case */
  if (o1 == 0 && on_segment(p1, p2, q1)) return true;
  if (o2 == 0 && on_segment(p1, q2, q1)) return true;
  if (o3 == 0 && on_segment(p2, p1, q2)) return true;
  if (o4 == 0 && on_segment(p2, q1, q2)) return true;
  return false;
}
/* check if a polygon diagonal intersects any polygon segments */
static bool intersects_polygon(const ec_node *a, const ec_node *b) {
  const ec_node *p = a;
  do {
    if (p->i != a->i && p->next->i != a->i && p->i != b->i && p->next->i != b->i && intersects(p, p->next, a, b))
      return true;
    p = p->next;
  } while (p != a);
  return false;
}
/* check if a polygon diagonal is locally inside the polygon */
static bool locally_inside(const ec_node *a, const ec_node *b) {
  return area(a->prev, a, a->next) < 0 ? area(a, b, a->next) >= 0 && area(a, a->prev, b) >= 0
                                       : area(a, b, a->prev) < 0 || area(a, a->next, b) < 0;
}
/* check if the middle point of a polygon diagonal is inside the polygon */
static bool middle_inside(const ec_node *a, const ec_node *b) {
  const ec_node *p = a;
  bool inside = false;
  const double px = (a->x + b->x) / 2, py = (a->y + b->y) / 2;
  do {
    if (((p->y > py) != (p->next->y > py)) && p->next->y != p->y &&
        (px < (p->next->x - p->x) * (py - p->y) / (p->next->y - p->y) + p->x))
      inside = !inside;
    p = p->next;
  } while (p != a);
  return inside;
}
/* check if a diagonal between two polygon nodes is valid (lies in polygon interior) */
static bool is_valid_diagonal(const ec_node *a, const ec_node *b) {
  return a->next->i != b->i && a->prev->i != b->i && !intersects_polygon(a, b) &&
         ((locally_inside(a, b) && locally_inside(b, a) && middle_inside(a, b) &&
           (area(a->prev, a, b->prev) != 0 || area(a, b->prev, b) != 0)) ||
          (equals(a, b) && area(a->prev, a, a->next) > 0 && area(b->prev, b, b->next) > 0));
}
/* link two polygon vertices with a bridge */
static ec_node *split_polygon(ec_ctx *c, ec_node *a, ec_node *b) {
  ec_node *a2 = create_node(c, a->i, a->x, a->y), *b2 = create_node(c, b->i, b->x, b->y), *an = a->next, *bp = b->prev;
  a->next = b;
  b->prev = a;
  a2->next = an;
  an->prev = a2;
  b2->next = a2;
  a2->prev = b2;
  bp->next = b2;
  b2->prev = bp;
  return b2;
}
/* Simon Tatham's linked list merge sort algorithm */
static ec_node *sort_linked(ec_node *list) {
  int num_merges, in_size = 1;
  do {
    ec_node *p = list, *e, *tail = NULL;
    list = NULL;
    num_merges = 0;
    while (p) {
      num_merges++;
      ec_node *q = p;
      int p_size = 0;
      for (int i = 0; i < in_size; i++) {
        p_size++;
        q = q->next_z;
        if (!q) break;
      }
      int q_size = in_size;
      while (p_size > 0 || (q_size > 0 && q)) {
        if (p_size != 0 && (q_size == 0 || !q || p->z <= q->z)) {
          e = p;
          p = p->next_z;
          p_size--;
        } else {
          e = q;
          q = q->next_z;
          q_size--;
        }
        if (tail) tail->next_z = e;
        else list = e;
        e->prev_z = tail;
        tail = e;
      }
      p = q;
    }
    tail->next_z = NULL;
    in_size *= 2;
  } while (num_merges > 1);
  return list;
}
/* interlink polygon nodes in z-order */
static void index_curve(ec_node *start, double min_x, double min_y, double inv_size) {
  ec_node *p = start;
  do {
    if (p->z == 0) p->z = z_order(p->x, p->y, min_x, min_y, inv_size);
    p->prev_z = p->prev;
    p->next_z = p->next;
    p = p->next;
  } while (p != start);
  p->prev_z->next_z = NULL;
  p->prev_z = NULL;
  sort_linked(p);
}
static void earcut_linked(ec_ctx *c, ec_node *ear, int dim, double min_x, double min_y, double inv_size, int pass);
/* go through all polygon nodes and cure small local self-intersections */
static ec_node *cure_local_intersections(ec_ctx *c, ec_node *start) {
  ec_node *p = start;
  do {
    ec_node *a = p->prev, *b = p->next->next;
    if (!equals(a, b) && intersects(a, p, p->next, b) && locally_inside(a, b) && locally_inside(b, a)) {
      ipush(c->tri, a->i);
      ipush(c->tri, p->i);
      ipush(c->tri, b->i);
      /* remove two nodes involved */
      remove_node(p);
      remove_node(p->next);
      p = start = b;
    }
    p = p->next;
  } while (p != start);
  return filter_points(p, NULL);
}
/* try splitting polygon into two and triangulate them independently */
static void split_earcut(ec_ctx *c, ec_node *start, int dim, double min_x, double min_y, double inv_size) {
  ec_node *a = start;
  do {
    ec_node *b = a->next->next;
    while (b != a->prev) {
      if (a->i != b->i && is_valid_diagonal(a, b)) {
        ec_node *cc = split_polygon(c, a, b);
        a = filter_points(a, a->next);
        cc = filter_points(cc, cc->next);
        earcut_linked(c, a, dim, min_x, min_y, inv_size, 0);
        earcut_linked(c, cc, dim, min_x, min_y, inv_size, 0);
        return;
      }
      b = b->next;
    }
    a = a->next;
  } while (a != start);
}
/* main ear slicing loop which triangulates a polygon (given as a linked list) */
static void earcut_linked(ec_ctx *c, ec_node *ear, int dim, double min_x, double min_y, double inv_size, int pass) {
  if (!ear) return;
  /* interlink polygon nodes in z-order */
  if (!pass && inv_size != 0) index_curve(ear, min_x, min_y, inv_size);
  ec_node *stop = ear;
  /* iterate through ears, slicing them one by one */
  while (ear->prev != ear->next) {
    ec_node *prev = ear->prev, *next = ear->next;
    if (inv_size != 0 ? is_ear_hashed(ear, min_x, min_y, inv_size) : is_ear(ear)) {
      ipush(c->tri, prev->i);
      ipush(c->tri, ear->i);
      ipush(c->tri, next->i);
      remove_node(ear);
      /* skipping the next vertex leads to less sliver triangles */
      ear = next->next;
      stop = next->next;
      continue;
    }
    ear = next;
    /* if we looped through the whole remaining polygon and can't find any more ears */
    if (ear == stop) {
      if (!pass) {
        earcut_linked(c, filter_points(ear, NULL), dim, min_x, min_y, inv_size, 1);
      } else if (pass == 1) {
        ear = cure_local_intersections(c, filter_points(ear, NULL));
        earcut_linked(c, ear, dim, min_x, min_y, inv_size, 2);
      } else if (pass == 2) {
        split_earcut(c, ear, dim, min_x, min_y, inv_size);
      }
      break;
    }
  }
}
/* find the leftmost node of a polygon ring */
static ec_node *get_leftmost(ec_node *start) {
  ec_node *p = start, *leftmost = start;
  do {
    if (p->x < leftmost->x || (p->x == leftmost->x && p->y < leftmost->y)) leftmost = p;
    p = p->next;
  } while (p != start);
  return leftmost;
}
static double compare_xy_slope(const ec_node *a, const ec_node *b) {
  double result = a->x - b->x;
  if (result == 0) {
    result = a->y - b->y;
    if (result == 0) {
      const double a_slope = (a->next->y - a->y) / (a->next->x - a->x);
      const double b_slope = (b->next->y - b->y) / (b->next->x - b->x);
      result = a_slope - b_slope;
    }
  }
  return result != result ? 0 : result; /* a NaN comparison result sorts as 0, as Array.prototype.sort */
}
/* whether sector in vertex m contains sector in vertex p in the same coordinates */
static bool sector_contains_sector(const ec_node *m, const ec_node *p) {
  return area(m->prev, m, p->prev) < 0 && area(p->next, m, m->next) < 0;
}
/* David Eberly's algorithm for finding a bridge between hole and outer polygon */
static ec_node *find_hole_bridge(ec_node *hole, ec_node *outer_node) {
  ec_node *p = outer_node, *m = NULL;
  const double hx = hole->x, hy = hole->y;
  double qx = -INFINITY;
  if (equals(hole, p)) return p;
  do {
    if (equals(hole, p->next)) return p->next;
    else if (hy <= p->y && hy >= p->next->y && p->next->y != p->y) {
      const double x = p->x + (hy - p->y) * (p->next->x - p->x) / (p->next->y - p->y);
      if (x <= hx && x > qx) {
        qx = x;
        m = p->x < p->next->x ? p : p->next;
        if (x == hx) return m; /* hole touches outer segment; pick leftmost endpoint */
      }
    }
    p = p->next;
  } while (p != outer_node);
  if (!m) return NULL;
  ec_node *stop = m;
  const double mx = m->x, my = m->y;
  double tan_min = INFINITY;
  p = m;
  do {
    if (hx >= p->x && p->x >= mx && hx != p->x &&
        point_in_triangle(hy < my ? hx : qx, hy, mx, my, hy < my ? qx : hx, hy, p->x, p->y)) {
      const double tan = fabs(hy - p->y) / (hx - p->x); /* tangential */
      if (locally_inside(p, hole) &&
          (tan < tan_min || (tan == tan_min && (p->x > m->x || (p->x == m->x && sector_contains_sector(m, p)))))) {
        m = p;
        tan_min = tan;
      }
    }
    p = p->next;
  } while (p != stop);
  return m;
}
static ec_node *eliminate_hole(ec_ctx *c, ec_node *hole, ec_node *outer_node) {
  ec_node *bridge = find_hole_bridge(hole, outer_node);
  if (!bridge) return outer_node;
  ec_node *bridge_reverse = split_polygon(c, bridge, hole);
  filter_points(bridge_reverse, bridge_reverse->next);
  return filter_points(bridge, bridge->next);
}
/* link every hole into the outer loop, producing a single-ring polygon without holes */
static ec_node *eliminate_holes(ec_ctx *c, const double *data, int n_coords, const int *hole_indices, int len,
                                ec_node *outer_node, int dim) {
  ec_node **queue = malloc(sizeof(ec_node *) * (size_t)len);
  int qn = 0;
  for (int i = 0; i < len; i++) {
    const int start = hole_indices[i] * dim;
    const int end = i < len - 1 ? hole_indices[i + 1] * dim : n_coords;
    ec_node *list = linked_list(c, data, start, end, dim, false);
    if (list == list->next) list->steiner = true;
    queue[qn++] = get_leftmost(list);
  }
  /* queue.sort(compareXYSlope): stable, as V8's sort */
  for (int i = 1; i < qn; i++) {
    ec_node *k = queue[i];
    int j = i - 1;
    while (j >= 0 && compare_xy_slope(queue[j], k) > 0) { queue[j + 1] = queue[j]; j--; }
    queue[j + 1] = k;
  }
  for (int i = 0; i < qn; i++) outer_node = eliminate_hole(c, queue[i], outer_node);
  free(queue);
  return outer_node;
}

int sp_earcut_triangulate(const double *data, int n_coords, const int *hole_indices, int hole_count, int dim,
                           int **out) {
  if (dim <= 0) dim = 2;
  ibuf tri = { 0 };
  ec_ctx c = { .tri = &tri };
  const bool has_holes = hole_indices && hole_count;
  const int outer_len = has_holes ? hole_indices[0] * dim : n_coords;
  ec_node *outer_node = linked_list(&c, data, 0, outer_len, dim, true);
  if (outer_node && outer_node->next != outer_node->prev) {
    double min_x = 0, min_y = 0, inv_size = 0;
    if (has_holes) outer_node = eliminate_holes(&c, data, n_coords, hole_indices, hole_count, outer_node, dim);
    /* if the shape is not too simple, we'll use z-order curve hash later; calculate polygon bbox */
    if (n_coords > 80 * dim) {
      min_x = data[0];
      min_y = data[1];
      double max_x = min_x, max_y = min_y;
      for (int i = dim; i < outer_len; i += dim) {
        const double x = data[i], y = data[i + 1];
        if (x < min_x) min_x = x;
        if (y < min_y) min_y = y;
        if (x > max_x) max_x = x;
        if (y > max_y) max_y = y;
      }
      inv_size = fmax(max_x - min_x, max_y - min_y);
      inv_size = inv_size != 0 ? 32767 / inv_size : 0;
    }
    earcut_linked(&c, outer_node, dim, min_x, min_y, inv_size, 0);
  }
  for (int i = 0; i < c.nblocks; i++) free(c.blocks[i]);
  free(c.blocks);
  *out = tri.a;
  return tri.n;
}

/* ════════════════════════════ ShapeUtils ════════════════════════════ */

double sp_shape_utils_area(const dvec2 *contour, int n) {
  double a = 0.0;
  for (int p = n - 1, q = 0; q < n; p = q++) a += contour[p].x * contour[q].y - contour[q].x * contour[p].y;
  return a * 0.5;
}
bool sp_shape_utils_is_clock_wise(const dvec2 *pts, int n) { return sp_shape_utils_area(pts, n) < 0; }

static void remove_dup_end_pts(const dvec2 *points, int *n) {
  const int l = *n;
  if (l > 2 && veq(points[l - 1], points[0])) (*n)--;
}
int sp_shape_utils_triangulate_shape(const dvec2 *contour, int *contour_n, const dvec2 *const *holes,
                                      int *hole_n, int hole_count, int **faces) {
  dbuf vertices = { 0 }; /* flat array of vertices like [ x0,y0, x1,y1, x2,y2, ... ] */
  ibuf hole_indices = { 0 };
  remove_dup_end_pts(contour, contour_n);
  for (int i = 0; i < *contour_n; i++) { dpush(&vertices, contour[i].x); dpush(&vertices, contour[i].y); }
  int hole_index = *contour_n;
  for (int i = 0; i < hole_count; i++) remove_dup_end_pts(holes[i], &hole_n[i]);
  for (int i = 0; i < hole_count; i++) {
    ipush(&hole_indices, hole_index);
    hole_index += hole_n[i];
    for (int k = 0; k < hole_n[i]; k++) { dpush(&vertices, holes[i][k].x); dpush(&vertices, holes[i][k].y); }
  }
  int *tri = NULL;
  const int nt = sp_earcut_triangulate(vertices.a, vertices.n, hole_indices.a, hole_indices.n, 2, &tri);
  free(vertices.a);
  free(hole_indices.a);
  *faces = tri;
  return nt / 3;
}

/* ════════════════════════════ Curves ════════════════════════════ */

static double catmull_rom(double t, double p0, double p1, double p2, double p3) {
  const double v0 = (p2 - p0) * 0.5, v1 = (p3 - p1) * 0.5, t2 = t * t, t3 = t * t2;
  return (2 * p1 - 2 * p2 + v0 + v1) * t3 + (-3 * p1 + 3 * p2 - 2 * v0 - v1) * t2 + v0 * t + p1;
}
static double quadratic_bezier(double t, double p0, double p1, double p2) {
  const double k = 1 - t;
  return k * k * p0 + 2 * (1 - t) * t * p1 + t * t * p2;
}
static double cubic_bezier(double t, double p0, double p1, double p2, double p3) {
  const double k = 1 - t;
  return k * k * k * p0 + 3 * k * k * t * p1 + 3 * (1 - t) * t * t * p2 + t * t * t * p3;
}

dvec2 shape_curve_get_point(const shape_curve *c, double t) {
  switch (c->type) {
  case SC_LINE_CURVE:
    if (t == 1) return c->v2;
    return (dvec2){ (c->v2.x - c->v1.x) * t + c->v1.x, (c->v2.y - c->v1.y) * t + c->v1.y };
  case SC_QUADRATIC_BEZIER_CURVE:
    return (dvec2){ quadratic_bezier(t, c->v0.x, c->v1.x, c->v2.x), quadratic_bezier(t, c->v0.y, c->v1.y, c->v2.y) };
  case SC_CUBIC_BEZIER_CURVE:
    return (dvec2){ cubic_bezier(t, c->v0.x, c->v1.x, c->v2.x, c->v3.x),
                       cubic_bezier(t, c->v0.y, c->v1.y, c->v2.y, c->v3.y) };
  case SC_ELLIPSE_CURVE: {
    const double two_pi = M_PI * 2;
    double delta_angle = c->a_end_angle - c->a_start_angle;
    const bool same_points = fabs(delta_angle) < EPS;
    /* ensures that deltaAngle is 0 .. 2 PI */
    while (delta_angle < 0) delta_angle += two_pi;
    while (delta_angle > two_pi) delta_angle -= two_pi;
    if (delta_angle < EPS) delta_angle = same_points ? 0 : two_pi;
    if (c->a_clockwise && !same_points) delta_angle = delta_angle == two_pi ? -two_pi : delta_angle - two_pi;
    const double angle = c->a_start_angle + t * delta_angle;
    double x = c->a_x + c->x_radius * cos(angle), y = c->a_y + c->y_radius * sin(angle);
    if (c->a_rotation != 0) {
      const double cs = cos(c->a_rotation), sn = sin(c->a_rotation), tx = x - c->a_x, ty = y - c->a_y;
      /* Rotate the point about the center of the ellipse. */
      x = tx * cs - ty * sn + c->a_x;
      y = tx * sn + ty * cs + c->a_y;
    }
    return (dvec2){ x, y };
  }
  case SC_SPLINE_CURVE: {
    const dvec2 *points = c->points;
    const int l = c->point_count;
    const double p = (l - 1) * t;
    const int int_point = (int)floor(p);
    const double weight = p - int_point;
    const dvec2 p0 = points[int_point == 0 ? int_point : int_point - 1];
    const dvec2 p1 = points[int_point];
    const dvec2 p2 = points[int_point > l - 2 ? l - 1 : int_point + 1];
    const dvec2 p3 = points[int_point > l - 3 ? l - 1 : int_point + 2];
    return (dvec2){ catmull_rom(weight, p0.x, p1.x, p2.x, p3.x), catmull_rom(weight, p0.y, p1.y, p2.y, p3.y) };
  }
  }
  return (dvec2){ 0, 0 };
}

/* Curve.getLengths(divisions = arcLengthDivisions) */
static const double *curve_get_lengths(shape_curve *c, int *count) {
  const int divisions = c->arc_length_divisions ? c->arc_length_divisions : 200;
  if (c->cache_arc_lengths && c->cache_count == divisions + 1) { *count = c->cache_count; return c->cache_arc_lengths; }
  free(c->cache_arc_lengths);
  double *cache = malloc(sizeof(double) * (size_t)(divisions + 1));
  dvec2 last = shape_curve_get_point(c, 0);
  double sum = 0;
  cache[0] = 0;
  for (int p = 1; p <= divisions; p++) {
    const dvec2 current = shape_curve_get_point(c, (double)p / divisions);
    const double dx = current.x - last.x, dy = current.y - last.y;
    sum += sqrt(dx * dx + dy * dy);
    cache[p] = sum;
    last = current;
  }
  c->cache_arc_lengths = cache;
  c->cache_count = divisions + 1;
  *count = c->cache_count;
  return cache;
}
double shape_curve_get_length(shape_curve *c) {
  int n;
  const double *l = curve_get_lengths(c, &n);
  return l[n - 1];
}
/* Curve.getUtoTmapping(u) */
static double curve_u_to_t(shape_curve *c, double u) {
  int il;
  const double *arc_lengths = curve_get_lengths(c, &il);
  const double target = u * arc_lengths[il - 1];
  int low = 0, high = il - 1, i = 0;
  while (low <= high) {
    i = (int)floor(low + (high - low) / 2.0);
    const double comparison = arc_lengths[i] - target;
    if (comparison < 0) low = i + 1;
    else if (comparison > 0) high = i - 1;
    else { high = i; break; }
  }
  i = high;
  if (arc_lengths[i] == target) return (double)i / (il - 1);
  const double before = arc_lengths[i], after = arc_lengths[i + 1];
  const double segment_fraction = (target - before) / (after - before);
  return (i + segment_fraction) / (il - 1);
}
dvec2 shape_curve_get_point_at(shape_curve *c, double u) {
  if (c->type == SC_LINE_CURVE) return shape_curve_get_point(c, u);
  return shape_curve_get_point(c, curve_u_to_t(c, u));
}

/* ════════════════════════════ Path ════════════════════════════ */

void sp_path_init(sp_path *p) { memset(p, 0, sizeof *p); }
static void curve_dispose(shape_curve *c) {
  free(c->points);
  free(c->cache_arc_lengths);
}
void sp_path_dispose(sp_path *p) {
  for (int i = 0; i < p->curve_count; i++) curve_dispose(&p->curves[i]);
  free(p->curves);
  free(p->cache_lengths);
  memset(p, 0, sizeof *p);
}
static shape_curve *push_curve(sp_path *p, shape_curve c) {
  p->curves = grow(p->curves, &p->curve_cap, p->curve_count + 1, sizeof(shape_curve));
  c.arc_length_divisions = 200;
  p->curves[p->curve_count] = c;
  free(p->cache_lengths);
  p->cache_lengths = NULL;
  p->cache_lengths_count = 0;
  return &p->curves[p->curve_count++];
}
void sp_path_copy(sp_path *dst, const sp_path *src) {
  sp_path_init(dst);
  for (int i = 0; i < src->curve_count; i++) {
    shape_curve c = src->curves[i];
    c.cache_arc_lengths = NULL;
    c.cache_count = 0;
    if (c.points) {
      c.points = malloc(sizeof(dvec2) * (size_t)c.point_count);
      memcpy(c.points, src->curves[i].points, sizeof(dvec2) * (size_t)c.point_count);
    }
    push_curve(dst, c);
  }
  dst->auto_close = src->auto_close;
  dst->current_point = src->current_point;
}
void sp_path_set_from_points(sp_path *p, const dvec2 *points, int n) {
  sp_path_move_to(p, points[0].x, points[0].y);
  for (int i = 1; i < n; i++) sp_path_line_to(p, points[i].x, points[i].y);
}
void sp_path_move_to(sp_path *p, double x, double y) { p->current_point = (dvec2){ x, y }; }
void sp_path_line_to(sp_path *p, double x, double y) {
  push_curve(p, (shape_curve){ .type = SC_LINE_CURVE, .v1 = p->current_point, .v2 = { x, y } });
  p->current_point = (dvec2){ x, y };
}
void sp_path_quadratic_curve_to(sp_path *p, double cpx, double cpy, double x, double y) {
  push_curve(p, (shape_curve){ .type = SC_QUADRATIC_BEZIER_CURVE, .v0 = p->current_point, .v1 = { cpx, cpy }, .v2 = { x, y } });
  p->current_point = (dvec2){ x, y };
}
void sp_path_bezier_curve_to(sp_path *p, double cp1x, double cp1y, double cp2x, double cp2y, double x, double y) {
  push_curve(p, (shape_curve){ .type = SC_CUBIC_BEZIER_CURVE, .v0 = p->current_point, .v1 = { cp1x, cp1y },
                             .v2 = { cp2x, cp2y }, .v3 = { x, y } });
  p->current_point = (dvec2){ x, y };
}
void sp_path_spline_thru(sp_path *p, const dvec2 *pts, int n) {
  dvec2 *npts = malloc(sizeof(dvec2) * (size_t)(n + 1));
  npts[0] = p->current_point;
  memcpy(npts + 1, pts, sizeof(dvec2) * (size_t)n);
  push_curve(p, (shape_curve){ .type = SC_SPLINE_CURVE, .points = npts, .point_count = n + 1 });
  p->current_point = pts[n - 1];
}
void sp_path_arc(sp_path *p, double x, double y, double radius, double start_angle, double end_angle, bool clockwise) {
  const double x0 = p->current_point.x, y0 = p->current_point.y;
  sp_path_absarc(p, x + x0, y + y0, radius, start_angle, end_angle, clockwise);
}
void sp_path_absarc(sp_path *p, double x, double y, double radius, double start_angle, double end_angle,
                     bool clockwise) {
  sp_path_absellipse(p, x, y, radius, radius, start_angle, end_angle, clockwise, 0);
}
void sp_path_ellipse(sp_path *p, double x, double y, double x_radius, double y_radius, double start_angle,
                      double end_angle, bool clockwise, double rotation) {
  const double x0 = p->current_point.x, y0 = p->current_point.y;
  sp_path_absellipse(p, x + x0, y + y0, x_radius, y_radius, start_angle, end_angle, clockwise, rotation);
}
void sp_path_absellipse(sp_path *p, double x, double y, double x_radius, double y_radius, double start_angle,
                         double end_angle, bool clockwise, double rotation) {
  const shape_curve curve = { .type = SC_ELLIPSE_CURVE, .a_x = x, .a_y = y, .x_radius = x_radius, .y_radius = y_radius,
                            .a_start_angle = start_angle, .a_end_angle = end_angle, .a_clockwise = clockwise,
                            .a_rotation = rotation };
  if (p->curve_count > 0) {
    /* if a previous curve is present, attempt to join */
    const dvec2 first_point = shape_curve_get_point(&curve, 0);
    if (!veq(first_point, p->current_point)) sp_path_line_to(p, first_point.x, first_point.y);
  }
  push_curve(p, curve);
  p->current_point = shape_curve_get_point(&curve, 1);
}
void sp_path_close_path(sp_path *p) {
  if (!p->curve_count) return;
  const dvec2 start_point = shape_curve_get_point(&p->curves[0], 0);
  const dvec2 end_point = shape_curve_get_point(&p->curves[p->curve_count - 1], 1);
  if (!veq(start_point, end_point))
    push_curve(p, (shape_curve){ .type = SC_LINE_CURVE, .v1 = end_point, .v2 = start_point });
}
int sp_path_get_points(const sp_path *p, int divisions, dvec2 **out) {
  if (divisions <= 0) divisions = 12;
  vbuf points = { 0 };
  bool has_last = false;
  dvec2 last = { 0, 0 };
  for (int i = 0; i < p->curve_count; i++) {
    const shape_curve *curve = &p->curves[i];
    const int resolution = curve->type == SC_ELLIPSE_CURVE ? divisions * 2
                           : curve->type == SC_LINE_CURVE  ? 1
                           : curve->type == SC_SPLINE_CURVE ? divisions * curve->point_count
                                                             : divisions;
    for (int d = 0; d <= resolution; d++) {
      const dvec2 point = shape_curve_get_point(curve, (double)d / resolution);
      if (has_last && veq(last, point)) continue; /* ensures no consecutive points are duplicates */
      vpush(&points, point);
      last = point;
      has_last = true;
    }
  }
  if (p->auto_close && points.n > 1 && !veq(points.a[points.n - 1], points.a[0])) vpush(&points, points.a[0]);
  *out = points.a;
  return points.n;
}
static const double *path_curve_lengths(sp_path *p) {
  if (p->cache_lengths && p->cache_lengths_count == p->curve_count) return p->cache_lengths;
  free(p->cache_lengths);
  p->cache_lengths = malloc(sizeof(double) * (size_t)(p->curve_count ? p->curve_count : 1));
  double sums = 0;
  for (int i = 0; i < p->curve_count; i++) {
    sums += shape_curve_get_length(&p->curves[i]);
    p->cache_lengths[i] = sums;
  }
  p->cache_lengths_count = p->curve_count;
  return p->cache_lengths;
}
double sp_path_get_length(sp_path *p) {
  if (!p->curve_count) return 0;
  return path_curve_lengths(p)[p->curve_count - 1];
}
dvec2 sp_path_get_point(sp_path *p, double t) {
  const double d = t * sp_path_get_length(p);
  const double *curve_lengths = path_curve_lengths(p);
  for (int i = 0; i < p->curve_count; i++) {
    if (curve_lengths[i] >= d) {
      const double diff = curve_lengths[i] - d;
      shape_curve *curve = &p->curves[i];
      const double segment_length = shape_curve_get_length(curve);
      const double u = segment_length == 0 ? 0 : 1 - diff / segment_length;
      return shape_curve_get_point_at(curve, u);
    }
  }
  return (dvec2){ NAN, NAN }; /* three.js returns null */
}
int sp_path_get_spaced_points(sp_path *p, int divisions, dvec2 **out) {
  if (divisions <= 0) divisions = 40;
  vbuf points = { 0 };
  for (int i = 0; i <= divisions; i++) vpush(&points, sp_path_get_point(p, (double)i / divisions));
  if (p->auto_close) vpush(&points, points.a[0]);
  *out = points.a;
  return points.n;
}

/* ════════════════════════════ Shape ════════════════════════════ */

void sp_shape_add_hole(sp_shape *s, const sp_path *hole) {
  s->holes = grow(s->holes, &s->hole_cap, s->hole_count + 1, sizeof(sp_path));
  sp_path_copy(&s->holes[s->hole_count++], hole);
}
void sp_shape_extract_points(const sp_shape *s, int divisions, shape_points *out) {
  memset(out, 0, sizeof *out);
  out->shape_count = sp_path_get_points(&s->path, divisions, &out->shape);
  out->hole_count = s->hole_count;
  if (s->hole_count) {
    out->holes = calloc((size_t)s->hole_count, sizeof(dvec2 *));
    out->hole_counts = calloc((size_t)s->hole_count, sizeof(int));
    for (int i = 0; i < s->hole_count; i++) out->hole_counts[i] = sp_path_get_points(&s->holes[i], divisions, &out->holes[i]);
  }
}
void shape_points_free(shape_points *sp) {
  free(sp->shape);
  for (int i = 0; i < sp->hole_count; i++) free(sp->holes[i]);
  free(sp->holes);
  free(sp->hole_counts);
  memset(sp, 0, sizeof *sp);
}

/* ════════════════════════════ geometry helpers ════════════════════════════ */

static t3_attribute *f32_attr(const double *d, int n_values, int item) {
  float *f = malloc(sizeof(float) * (size_t)(n_values ? n_values : 1));
  for (int i = 0; i < n_values; i++) f[i] = (float)d[i];
  t3_attribute *a = t3_attribute_new(T3_FLOAT32, f, n_values / item, item);
  free(f);
  return a;
}
/* BufferGeometry.setIndex(array): Uint32 when an index exceeds 65535, else Uint16 */
static void set_index(t3_geometry *g, const int *idx, int n) {
  int max = 0;
  for (int i = 0; i < n; i++) if (idx[i] > max) max = idx[i];
  if (max > 65535) {
    t3_geometry_set_index(g, t3_attribute_new(T3_UINT32, idx, n, 1));
  } else {
    uint16_t *s = malloc(sizeof(uint16_t) * (size_t)(n > 0 ? n : 1));
    for (int i = 0; i < n; i++) s[i] = (uint16_t)idx[i];
    t3_geometry_set_index(g, t3_attribute_new(T3_UINT16, s, n, 1));
    free(s);
  }
}
static int index_at(const t3_attribute *ix, int i) {
  return ix->type == T3_UINT16 ? ((const uint16_t *)ix->array)[i] : (int)((const uint32_t *)ix->array)[i];
}
/* Vector3.normalize(): divideScalar(length() || 1) */
static void normalize3(double *v) {
  double l = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (l == 0) l = 1;
  const double s = 1 / l;
  v[0] *= s; v[1] *= s; v[2] *= s;
}
/* BufferGeometry.computeVertexNormals() exactly as three.js: sums in doubles read from / stored to Float32 */
static void compute_vertex_normals(t3_geometry *g) {
  t3_attribute *pa = g->attributes[T3_ATTR_POSITION];
  if (!pa) return;
  const int n = pa->count;
  float *nrm = calloc((size_t)(n ? n : 1) * 3, sizeof(float));
  const float *p = (const float *)pa->array;
  t3_attribute *ix = g->index;
  const int tris = ix ? ix->count : n;
  for (int i = 0; i + 2 < tris; i += 3) {
    const int va = ix ? index_at(ix, i) : i, vb = ix ? index_at(ix, i + 1) : i + 1, vc = ix ? index_at(ix, i + 2) : i + 2;
    const double ax = p[va * 3], ay = p[va * 3 + 1], az = p[va * 3 + 2];
    const double bx = p[vb * 3], by = p[vb * 3 + 1], bz = p[vb * 3 + 2];
    const double cx = p[vc * 3], cy = p[vc * 3 + 1], cz = p[vc * 3 + 2];
    const double cbx = cx - bx, cby = cy - by, cbz = cz - bz, abx = ax - bx, aby = ay - by, abz = az - bz;
    const double nx = cby * abz - cbz * aby, ny = cbz * abx - cbx * abz, nz = cbx * aby - cby * abx;
    if (ix) {
      const int v3[3] = { va, vb, vc };
      for (int k = 0; k < 3; k++) {
        float *o = &nrm[v3[k] * 3];
        o[0] = (float)((double)o[0] + nx); o[1] = (float)((double)o[1] + ny); o[2] = (float)((double)o[2] + nz);
      }
    } else {
      for (int k = 0; k < 3; k++) { nrm[(i + k) * 3] = (float)nx; nrm[(i + k) * 3 + 1] = (float)ny; nrm[(i + k) * 3 + 2] = (float)nz; }
    }
  }
  /* normalizeNormals() */
  for (int i = 0; i < n; i++) {
    double v[3] = { nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2] };
    normalize3(v);
    nrm[i * 3] = (float)v[0]; nrm[i * 3 + 1] = (float)v[1]; nrm[i * 3 + 2] = (float)v[2];
  }
  t3_geometry_set_attribute(g, T3_ATTR_NORMAL, t3_attribute_new(T3_FLOAT32, nrm, n, 3));
  free(nrm);
}

/* ════════════════════════════ ShapeGeometry ════════════════════════════ */

static void shape_geometry_add(const sp_shape *shape, int curve_segments, ibuf *indices, dbuf *vertices, dbuf *normals,
                               dbuf *uvs, int *group_count) {
  const int index_offset = vertices->n / 3;
  shape_points points;
  sp_shape_extract_points(shape, curve_segments, &points);
  /* check direction of vertices */
  if (!sp_shape_utils_is_clock_wise(points.shape, points.shape_count)) vreverse(points.shape, points.shape_count);
  for (int i = 0; i < points.hole_count; i++)
    if (sp_shape_utils_is_clock_wise(points.holes[i], points.hole_counts[i])) vreverse(points.holes[i], points.hole_counts[i]);
  int *faces = NULL;
  const int nf = sp_shape_utils_triangulate_shape(points.shape, &points.shape_count, (const dvec2 *const *)points.holes,
                                                   points.hole_counts, points.hole_count, &faces);
  /* join vertices of inner and outer paths to a single array; vertices, normals, uvs */
  for (int h = -1; h < points.hole_count; h++) {
    const dvec2 *vs = h < 0 ? points.shape : points.holes[h];
    const int vn = h < 0 ? points.shape_count : points.hole_counts[h];
    for (int i = 0; i < vn; i++) {
      dpush(vertices, vs[i].x); dpush(vertices, vs[i].y); dpush(vertices, 0);
      dpush(normals, 0); dpush(normals, 0); dpush(normals, 1);
      dpush(uvs, vs[i].x); dpush(uvs, vs[i].y); /* world uvs */
    }
  }
  /* indices */
  for (int i = 0; i < nf; i++) {
    ipush(indices, faces[i * 3] + index_offset);
    ipush(indices, faces[i * 3 + 1] + index_offset);
    ipush(indices, faces[i * 3 + 2] + index_offset);
    *group_count += 3;
  }
  free(faces);
  shape_points_free(&points);
}
static t3_geometry *shape_geometry(const sp_shape *const *shapes, int n, int curve_segments, bool array) {
  ibuf indices = { 0 };
  dbuf vertices = { 0 }, normals = { 0 }, uvs = { 0 };
  t3_geometry *g = t3_geometry_new();
  int group_start = 0, group_count = 0;
  for (int i = 0; i < n; i++) {
    shape_geometry_add(shapes[i], curve_segments, &indices, &vertices, &normals, &uvs, &group_count);
    if (array) {
      t3_geometry_add_group(g, group_start, group_count, i); /* enables MultiMaterial support */
      group_start += group_count;
      group_count = 0;
    }
  }
  set_index(g, indices.a, indices.n);
  t3_geometry_set_attribute(g, T3_ATTR_POSITION, f32_attr(vertices.a, vertices.n, 3));
  t3_geometry_set_attribute(g, T3_ATTR_NORMAL, f32_attr(normals.a, normals.n, 3));
  t3_geometry_set_attribute(g, T3_ATTR_UV, f32_attr(uvs.a, uvs.n, 2));
  free(indices.a); free(vertices.a); free(normals.a); free(uvs.a);
  return g;
}
t3_geometry *sp_shape_geometry_new(const sp_shape *shape, int curve_segments) {
  return shape_geometry(&shape, 1, curve_segments, false);
}
t3_geometry *sp_shape_geometry_new_array(const sp_shape *const *shapes, int n, int curve_segments) {
  return shape_geometry(shapes, n, curve_segments, true);
}

/* ════════════════════════════ ExtrudeGeometry ════════════════════════════ */

sp_extrude_options sp_extrude_options_default(void) {
  return (sp_extrude_options){ .curve_segments = 12, .steps = 1, .depth = 1, .bevel_enabled = true,
                                .bevel_thickness = 0.2, .bevel_size = NAN, .bevel_offset = 0, .bevel_segments = 3 };
}

/* mergeOverlappingPoints: removes points closer than a scaled 1e-10 to their predecessor, wrapping around */
static void merge_overlapping_points(dvec2 *points, int *n) {
  const double THRESHOLD = 1e-10, THRESHOLD_SQ = THRESHOLD * THRESHOLD;
  if (*n == 0) return;
  dvec2 prev_pos = points[0];
  for (int i = 1; i <= *n; i++) {
    const int current_index = i % *n;
    const dvec2 current_pos = points[current_index];
    const double dx = current_pos.x - prev_pos.x, dy = current_pos.y - prev_pos.y;
    const double dist_sq = dx * dx + dy * dy;
    const double s = fmax(fmax(fabs(current_pos.x), fabs(current_pos.y)), fmax(fabs(prev_pos.x), fabs(prev_pos.y)));
    const double threshold_sq_scaled = THRESHOLD_SQ * s * s;
    if (dist_sq <= threshold_sq_scaled) {
      memmove(&points[current_index], &points[current_index + 1], sizeof(dvec2) * (size_t)(*n - current_index - 1));
      (*n)--;
      i--;
      if (*n == 0) return;
      continue;
    }
    prev_pos = current_pos;
  }
}

/* getBevelVec: computes for inPt the corresponding point inPt' on a new contour shifted by 1 unit to the left */
static dvec2 get_bevel_vec(dvec2 in_pt, dvec2 in_prev, dvec2 in_next) {
  double v_trans_x, v_trans_y, shrink_by;
  const double v_prev_x = in_pt.x - in_prev.x, v_prev_y = in_pt.y - in_prev.y;
  const double v_next_x = in_next.x - in_pt.x, v_next_y = in_next.y - in_pt.y;
  const double v_prev_lensq = v_prev_x * v_prev_x + v_prev_y * v_prev_y;
  /* check for collinear edges */
  const double collinear0 = v_prev_x * v_next_y - v_prev_y * v_next_x;
  if (fabs(collinear0) > EPS) {
    /* not collinear */
    const double v_prev_len = sqrt(v_prev_lensq);
    const double v_next_len = sqrt(v_next_x * v_next_x + v_next_y * v_next_y);
    /* shift adjacent points by unit vectors to the left */
    const double pt_prev_shift_x = in_prev.x - v_prev_y / v_prev_len;
    const double pt_prev_shift_y = in_prev.y + v_prev_x / v_prev_len;
    const double pt_next_shift_x = in_next.x - v_next_y / v_next_len;
    const double pt_next_shift_y = in_next.y + v_next_x / v_next_len;
    /* scaling factor for v_prev to intersection point */
    const double sf = ((pt_next_shift_x - pt_prev_shift_x) * v_next_y - (pt_next_shift_y - pt_prev_shift_y) * v_next_x) /
                      (v_prev_x * v_next_y - v_prev_y * v_next_x);
    /* vector from inPt to intersection point */
    v_trans_x = pt_prev_shift_x + v_prev_x * sf - in_pt.x;
    v_trans_y = pt_prev_shift_y + v_prev_y * sf - in_pt.y;
    /* Don't normalize!, otherwise sharp corners become ugly but prevent crazy spikes */
    const double v_trans_lensq = v_trans_x * v_trans_x + v_trans_y * v_trans_y;
    if (v_trans_lensq <= 2) return (dvec2){ v_trans_x, v_trans_y };
    shrink_by = sqrt(v_trans_lensq / 2);
  } else {
    /* handle special case of collinear edges */
    bool direction_eq = false; /* assumes: opposite */
    if (v_prev_x > EPS) {
      if (v_next_x > EPS) direction_eq = true;
    } else {
      if (v_prev_x < -EPS) {
        if (v_next_x < -EPS) direction_eq = true;
      } else {
        /* Math.sign(v_prev_y) === Math.sign(v_next_y) */
        if (sign(v_prev_y) == sign(v_next_y)) direction_eq = true;
      }
    }
    if (direction_eq) {
      v_trans_x = -v_prev_y;
      v_trans_y = v_prev_x;
      shrink_by = sqrt(v_prev_lensq);
    } else {
      v_trans_x = v_prev_x;
      v_trans_y = v_prev_y;
      shrink_by = sqrt(v_prev_lensq / 2);
    }
  }
  return (dvec2){ v_trans_x / shrink_by, v_trans_y / shrink_by };
}
static dvec2 scale_pt2(dvec2 pt, dvec2 vec, double size) { return (dvec2){ pt.x + vec.x * size, pt.y + vec.y * size }; }

typedef struct {
  dbuf *vertices_array, *uv_array, placeholder;
  t3_geometry *g;
} extrude_ctx;
static void ex_v(extrude_ctx *x, double a, double b, double c) {
  dpush(&x->placeholder, a); dpush(&x->placeholder, b); dpush(&x->placeholder, c);
}
static void ex_add_vertex(extrude_ctx *x, int index) {
  dpush(x->vertices_array, x->placeholder.a[index * 3]);
  dpush(x->vertices_array, x->placeholder.a[index * 3 + 1]);
  dpush(x->vertices_array, x->placeholder.a[index * 3 + 2]);
}
static void ex_f3(extrude_ctx *x, int a, int b, int c) {
  ex_add_vertex(x, a); ex_add_vertex(x, b); ex_add_vertex(x, c);
  const int next_index = x->vertices_array->n / 3;
  const double *v = x->vertices_array->a;
  /* WorldUVGenerator.generateTopUV */
  for (int k = 3; k >= 1; k--) {
    const int i = next_index - k;
    dpush(x->uv_array, v[i * 3]);
    dpush(x->uv_array, v[i * 3 + 1]);
  }
}
static void ex_f4(extrude_ctx *x, int a, int b, int c, int d) {
  ex_add_vertex(x, a); ex_add_vertex(x, b); ex_add_vertex(x, d);
  ex_add_vertex(x, b); ex_add_vertex(x, c); ex_add_vertex(x, d);
  const int next_index = x->vertices_array->n / 3;
  const double *v = x->vertices_array->a;
  /* WorldUVGenerator.generateSideWallUV(indexA = n-6, indexB = n-3, indexC = n-2, indexD = n-1) */
  const int ia = next_index - 6, ib = next_index - 3, ic = next_index - 2, id = next_index - 1;
  const double a_x = v[ia * 3], a_y = v[ia * 3 + 1], a_z = v[ia * 3 + 2];
  const double b_x = v[ib * 3], b_y = v[ib * 3 + 1], b_z = v[ib * 3 + 2];
  const double c_x = v[ic * 3], c_y = v[ic * 3 + 1], c_z = v[ic * 3 + 2];
  const double d_x = v[id * 3], d_y = v[id * 3 + 1], d_z = v[id * 3 + 2];
  dvec2 uvs[4];
  if (fabs(a_y - b_y) < fabs(a_x - b_x)) {
    uvs[0] = (dvec2){ a_x, 1 - a_z }; uvs[1] = (dvec2){ b_x, 1 - b_z };
    uvs[2] = (dvec2){ c_x, 1 - c_z }; uvs[3] = (dvec2){ d_x, 1 - d_z };
  } else {
    uvs[0] = (dvec2){ a_y, 1 - a_z }; uvs[1] = (dvec2){ b_y, 1 - b_z };
    uvs[2] = (dvec2){ c_y, 1 - c_z }; uvs[3] = (dvec2){ d_y, 1 - d_z };
  }
  const int order[6] = { 0, 1, 3, 1, 2, 3 };
  for (int k = 0; k < 6; k++) { dpush(x->uv_array, uvs[order[k]].x); dpush(x->uv_array, uvs[order[k]].y); }
}

static void extrude_add_shape(extrude_ctx *x, const sp_shape *shape, const sp_extrude_options *o) {
  x->placeholder.n = 0;
  const int curve_segments = o->curve_segments;
  const int steps = o->steps;
  const double depth = o->depth;
  bool bevel_enabled = o->bevel_enabled;
  double bevel_thickness = o->bevel_thickness;
  double bevel_size = isnan(o->bevel_size) ? bevel_thickness - 0.1 : o->bevel_size;
  double bevel_offset = o->bevel_offset;
  int bevel_segments = o->bevel_segments;
  /* Safeguards if bevels are not enabled */
  if (!bevel_enabled) {
    bevel_segments = 0;
    bevel_thickness = 0;
    bevel_size = 0;
    bevel_offset = 0;
  }
  /* Variables initialization */
  shape_points sp;
  sp_shape_extract_points(shape, curve_segments, &sp);
  const bool reverse = !sp_shape_utils_is_clock_wise(sp.shape, sp.shape_count);
  if (reverse) {
    vreverse(sp.shape, sp.shape_count);
    /* Maybe we should also check if holes are in the opposite direction, just to be safe ... */
    for (int h = 0; h < sp.hole_count; h++)
      if (sp_shape_utils_is_clock_wise(sp.holes[h], sp.hole_counts[h])) vreverse(sp.holes[h], sp.hole_counts[h]);
  }
  merge_overlapping_points(sp.shape, &sp.shape_count);
  for (int h = 0; h < sp.hole_count; h++) merge_overlapping_points(sp.holes[h], &sp.hole_counts[h]);
  const int num_holes = sp.hole_count;
  dvec2 *contour = sp.shape; /* vertices has all points but contour has only points of circumference */
  int contour_n = sp.shape_count;
  dvec2 **holes = sp.holes;
  int *hole_n = sp.hole_counts;
  /* vertices = contour.concat(holes...) */
  int vlen = contour_n;
  for (int h = 0; h < num_holes; h++) vlen += hole_n[h];
  dvec2 *vertices = malloc(sizeof(dvec2) * (size_t)(vlen ? vlen : 1));
  {
    int k = 0;
    for (int i = 0; i < contour_n; i++) vertices[k++] = contour[i];
    for (int h = 0; h < num_holes; h++) for (int i = 0; i < hole_n[h]; i++) vertices[k++] = holes[h][i];
  }
  /* Find directions for point movement */
  dvec2 *contour_movements = malloc(sizeof(dvec2) * (size_t)(contour_n ? contour_n : 1));
  for (int i = 0, il = contour_n, j = il - 1, k = i + 1; i < il; i++, j++, k++) {
    if (j == il) j = 0;
    if (k == il) k = 0;
    contour_movements[i] = get_bevel_vec(contour[i], contour[j], contour[k]);
  }
  dvec2 **holes_movements = calloc((size_t)(num_holes ? num_holes : 1), sizeof(dvec2 *));
  dvec2 *vertices_movements = malloc(sizeof(dvec2) * (size_t)(vlen ? vlen : 1));
  memcpy(vertices_movements, contour_movements, sizeof(dvec2) * (size_t)contour_n);
  {
    int k0 = contour_n;
    for (int h = 0; h < num_holes; h++) {
      const dvec2 *ahole = holes[h];
      dvec2 *one = malloc(sizeof(dvec2) * (size_t)(hole_n[h] ? hole_n[h] : 1));
      for (int i = 0, il = hole_n[h], j = il - 1, k = i + 1; i < il; i++, j++, k++) {
        if (j == il) j = 0;
        if (k == il) k = 0;
        one[i] = get_bevel_vec(ahole[i], ahole[j], ahole[k]);
      }
      holes_movements[h] = one;
      memcpy(vertices_movements + k0, one, sizeof(dvec2) * (size_t)hole_n[h]);
      k0 += hole_n[h];
    }
  }
  int *faces = NULL, flen;
  if (bevel_segments == 0) {
    flen = sp_shape_utils_triangulate_shape(contour, &contour_n, (const dvec2 *const *)holes, hole_n, num_holes, &faces);
  } else {
    vbuf contracted = { 0 };
    vbuf *expanded = calloc((size_t)(num_holes ? num_holes : 1), sizeof(vbuf));
    /* Loop bevelSegments, 1 for the front, 1 for the back */
    for (int b = 0; b < bevel_segments; b++) {
      const double t = (double)b / bevel_segments;
      const double z = bevel_thickness * cos(t * M_PI / 2);
      const double bs = bevel_size * sin(t * M_PI / 2) + bevel_offset;
      /* contract shape */
      for (int i = 0; i < contour_n; i++) {
        const dvec2 vert = scale_pt2(contour[i], contour_movements[i], bs);
        ex_v(x, vert.x, vert.y, -z);
        if (t == 0) vpush(&contracted, vert);
      }
      /* expand holes */
      for (int h = 0; h < num_holes; h++) {
        for (int i = 0; i < hole_n[h]; i++) {
          const dvec2 vert = scale_pt2(holes[h][i], holes_movements[h][i], bs);
          ex_v(x, vert.x, vert.y, -z);
          if (t == 0) vpush(&expanded[h], vert);
        }
      }
    }
    const dvec2 **eh = malloc(sizeof(dvec2 *) * (size_t)(num_holes ? num_holes : 1));
    int *ehn = malloc(sizeof(int) * (size_t)(num_holes ? num_holes : 1));
    for (int h = 0; h < num_holes; h++) { eh[h] = expanded[h].a; ehn[h] = expanded[h].n; }
    int cn = contracted.n;
    flen = sp_shape_utils_triangulate_shape(contracted.a, &cn, eh, ehn, num_holes, &faces);
    for (int h = 0; h < num_holes; h++) free(expanded[h].a);
    free(expanded); free(eh); free(ehn); free(contracted.a);
  }
  const double bs = bevel_size + bevel_offset;
  /* Back facing vertices */
  for (int i = 0; i < vlen; i++) {
    const dvec2 vert = bevel_enabled ? scale_pt2(vertices[i], vertices_movements[i], bs) : vertices[i];
    ex_v(x, vert.x, vert.y, 0);
  }
  /* Add stepped vertices... Including front facing vertices */
  for (int s = 1; s <= steps; s++) {
    for (int i = 0; i < vlen; i++) {
      const dvec2 vert = bevel_enabled ? scale_pt2(vertices[i], vertices_movements[i], bs) : vertices[i];
      ex_v(x, vert.x, vert.y, depth / steps * s);
    }
  }
  /* Add bevel segments planes */
  for (int b = bevel_segments - 1; b >= 0; b--) {
    const double t = (double)b / bevel_segments;
    const double z = bevel_thickness * cos(t * M_PI / 2);
    const double bs2 = bevel_size * sin(t * M_PI / 2) + bevel_offset;
    /* contract shape */
    for (int i = 0; i < contour_n; i++) {
      const dvec2 vert = scale_pt2(contour[i], contour_movements[i], bs2);
      ex_v(x, vert.x, vert.y, depth + z);
    }
    /* expand holes */
    for (int h = 0; h < num_holes; h++) {
      for (int i = 0; i < hole_n[h]; i++) {
        const dvec2 vert = scale_pt2(holes[h][i], holes_movements[h][i], bs2);
        ex_v(x, vert.x, vert.y, depth + z);
      }
    }
  }
  /* Faces: top and bottom faces (buildLidFaces) */
  {
    const int start = x->vertices_array->n / 3;
    if (bevel_enabled) {
      int layer = 0; /* steps + 1 */
      int offset = vlen * layer;
      /* Bottom faces */
      for (int i = 0; i < flen; i++) {
        const int *f = &faces[i * 3];
        ex_f3(x, f[2] + offset, f[1] + offset, f[0] + offset);
      }
      layer = steps + bevel_segments * 2;
      offset = vlen * layer;
      /* Top faces */
      for (int i = 0; i < flen; i++) {
        const int *f = &faces[i * 3];
        ex_f3(x, f[0] + offset, f[1] + offset, f[2] + offset);
      }
    } else {
      for (int i = 0; i < flen; i++) {
        const int *f = &faces[i * 3];
        ex_f3(x, f[2], f[1], f[0]);
      }
      for (int i = 0; i < flen; i++) {
        const int *f = &faces[i * 3];
        ex_f3(x, f[0] + vlen * steps, f[1] + vlen * steps, f[2] + vlen * steps);
      }
    }
    t3_geometry_add_group(x->g, start, x->vertices_array->n / 3 - start, 0);
  }
  /* Sides faces (buildSideFaces) */
  {
    const int start = x->vertices_array->n / 3;
    int layeroffset = 0;
    for (int h = -1; h < num_holes; h++) {
      const int cl = h < 0 ? contour_n : hole_n[h];
      /* sidewalls(contour, layeroffset) */
      int i = cl;
      while (--i >= 0) {
        const int j = i;
        int k = i - 1;
        if (k < 0) k = cl - 1;
        for (int s = 0, sl = steps + bevel_segments * 2; s < sl; s++) {
          const int slen1 = vlen * s, slen2 = vlen * (s + 1);
          const int a = layeroffset + j + slen1, b = layeroffset + k + slen1, c = layeroffset + k + slen2,
                    d = layeroffset + j + slen2;
          ex_f4(x, a, b, c, d);
        }
      }
      layeroffset += cl;
    }
    t3_geometry_add_group(x->g, start, x->vertices_array->n / 3 - start, 1);
  }
  free(faces);
  for (int h = 0; h < num_holes; h++) free(holes_movements[h]);
  free(holes_movements);
  free(vertices_movements);
  free(contour_movements);
  free(vertices);
  shape_points_free(&sp);
}

t3_geometry *sp_extrude_geometry_new(const sp_shape *const *shapes, int n, const sp_extrude_options *opts) {
  const sp_extrude_options o = opts ? *opts : sp_extrude_options_default();
  dbuf vertices_array = { 0 }, uv_array = { 0 };
  t3_geometry *g = t3_geometry_new();
  extrude_ctx x = { .vertices_array = &vertices_array, .uv_array = &uv_array, .g = g };
  for (int i = 0; i < n; i++) extrude_add_shape(&x, shapes[i], &o);
  free(x.placeholder.a);
  t3_geometry_set_attribute(g, T3_ATTR_POSITION, f32_attr(vertices_array.a, vertices_array.n, 3));
  t3_geometry_set_attribute(g, T3_ATTR_UV, f32_attr(uv_array.a, uv_array.n, 2));
  compute_vertex_normals(g);
  free(vertices_array.a);
  free(uv_array.a);
  return g;
}

/* ════════════════════════════ CapsuleGeometry ════════════════════════════ */

t3_geometry *sp_capsule_geometry_new(double radius, double height, int cap_segments, int radial_segments,
                                      int height_segments) {
  height = fmax(0, height);
  cap_segments = cap_segments < 1 ? 1 : cap_segments;
  radial_segments = radial_segments < 3 ? 3 : radial_segments;
  height_segments = height_segments < 1 ? 1 : height_segments;
  ibuf indices = { 0 };
  dbuf vertices = { 0 }, normals = { 0 }, uvs = { 0 };
  const double half_height = height / 2;
  const double cap_arc_length = (M_PI / 2) * radius;
  const double cylinder_part_length = height;
  const double total_arc_length = 2 * cap_arc_length + cylinder_part_length;
  const int num_vertical_segments = cap_segments * 2 + height_segments;
  const int vertices_per_row = radial_segments + 1;
  for (int iy = 0; iy <= num_vertical_segments; iy++) {
    double current_arc_length = 0, profile_y = 0, profile_radius = 0, normal_y_component = 0;
    if (iy <= cap_segments) {
      /* bottom cap */
      const double segment_progress = (double)iy / cap_segments;
      const double angle = (segment_progress * M_PI) / 2;
      profile_y = -half_height - radius * cos(angle);
      profile_radius = radius * sin(angle);
      normal_y_component = -radius * cos(angle);
      current_arc_length = segment_progress * cap_arc_length;
    } else if (iy <= cap_segments + height_segments) {
      /* middle section */
      const double segment_progress = (double)(iy - cap_segments) / height_segments;
      profile_y = -half_height + segment_progress * height;
      profile_radius = radius;
      normal_y_component = 0;
      current_arc_length = cap_arc_length + segment_progress * cylinder_part_length;
    } else {
      /* top cap */
      const double segment_progress = (double)(iy - cap_segments - height_segments) / cap_segments;
      const double angle = (segment_progress * M_PI) / 2;
      profile_y = half_height + radius * sin(angle);
      profile_radius = radius * cos(angle);
      normal_y_component = radius * sin(angle);
      current_arc_length = cap_arc_length + cylinder_part_length + segment_progress * cap_arc_length;
    }
    const double v = fmax(0, fmin(1, current_arc_length / total_arc_length));
    /* special case for the poles */
    double u_offset = 0;
    if (iy == 0) u_offset = 0.5 / radial_segments;
    else if (iy == num_vertical_segments) u_offset = -0.5 / radial_segments;
    for (int ix = 0; ix <= radial_segments; ix++) {
      const double u = (double)ix / radial_segments;
      const double theta = u * M_PI * 2;
      const double sin_theta = sin(theta), cos_theta = cos(theta);
      dpush(&vertices, -profile_radius * cos_theta);
      dpush(&vertices, profile_y);
      dpush(&vertices, profile_radius * sin_theta);
      double nv[3] = { -profile_radius * cos_theta, normal_y_component, profile_radius * sin_theta };
      normalize3(nv);
      dpush(&normals, nv[0]); dpush(&normals, nv[1]); dpush(&normals, nv[2]);
      dpush(&uvs, u + u_offset);
      dpush(&uvs, v);
    }
    if (iy > 0) {
      const int prev_index_row = (iy - 1) * vertices_per_row;
      for (int ix = 0; ix < radial_segments; ix++) {
        const int i1 = prev_index_row + ix, i2 = prev_index_row + ix + 1;
        const int i3 = iy * vertices_per_row + ix, i4 = iy * vertices_per_row + ix + 1;
        ipush(&indices, i1); ipush(&indices, i2); ipush(&indices, i3);
        ipush(&indices, i2); ipush(&indices, i4); ipush(&indices, i3);
      }
    }
  }
  t3_geometry *g = t3_geometry_new();
  set_index(g, indices.a, indices.n);
  t3_geometry_set_attribute(g, T3_ATTR_POSITION, f32_attr(vertices.a, vertices.n, 3));
  t3_geometry_set_attribute(g, T3_ATTR_NORMAL, f32_attr(normals.a, normals.n, 3));
  t3_geometry_set_attribute(g, T3_ATTR_UV, f32_attr(uvs.a, uvs.n, 2));
  free(indices.a); free(vertices.a); free(normals.a); free(uvs.a);
  return g;
}


/* ════════════════════════════ the public API (three.h) ════════════════════════════ */

/* a Path or a Shape: reference counted (T3_KIND_MISC), a shape whose holes a path leaves empty */
struct t3_path { uint32_t _kind; int _refs; void (*destroy)(void *); sp_shape s; };
struct t3_shape { uint32_t _kind; int _refs; void (*destroy)(void *); sp_shape s; };
static void path_destroy(void *p) {
  sp_shape *s = &((struct t3_path *)p)->s;
  sp_path_dispose(&s->path);
  for (int i = 0; i < s->hole_count; i++) sp_path_dispose(&s->holes[i]);
  free(s->holes);
}
static struct t3_path *path_alloc(const t3_vec2 *points, int n) {
  struct t3_path *p = t3__alloc(sizeof *p, T3_KIND_MISC);
  p->destroy = path_destroy;
  memset(&p->s, 0, sizeof p->s);
  if (points && n > 0) t3_path_set_from_points(p, points, n);
  return p;
}
t3_path *t3_path_new(const t3_vec2 *points, int n) { return path_alloc(points, n); }
t3_shape *t3_shape_new(const t3_vec2 *points, int n) { return (t3_shape *)path_alloc(points, n); }
static sp_path *P(void *path) { return &((struct t3_path *)path)->s.path; }
static dvec2 *to_d(const t3_vec2 *p, int n) {
  dvec2 *d = malloc(sizeof(dvec2) * (size_t)(n > 0 ? n : 1));
  T3_CHECK_ALLOC(d);
  for (int i = 0; i < n; i++) d[i] = (dvec2){ p[i].x, p[i].y };
  return d;
}
static int to_f(dvec2 *d, int n, t3_vec2 **out) {
  t3_vec2 *f = malloc(sizeof(t3_vec2) * (size_t)(n > 0 ? n : 1));
  T3_CHECK_ALLOC(f);
  for (int i = 0; i < n; i++) f[i] = (t3_vec2){ (float)d[i].x, (float)d[i].y };
  free(d);
  *out = f;
  return n;
}
void t3_path_set_from_points(void *path, const t3_vec2 *points, int n) {
  if (n <= 0) return;
  dvec2 *d = to_d(points, n);
  sp_path_set_from_points(P(path), d, n);
  free(d);
}
void t3_path_move_to(void *path, float x, float y) { sp_path_move_to(P(path), x, y); }
void t3_path_line_to(void *path, float x, float y) { sp_path_line_to(P(path), x, y); }
void t3_path_quadratic_curve_to(void *path, float cpx, float cpy, float x, float y) { sp_path_quadratic_curve_to(P(path), cpx, cpy, x, y); }
void t3_path_bezier_curve_to(void *path, float cp1x, float cp1y, float cp2x, float cp2y, float x, float y) {
  sp_path_bezier_curve_to(P(path), cp1x, cp1y, cp2x, cp2y, x, y);
}
void t3_path_spline_thru(void *path, const t3_vec2 *points, int n) {
  if (n <= 0) return;
  dvec2 *d = to_d(points, n);
  sp_path_spline_thru(P(path), d, n);
  free(d);
}
void t3_path_arc(void *path, float x, float y, float r, float a0, float a1, bool cw) { sp_path_arc(P(path), x, y, r, a0, a1, cw); }
void t3_path_absarc(void *path, float x, float y, float r, float a0, float a1, bool cw) { sp_path_absarc(P(path), x, y, r, a0, a1, cw); }
void t3_path_ellipse(void *path, float x, float y, float rx, float ry, float a0, float a1, bool cw, float rot) {
  sp_path_ellipse(P(path), x, y, rx, ry, a0, a1, cw, rot);
}
void t3_path_absellipse(void *path, float x, float y, float rx, float ry, float a0, float a1, bool cw, float rot) {
  sp_path_absellipse(P(path), x, y, rx, ry, a0, a1, cw, rot);
}
void t3_path_close_path(void *path) { sp_path_close_path(P(path)); }
int t3_path_get_points(void *path, int divisions, t3_vec2 **out) {
  dvec2 *d;
  const int n = sp_path_get_points(P(path), divisions, &d);
  return to_f(d, n, out);
}
int t3_path_get_spaced_points(void *path, int divisions, t3_vec2 **out) {
  dvec2 *d;
  const int n = sp_path_get_spaced_points(P(path), divisions, &d);
  return to_f(d, n, out);
}
float t3_path_get_length(void *path) { return (float)sp_path_get_length(P(path)); }
void t3_shape_add_hole(t3_shape *shape, const t3_path *hole) { sp_shape_add_hole(&((struct t3_path *)shape)->s, &((const struct t3_path *)hole)->s.path); }
int t3_shape_hole_count(const t3_shape *shape) { return ((const struct t3_path *)shape)->s.hole_count; }
float t3_shape_utils_area(const t3_vec2 *contour, int n) {
  dvec2 *d = to_d(contour, n);
  const double a = sp_shape_utils_area(d, n);
  free(d);
  return (float)a;
}
bool t3_shape_utils_is_clock_wise(const t3_vec2 *points, int n) { return t3_shape_utils_area(points, n) < 0; }
int t3_shape_utils_triangulate_shape(const t3_vec2 *contour, int n, const t3_vec2 *const *holes, const int *hole_n,
                                     int hole_count, int **faces) {
  dvec2 *c = to_d(contour, n);
  dvec2 **h = malloc(sizeof(dvec2 *) * (size_t)(hole_count > 0 ? hole_count : 1));
  int *hn = malloc(sizeof(int) * (size_t)(hole_count > 0 ? hole_count : 1));
  T3_CHECK_ALLOC(h); T3_CHECK_ALLOC(hn);
  for (int i = 0; i < hole_count; i++) { h[i] = to_d(holes[i], hole_n[i]); hn[i] = hole_n[i]; }
  int cn = n;
  const int nf = sp_shape_utils_triangulate_shape(c, &cn, (const dvec2 *const *)h, hn, hole_count, faces);
  for (int i = 0; i < hole_count; i++) free(h[i]);
  free(h); free(hn); free(c);
  return nf;
}
int t3_earcut_triangulate(const float *data, int n, const int *hole_indices, int hole_count, int dim, int **out) {
  double *d = malloc(sizeof(double) * (size_t)(n > 0 ? n : 1));
  T3_CHECK_ALLOC(d);
  for (int i = 0; i < n; i++) d[i] = data[i];
  const int r = sp_earcut_triangulate(d, n, hole_indices, hole_count, dim, out);
  free(d);
  return r;
}
t3_geometry *t3_shape_geometry_new(const t3_shape *shape, int curve_segments) {
  return sp_shape_geometry_new(&((const struct t3_path *)shape)->s, curve_segments);
}
t3_geometry *t3_shape_geometry_new_multi(const t3_shape *const *shapes, int n, int curve_segments) {
  const sp_shape **s = malloc(sizeof(sp_shape *) * (size_t)(n > 0 ? n : 1));
  T3_CHECK_ALLOC(s);
  for (int i = 0; i < n; i++) s[i] = &((const struct t3_path *)shapes[i])->s;
  t3_geometry *g = sp_shape_geometry_new_array(s, n, curve_segments);
  free(s);
  return g;
}
t3_extrude_options t3_extrude_options_default(void) {
  return (t3_extrude_options){ .curve_segments = 12, .steps = 1, .depth = 1, .bevel_enabled = true, .bevel_thickness = 0.2f,
                               .bevel_size = NAN, .bevel_offset = 0, .bevel_segments = 3 };
}
t3_geometry *t3_extrude_geometry_new(const t3_shape *const *shapes, int n, const t3_extrude_options *options) {
  const t3_extrude_options o = options ? *options : t3_extrude_options_default();
  /* the options as JS numbers: a float's exact value (0.2f is not 0.2), the three.js defaults where unset */
  sp_extrude_options d = { .curve_segments = o.curve_segments, .steps = o.steps, .depth = o.depth, .bevel_enabled = o.bevel_enabled,
                           .bevel_thickness = o.bevel_thickness, .bevel_size = isnan(o.bevel_size) ? NAN : o.bevel_size,
                           .bevel_offset = o.bevel_offset, .bevel_segments = o.bevel_segments };
  if (!options) { d.bevel_thickness = 0.2; }
  const sp_shape **s = malloc(sizeof(sp_shape *) * (size_t)(n > 0 ? n : 1));
  T3_CHECK_ALLOC(s);
  for (int i = 0; i < n; i++) s[i] = &((const struct t3_path *)shapes[i])->s;
  t3_geometry *g = sp_extrude_geometry_new(s, n, &d);
  free(s);
  return g;
}
t3_geometry *t3_capsule_geometry_new(float radius, float height, int cap_segments, int radial_segments, int height_segments) {
  return sp_capsule_geometry_new(radius, height, cap_segments, radial_segments, height_segments);
}
