#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "three.h"

int main(void) {
  t3_geometry *src = t3_plane_geometry_new(2, 3, 32, 16);
  size_t n = t3_geometry_page_encode(src,NULL,0);
  assert(n == 16 + 33*17*32 + 32*16*12);
  uint8_t *a = malloc(n+1), *b = malloc(n);
  uint8_t *p = a+1; /* unaligned payload */
  assert(!t3_geometry_page_encode(src,p,n-1));
  assert(t3_geometry_page_encode(src,p,n)==n);
  t3_geometry *g = t3_geometry_page_decode(p,n);
  assert(g && g->index->type==T3_UINT16 && g->has_bounding_sphere && g->has_bounding_box);
  assert(g->attributes[T3_ATTR_UV]->count==33*17);
  t3_release(src);
  assert(t3_geometry_page_encode(g,b,n)==n && !memcmp(p,b,n));
  for (size_t i=0; i<n; i++) assert(!t3_geometry_page_decode(p,i));
  p[n-1]=255;
  assert(!t3_geometry_page_decode(p,n));
  memcpy(p,b,n);
  p[18]=0xc0; p[19]=0x7f;
  assert(!t3_geometry_page_decode(p,n));
  memcpy(p,b,n);
  p[7]=255;
  assert(!t3_geometry_page_decode(p,n));
  free(a); free(b);
  src=t3_geometry_to_non_indexed(g);
  assert(t3_geometry_page_encode(src,NULL,0)==16+32*16*6*34);
  t3_attribute_f32(src->attributes[T3_ATTR_POSITION])[0]=NAN;
  assert(!t3_geometry_page_encode(src,NULL,0));
  t3_release(src);
  t3_release(g);
}
