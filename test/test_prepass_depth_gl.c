/* The depth prepass of its own on GLES (t3_renderer_render_prepass) with the depth programs (T3_PREPASS_DEPTH_PROGRAMS,
 * as on WebGPU): each opaque mesh whose depth program draws its colour program's depth (no alpha test, alpha to
 * coverage, transmission, morph targets or skinning) is drawn with it, not with its colour program and no colour
 * written. A floor, four boxes, an InstancedMesh of two and an alpha-tested box (which keeps its colour program) under a
 * sun casting PCF shadows (three.c's own tables have no program for the alpha-tested box: its draws are skipped). The
 * prepass, then the colour render over its depth (colour cleared, depth kept), must draw
 * the picture of the colour render alone byte for byte over three frames (invariant gl_Position: the two programs write
 * the same depth to the bit, and the colour draws keep every pixel), and the prepass must have drawn the six meshes
 * that qualify with depth programs (t3_render_info.prepass_depth). Both draw into a render target; the colour render
 * of the floor alone over the whole prepass's depth must lose the floor where the boxes stood (the prepass wrote depth).
 * The control (T3_TEST_CONTROL=1, three.c's T3_TEST_PREPASS_PLAIN_CASTER) draws every mesh's prepass with the plain
 * depth program, the InstancedMesh's too, whose depth then lands where its instances are not: the picture must change.
 * T3_TEST_PREPASS_COLOUR=1 draws the prepass with the colour programs, as before (prepass_depth 0: the test fails).
 * The colour render over the prepass (t3_renderer_set_prepass_loaded) draws the six meshes the prepass drew with no depth
 * written (t3_render_info.prepass_loaded), and a mesh left out of the prepass writes its own: with the InstancedMesh
 * hidden from the prepass the picture is still the colour render's alone. Controls that must fail:
 * T3_TEST_PREPASS_DEPTH_WRITE=1 (every colour draw writes depth, as before: none counted) and
 * T3_TEST_PREPASS_LOADED_ALL=1 (no opaque colour draw writes depth, the InstancedMesh's too: the picture changes).
 * GLES: cc ... -I include -I src test/test_prepass_depth_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "three.h"

#define W 160
#define H 120

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL: "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static t3_scene *scene;
static t3_camera *cam;
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}

static void build(void) {
  uint8_t cut[8 * 8 * 4];
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    cut[i * 4] = 220; cut[i * 4 + 1] = 160; cut[i * 4 + 2] = 90; cut[i * 4 + 3] = on ? 255 : 0;
  }
  t3_texture *holes = t3_data_texture_new(8, 8, cut);
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(45, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0.5f, 4, 7);
  t3_object_look_at(cam, 0, 0.5f, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_material *floor_m = t3_mesh_standard_material_new(0xb0b0b0);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(10, 10, 1, 1), floor_m);
  floor->base.receive_shadow = true;
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_geometry *g = t3_box_geometry_new(0.9f, 0.9f, 0.9f, 1, 1, 1);
  for (int i = 0; i < 4; i++) {
    t3_material *m = t3_mesh_standard_material_new(0xffffff - (uint32_t)i * 0x182030);
    m->roughness = 0.3f + 0.15f * (float)i;
    t3_mesh *b = t3_mesh_new(g, m);
    t3_object_set_position(b, -3 + 2 * (float)i, 0.5f, -0.5f * (float)(i & 1));
    t3_object_set_rotation(b, 0, 0.4f * (float)i, 0);
    b->base.cast_shadow = b->base.receive_shadow = true;

    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  t3_material *im_m = t3_mesh_standard_material_new(0x60a0e0);
  t3_instanced_mesh *im = t3_instanced_mesh_new(g, im_m, 2);
  for (int i = 0; i < 2; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = -1.2f + 2.6f * (float)i; m.e[13] = 0.5f; m.e[14] = 1.6f;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;

  t3_object_add(&scene->base, im);
  t3_release(im);
  t3_material *cut_m = t3_mesh_standard_material_new(0xffffff);
  t3_material_set_map(cut_m, holes);
  cut_m->alpha_test = 0.5f;
  cut_m->side = T3_DOUBLE_SIDE;
  t3_mesh *cb = t3_mesh_new(g, cut_m);
  t3_object_set_position(cb, 0.3f, 1.4f, 0.8f);
  t3_object_add(&scene->base, cb);
  t3_release(cb);

}

int main(void) {
  if (getenv("T3_TEST_CONTROL")) setenv("T3_TEST_PREPASS_PLAIN_CASTER", "1", 1);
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

  build();
  static uint8_t ref[3][W * H * 4], pre[3][W * H * 4];
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  /* into a render target with its own depth, as an embedder's scene target (both renders draw into it: drawn to the
   * screen, a render that encodes its output in a pass of its own goes through the renderer's linear target, whose
   * depth the prepass does not share) */
  t3_render_target *rt = t3_render_target_new(W, H, NULL);
  t3_renderer_set_render_target(r, rt);
  for (int f = 0; f < 3; f++) {
    t3_renderer_render(r, scene, cam);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, ref[f]);
  }
  for (int f = 0; f < 3; f++) {
    t3_renderer_render_prepass(r, scene, cam);          /* clears colour and depth, writes the depth */
    unsigned depth_draws = t3_renderer_info(r)->prepass_depth;
    t3_renderer_set_auto_clear(r, false);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);                        /* (the colour the prepass left: none written, but cleared) */
    t3_renderer_set_prepass_loaded(r, true);            /* the meshes the prepass drew write no depth now */
    t3_renderer_render(r, scene, cam);                   /* over the prepass's depth */
    t3_renderer_set_prepass_loaded(r, false);
    unsigned loaded = t3_renderer_info(r)->prepass_loaded;
    t3_renderer_set_auto_clear(r, true);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pre[f]);
    int d = differ(pre[f], ref[f]);
    if (getenv("T3_TEST_VERBOSE")) fprintf(stderr, "frame %d: %d bytes apart, %u depth draws, %u calls\n", f, d, depth_draws, t3_renderer_info(r)->calls);
    CHECK(d == 0, "frame %d: the prepass and the colour render over it draw %d bytes apart from the colour render alone", f, d);
    CHECK(depth_draws == 6, "frame %d: the prepass drew %u meshes with depth programs, 6 expected (the floor, four boxes, the InstancedMesh)",
          f, depth_draws);
    CHECK(loaded == 6, "frame %d: %u colour draws wrote no depth over the prepass, 6 expected (the meshes the prepass drew)", f, loaded);
  }
  /* the prepass writes depth: with every mesh but the floor hidden from the colour render, the floor is lost where the
   * boxes stood in the prepass (a prepass that wrote nothing would pass the checks above) */
  {
    static uint8_t floor_only[W * H * 4], floor_pre[W * H * 4];
    t3_object **kids = scene->base.children;
    int nk = scene->base.child_count;
    for (int i = 0; i < nk; i++) if (kids[i]->type != T3_DIRECTIONAL_LIGHT && i != 1) kids[i]->visible = false;
    t3_renderer_render(r, scene, cam);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, floor_only);
    for (int i = 0; i < nk; i++) kids[i]->visible = true;
    t3_renderer_render_prepass(r, scene, cam);
    for (int i = 0; i < nk; i++) if (kids[i]->type != T3_DIRECTIONAL_LIGHT && i != 1) kids[i]->visible = false;
    t3_renderer_set_auto_clear(r, false);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    t3_renderer_render(r, scene, cam);
    t3_renderer_set_auto_clear(r, true);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, floor_pre);
    for (int i = 0; i < nk; i++) kids[i]->visible = true;
    int lost = differ(floor_only, floor_pre);
    if (getenv("T3_TEST_VERBOSE")) fprintf(stderr, "the floor alone over the whole prepass: %d bytes lost\n", lost);
    CHECK(lost > W * H / 10, "the floor alone over the whole prepass's depth lost only %d bytes: the prepass wrote no depth", lost);
  }
  /* a mesh the prepass did not draw writes its own depth over it: the InstancedMesh left out of the prepass (hidden for
   * it), the colour render must still draw the picture (written with no depth, the floor drawn after it would cover it) */
  {
    static uint8_t part[W * H * 4];
    t3_object **kids = scene->base.children;
    int nk = scene->base.child_count, im = -1;
    for (int i = 0; i < nk; i++) if (kids[i]->type == T3_INSTANCED_MESH) im = i;
    kids[im]->visible = false;
    t3_renderer_render_prepass(r, scene, cam);
    kids[im]->visible = true;
    t3_renderer_set_auto_clear(r, false);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    t3_renderer_set_prepass_loaded(r, true);
    t3_renderer_render(r, scene, cam);
    t3_renderer_set_prepass_loaded(r, false);
    t3_renderer_set_auto_clear(r, true);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, part);
    int d = differ(part, ref[0]);
    if (getenv("T3_TEST_VERBOSE")) fprintf(stderr, "the InstancedMesh left out of the prepass: %d bytes apart\n", d);
    CHECK(d == 0, "with the InstancedMesh left out of the prepass the colour render draws %d bytes apart", d);
  }
  CHECK(differ(ref[0], ref[1]) == 0, "the reference changes between frames");
  int lit = 0;
  for (int i = 0; i < W * H; i++) lit += ref[0][i * 4] > 40;
  CHECK(lit > W * H / 4, "the reference is nearly empty (%d lit pixels)", lit);
  CHECK(glGetError() == GL_NO_ERROR, "a GL error");
  t3_renderer_set_render_target(r, NULL);
  t3_release(rt);
  t3_renderer_destroy(r);
  t3_release(cam); t3_release(scene);
  if (failures) { fprintf(stderr, "test_prepass_depth_gl: %d failure(s)\n", failures); return 1; }
  puts("ok test_prepass_depth_gl: the prepass with depth programs, then the colour render, draws the picture of the colour render alone byte for byte");
  return 0;
}
