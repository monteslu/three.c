#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include "three.h"

static void check(const t3_geometry *g, int start, int count) {
  t3_meshlet_set *s = t3_meshlets_build(g, start, count);
  assert(s && s->node_count == s->meshlet_count * 2 - 1);
  assert(s->nodes[0].escape == s->node_count);
  uint32_t off = 0, nv = 0;
  for (uint32_t k = 0; k < s->meshlet_count; ++k) {
    t3_meshlet m = s->meshlets[k];
    assert(m.first == start + off && m.vertex_offset == nv && m.vertex_count <= 64);
    assert(m.count && m.count % 3 == 0 && m.count <= 384);
    for (uint32_t j = 0; j < m.count; ++j, ++off) {
      assert(s->indices[off] < m.vertex_count);
      uint32_t v = s->vertices[nv + s->indices[off]];
      uint32_t i = start + off;
      const t3_attribute *ix = g->index;
      assert(v == (!ix ? i : ix->type == T3_UINT16 ? ((uint16_t *)ix->array)[i] : ((uint32_t *)ix->array)[i]));
      float *p = t3_attribute_f32(g->attributes[T3_ATTR_POSITION]) + v * 3;
      assert(p[0] >= m.bounds.min.x && p[0] <= m.bounds.max.x);
      assert(p[1] >= m.bounds.min.y && p[1] <= m.bounds.max.y);
      assert(p[2] >= m.bounds.min.z && p[2] <= m.bounds.max.z);
    }
    nv += m.vertex_count;
  }
  assert(off == s->count && nv == s->vertex_count);
  uint32_t *ids = malloc(sizeof *ids * s->meshlet_count);
  for (int step = -20; step <= 20; ++step) {
    t3_frustum f = {0};
    f.planes[0] = (t3_plane){{1, -1, 1}, step / 10.f};
    f.planes[1] = (t3_plane){{-1, 0, 0}, 0};
    uint32_t n = t3_meshlets_visible(s, &f, ids, s->meshlet_count), j = 0;
    for (uint32_t k = 0; k < s->meshlet_count; ++k) {
      t3_box3 b = s->meshlets[k].bounds;
      if (b.max.x - b.min.y + b.max.z + f.planes[0].constant >= 0 && b.min.x <= 0) {
        assert(j < n && ids[j] == k);
        ++j;
      }
    }
    assert(n == j && t3_meshlets_visible(s, &f, NULL, 0) == n);
    uint32_t small[2] = {0, 123456};
    assert(t3_meshlets_visible(s, &f, small, 1) == n && small[1] == 123456);
    if (n) assert(small[0] == ids[0]);
  }
  free(ids);
  t3_meshlets_free(s);
}

int main(void) {
  t3_geometry *g = t3_sphere_geometry_new(1, 128, 64);
  check(g, 0, g->index->count);
  check(g, 9, g->index->count - 15);
  assert(!t3_meshlets_build(g, -1, 3) && !t3_meshlets_build(g, 0, 4));
  assert(!t3_meshlets_build(g, 1, g->index->count));
  t3_geometry_set_index(g, NULL);
  check(g, 5, 3000);
  uint32_t data[390] = {0};
  t3_attribute *ix = t3_attribute_new(T3_UINT32, data, 390, 1);
  t3_geometry_set_index(g, ix);
  check(g, 0, 390);
  ((uint32_t *)ix->array)[2] = UINT32_MAX;
  assert(!t3_meshlets_build(g, 0, 390));
  t3_release(ix);
  uint16_t small[] = {1, 2, 3, 2, 3, 4};
  ix = t3_attribute_new(T3_UINT16, small, 6, 1);
  t3_geometry_set_index(g, ix);
  t3_release(ix);
  check(g, 0, 6);
  t3_attribute_f32(g->attributes[T3_ATTR_POSITION])[3] = NAN;
  assert(!t3_meshlets_build(g, 0, 6));
  t3_release(g);
  t3_meshlets_free(NULL);
  return 0;
}
