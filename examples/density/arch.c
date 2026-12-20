/* A shelf pierced by a wind arch. Store the light visibility in the cell slot
 * after extraction. No rendering or graphics API calls during generation. */
#include <math.h>
#include <string.h>
#include "three.h"

#define N 32
#define SIDE (N+1)
#define MAX 180000
static float grid[SIDE*SIDE*SIDE];
static t3_surfel block[N*N*N], scene[MAX];

static float value(uint32_t i) {
  i^=i>>16; i*=0x7feb352du;
  i^=i>>15; i*=0x846ca68bu;
  i^=i>>16;
  return (float)(i>>8)*(2.f/16777216.f)-1;
}
static float fade(float t) { return t*t*(3-2*t); }
static float noise3(float x,float y,float z) {
  int ix=(int)floorf(x),iy=(int)floorf(y),iz=(int)floorf(z);
  float u=fade(x-ix),v=fade(y-iy),w=fade(z-iz);
  uint32_t i=ix+iy*1973u+iz*92773u;
  float a[4];
  for (int k=0; k<4; k++) {
    uint32_t j=i+(k&1)*1973u+(k>>1)*92773u;
    a[k]=value(j)*(1-u)+value(j+1)*u;
  }
  return ((1-v)*a[0]+v*a[1])*(1-w)+((1-v)*a[2]+v*a[3])*w;
}

static float field(float x,float y,float z) {
  float warp=noise3(.18f*x,.08f*y,.18f*z);
  float noise=.44f*noise3(.55f*x+.2f*z,.57f*y,.55f*z-.2f*x)
             +.19f*noise3(.85f*x,1.62f*y+.19f*x,.85f*z)+.06f*noise3(1.9f*z,2.73f*y,1.9f*x);
  float ridge=(x+1.4f*warp)*.081f, depth=(z+warp+.06f*y)*.23f;
  float roof=8.4f+1.6f*warp+.14f*z;
  float rock=fmaxf((sqrtf(ridge*ridge+depth*depth)-1)*5,y-roof);
  float arch=5.8f+.52f*warp-sqrtf((x+.17f*z)*(x+.17f*z)+1.15f*y*y);
  float ground=y+.51f*warp+.035f*z-1.9f*expf(-.046f*((x+10)*(x+10)+z*z));
  float rim=sqrtf(.85f*x*x+1.39f*z*z)-13.4f+warp*1.05f-y*.28f;
  ground=fmaxf(ground,fmaxf(rim,-4.f-y+.65f*warp));
  float body=fminf(ground,fmaxf(-3.4f-y,fmaxf(rock,arch)));
  return body+noise*(.24f+.76f*fminf(1,fabsf(y)));
}

int generate(void) {
  int total=0;
  for (int bz=-2; bz<2; bz++) for (int by=-1; by<2; by++) for (int bx=-2; bx<2; bx++) {
    for (int z=0; z<=N; z++) for (int y=0; y<=N; y++) for (int x=0; x<=N; x++)
      grid[x+SIDE*(y+SIDE*z)]=field((x+N*bx)*.25f,(y+N*by)*.25f,(z+N*bz)*.25f);
    int n=t3_density_surfels(grid,SIDE*SIDE*SIDE,N,block,N*N*N);
    if (n<0 || total+n>MAX) return -1;
    for (int i=0; i<n; ++i) {
      t3_surfel s=block[i];
      float x=s.center.x=(s.center.x+N*bx)*.25f;
      float y=s.center.y=(s.center.y+N*by)*.25f;
      float z=s.center.z=(s.center.z+N*bz)*.25f;
      s.radius*=y < 1.f ? .305f : .269f;
      float e=.23f;
      float nx=field(x+e,y,z)-field(x-e,y,z), ny=field(x,y+e,z)-field(x,y-e,z), nz=field(x,y,z+e)-field(x,y,z-e);
      float len=sqrtf(nx*nx+ny*ny+nz*nz);
      if (len>.001f) s.normal=t3_v3(nx/len,ny/len,nz/len);
      float visibility=1;
      for (float t=.35f; t<28; ) {
        float h=field(x-.74f*t,y+.55f*t,z+.39f*t);
        if (h<0) {visibility=0; break;}
        visibility=fminf(visibility,6*h/t);
        t+=fmaxf(.19f,.42f*h);
      }
      memcpy(&s.cell,&visibility,4);
      scene[total++]=s;
    }
  }
  return total;
}

const t3_surfel *records(void) {return scene;}
