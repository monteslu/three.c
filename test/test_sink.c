/* t3_gen_sink_statements (gen_program.h, src/gen_sink.inc): the statements of a fragment program's main move past the
 * blocks that do not need them, and the program draws the same picture.
 *
 * 1. Small programs (WGSL and GLSL) whose result is known: a value read only after the loop moves to after it, with
 *    the statements that compute only it (the irradiance chain); one the loop reads stays; one whose move would hold
 *    an operand longer stays (q); a statement taking a derivative stays; nothing moves across a discard; a statement
 *    moves inside a block's body too.
 * 2. Every fragment program of three.c's own GL and WebGPU tables: the same lines (only main's reordered, every line
 *    kept), the text outside main unchanged, and the pass changes some programs of each language.
 * 3. GLES build: the GLES backend keeps r187's order (a lit scene drawn changes no program: gen_program.h says why).
 *    WebGPU build (T3_WGPU): every changed program of the WebGPU table compiles, and a scene of lit standard materials
 *    (a shadow-casting sun and a point light, rough and smooth, metal and not, emissive; three.c's own table has
 *    standard+shadow+l1100+s100) drawn with the programs as r187 wrote them (T3_TEST_SINK_OFF=1) and as the pass
 *    leaves them is the same byte for byte over two frames, the pass having changed the programs the scene draws with.
 *    Exits 77 when there is no WebGPU adapter.
 * The control (T3_TEST_SINK_WRONG=1: a statement may move past a block that reads what it writes) must fail.
 * GLES: cc ... -I include -I src test/test_sink.c src/gen/programs_wgpu.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm
 * WebGPU (after WGPU=1 ./build.sh): cc ... -DT3_WGPU -I include -I src -I <dawn>/include test/test_sink.c build/native-wgpu/libthree.a
 *         -L<dawn>/lib -lwebgpu_dawn -lEGL -lGLESv2 -lz -lm */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef T3_WGPU
#include <webgpu/webgpu.h>
#else
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#endif

#include "three.h"
#include "gen_program.h"

#define W 160
#define H 120

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL: "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static const char WGSL_IN[] =
  "var<private> irradiance : vec3<f32>;\n"
  "var<private> directDiffuse : vec3<f32>;\n"
  "var<private> normalWorld : vec3<f32>;\n"
  "\n"
  "fn twice ( x : f32 ) -> f32 {\n"
  "\treturn x * 2.0;\n"
  "}\n"
  "\n"
  "@fragment\n"
  "fn main( @location( 0 ) n : vec3<f32>, @location( 1 ) c : f32 ) -> @location( 0 ) vec4<f32> {\n"
  "\n"
  "\t// code\n"
  "\tnormalWorld = normalize( n );\n"
  "\tirradiance = vec3<f32>( 0.0, 0.0, 0.0 );\n"
  "\tirradiance = ( irradiance + vec3<f32>( normalWorld.y ) );\n"
  "\tlet p = twice( c );\n"
  "\tlet q = ( p * p );\n"
  "\tlet k = ( p + 1.0 );\n"
  "\tlet d = dpdx( c );\n"
  "\tdirectDiffuse = vec3<f32>( 0.0, 0.0, 0.0 );\n"
  "\tlet e = ( c * 3.0 );\n"
  "\tlet f = ( e + 1.0 );\n"
  "\tif ( ( k > 2.0 ) ) {\n"
  "\n"
  "\t\tlet inner = ( c * 5.0 );\n"
  "\t\tfor ( var j : i32 = 0; j < 2; j ++ ) {\n"
  "\t\t\tdirectDiffuse = ( directDiffuse + vec3<f32>( c ) );\n"
  "\t\t}\n"
  "\t\tdirectDiffuse = ( directDiffuse * inner );\n"
  "\n"
  "\t}\n"
  "\tfor ( var i : i32 = 0; i < 4; i ++ ) {\n"
  "\n"
  "\t\tdirectDiffuse = ( directDiffuse + ( normalWorld * vec3<f32>( f32( i ) ) ) );\n"
  "\n"
  "\t}\n"
  "\tif ( ( c < 0.0 ) ) {\n"
  "\t\tdiscard;\n"
  "\t}\n"
  "\treturn vec4<f32>( ( directDiffuse + irradiance ) * vec3<f32>( q + d + f ), 1.0 );\n"
  "}\n";
