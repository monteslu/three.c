#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "three.h"

static void masks(void) {
  float d[8]={0};
  t3_surfel s[2];
  assert(t3_density_surfels(NULL,8,1,s,1)==-1);
  assert(t3_density_surfels(d,7,1,s,1)==-1);
  assert(t3_density_surfels(d,8,129,s,1)==-1);
  for (int mask=0; mask<256; mask++) {
    for (int i=0; i<8; i++) d[i]=(mask>>i)&1?-FLT_MAX:FLT_MAX;
    int n=t3_density_surfels(d,8,1,s,1);
    assert(n==(mask!=0 && mask!=255));
    if (!n) continue;
    assert(s->cell==0 && fabsf(t3_vec3_length(s->normal)-1)<1e-5f);
    for (int i=0; i<8; i++) {
      t3_vec3 v=t3_vec3_sub(t3_v3(i&1,(i>>1)&1,i>>2),s->center);
      float h=t3_vec3_dot(v,s->normal);
      assert(t3_vec3_length_sq(v)-h*h<=s->radius*s->radius+1e-5f);
    }
  }
  s->radius=42;
  d[7]=NAN;
  assert(t3_density_surfels(d,8,1,s,1)==-1 && s->radius==42);
  d[7]=INFINITY;
  assert(t3_density_surfels(d,8,1,NULL,0)==-1);
}

static void slabs(void) {
  float d[125];
  t3_surfel s[33];
  /* Negative interior, two zero surfaces exactly on sample planes. */
  for (int i=0; i<125; i++) d[i]=fabsf((i/5)%5-2.f)-1;
  assert(t3_density_surfels(d,125,4,NULL,0)==32);
  s[1].radius=42;
  assert(t3_density_surfels(d,125,4,s,1)==32 && s[1].radius==42);
  assert(t3_density_surfels(d,125,4,s,32)==32);
  for (int i=0; i<32; i++) {
    int top=(i/4)%2;
    assert(s[i].center.y==(top?3:1) && s[i].normal.y==(top?1:-1));
    assert(fabsf(s[i].radius-sqrtf(.5f))<1e-6f);
    assert(!i || s[i].cell>s[i-1].cell);
  }
}

static float field(int x,int y,int z) {
  return sqrtf((x-8.1f)*(x-8.1f)+(y-7.8f)*(y-7.8f)+(z-8.3f)*(z-8.3f))-6.4f;
}

static void sphere(void) {
  float d[17*17*17];
  t3_surfel s[4096], part[512];
  for (int i=0; i<4913; i++) d[i]=field(i%17,i/17%17,i/289);
  int n=t3_density_surfels(d,4913,16,s,4096);
  assert(n>700 && n<850);
  int lookup[4096]={0};
  float error=0, dot=1;
  for (int i=0; i<n; i++) {
    t3_vec3 v=t3_vec3_sub(s[i].center,t3_v3(8.1f,7.8f,8.3f));
    error=fmaxf(error,fabsf(t3_vec3_length(v)-6.4f));
    dot=fminf(dot,t3_vec3_dot(s[i].normal,t3_vec3_normalize(v)));
    lookup[s[i].cell]=i+1;
  }
  printf("%d sphere elements, max radial error %g cells, min normal dot %g\n",n,error,dot);
  /* Interpolation gives the corners a weighted mean distance R. The
   * variance per unit coordinate is at most 1/4, so the mean position
   * has radius in [sqrt(R^2 - 3/4), R] by the variance identity. */
  assert(error<=6.4f-sqrtf(6.4f*6.4f-.75f)+1e-5f && dot>.99f);
  int seen=0;
  for (int b=0; b<8; b++) {
    int x=(b&1)*8,y=(b&2)*4,z=(b&4)*2;
    for (int i=0; i<729; i++) d[i]=field(x+i%9,y+i/9%9,z+i/81);
    int m=t3_density_surfels(d,729,8,part,512);
    for (int i=0; i<m; i++) {
      int j=part[i].cell,cell=x+j%8+16*(y+j/8%8+16*(z+j/64));
      assert(lookup[cell]);
      t3_surfel ref=s[lookup[cell]-1];
      assert(t3_vec3_distance(t3_vec3_add(part[i].center,t3_v3(x,y,z)),ref.center)<2e-6f);
      assert(part[i].radius==ref.radius && !memcmp(&part[i].normal,&ref.normal,sizeof(t3_vec3)));
      lookup[cell]=0;
      seen++;
    }
  }
  assert(seen==n);
}

static void ranges(void) {
  enum { N=7, P=(N+1)*(N+1), L=P*(N+1), CAP=N*N*N };
  float d[L];
  t3_surfel full[CAP], parts[CAP];
  for (int i=0;i<L;i++) d[i]=(float)((i*47+i/11)%103)-51;
  int total=t3_density_surfels(d,L,N,full,CAP);
  assert(total>0);
  for (int step=1;step<=N;step++) {
    int n=0;
    for (int z=0;z<N;z+=step) {
      int end=z+step<N?z+step:N;
      int got=t3_density_surfels_range(d,L,N,z,end,parts+n,CAP-n);
      assert(got>0 && got==t3_density_surfels_range(d,L,N,z,end,NULL,0));
      n+=got;
    }
    assert(n==total && !memcmp(parts,full,n*sizeof *full));
  }
  parts[1].radius=42;
  d[0]=NAN;
  d[5*P]=INFINITY;
  int n=t3_density_surfels_range(d,L,N,1,4,parts,1);
  assert(n>1 && parts[0].cell>=N*N && parts[1].radius==42);
  parts[0].radius=42;
  assert(t3_density_surfels_range(d,L,N,0,1,parts,CAP)==-1);
  assert(t3_density_surfels_range(d,L,N,1,5,parts,CAP)==-1);
  assert(t3_density_surfels_range(d,L,N,N,N,parts,CAP)==0);
  assert(t3_density_surfels_range(d,L,N,-1,0,parts,CAP)==-1);
  assert(t3_density_surfels_range(d,L,N,4,3,parts,CAP)==-1);
  assert(t3_density_surfels_range(d,L,N,0,N+1,parts,CAP)==-1);
  assert(t3_density_surfels_range(d,L-1,N,1,2,parts,CAP)==-1);
  assert(parts[0].radius==42);
}

int main(void) {
  ranges();
  masks();
  slabs();
  sphere();
  return 0;
}
