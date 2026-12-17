/* One independently releasable static triangle range. Page data is little
 * endian and may be unaligned (for example, inside a packed cart asset). */
static const t3_attr_slot page_slots[] = {
  T3_ATTR_POSITION, T3_ATTR_NORMAL, T3_ATTR_UV, T3_ATTR_TANGENT, T3_ATTR_COLOR, T3_ATTR_UV1
};
static const unsigned page_sizes[] = {3, 3, 2, 4, 4, 2};
#define T3_PAGE_ATTRS 6
static uint32_t page_read32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static void page_write32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v; p[1] = (uint8_t)(v>>8); p[2] = (uint8_t)(v>>16); p[3] = (uint8_t)(v>>24);
}

static size_t page_size(unsigned mask, uint32_t nv, uint32_t ni) {
  if (!(mask & 1u) || mask >> T3_PAGE_ATTRS || !nv || nv > 65535 || !ni || ni > 3*131072 || ni%3) return 0;
  size_t bytes = 16 + ni*2;
  for (int i = 0; i < T3_PAGE_ATTRS; i++) if (mask & (1u<<i)) bytes += 4*nv*page_sizes[i];
  return bytes;
}

t3_geometry *t3_geometry_page_decode(const void *data, size_t size) {
  const uint8_t *p = data;
  if (!p || size < 16 || memcmp(p, "T3P1", 4)) return NULL;
  uint32_t mask = page_read32(p+4), nv = page_read32(p+8), ni = page_read32(p+12);
  if (size != page_size(mask,nv,ni)) return NULL;
  p += 16;
  t3_geometry *g = t3_geometry_new();
  for (int i = 0; i < T3_PAGE_ATTRS; i++) if (mask & (1u<<i)) {
    t3_attribute *a = t3_attribute_new(T3_FLOAT32,NULL,(int)nv,(int)page_sizes[i]);
    t3_geometry_set_attribute(g,page_slots[i],a);
    t3_release(a);
    for (uint32_t k = 0; k < nv*page_sizes[i]; k++, p+=4) {
      uint32_t v = page_read32(p);
      if ((v & 0x7f800000u) == 0x7f800000u) goto invalid;
      memcpy(t3_attribute_f32(a)+k, &v, 4);
    }
  }
  t3_attribute *ix = t3_attribute_new(T3_UINT16,NULL,(int)ni,1);
  t3_geometry_set_index(g,ix);
  t3_release(ix);
  for (uint32_t i = 0; i < ni; i++, p+=2) {
    uint16_t v = (uint16_t)(p[0] | (p[1]<<8));
    if (v >= nv) goto invalid;
    ((uint16_t *)ix->array)[i] = v;
  }
  t3_geometry_compute_bounding_sphere(g);
  if (!isfinite(g->bounding_sphere.radius)) goto invalid;
  return g;
invalid:
  t3_release(g);
  return NULL;
}

size_t t3_geometry_page_encode(const t3_geometry *g, void *data, size_t capacity) {
  if (!g || g->named_count || g->morph_count || g->group_count || g->draw_start ||
      !g->attributes[T3_ATTR_POSITION]) return 0;
  const t3_attribute *ix = g->index;
  if (ix && (!ix->array || ix->item_size != 1 || (ix->type != T3_UINT16 && ix->type != T3_UINT32))) return 0;
  int nv = g->attributes[T3_ATTR_POSITION]->count, ni = ix ? ix->count : nv;
  if (g->draw_count >= 0 && g->draw_count != ni) return 0;
  unsigned mask = 0;
  for (int s = 0; s < T3_ATTR_COUNT; s++) if (g->attributes[s]) {
    const t3_attribute *a = g->attributes[s];
    int i = 0;
    while (i < T3_PAGE_ATTRS && (int)page_slots[i] != s) i++;
    if (i == T3_PAGE_ATTRS || !a->array || a->type != T3_FLOAT32 || a->mesh_per_attribute ||
        a->count != nv || a->item_size != (int)page_sizes[i]) return 0;
    mask |= 1u<<i;
  }
  size_t bytes = page_size(mask,(uint32_t)nv,(uint32_t)ni);
  if (!bytes || (data && capacity < bytes)) return 0;
  uint8_t *p = data;
  if (p) {
    memcpy(p,"T3P1",4);
    page_write32(p+4,mask); page_write32(p+8,(uint32_t)nv); page_write32(p+12,(uint32_t)ni);
    p += 16;
  }
  for (int i = 0; i < T3_PAGE_ATTRS; i++) if (mask & (1u<<i)) {
    const float *f = g->attributes[page_slots[i]]->array;
    for (int k = 0; k < nv*(int)page_sizes[i]; k++) {
      uint32_t v;
      memcpy(&v, f+k, 4);
      if ((v & 0x7f800000u) == 0x7f800000u) return 0;
      if (p) { page_write32(p,v); p += 4; }
    }
  }
  for (int i = 0; i < ni; i++) {
    uint32_t v = !ix ? (uint32_t)i : ix->type == T3_UINT16 ? ((uint16_t *)ix->array)[i] : ((uint32_t *)ix->array)[i];
    if (v >= (uint32_t)nv) return 0;
    if (p) { *p++ = (uint8_t)v; *p++ = (uint8_t)(v>>8); }
  }
  return bytes;
}
#undef T3_PAGE_ATTRS