/* normalWorld (only the second loop reads it) moves past the if; irradiance (read after both blocks, its operand
 * normalWorld moving with it and then read by the loop) moves past the if and the loop, f and e with it (e only feeds
 * f); p stays (k reads it before the if), so q stays (moving it would hold p longer); k stays (the if reads it); d
 * takes a derivative; directDiffuse's start stays (the blocks read it); inside the if, inner moves past the inner
 * loop; nothing passes the discard */
static const char WGSL_OUT[] =
  "var<private> irradiance : vec3<f32>;\n"
  "var<private> directDiffuse : vec3<f32>;\n"
  "var<private> normalWorld : vec3<f32>;\n"
  "\n"
  "fn twice ( x : f32 ) -> f32 {\n"
  "\treturn x * 2.0;\n"
  "}\n"
  "\n"
  "@fragment\n"
  "fn main( @location( 0 ) n : vec3<f32>, @location( 1 ) c : f32 ) -> @location( 0 ) vec4<f32> {\n"
  "\n"
  "\t// code\n"
  "\tlet p = twice( c );\n"
  "\tlet q = ( p * p );\n"
  "\tlet k = ( p + 1.0 );\n"
  "\tlet d = dpdx( c );\n"
  "\tdirectDiffuse = vec3<f32>( 0.0, 0.0, 0.0 );\n"
  "\tif ( ( k > 2.0 ) ) {\n"
  "\n"
  "\t\tfor ( var j : i32 = 0; j < 2; j ++ ) {\n"
  "\t\t\tdirectDiffuse = ( directDiffuse + vec3<f32>( c ) );\n"
  "\t\t}\n"
  "\t\tlet inner = ( c * 5.0 );\n"
  "\t\tdirectDiffuse = ( directDiffuse * inner );\n"
  "\n"
  "\t}\n"
  "\tnormalWorld = normalize( n );\n"
  "\tfor ( var i : i32 = 0; i < 4; i ++ ) {\n"
  "\n"
  "\t\tdirectDiffuse = ( directDiffuse + ( normalWorld * vec3<f32>( f32( i ) ) ) );\n"
  "\n"
  "\t}\n"
  "\tirradiance = vec3<f32>( 0.0, 0.0, 0.0 );\n"
  "\tirradiance = ( irradiance + vec3<f32>( normalWorld.y ) );\n"
  "\tlet e = ( c * 3.0 );\n"
  "\tlet f = ( e + 1.0 );\n"
  "\tif ( ( c < 0.0 ) ) {\n"
  "\t\tdiscard;\n"
  "\t}\n"
  "\treturn vec4<f32>( ( directDiffuse + irradiance ) * vec3<f32>( q + d + f ), 1.0 );\n"
  "}\n";

static const char GLSL_IN[] =
  "#version 300 es\n"
  "precision highp float;\n"
  "in vec3 vN;\n"
  "layout( location = 0 ) out vec4 fragColor;\n"
  "vec3 irradiance;\n"
  "vec3 directDiffuse;\n"
  "vec3 normalWorld;\n"
  "\n"
  "void main() {\n"
  "\n"
  "\tnormalWorld = normalize( vN );\n"
  "\tirradiance = vec3( 0.0, 0.0, 0.0 );\n"
  "\tirradiance = ( irradiance + vec3( normalWorld.y ) );\n"
  "\tfloat t = fwidth( vN.x );\n"
  "\tdirectDiffuse = vec3( 0.0, 0.0, 0.0 );\n"
  "\tfor ( int i = 0; i < 4; i ++ ) {\n"
  "\n"
  "\t\tdirectDiffuse = ( directDiffuse + ( normalWorld * vec3( float( i ) ) ) );\n"
  "\n"
  "\t}\n"
  "\tfragColor = vec4( directDiffuse + irradiance + vec3( t ), 1.0 );\n"
  "}\n";
