/* One oriented surface element per sign-changing cell. Keep all arithmetic
 * local so that the camera and brick can be far from the world origin. */
static t3_surfel density_surfel(const float d[8], int x, int y, int z, int n) {
  double p[3]={0}, g[3]={0}, longest=0;
  int hits=0, fallback=0;
  /* Corner bits are x, y, z. Visit each of the twelve edges once. */
  for (int axis=0; axis<3; ++axis) {
    int bit=1<<axis;
    for (int i=0; i<8; ++i) if (!(i&bit)) {
      double a=d[i], b=d[i|bit];
      if ((a<0)==(b<0)) continue;
      double t=a/(a-b);
      for (int k=0; k<3; ++k) p[k]+=k==axis?t:((i>>k)&1);
      if (fabs(b-a)>longest) {
        longest=fabs(b-a);
        fallback=(axis+1)*(b>a?1:-1);
      }
      ++hits;
    }
  }
  for (int k=0; k<3; ++k) p[k]/=hits;
  /* Gradient of the trilinear interpolant at the mean crossing. */
  for (int axis=0; axis<3; ++axis) {
    int bit=1<<axis;
    for (int i=0; i<8; ++i) if (!(i&bit)) {
      double w=1;
      for (int k=0; k<3; ++k) if (k!=axis) w*=((i>>k)&1)?p[k]:1-p[k];
      g[axis]+=w*((double)d[i|bit]-d[i]);
    }
  }
  double len=sqrt(g[0]*g[0]+g[1]*g[1]+g[2]*g[2]);
  if (len<=longest*1e-10) {
    /* Ambiguous saddle. Preserve an actual edge direction. */
    g[0]=g[1]=g[2]=0;
    g[abs(fallback)-1]=fallback>0?1:-1;
  } else {
    for (int k=0; k<3; ++k) g[k]/=len;
  }
  /* Project all corners onto the tangent plane for a conservative disc. */
  double r2=0;
  for (int i=0; i<8; ++i) {
    double dot=0, dist=0;
    for (int k=0; k<3; ++k) {
      double v=((i>>k)&1)-p[k];
      dot+=v*g[k];
      dist+=v*v;
    }
    r2=fmax(r2,dist-dot*dot);
  }
  return (t3_surfel){{(float)(x+p[0]),(float)(y+p[1]),(float)(z+p[2])},(float)sqrt(r2),
                     {(float)g[0],(float)g[1],(float)g[2]},(uint32_t)(x+n*(y+n*z))};
}

int t3_density_surfels(const float *samples, size_t count, int cells, t3_surfel *out, size_t capacity) {
  return t3_density_surfels_range(samples,count,cells,0,cells,out,capacity);
}

int t3_density_surfels_range(const float *samples, size_t count, int cells, int first_z, int end_z,
                             t3_surfel *out, size_t capacity) {
  if (!samples || cells<1 || cells>128) return -1;
  int row=cells+1, plane=row*row;
  if (count!=(size_t)row*plane) return -1;
  if (first_z<0 || end_z<first_z || end_z>cells) return -1;
  if (first_z==end_z) return 0;
  for (int i=first_z*plane; i<(end_z+1)*plane; ++i) {
    uint32_t bits;
    memcpy(&bits,samples+i,sizeof bits);
    if ((bits&0x7f800000u)==0x7f800000u) return -1;
  }
  int total=0;
  for (int z=first_z; z<end_z; ++z) for (int y=0; y<cells; ++y) for (int x=0; x<cells; ++x) {
    const float *a=samples+x+row*y+plane*z, *b=a+plane;
    const float d[8]={a[0],a[1],a[row],a[row+1],b[0],b[1],b[row],b[row+1]};
    int i=1;
    while (i<8 && (d[i]<0)==(d[0]<0)) ++i;
    if (i==8) continue;
    if (out && (size_t)total<capacity) out[total]=density_surfel(d,x,y,z,cells);
    ++total;
  }
  return total;
}
