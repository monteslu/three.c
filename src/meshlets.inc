/* Greedy packing in source order. Two passes keep scratch space independent
 * of the size of the source attributes, even for sparse index buffers. */
static void meshlet_extend(t3_box3 *b, t3_vec3 v) {
  if (v.x < b->min.x) b->min.x = v.x;
  if (v.y < b->min.y) b->min.y = v.y;
  if (v.z < b->min.z) b->min.z = v.z;
  if (v.x > b->max.x) b->max.x = v.x;
  if (v.y > b->max.y) b->max.y = v.y;
  if (v.z > b->max.z) b->max.z = v.z;
}

static bool meshlet_pack(t3_meshlet_set *s, const t3_attribute *p, const t3_attribute *index) {
  uint32_t vertices[67], nv = 0, nm = 0;
  uint8_t slots[128]; /* one-based local index; allow three speculative inserts */
  for (uint32_t i = 0; i < s->count;) {
    memset(slots, 0, sizeof slots);
    uint32_t begin = i, used = 0;
    t3_meshlet m = { .first = s->first + begin, .vertex_offset = nv };
    while (i < s->count && i - begin < 128 * 3) {
      uint32_t next = used;
      for (int k = 0; k < 3; ++k) {
        uint32_t j = s->first + i + k;
        uint32_t v = !index ? j : index->type == T3_UINT16 ? ((uint16_t *)index->array)[j]
                                                           : ((uint32_t *)index->array)[j];
        if (v >= (uint32_t)p->count) return false;
        uint32_t slot = (v * 2654435769u) >> 25;
        while (slots[slot] && vertices[slots[slot] - 1] != v) slot = (slot + 1) & 127;
        if (!slots[slot]) {
          vertices[next++] = v;
          slots[slot] = (uint8_t)next;
        }
        if (s->indices) s->indices[i + k] = slots[slot] - 1;
      }
      if (next > 64) break; /* retry the entire triangle in the next meshlet */
      used = next;
      i += 3;
    }
    if (s->meshlets) {
      for (uint32_t k = 0; k < used; ++k) {
        const float *a = (const float *)p->array + (size_t)vertices[k] * 3;
        t3_vec3 v = {a[0], a[1], a[2]};
        if (!isfinite(v.x) || !isfinite(v.y) || !isfinite(v.z)) return false;
        if (!k) m.bounds.min = m.bounds.max = v;
        else meshlet_extend(&m.bounds, v);
      }
      memcpy(s->vertices + nv, vertices, used * sizeof *vertices);
      m.count = i - begin;
      m.vertex_count = used;
      s->meshlets[nm] = m;
    }
    nv += used;
    ++nm;
  }
  s->meshlet_count = nm;
  s->vertex_count = nv;
  return true;
}

static t3_box3 meshlet_tree(t3_meshlet_set *s, uint32_t first, uint32_t count) {
  t3_meshlet_node *n = &s->nodes[s->node_count++];
  n->first_meshlet = first;
  n->meshlet_count = count;
  if (count == 1) n->bounds = s->meshlets[first].bounds;
  else {
    uint32_t mid = count / 2;
    n->bounds = meshlet_tree(s, first, mid);
    t3_box3 right = meshlet_tree(s, first + mid, count - mid);
    meshlet_extend(&n->bounds, right.min);
    meshlet_extend(&n->bounds, right.max);
  }
  n->escape = s->node_count;
  return n->bounds;
}

void t3_meshlets_free(t3_meshlet_set *s) {
  if (!s) return;
  free(s->indices);
  free(s->vertices);
  free(s->meshlets);
  free(s->nodes);
  free(s);
}

t3_meshlet_set *t3_meshlets_build(const t3_geometry *g, int first, int count) {
  if (!g || first < 0 || count <= 0 || count % 3) return NULL;
  const t3_attribute *p = g->attributes[T3_ATTR_POSITION], *ix = g->index;
  if (!p || !p->array || p->count <= 0 || p->type != T3_FLOAT32 || p->item_size != 3 ||
      p->mesh_per_attribute || (size_t)p->count > SIZE_MAX / (3 * sizeof(float))) return NULL;
  if (ix && (!ix->array || ix->item_size != 1 || ix->mesh_per_attribute ||
             (ix->type != T3_UINT16 && ix->type != T3_UINT32) ||
             (size_t)ix->count > SIZE_MAX / (ix->type == T3_UINT16 ? 2 : 4))) return NULL;
  int available = ix ? ix->count : p->count;
  if (first > available || count > available - first) return NULL;
  t3_meshlet_set *s = calloc(1, sizeof *s);
  if (!s) return NULL;
  s->first = first;
  s->count = count;
  if (!meshlet_pack(s, p, ix)) goto fail;
  s->indices = malloc(s->count);
  s->vertices = calloc(s->vertex_count, sizeof *s->vertices);
  s->meshlets = calloc(s->meshlet_count, sizeof *s->meshlets);
  s->nodes = calloc(2 * s->meshlet_count - 1, sizeof *s->nodes);
  if (!s->indices || !s->vertices || !s->meshlets || !s->nodes || !meshlet_pack(s, p, ix)) goto fail;
  meshlet_tree(s, 0, s->meshlet_count);
  return s;
fail:
  t3_meshlets_free(s);
  return NULL;
}

uint32_t t3_meshlets_visible(const t3_meshlet_set *s, const t3_frustum *f,
                             uint32_t *ids, uint32_t capacity) {
  uint32_t total = 0;
  if (!s || !f) return 0;
  for (uint32_t i = 0; i < s->node_count;) {
    const t3_meshlet_node *n = &s->nodes[i];
    t3_box3 b = n->bounds;
    bool inside = true, outside = false;
    for (int k = 0; k < 6; ++k) {
      t3_plane p = f->planes[k];
      t3_vec3 v = p.normal;
      float hi = v.x * (v.x < 0 ? b.min.x : b.max.x) + v.y * (v.y < 0 ? b.min.y : b.max.y)
               + v.z * (v.z < 0 ? b.min.z : b.max.z) + p.constant;
      if (hi < 0) { outside = true; break; }
      float lo = v.x * (v.x < 0 ? b.max.x : b.min.x) + v.y * (v.y < 0 ? b.max.y : b.min.y)
               + v.z * (v.z < 0 ? b.max.z : b.min.z) + p.constant;
      if (lo < 0) inside = false;
    }
    if (!outside && !inside && n->meshlet_count > 1) { ++i; continue; }
    if (!outside) {
      if (ids) for (uint32_t j = 0; j < n->meshlet_count && total + j < capacity; ++j)
        ids[total + j] = n->first_meshlet + j;
      total += n->meshlet_count;
    }
    i = n->escape;
  }
  return total;
}