static const char GLSL_OUT[] =
  "#version 300 es\n"
  "precision highp float;\n"
  "in vec3 vN;\n"
  "layout( location = 0 ) out vec4 fragColor;\n"
  "vec3 irradiance;\n"
  "vec3 directDiffuse;\n"
  "vec3 normalWorld;\n"
  "\n"
  "void main() {\n"
  "\n"
  "\tnormalWorld = normalize( vN );\n"
  "\tfloat t = fwidth( vN.x );\n"
  "\tdirectDiffuse = vec3( 0.0, 0.0, 0.0 );\n"
  "\tfor ( int i = 0; i < 4; i ++ ) {\n"
  "\n"
  "\t\tdirectDiffuse = ( directDiffuse + ( normalWorld * vec3( float( i ) ) ) );\n"
  "\n"
  "\t}\n"
  "\tirradiance = vec3( 0.0, 0.0, 0.0 );\n"
  "\tirradiance = ( irradiance + vec3( normalWorld.y ) );\n"
  "\tfragColor = vec4( directDiffuse + irradiance + vec3( t ), 1.0 );\n"
  "}\n";

static void show_diff(const char *what, const char *got, const char *want) {
  int line = 1;
  const char *a = got, *b = want;
  while (*a && *a == *b) { if (*a == '\n') line++; a++; b++; }
  const char *ae = strchr(a, '\n'), *be = strchr(b, '\n');
  fprintf(stderr, "%s: line %d is \"%.*s\", expected \"%.*s\"\n", what, line, ae ? (int)(ae - a) : (int)strlen(a), a, be ? (int)(be - b) : (int)strlen(b), b);
}

/* the lines of a text, sorted, for a same-lines check */
static int cmp_lines(const void *x, const void *y) { return strcmp(*(char *const *)x, *(char *const *)y); }
static char **lines_of(char *t, int *n) {
  int c = 1;
  for (char *p = t; *p; p++) c += *p == '\n';
  char **l = malloc(sizeof *l * (size_t)c);
  int k = 0;
  for (char *p = t;; ) { l[k++] = p; char *e = strchr(p, '\n'); if (!e) break; *e = 0; p = e + 1; }
  *n = k;
  return l;
}
/* main's opening line and closing line (the first line starting with '}' after it) */
static void main_span(char **l, int n, bool wgsl, int *open, int *close) {
  *open = *close = -1;
  for (int i = 0; i < n; i++) if (!strncmp(l[i], wgsl ? "fn main" : "void main", wgsl ? 7 : 9)) { *open = i; break; }
  if (*open < 0) return;
  while (*open < n && !strchr(l[*open], '{')) (*open)++;
  for (int i = *open + 1; i < n; i++) if (l[i][0] == '}') { *close = i; break; }
}

#ifdef T3_WGPU
static WGPUInstance inst;
static WGPUDevice dev;
static WGPUQueue queue;
static int wgpu_errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (wgpu_errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static int setup(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL; int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_HighPerformance };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) return 77;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) return 77;
  queue = wgpuDeviceGetQueue(dev);
  return 0;
}
/* Tint accepts the WGSL (an error scope around the module) */
static int scope_err;
static void pop_cb(WGPUPopErrorScopeStatus st, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)st; (void)m; (void)u2; *(int *)u1 = t == WGPUErrorType_NoError ? 1 : 2;
  if (t != WGPUErrorType_NoError && scope_err++ < 3) fprintf(stderr, "%.*s\n", (int)(m.length > 300 ? 300 : m.length), m.data);
}
static bool compiles(const char *text) {
  wgpuDevicePushErrorScope(dev, WGPUErrorFilter_Validation);
  WGPUShaderSourceWGSL src = { .chain = { .sType = WGPUSType_ShaderSourceWGSL }, .code = { text, WGPU_STRLEN } };
  WGPUShaderModuleDescriptor md = { .nextInChain = &src.chain };
  WGPUShaderModule m = wgpuDeviceCreateShaderModule(dev, &md);
  int res = 0;
  wgpuDevicePopErrorScope(dev, (WGPUPopErrorScopeCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = pop_cb, .userdata1 = &res });
  while (!res) wgpuInstanceProcessEvents(inst);
  if (m) wgpuShaderModuleRelease(m);
  return res == 1;
}
#endif

/* every fragment program of a table: the same lines, main's only reordered; on WebGPU each changed one compiles */
static void sweep(const t3_gen_table *t, bool wgsl, bool compile) {
  char err[256];
  int changed = 0, checked = 0, compiled = 0;
  for (unsigned i = 0; i < t->count; i++) {
    const t3_gen_program *p = &t->programs[i];
    char *f = t3_gen_source(p, true, err, sizeof err);
    if (!f) { CHECK(0, "%s", err); continue; }
    int moved = 0;
    char *s = t3_gen_sink_statements(f, wgsl, &moved);
    if (!s) { CHECK(0, "%s: out of memory", p->state); free(f); continue; }
    checked++;
    if (strcmp(s, f)) {
      changed++;
      CHECK(moved > 0, "%s: the text changed with no move", p->state);
#ifdef T3_WGPU
      if (compile) { compiled++; CHECK(compiles(s), "%s: the WebGPU fragment program no longer compiles", p->state); }
#else
      (void)compile;
#endif
      char *fa = strdup(f), *sa = strdup(s);
      int na, nb;
      char **la = lines_of(fa, &na), **lb = lines_of(sa, &nb);
      CHECK(na == nb, "%s: %d lines, %d before", p->state, nb, na);
      if (na == nb) {
        int oa, ca, ob, cb;
        main_span(la, na, wgsl, &oa, &ca);
        main_span(lb, nb, wgsl, &ob, &cb);
        CHECK(oa >= 0 && oa == ob && ca == cb, "%s: main moved", p->state);
        bool same_out = true;
        for (int k = 0; k < na; k++) if ((k <= oa || k >= ca) && strcmp(la[k], lb[k])) same_out = false;
        CHECK(same_out, "%s: a line outside main changed", p->state);
        qsort(la, (size_t)na, sizeof *la, cmp_lines);
        qsort(lb, (size_t)nb, sizeof *lb, cmp_lines);
        bool same = true;
        for (int k = 0; k < na; k++) if (strcmp(la[k], lb[k])) same = false;
        CHECK(same, "%s: the lines are not the same lines", p->state);
      }
      free(la); free(lb); free(fa); free(sa);
    } else CHECK(moved == 0, "%s: moves reported, the text unchanged", p->state);
    free(s);
    free(f);
  }
  if (getenv("T3_TEST_VERBOSE")) fprintf(stderr, "%s table: %d fragment programs, %d changed, %d of them compiled\n", wgsl ? "WebGPU" : "GL", checked, changed, compiled);
  CHECK(changed > checked / 10, "the pass changed %d of the %s table's %d fragment programs", changed, wgsl ? "WebGPU" : "GL", checked);
}

static t3_scene *scene;
static t3_camera *cam;

static void build(void) {
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(45, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0.5f, 4, 7);
  t3_object_look_at(cam, 0, 0.5f, 0);
  t3_light *sun = t3_directional_light_new(0xfff0e0, 1.5f);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_light *pt = t3_point_light_new(0xff6040, 6, 8, 2);
  t3_object_set_position(pt, -1, 1.5f, 1);
  t3_object_add(&scene->base, pt);
  t3_release(pt);
  t3_material *floor_m = t3_mesh_standard_material_new(0xb0b0b0);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(10, 10, 1, 1), floor_m);
  floor->base.receive_shadow = true;
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_release(floor);
  t3_geometry *g = t3_sphere_geometry_new(0.6f, 24, 16);
  for (int i = 0; i < 4; i++) {
    t3_material *m = t3_mesh_standard_material_new(0xffffff - (uint32_t)i * 0x182030);
    m->roughness = 0.2f + 0.2f * (float)i;
    m->metalness = 0.25f * (float)i;
    if (i == 1) m->emissive = t3_color_hex(0x302010);
    t3_mesh *b = t3_mesh_new(g, m);
    t3_object_set_position(b, -3 + 2 * (float)i, 0.6f, -0.5f * (float)(i & 1));
    b->base.cast_shadow = b->base.receive_shadow = true;
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
}

/* the scene drawn by a new renderer (its programs built now, the pass on or off), two frames */
static void draw(uint8_t out[2][W * H * 4]) {
  t3_renderer *r = t3_renderer_new(W, H);
#ifdef T3_WGPU
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
#endif
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  for (int f = 0; f < 2; f++) {
    t3_renderer_render(r, scene, cam);
#ifdef T3_WGPU
    t3_renderer_wgpu_submit(r);
    t3_renderer_wgpu_read(r, out[f]);
#else
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out[f]);
#endif
  }
  t3_renderer_destroy(r);
}

int main(void) {
  /* 1. known programs */
  {
    char *s = t3_gen_sink_statements(WGSL_IN, true, NULL);
    CHECK(s && !strcmp(s, WGSL_OUT), "the WGSL program is not moved as expected");
    if (s && strcmp(s, WGSL_OUT)) show_diff("WGSL", s, WGSL_OUT);
    free(s);
    s = t3_gen_sink_statements(GLSL_IN, false, NULL);
    CHECK(s && !strcmp(s, GLSL_OUT), "the GLSL program is not moved as expected");
    if (s && strcmp(s, GLSL_OUT)) show_diff("GLSL", s, GLSL_OUT);
    free(s);
  }
#ifdef T3_WGPU
  int st = setup();
  if (st == 77) { puts("test_sink: no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
#else
  EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(dpy, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_DEPTH_SIZE, 24, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(dpy, surf, surf, ctx)) return fprintf(stderr, "no GLES 3 context\n"), 2;
#endif

  /* 2. three.c's own tables */
  sweep(&t3_gen_base_gl, false, false);
  sweep(&t3_gen_base_wgpu, true, true);

  /* 3. the same picture */
  build();
  static uint8_t off[2][W * H * 4], on[2][W * H * 4];
  setenv("T3_TEST_SINK_OFF", "1", 1);
  unsigned before = t3_gen_sink_programs;
  draw(off);
  CHECK(t3_gen_sink_programs == before, "programs changed with the pass off");
  unsetenv("T3_TEST_SINK_OFF");
  draw(on);
  unsigned changed = t3_gen_sink_programs - before;
  if (getenv("T3_TEST_VERBOSE")) fprintf(stderr, "the scene's programs: %u changed by the pass\n", changed);
#ifdef T3_WGPU
  CHECK(changed >= 1, "the pass changed %u of the scene's programs (the lit one should change)", changed);
#else
  CHECK(changed == 0, "the GLES backend changed %u of the scene's programs: it keeps r187's order", changed);
#endif
  for (int f = 0; f < 2; f++) {
    int d = 0;
    for (int i = 0; i < W * H * 4; i++) d += on[f][i] != off[f][i];
    if (getenv("T3_TEST_VERBOSE")) fprintf(stderr, "frame %d: %d bytes apart\n", f, d);
    CHECK(d == 0, "frame %d: the programs after the pass draw %d bytes apart from r187's", f, d);
  }
  int lit = 0;
  for (int i = 0; i < W * H; i++) lit += off[0][i * 4] > 40;
  CHECK(lit > W * H / 4, "the picture is nearly empty (%d lit pixels)", lit);
#ifdef T3_WGPU
  CHECK(!wgpu_errors, "%d WebGPU errors", wgpu_errors);
#else
  CHECK(glGetError() == GL_NO_ERROR, "a GL error");
#endif
  t3_release(cam); t3_release(scene);
  if (failures) { fprintf(stderr, "test_sink: %d failure(s)\n", failures); return 1; }
#ifdef T3_WGPU
  puts("ok test_sink (webgpu): fragment programs with statements moved past the blocks that do not need them draw r187's picture byte for byte");
#else
  puts("ok test_sink: statements moved as expected, every base-table program keeps its lines, GLES keeps r187's order");
#endif
  return 0;
}
