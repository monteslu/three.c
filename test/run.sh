#!/usr/bin/env bash
# Build and run three.c's C tests (after ./build.sh). GPU tests run headless
# on the EGL surfaceless platform.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
CC="${CC:-cc}"
mkdir -p build/test
fail=0
run() { local name=$1; shift; if "$@"; then echo "ok    $name"; else echo "FAIL  $name"; fail=1; fi; }
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_math.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_math
run test_math ./build/test/test_math
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_meshlets.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_meshlets
run test_meshlets ./build/test/test_meshlets
"$CC" -std=c99 -O2 -I include test/test_geometry_page.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_geometry_page
run test_geometry_page ./build/test/test_geometry_page
"$CC" -std=c99 -O2 -I include test/test_density.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_density
run test_density ./build/test/test_density
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_lod_screen.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_lod_screen
run test_lod_screen ./build/test/test_lod_screen
"$CC" -std=c99 -O2 -I src test/test_wgpu_write.c -o build/test/test_wgpu_write
run test_wgpu_write ./build/test/test_wgpu_write
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -ffunction-sections -fdata-sections -I include -I src \
  test/test_shadow_cache.c -Wl,--gc-sections -lGLESv2 -lm -o build/test/test_shadow_cache
run test_shadow_cache ./build/test/test_shadow_cache
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -ffunction-sections -fdata-sections -I include -I src test/test_instance_stream.c -Wl,--gc-sections -lGLESv2 -lm -o build/test/test_instance_stream
run test_instance_stream ./build/test/test_instance_stream
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -ffunction-sections -fdata-sections -I include -I src test/test_prepass_mask.c -Wl,--gc-sections -lGLESv2 -lm -o build/test/test_prepass_mask
run test_prepass_mask ./build/test/test_prepass_mask
# every WebGPU vertex program's clip position @invariant (a prepass and the colour pass agree on Metal); the control
# checks the table's programs without the rewrite and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_invariant_position.c src/gen/programs_wgpu.c src/gen/programs_gl.c \
  build/native/libthree.a -lGLESv2 -lz -lm -o build/test/test_invariant_position
run test_invariant_position ./build/test/test_invariant_position
run test_invariant_position_control sh -c "! T3_TEST_CONTROL=1 ./build/test/test_invariant_position >/dev/null 2>&1"
# fragment programs with statements moved past the blocks that do not need them (t3_gen_sink_statements): known programs,
# every base-table fragment program, and a lit scene byte for byte against r187's programs; the control lets a statement
# move past a block that reads it and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_sink.c src/gen/programs_wgpu.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_sink
run test_sink env EGL_PLATFORM=surfaceless ./build/test/test_sink
run test_sink_control sh -c "! T3_TEST_SINK_WRONG=1 EGL_PLATFORM=surfaceless ./build/test/test_sink >/dev/null 2>&1"
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -ffunction-sections -fdata-sections -I include -I src \
  test/test_scene_sort.c build/native/libthree.a -Wl,--gc-sections -lGLESv2 -lm -o build/test/test_scene_sort
run test_scene_sort ./build/test/test_scene_sort
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_attr_locations.c build/native/libthree.a -Wl,--allow-multiple-definition -lEGL -lGLESv2 -lz -lm -o build/test/test_attr_locations
run test_attr_locations ./build/test/test_attr_locations
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_no_gl.c build/native/libthree.a -lz -lm -o build/test/test_no_gl
run test_no_gl ./build/test/test_no_gl
# occlusion tests decided by the depth's pyramids answer as the texel loops do; the control leaves the sweep out of the
# bound and must disagree
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_occl_pyramid.c build/native/libthree.a -lGLESv2 -lz -lm -o build/test/test_occl_pyramid
run test_occl_pyramid ./build/test/test_occl_pyramid
run test_occl_pyramid_control sh -c "! T3_TEST_CONTROL=1 ./build/test/test_occl_pyramid >/dev/null"
# the occlusion tests' sphere rectangles made 4 corners at a time are the corner-by-corner ones; the control is off by an ulp
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_occl_rect.c build/native/libthree.a -lGLESv2 -lz -lm -o build/test/test_occl_rect
run test_occl_rect ./build/test/test_occl_rect
run test_occl_rect_control sh -c "! T3_TEST_CONTROL=1 ./build/test/test_occl_rect >/dev/null"
# t3_graph_version moves on adds, removes, reparents and the layers setter, not on moves; the control must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_graph_version.c build/native/libthree.a -lz -lm -o build/test/test_graph_version
run test_graph_version ./build/test/test_graph_version
run test_graph_version_control sh -c "! T3_TEST_CONTROL=1 ./build/test/test_graph_version >/dev/null"
# an item of another render list (the transparent one) has no index in the opaque one: tc_draw read its culled-draw
# table out of bounds when a pointer subtraction gave it one; the control is that subtraction as compiled (must fail)
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_item_index.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_item_index
run test_item_index ./build/test/test_item_index
run test_item_index_control sh -c "! T3_TEST_ITEM_INDEX_SUB=1 ./build/test/test_item_index >/dev/null"
# the world-matrix update gives a plain recursive updateMatrixWorld's matrices bit for bit while objects move and the
# graph changes (an onUpdateMatrixWorld reshaping it mid-walk too); the control moves objects after the update (must fail)
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_world_walk.c build/native/libthree.a -lz -lm -o build/test/test_world_walk
run test_world_walk ./build/test/test_world_walk
run test_world_walk_control sh -c "! T3_TEST_CONTROL=1 ./build/test/test_world_walk >/dev/null"
# the renderer's culling caches follow instance changes (version, count, a set sphere), depth passes draw the casters
# in view (hidden parents, moves) and update skeletons; the control expects a stale cull and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_cull_caches.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_cull_caches
run test_cull_caches env EGL_PLATFORM=surfaceless ./build/test/test_cull_caches
run test_cull_caches_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_cull_caches >/dev/null"
# a render keeps a skeleton's bone matrices while no world matrix changed, and updates them after any move (bones,
# their parent, set world matrices, a depth pass); the control keeps them after a move and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_skeleton_keep.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_skeleton_keep
run test_skeleton_keep env EGL_PLATFORM=surfaceless ./build/test/test_skeleton_keep
run test_skeleton_keep_control sh -c "! T3_TEST_SKELETON_KEEP=2 EGL_PLATFORM=surfaceless ./build/test/test_skeleton_keep >/dev/null"
run test_skeleton_keep_old env T3_TEST_SKELETON_KEEP=1 EGL_PLATFORM=surfaceless ./build/test/test_skeleton_keep
run test_skeleton_keep_rows_control sh -c "! T3_TEST_SKELETON_KEEP=4 EGL_PLATFORM=surfaceless ./build/test/test_skeleton_keep >/dev/null"
# the flattened scene's walks skip inert subtrees (bones, empty groups, cameras) and still find the meshes and lights a
# bone holds, skinned meshes and hidden parents; the control skips every bone's subtree whole and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_flat_inert.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_flat_inert
run test_flat_inert env EGL_PLATFORM=surfaceless ./build/test/test_flat_inert
run test_flat_inert_control sh -c "! T3_TEST_FLAT_INERT=2 EGL_PLATFORM=surfaceless ./build/test/test_flat_inert >/dev/null"
# instanced culling spheres checked once a frame with t3_renderer_begin_frame; the control checks every render (must fail)
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_inst_frame.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_inst_frame
run test_inst_frame env EGL_PLATFORM=surfaceless ./build/test/test_inst_frame
# (the instanced meshes checked all at once at the frame's first render, as before 0.187.50: the same answers)
run test_inst_frame_eager env T3_TEST_INST_EAGER=1 EGL_PLATFORM=surfaceless ./build/test/test_inst_frame
run test_inst_frame_control sh -c "! T3_TEST_INST_PER_PASS=1 EGL_PLATFORM=surfaceless ./build/test/test_inst_frame >/dev/null"
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_occlusion.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_occlusion
run test_occlusion env EGL_PLATFORM=surfaceless ./build/test/test_occlusion
# (every sphere in view tested before the walk, as before 0.187.50: the same answers)
run test_occlusion_bulk env T3_TEST_OCCL_BULK=1 EGL_PLATFORM=surfaceless ./build/test/test_occlusion
# the camera's tests made ahead on a thread (t3_renderer_cull_ahead) while a depth render draws give the same pictures
# and counts over frames of moves, removals and a hidden group; the control reads seen spheres as hidden and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_cull_ahead.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -lpthread -o build/test/test_cull_ahead
run test_cull_ahead env EGL_PLATFORM=surfaceless ./build/test/test_cull_ahead
run test_cull_ahead_control sh -c "! T3_TEST_CULL_AHEAD_WRONG=1 EGL_PLATFORM=surfaceless ./build/test/test_cull_ahead >/dev/null"
run test_occlusion_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_occlusion >/dev/null"
run test_occlusion_box_control sh -c "! T3_TEST_OCCL_BOX=0 EGL_PLATFORM=surfaceless ./build/test/test_occlusion >/dev/null"
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_depth_cull.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_depth_cull
run test_depth_cull env EGL_PLATFORM=surfaceless ./build/test/test_depth_cull
run test_depth_cull_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_depth_cull >/dev/null"
# several depth views in one call (t3_renderer_render_depth_views) draw what a render_depth_to each draws, byte for byte;
# the control records only the first view's casters for the others and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_depth_views.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_depth_views
run test_depth_views env EGL_PLATFORM=surfaceless ./build/test/test_depth_views
run test_depth_views_control sh -c "! T3_TEST_DEPTH_VIEWS_STALE=1 EGL_PLATFORM=surfaceless ./build/test/test_depth_views >/dev/null"
# PMREM scene captures: a filter in steps (filter_steps) makes the whole capture byte for byte, and the cheaper filters
# (ggx_samples, integration_size, T3_PMREM_FILTER_MIRROR) keep level 0 and stay within their bounds of r187's; the
# controls (a step leaves a unit undone; every capture filtered as r187's) must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_pmrem_filter.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_pmrem_filter
"$CC" -std=c99 -O2 -I include test/test_copy_rects.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_copy_rects
run test_copy_rects env EGL_PLATFORM=surfaceless ./build/test/test_copy_rects
run test_pmrem_filter env EGL_PLATFORM=surfaceless ./build/test/test_pmrem_filter
run test_pmrem_filter_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_pmrem_filter >/dev/null 2>&1"
run test_pmrem_filter_control2 sh -c "! T3_TEST_CONTROL=2 EGL_PLATFORM=surfaceless ./build/test/test_pmrem_filter >/dev/null 2>&1"
# texture update ranges: the ranged texels alone sent, the picture a whole upload's; the control writes a texel outside them
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_texture_ranges.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_texture_ranges
run test_texture_ranges env EGL_PLATFORM=surfaceless ./build/test/test_texture_ranges
run test_texture_ranges_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_texture_ranges >/dev/null 2>&1"
# GLTFLoader material names, KHR_materials_* and morph target names; the control renames the extensions (must fail)
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_gltf_materials.c build/native/libthree.a -lz -lm -o build/test/test_gltf_materials
run test_gltf_materials ./build/test/test_gltf_materials
run test_gltf_materials_control sh -c "! T3_TEST_CONTROL=1 ./build/test/test_gltf_materials 2>/dev/null"
"$CC" -std=c99 -g -fsanitize=address -D_POSIX_C_SOURCE=200809L -I include -I src test/test_free.c \
  src/{math,core,geometry,curves,animation,raycaster,loaders,gltf,renderer,backend_gles,gen_program}.c \
  src/gen/programs_gl.c src/gen/programs_dfg.c -w -lGLESv2 -lm -o build/test/test_free
run test_free ./build/test/test_free
for t in test_backend_seam test_shared_geometry test_instance_color test_gl_program_cache test_gl_transmission_fbo test_extension test_vertex_color_rgba test_blend_modes test_shadow_cutout test_clearcoat_uv test_density_views test_lod_views test_render_transparent test_scissor_forget; do
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src "test/$t.c" build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o "build/test/$t"
  run "$t" env EGL_PLATFORM=surfaceless "./build/test/$t"
done
# the scene update's world matrices with the parents' identity checked by the children that recompute: the same bits as
# checked for every parent (T3_TEST_WORLD_IDENT=1); the control takes every parent as the identity and must differ
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_world_ident.c build/native/libthree.a -lGLESv2 -lz -lm -o build/test/test_world_ident
run test_world_ident sh -c "./build/test/test_world_ident > build/test/wi_a.txt && T3_TEST_WORLD_IDENT=1 ./build/test/test_world_ident > build/test/wi_b.txt && cmp -s build/test/wi_a.txt build/test/wi_b.txt"
run test_world_ident_control sh -c "T3_TEST_WORLD_IDENT=2 ./build/test/test_world_ident > build/test/wi_c.txt && ! cmp -s build/test/wi_a.txt build/test/wi_c.txt"
# the renderer's scissor box set again after T3_FORGET_SCISSOR: the control trusts the box set last and must fail
run test_scissor_forget_control sh -c "! T3_TEST_SCISSOR_KEEP_BOX=1 EGL_PLATFORM=surfaceless ./build/test/test_scissor_forget >/dev/null 2>&1"
# t3_renderer_render_transparent: the control draws the second half with t3_renderer_render and must fail
run test_render_transparent_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_render_transparent >/dev/null 2>&1"
# t3_extension_camera: the control expects the first camera for a render with another and must fail
run test_extension_camera_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_extension >/dev/null 2>&1"
run test_extension_miss_control sh -c "! T3_TEST_CONTROL_MISS=1 EGL_PLATFORM=surfaceless ./build/test/test_extension >/dev/null 2>&1"
run test_extension_bc_control sh -c "! T3_TEST_BC_WRONG=1 EGL_PLATFORM=surfaceless ./build/test/test_extension >/dev/null 2>&1"
# extension names and hooks have room for hundreds of composed names of up to 63 characters; the control asks for the
# old limits (64 names of 31 characters) to hold and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_extension_names.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_extension_names
run test_extension_names env EGL_PLATFORM=surfaceless ./build/test/test_extension_names
run test_extension_names_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_extension_names >/dev/null 2>&1"
# MeshToonMaterial: as many tones as the gradientMap has texels, emissive, a linear gradientMap refused; the control (Lambert) must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_toon.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_toon
run test_toon env EGL_PLATFORM=surfaceless ./build/test/test_toon
run test_toon_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_toon >/dev/null 2>&1"
# t3_ies_texture_parse against three.js's IESLoader, texel for texel (three profiles; the control must differ)
"$CC" -std=c99 -O2 -I include test/test_ies.c build/native/libthree.a -lz -lm -o build/test/test_ies
run test_ies node test/test_ies.mjs build/test/test_ies
# BatchedMesh: the same picture as the meshes drawn one by one, in runs (1 draw, 3 with a hidden and a deleted instance), culled per instance; the control must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_batched.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_batched
run test_batched env EGL_PLATFORM=surfaceless ./build/test/test_batched
run test_batched_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_batched >/dev/null 2>&1"
# ArrayCamera: two and four views in one render equal the views rendered one by one; a view that looks away adds no draws; the control must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_array_camera.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_array_camera
run test_array_camera env EGL_PLATFORM=surfaceless T3_TEST_NO_TIMING=1 ./build/test/test_array_camera
run test_array_camera_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_array_camera >/dev/null 2>&1"
run test_capture_jobs node test/test_capture_jobs.mjs
run test_three_install node test/test_three_install.mjs
# a project table of thousands of states: the lists reach gen-programs.mjs and emit-programs.mjs in files, past Linux's
# 128 KiB cap on one argument; the control passes them as one comma-joined argument and must fail, saying why (E2BIG)
run test_long_state_list node test/test_long_state_list.mjs build/test/longlist
# an extension reading an r187 uniformArray (test/extensions/arr.mjs: a buffer binding of its own in the object group)
# draws with the values its hook sets; the control leaves one element at zero and must come out black. One whose
# elements no property names (arrbare.mjs: a buffer nothing fills) is refused by the generator, naming the binding;
# the generator without the check is that one's control (it passes the program and the check fails)
mkdir -p build/test/arrtab build/test/arrbare
printf 'standard+xarr\n' > build/test/arrtab/states.txt
printf 'standard+xarrbare\n' > build/test/arrbare/states.txt
run test_uniform_array_refused sh -c 'out=$(node tools/gen-project-table.mjs --name arrbare --out build/test/arrbare --states build/test/arrbare/states.txt \
  --cache build/test/arrbare/cache --extend test/extensions/arrbare.mjs 2>&1) && exit 1; echo "$out" | grep -q "buffer binding NodeBuffer_object_1 of group object (source none) is one nothing fills"'
if node tools/gen-project-table.mjs --name arrtab --out build/test/arrtab --states build/test/arrtab/states.txt \
     --cache build/test/arrtab/cache --extend test/extensions/arr.mjs >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_uniform_array.c build/test/arrtab/arrtab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_uniform_array
  run test_uniform_array env EGL_PLATFORM=surfaceless ./build/test/test_uniform_array
  run test_uniform_array_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_uniform_array >/dev/null 2>&1"
else
  echo "FAIL  test_uniform_array (gen-project-table)"; fail=1
fi
# auto-instanced meshes cast as one instanced draw (depth+instbig): 200 boxes, 4 draws instead of 203, the same picture;
# the control draws the casters one by one in both renderers and must fail
# the per-draw block ring: 300 frames of three renders with shadows make a handful of uniform buffer stores, not one a
# render call, and wrapped slices draw the same picture as a fresh renderer; the control orphans each write and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_ubo_ring.c build/native/libthree.a -Wl,--wrap=glBufferData,--wrap=glMapBufferRange,--wrap=glBufferSubData -lEGL -lGLESv2 -lz -lm -o build/test/test_ubo_ring
run test_ubo_ring env EGL_PLATFORM=surfaceless ./build/test/test_ubo_ring
run test_ubo_ring_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_ubo_ring >/dev/null 2>&1"
run test_ubo_ring_control_each sh -c "! T3_TEST_CONTROL=each EGL_PLATFORM=surfaceless ./build/test/test_ubo_ring >/dev/null 2>&1"
run test_ubo_ring_control_stream sh -c "! T3_TEST_CONTROL=stream EGL_PLATFORM=surfaceless ./build/test/test_ubo_ring >/dev/null 2>&1"
# t3_renderer_render_objects: the set drawn alone equals the scene with the rest hidden; the control adds a mesh
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_render_objects.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_render_objects
run test_render_objects env EGL_PLATFORM=surfaceless ./build/test/test_render_objects
run test_render_objects_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_render_objects >/dev/null 2>&1"
# t3_renderer_render_objects_lit: the lit set drawn alone equals the scene with the rest hidden (lights, fog, held shadow
# maps); the control draws it unlit and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_render_objects_lit.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_render_objects_lit
run test_render_objects_lit env EGL_PLATFORM=surfaceless ./build/test/test_render_objects_lit
run test_render_objects_lit_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_render_objects_lit >/dev/null 2>&1"
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_cast_batch.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_cast_batch
run test_cast_batch env EGL_PLATFORM=surfaceless ./build/test/test_cast_batch
run test_cast_batch_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_cast_batch >/dev/null 2>&1"
# an InstancedMesh draws the geometry and instance attributes it holds now, whatever it drew before (the same versions, or
# made at a freed one's address); the controls keep its vertex array by the geometry's version, and bounds by a freed
# geometry's address, and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_instance_geometry.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_instance_geometry
run test_instance_geometry env EGL_PLATFORM=surfaceless ./build/test/test_instance_geometry
for c in T3_TEST_INSTANCE_VAO T3_TEST_FREED_BOUNDS; do
  run "test_instance_geometry_$c (control)" sh -c "! $c=1 EGL_PLATFORM=surfaceless ./build/test/test_instance_geometry >/dev/null 2>&1"
done
# t3_mesh_set_shadow_geometry: shadow maps (three.c's own and depth renders marked shadow_map) draw a mesh's shadow
# geometry, every other render its geometry; the control draws the geometry in the shadow maps too and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_shadow_geometry.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_shadow_geometry
run test_shadow_geometry env EGL_PLATFORM=surfaceless ./build/test/test_shadow_geometry
run test_shadow_geometry_control sh -c "! T3_TEST_SHADOW_GEOMETRY_OFF=1 EGL_PLATFORM=surfaceless ./build/test/test_shadow_geometry >/dev/null 2>&1"
# extension materials auto-instanced (t3_renderer_set_extension_batching) and a texture sampled 24
# times: a table of the tests' own (the tint example, plain and instanced; many), captured on the mock GPU
mkdir -p build/test/exttab
printf 'standard+map+l1000+xtint\nstandard+map+instbig+l1000+xtint\nstandard+xmany\n' > build/test/exttab/states.txt
if node tools/gen-project-table.mjs --name exttab --out build/test/exttab --states build/test/exttab/states.txt \
     --cache build/test/exttab/cache --extend tools/extensions/tint.mjs --extend test/extensions/many.mjs >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_extension_batch.c build/test/exttab/exttab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_extension_batch
  run test_extension_batch env EGL_PLATFORM=surfaceless ./build/test/test_extension_batch
  # extension values set by slot draw what the same values set by name draw; the control sets one wrong and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_extension_slots.c build/test/exttab/exttab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_extension_slots
  run test_extension_slots env EGL_PLATFORM=surfaceless ./build/test/test_extension_slots
  run test_extension_slots_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_extension_slots >/dev/null 2>&1"
  # the material hook: materials changed per pass by it draw what materials set that way beforehand draw; the control
  # skips its second call for the colour draws after the shadow pass and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_material_hook.c build/test/exttab/exttab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_material_hook
  run test_material_hook env EGL_PLATFORM=surfaceless ./build/test/test_material_hook
  run test_material_hook_control sh -c "! T3_TEST_MATERIAL_HOOK_ONCE=1 EGL_PLATFORM=surfaceless ./build/test/test_material_hook >/dev/null 2>&1"
  # an extension's render hook (values set once a render a program) draws what the draw hook setting them all draws, with
  # a shadow pass between; a table of its own (exttabr: the tint example with shadows and casters); the control runs the
  # render hook only once and must fail
  mkdir -p build/test/exttabr
  printf 'standard+map+l1000+xtint\nstandard+map+instbig+l1000+xtint\nstandard+map+shadow+l1000+xtint\nstandard+map+instbig+shadow+l1000+xtint\ndepth+xtint\ndepth+instbig+xtint\n' > build/test/exttabr/states.txt
  if node tools/gen-project-table.mjs --name exttabr --out build/test/exttabr --states build/test/exttabr/states.txt \
       --cache build/test/exttabr/cache --extend tools/extensions/tint.mjs >/dev/null 2>&1; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_extension_render.c build/test/exttabr/exttabr_gl.c \
      build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_extension_render
    run test_extension_render env EGL_PLATFORM=surfaceless ./build/test/test_extension_render
    run test_extension_render_control sh -c "! T3_TEST_EXT_RENDER_ONCE=1 EGL_PLATFORM=surfaceless ./build/test/test_extension_render >/dev/null 2>&1"
  else
    echo "FAIL  test_extension_render (the exttabr table was not generated)"; fail=1
  fi
  # an extension texture sampled 24 times (a splat terrain's layer arrays) still draws on GLES
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_many_samples.c build/test/exttab/exttab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_many_samples
  run test_many_samples env EGL_PLATFORM=surfaceless ./build/test/test_many_samples
else
  echo "FAIL  test_extension_batch (gen-project-table)"; fail=1
fi
# material.alpha_to_coverage on a multisampled draw (r187's alphaToCoverage program from an extension: table a2ctab):
# the cut-out edge differs from the same draw with it off; the control draws both with it off and must fail (GLES here,
# WebGPU below)
mkdir -p build/test/a2ctab
printf 'basic+atest+xa2c\n' > build/test/a2ctab/states.txt
if node tools/gen-project-table.mjs --name a2ctab --out build/test/a2ctab --states build/test/a2ctab/states.txt \
     --cache build/test/a2ctab/cache --extend test/extensions/a2c.mjs >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_alpha_coverage.c build/test/a2ctab/a2ctab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_alpha_coverage
  run test_alpha_coverage env EGL_PLATFORM=surfaceless ./build/test/test_alpha_coverage
  run test_alpha_coverage_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_alpha_coverage >/dev/null 2>&1"
else
  echo "FAIL  test_alpha_coverage (gen-project-table)"; fail=1
fi
# CylinderGeometry with a zero radius has no tip triangles (index buffers and groups equal to three.js's); the control
# expects the old counts and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_cylinder_tips.c build/native/libthree.a -lz -lm -o build/test/test_cylinder_tips
run test_cylinder_tips ./build/test/test_cylinder_tips
run test_cylinder_tips_control sh -c "! T3_TEST_CONTROL=1 ./build/test/test_cylinder_tips >/dev/null"
# geometry attributes read by name (TSL attribute( name )), per vertex and per instance (InstancedBufferAttribute): table
# namedtab from test/extensions/named.mjs; the control gives the instanced geometry per-vertex attributes and must fail
mkdir -p build/test/namedtab
printf 'basic+xnamed\nbasic+inst+xnamed\nbasic+instbig+xnamed\n' > build/test/namedtab/states.txt
if node tools/gen-project-table.mjs --name namedtab --out build/test/namedtab --states build/test/namedtab/states.txt \
     --cache build/test/namedtab/cache --extend test/extensions/named.mjs >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_named_attributes.c build/test/namedtab/namedtab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_named_attributes
  run test_named_attributes env EGL_PLATFORM=surfaceless ./build/test/test_named_attributes
  # (an InstancedMesh's vertex array kept by its geometry's version alone: drawn with another geometry it must fail)
  run test_named_attributes_vao_control sh -c "! T3_TEST_INSTANCE_VAO=1 EGL_PLATFORM=surfaceless ./build/test/test_named_attributes >/dev/null 2>&1"
  run test_named_attributes_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_named_attributes >/dev/null 2>&1"
else
  echo "FAIL  test_named_attributes (gen-project-table)"; fail=1
fi
# MRT (r187's mrt()): a program with an extension's MRT output writes a second attachment (t3_renderer_set_mrt); table
# mrttab from test/extensions/mrt.mjs; the control declares no MRT attachment and must fail
mkdir -p build/test/mrttab
printf 'basic\nbasic+xmrt\n' > build/test/mrttab/states.txt
if node tools/gen-project-table.mjs --name mrttab --out build/test/mrttab --states build/test/mrttab/states.txt \
     --cache build/test/mrttab/cache --extend test/extensions/mrt.mjs >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_mrt.c build/test/mrttab/mrttab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_mrt
  run test_mrt env EGL_PLATFORM=surfaceless ./build/test/test_mrt
  run test_mrt_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_mrt >/dev/null 2>&1"
else
  echo "FAIL  test_mrt (gen-project-table)"; fail=1
fi
# Path, Shape, ShapeUtils, Earcut, ShapeGeometry, ExtrudeGeometry, CapsuleGeometry against three.js r187 (positions,
# normals and uvs within 1e-5, index and groups exact); the control diffs each case against another case and must fail.
# (after the tables above, whose generator fetches three.js r187 into build/three-r187)
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_shapes.c build/native/libthree.a -lz -lm -o build/test/test_shapes
if [ -f build/three-r187/package/build/three.webgpu.js ]; then
  run test_shapes node test/test_shapes.mjs build/test/test_shapes
  run test_shapes_control sh -c "! T3_TEST_CONTROL=1 node test/test_shapes.mjs build/test/test_shapes >/dev/null"
else
  echo "FAIL  test_shapes (three.js r187 not fetched into build/three-r187)"; fail=1
fi
# TSL cameraPosition in an extension program (r187's render-group uniform): the capture finds it in any state; the
# control expects another camera position and must fail. Basic, Lambert and Lambert with a light map (a lit program
# that carries baked light, which a surface reading the camera's place sits on)
mkdir -p build/test/campostab
printf 'basic+xcampos\nlambert+xcampos\nlambert+lmap+xcampos\n' > build/test/campostab/states.txt
if node tools/gen-project-table.mjs --name campostab --out build/test/campostab --states build/test/campostab/states.txt \
     --cache build/test/campostab/cache --extend test/extensions/campos.mjs >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_camera_position.c build/test/campostab/campostab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_camera_position
  run test_camera_position env EGL_PLATFORM=surfaceless ./build/test/test_camera_position
  run test_camera_position_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_camera_position >/dev/null 2>&1"
else
  echo "FAIL  test_camera_position (gen-project-table)"; fail=1
fi
# every optional vertex attribute at once on an InstancedMesh (uv1, vertex and instance colours, tangents,
# five maps): the WebGPU vertex buffers three.c binds stay inside the 8 every device has. A table of the
# test's own state; GLES here, WebGPU (against this frame) below. The control (white instances) must fail.
VBS='physical+map+vcol+nearest+instbig+nmap+ao+tan+icol+l1000'
mkdir -p build/test/vbtab
printf '%s\n' "$VBS" > build/test/vbtab/states.txt
if node tools/gen-project-table.mjs --name vbtab --out build/test/vbtab --states build/test/vbtab/states.txt \
     --cache build/test/vbtab/cache >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_vertex_buffers.c build/test/vbtab/vbtab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_vertex_buffers
  run test_vertex_buffers env EGL_PLATFORM=surfaceless ./build/test/test_vertex_buffers build/test/vertex-buffers-gles.rgba
  run test_vertex_buffers_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_vertex_buffers >/dev/null 2>&1"
  # the layout itself, and on Dawn (lavapipe, when webgpu-node is installed) the old one-buffer-per-attribute layout refused
  run test_vertex_buffer_layout node test/test_vertex_buffer_layout.mjs build/test/vbtab/cache "$VBS"
else
  echo "FAIL  test_vertex_buffers (gen-project-table)"; fail=1
fi
# a texture sampled twice has a flipY flag per sample, all in the property map (mock GPU)
run test_flip_copies node test/test_flip_copies.mjs
# t3_renderer_set_missing_hook: with the core table alone the hook names the draw whose state is missing (once);
# with the full table it never runs
[ -f build/native_core/libthree.a ] || T3_TABLE=core ./build.sh >/dev/null 2>&1
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include test/test_missing_hook.c build/native_core/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_missing_hook
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -DFULL test/test_missing_hook.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_missing_hook_full
run test_missing_hook env EGL_PLATFORM=surfaceless ./build/test/test_missing_hook
run test_missing_hook_full env EGL_PLATFORM=surfaceless ./build/test/test_missing_hook_full
# t3_renderer_set_cover: the core table plus parts of the full table (compiled in under another name); a covering
# program with inert fog draws byte-identical to the state's own; the control (cover off) skips the draws and must fail
"$CC" -std=c99 -O2 -w -c -I include -I src -Dt3_gen_base_gl=t3_full_gl src/gen/programs_gl.c -o build/test/full_gl.o
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_cover.c build/test/full_gl.o build/native_core/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_cover
run test_cover env EGL_PLATFORM=surfaceless ./build/test/test_cover
run test_cover_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_cover >/dev/null 2>&1"
# the caster program remembered per material extension and caster kind follows a table registered later and the
# extension cleared and set back; the control (the table never registered) must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_cast_memo.c build/test/full_gl.o build/native_core/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_cast_memo
run test_cast_memo env EGL_PLATFORM=surfaceless ./build/test/test_cast_memo
run test_cast_memo_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_cast_memo >/dev/null 2>&1"
# a renderer made after a destroyed one draws its first frame from new VAOs (the shared ones were drawn with the
# deleted programs: NVIDIA drew nothing from them); the test models that driver; the control keeps the VAOs and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_vao_successor.c build/native/libthree.a -lEGL -lGLESv2 -ldl -lz -lm -o build/test/test_vao_successor
run test_vao_successor env EGL_PLATFORM=surfaceless ./build/test/test_vao_successor
run test_vao_successor_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_vao_successor >/dev/null 2>&1"
# the GLES depth prepass inside the colour render (t3_renderer_set_prepass_layers) draws the picture without it byte for
# byte; the control draws the prepass nearer (T3_TEST_PREPASS_NEAR) and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_prepass_layers_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_prepass_layers_gl
run test_prepass_layers_gl env EGL_PLATFORM=surfaceless ./build/test/test_prepass_layers_gl
run test_prepass_layers_gl_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_layers_gl >/dev/null 2>&1"
# its colour draws of the meshes the prepass drew write no depth; the control leaves every opaque draw's depth unwritten
# (the meshes off the prepass's layer too) and must fail
run test_prepass_layers_gl_loaded_control sh -c "! T3_TEST_PREPASS_LOADED_ALL=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_layers_gl >/dev/null 2>&1"
# the meshes around the camera on the inline prepass (t3_renderer_set_prepass_enclosing) draw the picture without it byte
# for byte, the room and the floor drawn depth-only first; the control draws the prepass nearer and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_prepass_enclosing_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_prepass_enclosing_gl
run test_prepass_enclosing_gl env EGL_PLATFORM=surfaceless ./build/test/test_prepass_enclosing_gl
run test_prepass_enclosing_gl_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_enclosing_gl >/dev/null 2>&1"
# (a limit below the room's and the floor's triangles takes neither: the draw count check must fail)
run test_prepass_enclosing_gl_limit_control sh -c "! T3_TEST_PREPASS_ENCLOSING=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_enclosing_gl >/dev/null 2>&1"
# a frame's GL calls inside their budget (counted by wrappers over every GLES 3.0 entry point), no redundant state call,
# and the old call sequence's picture byte for byte; the controls (budgets one call under, and the old call sequence) must fail
node test/gl_count_gen.mjs > build/test/gl_count.inc
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src -I build/test test/test_gl_calls.c build/native/libthree.a -ldl -lEGL -lGLESv2 -lz -lm -o build/test/test_gl_calls
run test_gl_calls env EGL_PLATFORM=surfaceless ./build/test/test_gl_calls
run test_gl_calls_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_gl_calls >/dev/null 2>&1"
run test_gl_calls_old_control sh -c "! T3_TEST_GL_CALLS_OLD=1 EGL_PLATFORM=surfaceless ./build/test/test_gl_calls >/dev/null 2>&1"
# the GLES depth prepass of its own (t3_renderer_render_prepass) with the depth programs, then the colour render over it,
# draws the colour render's picture byte for byte; the control draws every prepass with the plain caster and must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_prepass_depth_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_prepass_depth_gl
run test_prepass_depth_gl env EGL_PLATFORM=surfaceless ./build/test/test_prepass_depth_gl
run test_prepass_depth_gl_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_depth_gl >/dev/null 2>&1"
# (t3_renderer_set_prepass_loaded: the colour draws of the meshes the prepass drew write no depth; the controls write
# depth from every draw, counted as none loaded, and leave every opaque draw's depth unwritten: both must fail)
run test_prepass_depth_gl_write_control sh -c "! T3_TEST_PREPASS_DEPTH_WRITE=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_depth_gl >/dev/null 2>&1"
run test_prepass_depth_gl_loaded_control sh -c "! T3_TEST_PREPASS_LOADED_ALL=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_depth_gl >/dev/null 2>&1"
# the background over a depth prepass is depth tested (drawn where the prepass drew nothing), the same picture;
# control: drawn over every pixel as before (T3_TEST_BG_DEPTH_OFF) must fail
"$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_background_prepass_gl.c build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_background_prepass_gl
run test_background_prepass_gl env EGL_PLATFORM=surfaceless ./build/test/test_background_prepass_gl
run test_background_prepass_gl_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_background_prepass_gl >/dev/null 2>&1"
# a GLES prepass draw with no depth program (an alpha-tested box) takes its colour program reduced to its alpha (table
# pptab): the same picture byte for byte as the colour render alone; the control drops its discards and must fail
mkdir -p build/test/pptab
printf 'standard+map+nearest+atest+l1000\n' > build/test/pptab/states.txt
if node tools/gen-project-table.mjs --name pptab --out build/test/pptab --states build/test/pptab/states.txt \
     --cache build/test/pptab/cache >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_prepass_alpha_gl.c build/test/pptab/pptab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_prepass_alpha_gl
  run test_prepass_alpha_gl env EGL_PLATFORM=surfaceless ./build/test/test_prepass_alpha_gl
  run test_prepass_alpha_gl_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_alpha_gl >/dev/null 2>&1"
  run test_prepass_alpha_gl_off_control sh -c "! T3_TEST_PREPASS_ALPHA_OFF=1 EGL_PLATFORM=surfaceless ./build/test/test_prepass_alpha_gl >/dev/null 2>&1"
else
  echo "FAIL  test_prepass_alpha_gl (gen-project-table)"; fail=1
fi
# colour draws over a depth prepass tested depth EQUAL (alpha-tested cards, coplanar ones too, and an alpha to coverage
# plane, table peqtab): the picture without a prepass byte for byte, single and multisampled, the prepass inline and
# (GLES) as a render of its own; controls: the discards dropped with the depth test kept (EQUAL=2), dropped under
# EQUAL (3), and the draws as before (0) must fail (WebGPU below)
mkdir -p build/test/peqtab
printf 'standard+map+nearest+atest+ds+l1000\nbasic+atest+ds+xa2c\n' > build/test/peqtab/states.txt
if node tools/gen-project-table.mjs --name peqtab --out build/test/peqtab --states build/test/peqtab/states.txt \
     --cache build/test/peqtab/cache --extend test/extensions/a2c.mjs >/dev/null 2>&1; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_prepass_equal.c build/test/peqtab/peqtab_gl.c \
    build/native/libthree.a -lEGL -lGLESv2 -lz -lm -o build/test/test_prepass_equal
  run test_prepass_equal env EGL_PLATFORM=surfaceless ./build/test/test_prepass_equal
  run test_prepass_equal_control sh -c "! T3_TEST_PREPASS_EQUAL=2 EGL_PLATFORM=surfaceless ./build/test/test_prepass_equal >/dev/null 2>&1"
  run test_prepass_equal_off_control sh -c "! T3_TEST_PREPASS_EQUAL=0 EGL_PLATFORM=surfaceless ./build/test/test_prepass_equal >/dev/null 2>&1"
  run test_prepass_equal_nodiscard_control sh -c "! T3_TEST_PREPASS_EQUAL=3 EGL_PLATFORM=surfaceless ./build/test/test_prepass_equal >/dev/null 2>&1"
else
  echo "FAIL  test_prepass_equal (gen-project-table)"; fail=1
fi
# a project's own program table with three.c's core table: the same picture as the full table
if [ -d build/gen-programs ] && ls build/gen-programs/standard+map+nearest.gl.json >/dev/null 2>&1; then
  T3_TABLE=core ./build.sh >/dev/null 2>&1
  printf 'standard+map+nearest\n' > build/test/testproj-states.txt
  node tools/gen-project-table.mjs --name testproj --out build/test/testproj --states build/test/testproj-states.txt --cache build/gen-programs >/dev/null
  P="-std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_project_table.c"
  L="-lEGL -lGLESv2 -lz -lm"
  "$CC" $P -DFULL build/native/libthree.a $L -o build/test/test_project_full
  "$CC" $P -DPROJECT build/test/testproj/testproj_gl.c build/native_core/libthree.a $L -o build/test/test_project_proj
  "$CC" $P build/native_core/libthree.a $L -o build/test/test_project_core
  ok=1
  EGL_PLATFORM=surfaceless ./build/test/test_project_full full >/dev/null || ok=0
  EGL_PLATFORM=surfaceless ./build/test/test_project_proj project >/dev/null || ok=0
  EGL_PLATFORM=surfaceless ./build/test/test_project_core core >/dev/null || ok=0   # the control: must report missing
  cmp -s build/test/project-full.rgba build/test/project-project.rgba || ok=0
  cmp -s build/test/project-full.rgba build/test/project-core.rgba && ok=0         # the control must differ
  if [ $ok = 1 ]; then echo "ok    test_project_table"; else echo "FAIL  test_project_table"; fail=1; fi
else
  echo "skip  test_project_table (no captures in build/gen-programs: node tools/gen-programs.mjs)"
fi
# the runtime builder (after T3_BUILDER=1 T3_TABLE=core ./build.sh): the core
# table draws a material state it lacks by building it on first use in the
# embedded QuickJS, the same picture as the full table; and a sample of the
# full table's states built that way equals the emitted programs field for field
if [ -f build/native_core-builder/libthree.a ]; then
  P="-std=c99 -O2 -D_POSIX_C_SOURCE=200809L -I include -I src test/test_project_table.c"
  L="-lEGL -lGLESv2 -lz -lm -ldl"
  "$CC" $P -DFULL build/native/libthree.a $L -o build/test/test_project_full
  "$CC" $P -DBUILDER build/native_core-builder/libthree.a $L -o build/test/test_project_builder
  ok=1
  EGL_PLATFORM=surfaceless ./build/test/test_project_full full >/dev/null || ok=0
  EGL_PLATFORM=surfaceless ./build/test/test_project_builder builder >/dev/null || ok=0
  cmp -s build/test/project-full.rgba build/test/project-builder.rgba || ok=0
  if [ $ok = 1 ]; then echo "ok    test_builder_draw"; else echo "FAIL  test_builder_draw"; fail=1; fi
  B=build/test/parity
  mkdir -p $B
  "$CC" -O1 -w -I include -I src -Dt3_gen_base_gl=full_gl -c src/gen/programs_gl.c -o $B/full_gl.o
  "$CC" -O1 -w -I include -I src -Dt3_gen_base_wgpu=full_wgpu -c src/gen/programs_wgpu.c -o $B/full_wgpu.o
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_BUILDER -I include -I src test/test_builder_parity.c $B/full_gl.o $B/full_wgpu.o \
    build/native_core-builder/libthree.a $L -o $B/test_builder_parity
  run test_builder_parity "./$B/test_builder_parity" "${T3_PARITY_STRIDE:-40}"
else
  echo "skip  test_builder_draw, test_builder_parity (T3_BUILDER=1 T3_TABLE=core ./build.sh)"
fi
# WebGPU (after WGPU=1 ./build.sh, with native-dawn): exit 77 = no adapter, skipped
case "$(uname -s)-$(uname -m)" in
  Linux-x86_64) PLAT=linux-x64 ;; Linux-aarch64) PLAT=linux-arm64 ;; Darwin-arm64) PLAT=darwin-arm64 ;; Darwin-x86_64) PLAT=darwin-x64 ;; *) PLAT=unknown ;;
esac
ND="${NATIVE_DAWN:-$ROOT/node_modules/native-dawn/dist/$PLAT}"
if [ -f build/native-wgpu/libthree.a ] && [ -f "$ND/include/webgpu/webgpu.h" ]; then
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_depth_views.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_depth_views_wgpu
  set +e; ./build/test/test_depth_views_wgpu > build/test/test_depth_views_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_depth_views_wgpu"; elif [ $st = 77 ]; then echo "skip  test_depth_views_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_depth_views_wgpu"; grep -v '^Warning' build/test/test_depth_views_wgpu.log; fail=1; fi
  set +e; T3_TEST_DEPTH_VIEWS_STALE=1 ./build/test/test_depth_views_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_depth_views_wgpu_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_depth_views_wgpu_control"; else echo "FAIL  test_depth_views_wgpu_control (the control passed)"; fail=1; fi
  # WebGPU programs with statements moved past the blocks that do not need them: every changed one compiles, a lit scene
  # byte for byte against r187's programs; the control lets a statement move past a block that reads it and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_sink.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_sink_wgpu
  set +e; ./build/test/test_sink_wgpu > build/test/test_sink_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_sink_wgpu"; elif [ $st = 77 ]; then echo "skip  test_sink_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_sink_wgpu"; grep -v '^Warning' build/test/test_sink_wgpu.log; fail=1; fi
  set +e; T3_TEST_SINK_WRONG=1 ./build/test/test_sink_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_sink_wgpu_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_sink_wgpu_control"; else echo "FAIL  test_sink_wgpu_control (the control passed)"; fail=1; fi
  # one render drawn twice draws one picture (a render's kept instance runs are its own: two stamps never share a key, a
  # shadow pass does not leave them standing); the control keeps 0.187.54's key and must draw two renders apart
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_instance_runs_again.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_instance_runs_again
  set +e; ./build/test/test_instance_runs_again > build/test/test_instance_runs_again.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_instance_runs_again"; elif [ $st = 77 ]; then echo "skip  test_instance_runs_again (no WebGPU adapter)"
  else echo "FAIL  test_instance_runs_again"; grep -v '^Warning' build/test/test_instance_runs_again.log; fail=1; fi
  set +e; T3_TEST_IRUNS_KEY_OLD=1 ./build/test/test_instance_runs_again > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_instance_runs_again_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_instance_runs_again_control"; else echo "FAIL  test_instance_runs_again_control (the control passed)"; fail=1; fi
  # the camera's tests made ahead for an InstancedMesh's blocks of instances (t3_renderer_cull_ahead): the same pictures
  # and occlusion counts with the blocks' answers read; the control reads every answer as hidden and must draw apart
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_cull_ahead_wgpu.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -lpthread -o build/test/test_cull_ahead_wgpu
  set +e; ./build/test/test_cull_ahead_wgpu > build/test/test_cull_ahead_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_cull_ahead_wgpu"; elif [ $st = 77 ]; then echo "skip  test_cull_ahead_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_cull_ahead_wgpu"; grep -v '^Warning' build/test/test_cull_ahead_wgpu.log; fail=1; fi
  set +e; T3_TEST_CULL_AHEAD_WRONG=1 ./build/test/test_cull_ahead_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_cull_ahead_wgpu_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_cull_ahead_wgpu_control"; else echo "FAIL  test_cull_ahead_wgpu_control (the control passed)"; fail=1; fi
  # InstancedMeshes partly in view draw the runs of their instances in view (colour and shadow passes): the picture every
  # instance draws, byte for byte, with instances left out; the control shrinks the tested spheres and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_instance_runs.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_instance_runs_wgpu
  set +e; ./build/test/test_instance_runs_wgpu > build/test/test_instance_runs_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_instance_runs_wgpu"; elif [ $st = 77 ]; then echo "skip  test_instance_runs_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_instance_runs_wgpu"; grep -v '^Warning' build/test/test_instance_runs_wgpu.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_instance_runs_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_instance_runs_wgpu_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_instance_runs_wgpu_control"; else echo "FAIL  test_instance_runs_wgpu_control (the control passed)"; fail=1; fi
  # triangles culled before rasterisation (a compute pass, drawn indirectly): the picture every triangle draws, byte for
  # byte, with triangles left out; the control culls the faces the pipeline keeps and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_triangle_cull.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_triangle_cull_wgpu
  set +e; ./build/test/test_triangle_cull_wgpu > build/test/test_triangle_cull_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_triangle_cull_wgpu"; elif [ $st = 77 ]; then echo "skip  test_triangle_cull_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_triangle_cull_wgpu"; grep -v '^Warning' build/test/test_triangle_cull_wgpu.log; fail=1; fi
  set +e; T3_TEST_MESHLETS=1 ./build/test/test_triangle_cull_wgpu > build/test/test_triangle_cull_wgpu_meshlets.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_triangle_cull_wgpu_meshlets"; elif [ $st = 77 ]; then echo "skip  test_triangle_cull_wgpu_meshlets (no WebGPU adapter)"
  else echo "FAIL  test_triangle_cull_wgpu_meshlets"; grep -v '^Warning' build/test/test_triangle_cull_wgpu_meshlets.log; fail=1; fi
  set +e; T3_TEST_WGPU_COMPAT=1 ./build/test/test_triangle_cull_wgpu > build/test/test_triangle_cull_wgpu_compat.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_triangle_cull_wgpu_compat"; elif [ $st = 77 ]; then echo "skip  test_triangle_cull_wgpu_compat (no WebGPU adapter)"
  else echo "FAIL  test_triangle_cull_wgpu_compat"; grep -v '^Warning' build/test/test_triangle_cull_wgpu_compat.log; fail=1; fi
  # the scratch buffers made again at every run (a cart's handles come back: tests/triangle-cull-cart.mjs in the
  # engine runs it as a cart, with its control); natively the same pictures
  set +e; T3_TEST_TRICULL_REGROW=1 ./build/test/test_triangle_cull_wgpu > build/test/test_triangle_cull_wgpu_regrow.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_triangle_cull_wgpu_regrow"; elif [ $st = 77 ]; then echo "skip  test_triangle_cull_wgpu_regrow (no WebGPU adapter)"
  else echo "FAIL  test_triangle_cull_wgpu_regrow"; grep -v '^Warning' build/test/test_triangle_cull_wgpu_regrow.log; fail=1; fi
  # (two geometries of one index: the second culled by the first's tiles)
  set +e; T3_TEST_TILES_VERSION=1 ./build/test/test_triangle_cull_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_triangle_cull_wgpu_tiles_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_triangle_cull_wgpu_tiles_control"; else echo "FAIL  test_triangle_cull_wgpu_tiles_control (the control passed)"; fail=1; fi
  set +e; T3_TEST_TRICULL_WRONG=1 ./build/test/test_triangle_cull_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_triangle_cull_wgpu_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_triangle_cull_wgpu_control"; else echo "FAIL  test_triangle_cull_wgpu_control (the control passed)"; fail=1; fi
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_texture_ranges.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_texture_ranges_wgpu
  set +e; ./build/test/test_texture_ranges_wgpu > build/test/test_texture_ranges_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_texture_ranges_wgpu"; elif [ $st = 77 ]; then echo "skip  test_texture_ranges_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_texture_ranges_wgpu"; grep -v '^Warning' build/test/test_texture_ranges_wgpu.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_texture_ranges_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_texture_ranges_wgpu_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_texture_ranges_wgpu_control"; else echo "FAIL  test_texture_ranges_wgpu_control (the control passed)"; fail=1; fi
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_external.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_external
  set +e; ./build/test/test_wgpu_external > build/test/test_wgpu_external.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_external"; elif [ $st = 77 ]; then echo "skip  test_wgpu_external (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_external"; grep -v '^Warning' build/test/test_wgpu_external.log; fail=1; fi
  set +e; T3_TEST_NO_TIMESTAMPS=1 ./build/test/test_wgpu_external > build/test/test_wgpu_no_timestamps.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_no_timestamps"; elif [ $st = 77 ]; then echo "skip  test_wgpu_no_timestamps (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_no_timestamps"; grep -v '^Warning' build/test/test_wgpu_no_timestamps.log; fail=1; fi
  # its control (T3_TEST_CONTROL=1: keep_multisampled ignored, the prepass drawn as a plain render) must fail, on both checks
  set +e; T3_TEST_CONTROL=1 ./build/test/test_wgpu_external > build/test/test_wgpu_external_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_external_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  keep_multisampled: the render left its resolve view untouched" build/test/test_wgpu_external_control.log \
    && grep -q "FAIL  depth prepass: no colour written" build/test/test_wgpu_external_control.log \
    && grep -q "FAIL  discard_multisampled: the render's pass discarded its samples" build/test/test_wgpu_external_control.log; then echo "ok    test_wgpu_external_control"
  else echo "FAIL  test_wgpu_external_control (the control passed)"; fail=1; fi
  # t3_renderer_render_objects_lit through an external target and encoder: the lit, shadowed set drawn alone equals the
  # scene with the rest hidden, byte for byte; its control (T3_TEST_CONTROL=1: the set drawn unlit) must fail on that check
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_render_objects_lit_wgpu.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_render_objects_lit_wgpu
  set +e; ./build/test/test_render_objects_lit_wgpu > build/test/test_render_objects_lit_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_render_objects_lit_wgpu"; elif [ $st = 77 ]; then echo "skip  test_render_objects_lit_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_render_objects_lit_wgpu"; grep -v '^Warning' build/test/test_render_objects_lit_wgpu.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_render_objects_lit_wgpu > build/test/test_render_objects_lit_wgpu_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_render_objects_lit_wgpu_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  frame [0-9]*: the set drawn alone differs from the scene with the rest hidden" \
    build/test/test_render_objects_lit_wgpu_control.log; then echo "ok    test_render_objects_lit_wgpu_control"
  else echo "FAIL  test_render_objects_lit_wgpu_control (the control passed)"; fail=1; fi
  # a geometry's static float attributes as one interleaved vertex buffer: the same picture byte for byte as a buffer
  # each (T3_TEST_WGPU_SEPARATE=1), in fewer pass sets; its control (the camera moved) must fail on the picture
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_interleave.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_interleave
  set +e; T3_TEST_WGPU_SEPARATE=1 ./build/test/test_wgpu_interleave --write build/test/interleave-separate.bin > build/test/test_wgpu_interleave.log 2>&1; st=$?
  if [ $st = 0 ]; then ./build/test/test_wgpu_interleave --compare build/test/interleave-separate.bin >> build/test/test_wgpu_interleave.log 2>&1; st=$?; fi; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_interleave"; elif [ $st = 77 ]; then echo "skip  test_wgpu_interleave (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_interleave"; grep -v '^Warning' build/test/test_wgpu_interleave.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_wgpu_interleave --compare build/test/interleave-separate.bin > build/test/test_wgpu_interleave_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_interleave_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  the picture differs" build/test/test_wgpu_interleave_control.log; then echo "ok    test_wgpu_interleave_control"
  else echo "FAIL  test_wgpu_interleave_control (the control passed)"; fail=1; fi
  # auto-instanced batches drawn with firstInstance over the instance stream bound once: the same picture byte for byte as
  # with the stream bound at each batch (T3_TEST_WGPU_BATCH_OFFSETS=1), in fewer pass sets; its control (=2: the
  # firstInstance left out) must fail on the picture
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_first_instance.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_first_instance
  set +e; T3_TEST_WGPU_BATCH_OFFSETS=1 ./build/test/test_wgpu_first_instance --write build/test/first-instance-offsets.bin > build/test/test_wgpu_first_instance.log 2>&1; st=$?
  if [ $st = 0 ]; then ./build/test/test_wgpu_first_instance --compare build/test/first-instance-offsets.bin >> build/test/test_wgpu_first_instance.log 2>&1; st=$?; fi; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_first_instance"; elif [ $st = 77 ]; then echo "skip  test_wgpu_first_instance (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_first_instance"; grep -v '^Warning' build/test/test_wgpu_first_instance.log; fail=1; fi
  set +e; T3_TEST_WGPU_BATCH_OFFSETS=2 ./build/test/test_wgpu_first_instance --compare build/test/first-instance-offsets.bin > build/test/test_wgpu_first_instance_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_first_instance_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  the picture differs" build/test/test_wgpu_first_instance_control.log; then echo "ok    test_wgpu_first_instance_control"
  else echo "FAIL  test_wgpu_first_instance_control (the control passed)"; fail=1; fi
  # the vertex buffer table grows with thousands of buffers (3000 InstancedMeshes, a third freed, a third moved): the
  # pictures of a fresh renderer, byte for byte; the control moves one more mesh before the last render and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_many_buffers.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_many_buffers
  set +e; ./build/test/test_wgpu_many_buffers > build/test/test_wgpu_many_buffers.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_many_buffers"; elif [ $st = 77 ]; then echo "skip  test_wgpu_many_buffers (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_many_buffers"; grep -v '^Warning' build/test/test_wgpu_many_buffers.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_wgpu_many_buffers > build/test/test_wgpu_many_buffers_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_many_buffers_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  after the removals and moves the picture differs" build/test/test_wgpu_many_buffers_control.log; then echo "ok    test_wgpu_many_buffers_control"
  else echo "FAIL  test_wgpu_many_buffers_control (the control passed)"; fail=1; fi
  # geometries made of the same attribute objects share one interleaved buffer: 40 InstancedMeshes, each with its own
  # geometry of one shape's attributes, draw the separate buffers' pictures byte for byte (drawn, the shared normals
  # rewritten, half freed) from one interleaved buffer; the control rewrites the normals without a version bump and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_shared_interleave.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_shared_interleave
  set +e; T3_TEST_WGPU_SEPARATE=1 ./build/test/test_wgpu_shared_interleave --write build/test/shared-interleave-separate.bin > build/test/test_wgpu_shared_interleave.log 2>&1; st=$?
  if [ $st = 0 ]; then ./build/test/test_wgpu_shared_interleave --compare build/test/shared-interleave-separate.bin >> build/test/test_wgpu_shared_interleave.log 2>&1; st=$?; fi; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_shared_interleave"; elif [ $st = 77 ]; then echo "skip  test_wgpu_shared_interleave (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_shared_interleave"; grep -v '^Warning' build/test/test_wgpu_shared_interleave.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_wgpu_shared_interleave --compare build/test/shared-interleave-separate.bin > build/test/test_wgpu_shared_interleave_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_shared_interleave_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  the normals rewritten: the picture differs" build/test/test_wgpu_shared_interleave_control.log; then echo "ok    test_wgpu_shared_interleave_control"
  else echo "FAIL  test_wgpu_shared_interleave_control (the control passed)"; fail=1; fi
  # an InstancedMesh's instance inputs as one record in an arena drawn with firstInstance: the separate buffers' pictures (drawn,
  # changed, a third freed, one changed a dozen times, the arena replaced) in fewer pass sets; the control changes matrices without a version bump
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_instance_record.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_instance_record
  set +e; T3_TEST_WGPU_SEPARATE=1 ./build/test/test_wgpu_instance_record --write build/test/instance-record-separate.bin > build/test/test_wgpu_instance_record.log 2>&1; st=$?
  if [ $st = 0 ]; then ./build/test/test_wgpu_instance_record --compare build/test/instance-record-separate.bin >> build/test/test_wgpu_instance_record.log 2>&1; st=$?; fi; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_instance_record"; elif [ $st = 77 ]; then echo "skip  test_wgpu_instance_record (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_instance_record"; grep -v '^Warning' build/test/test_wgpu_instance_record.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_wgpu_instance_record --compare build/test/instance-record-separate.bin > build/test/test_wgpu_instance_record_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_instance_record_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  matrices and colours changed: the picture differs" build/test/test_wgpu_instance_record_control.log; then echo "ok    test_wgpu_instance_record_control"
  else echo "FAIL  test_wgpu_instance_record_control (the control passed)"; fail=1; fi
  # static vertex sets and indices in arenas (baseVertex, firstIndex): the own buffers' pictures byte for byte (drawn, an
  # index rewritten six and twelve times, the vertex arena replaced) in fewer pass sets; the control rewrites the index
  # without a version bump and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_arenas.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_arenas
  set +e; T3_TEST_WGPU_ARENAS_OFF=1 ./build/test/test_wgpu_arenas --write build/test/arenas-own.bin > build/test/test_wgpu_arenas.log 2>&1; st=$?
  if [ $st = 0 ]; then ./build/test/test_wgpu_arenas --compare build/test/arenas-own.bin >> build/test/test_wgpu_arenas.log 2>&1; st=$?; fi; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_arenas"; elif [ $st = 77 ]; then echo "skip  test_wgpu_arenas (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_arenas"; grep -v '^Warning' build/test/test_wgpu_arenas.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_wgpu_arenas --compare build/test/arenas-own.bin > build/test/test_wgpu_arenas_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_arenas_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  an index rewritten: the picture differs" build/test/test_wgpu_arenas_control.log; then echo "ok    test_wgpu_arenas_control"
  else echo "FAIL  test_wgpu_arenas_control (the control passed)"; fail=1; fi
  # a device limit on buffer size (6 MB): no arena past it, the same pictures; the control lets arenas grow past it
  set +e; T3_TEST_ARENA_LIMIT=6291456 ./build/test/test_wgpu_arenas --compare build/test/arenas-own.bin > build/test/test_wgpu_arenas_limit.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_arenas_limit"; elif [ $st = 77 ]; then echo "skip  test_wgpu_arenas_limit (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_arenas_limit"; grep -v '^Warning' build/test/test_wgpu_arenas_limit.log; fail=1; fi
  set +e; T3_TEST_ARENA_LIMIT=6291456 T3_TEST_ARENA_UNCAPPED=1 ./build/test/test_wgpu_arenas --compare build/test/arenas-own.bin > build/test/test_wgpu_arenas_limit_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_arenas_limit_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "past the device" build/test/test_wgpu_arenas_limit_control.log; then echo "ok    test_wgpu_arenas_limit_control"
  else echo "FAIL  test_wgpu_arenas_limit_control (the control passed)"; fail=1; fi
  # 32-bit float textures in a filterable map slot, as r187 binds them: filtered on a device with float32-filterable,
  # read nearest through an unfilterable-float binding on one without (a DataTexture and a render target of FloatType),
  # with no WebGPU error; the control (T3_TEST_WGPU_F32_OLD=1) binds them as declared and must fail on the errors
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_float_filter.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_float_filter
  for m in feature no-feature; do
    set +e; ./build/test/test_wgpu_float_filter --$m > build/test/test_wgpu_float_filter_$m.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_wgpu_float_filter --$m"; elif [ $st = 77 ]; then echo "skip  test_wgpu_float_filter --$m (no WebGPU adapter or feature)"
    else echo "FAIL  test_wgpu_float_filter --$m"; grep -v '^Warning' build/test/test_wgpu_float_filter_$m.log; fail=1; fi
  done
  set +e; T3_TEST_WGPU_F32_OLD=1 ./build/test/test_wgpu_float_filter --no-feature > build/test/test_wgpu_float_filter_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_float_filter_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  a DataTexture of FloatType: .* WebGPU error" build/test/test_wgpu_float_filter_control.log \
    && grep -q "FAIL  a render target of FloatType: .* WebGPU error" build/test/test_wgpu_float_filter_control.log; then echo "ok    test_wgpu_float_filter_control"
  else echo "FAIL  test_wgpu_float_filter_control (the control passed)"; fail=1; fi
  # Keep the nearest covered depth sample for a post pass, even after a clear or resize.
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_depth_resolve.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_depth_resolve
  set +e; ./build/test/test_wgpu_depth_resolve > build/test/test_wgpu_depth_resolve.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_depth_resolve"; elif [ $st = 77 ]; then echo "skip  test_wgpu_depth_resolve (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_depth_resolve"; grep -v '^Warning' build/test/test_wgpu_depth_resolve.log; fail=1; fi
  # Share skin and morph programs. Compare the final joint and vertices across array sizes and texture rows.
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_skin.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_skin
  set +e; ./build/test/test_wgpu_skin > build/test/test_wgpu_skin.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_skin"; elif [ $st = 77 ]; then echo "skip  test_wgpu_skin (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_skin"; grep -v '^Warning' build/test/test_wgpu_skin.log; fail=1; fi
  # mip levels under 8 texels on a side drawn through a scratch target (lavapipe drawing into such a level corrupts
  # memory now and then): no mip pass draws into a smaller target, and a 37 x 20 and a 64 x 64 chain hold the bytes the
  # levels drawn in place give; the control (T3_TEST_MIP_DIRECT=1, every level in place) must fail the target check
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_mip_small.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_mip_small
  set +e; ./build/test/test_wgpu_mip_small > build/test/test_wgpu_mip_small.log 2>&1; st=$?
  T3_TEST_MIP_DIRECT=1 ./build/test/test_wgpu_mip_small > build/test/test_wgpu_mip_small_control.log 2>&1; stc=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_mip_small (no WebGPU adapter)"
  elif [ $st = 0 ] && cmp -s <(grep ' level ' build/test/test_wgpu_mip_small.log) <(grep ' level ' build/test/test_wgpu_mip_small_control.log); then echo "ok    test_wgpu_mip_small"
  else echo "FAIL  test_wgpu_mip_small"; grep -v '^Warning' build/test/test_wgpu_mip_small.log | grep -v ' level ' ; fail=1; fi
  if [ $st = 77 ]; then :
  elif [ $stc != 0 ] && grep -q "FAIL  a mip pass drew into a target 1 texel" build/test/test_wgpu_mip_small_control.log; then echo "ok    test_wgpu_mip_small_control"
  else echo "FAIL  test_wgpu_mip_small_control (the control passed)"; fail=1; fi
  # a per-draw uniform block that holds what was last streamed keeps its offset (its bind group set skipped): the
  # picture with every block streamed (T3_TEST_WGPU_BLOCKS=1) byte for byte in fewer pass sets; the control (=2, kept
  # unread) must fail on the picture
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_block_keep.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_block_keep
  set +e; T3_TEST_WGPU_BLOCKS=1 ./build/test/test_wgpu_block_keep --write build/test/block-keep-streamed.bin > build/test/test_wgpu_block_keep.log 2>&1; st=$?
  if [ $st = 0 ]; then ./build/test/test_wgpu_block_keep --compare build/test/block-keep-streamed.bin >> build/test/test_wgpu_block_keep.log 2>&1; st=$?; fi; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_block_keep"; elif [ $st = 77 ]; then echo "skip  test_wgpu_block_keep (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_block_keep"; grep -v '^Warning' build/test/test_wgpu_block_keep.log; fail=1; fi
  set +e; T3_TEST_WGPU_BLOCKS=2 ./build/test/test_wgpu_block_keep --compare build/test/block-keep-streamed.bin > build/test/test_wgpu_block_keep_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_block_keep_control (no WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  the picture differs" build/test/test_wgpu_block_keep_control.log; then echo "ok    test_wgpu_block_keep_control"
  else echo "FAIL  test_wgpu_block_keep_control (the control passed)"; fail=1; fi
  # instance records shared by a model's parts and written again by their changed rows: every frame byte for byte against
  # the whole-record references; the control leaves the changed rows unwritten and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_irec_rows.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_irec_rows
  set +e; T3_TEST_IREC_ROWS=0 T3_TEST_IREC_GEOMETRY=1 ./build/test/test_wgpu_irec_rows --write build/test/irec-rows-ref.bin > build/test/test_wgpu_irec_rows.log 2>&1; st=$?
  if [ $st = 0 ]; then ./build/test/test_wgpu_irec_rows --compare build/test/irec-rows-ref.bin >> build/test/test_wgpu_irec_rows.log 2>&1; st=$?; fi; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_irec_rows"; elif [ $st = 77 ]; then echo "skip  test_wgpu_irec_rows (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_irec_rows"; grep -v '^Warning' build/test/test_wgpu_irec_rows.log; fail=1; fi
  set +e; T3_TEST_IREC_ROWS=2 ./build/test/test_wgpu_irec_rows --compare build/test/irec-rows-ref.bin > build/test/test_wgpu_irec_rows_control.log 2>&1; st=$?
  T3_TEST_IREC_ROWS=3 ./build/test/test_wgpu_irec_rows --compare build/test/irec-rows-ref.bin > build/test/test_wgpu_irec_rows_control3.log 2>&1; st3=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_wgpu_irec_rows_control (no WebGPU adapter)"
  elif [ $st != 0 ] && [ $st3 != 0 ] && grep -q "FAIL  frame" build/test/test_wgpu_irec_rows_control.log && grep -q "FAIL  frame 14" build/test/test_wgpu_irec_rows_control3.log; then echo "ok    test_wgpu_irec_rows_control"
  else echo "FAIL  test_wgpu_irec_rows_control (the control passed)"; fail=1; fi
  # texture sampling (mipmaps, anisotropy, sampler fields changed after the upload): GLES and WebGPU draw the same
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_texture_parity.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_texture_parity
  set +e; EGL_PLATFORM=surfaceless ./build/test/test_texture_parity > build/test/test_texture_parity.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_texture_parity"; elif [ $st = 77 ]; then echo "skip  test_texture_parity (no GLES context or WebGPU adapter)"
  else echo "FAIL  test_texture_parity"; grep -v '^Warning' build/test/test_texture_parity.log; fail=1; fi
  # texture.onUpdate + renderer.initTexture: pixels dropped after the upload draw the kept texture's picture, follow
  # sampler and colour space changes (GLES, WebGPU core and compat); the control frees them before the upload and must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_texture_on_update.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_texture_on_update
  set +e; EGL_PLATFORM=surfaceless ./build/test/test_texture_on_update > build/test/test_texture_on_update.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_texture_on_update"; elif [ $st = 77 ]; then echo "skip  test_texture_on_update (no GLES context or WebGPU adapter)"
  else echo "FAIL  test_texture_on_update"; grep -v '^Warning' build/test/test_texture_on_update.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_texture_on_update > build/test/test_texture_on_update_control.log 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_texture_on_update_control (no GLES context or WebGPU adapter)"
  elif [ $st != 0 ] && grep -q "FAIL  GLES: the dropped texture draws the kept texture's picture" build/test/test_texture_on_update_control.log \
    && grep -q "FAIL  WebGPU: the dropped texture draws the kept texture's picture" build/test/test_texture_on_update_control.log; then echo "ok    test_texture_on_update_control"
  else echo "FAIL  test_texture_on_update_control (the control passed)"; fail=1; fi
  # Shared device setup and readback on both backends.
  for t in test_blend_modes test_shadow_cutout test_clearcoat_uv test_density_views test_lod_views; do
    exe=build/test/${t}_wgpu
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/"$t".c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o "$exe"
    set +e; "$exe" > "$exe.log" 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    ${t}_wgpu"; elif [ $st = 77 ]; then echo "skip  ${t}_wgpu (no WebGPU adapter)"
    else echo "FAIL  ${t}_wgpu"; grep -v "^Warning" "$exe.log"; fail=1; fi
  done
  # t3_renderer_render_transparent on WebGPU (the GLES run is in the loop above); the control must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_render_transparent.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_render_transparent_wgpu
  set +e; ./build/test/test_render_transparent_wgpu > build/test/test_render_transparent_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_render_transparent_wgpu"; elif [ $st = 77 ]; then echo "skip  test_render_transparent_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_render_transparent_wgpu"; grep -v "^Warning" build/test/test_render_transparent_wgpu.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_render_transparent_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 1 ]; then echo "ok    test_render_transparent_wgpu_control"; elif [ $st = 77 ]; then echo "skip  test_render_transparent_wgpu_control (no WebGPU adapter)"
  else echo "FAIL  test_render_transparent_wgpu_control (the control passed)"; fail=1; fi
  # TSL cameraPosition on WebGPU (the GLES run is above); the control must fail
  if [ -f build/test/campostab/campostab_wgpu.c ]; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_camera_position.c build/test/campostab/campostab_wgpu.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_camera_position_wgpu
    set +e; ./build/test/test_camera_position_wgpu > build/test/test_camera_position_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_camera_position_wgpu"; elif [ $st = 77 ]; then echo "skip  test_camera_position_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_camera_position_wgpu"; grep -v "^Warning" build/test/test_camera_position_wgpu.log; fail=1; fi
    set +e; T3_TEST_CONTROL=1 ./build/test/test_camera_position_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 1 ]; then echo "ok    test_camera_position_wgpu_control"; elif [ $st = 77 ]; then echo "skip  test_camera_position_wgpu_control (no WebGPU adapter)"
    else echo "FAIL  test_camera_position_wgpu_control (the control passed)"; fail=1; fi
  fi
  # geometry attributes read by name, per vertex and per instance, on WebGPU (the GLES run is above); the control must fail
  if [ -f build/test/namedtab/namedtab_wgpu.c ]; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_named_attributes.c build/test/namedtab/namedtab_wgpu.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_named_attributes_wgpu
    set +e; ./build/test/test_named_attributes_wgpu > build/test/test_named_attributes_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_named_attributes_wgpu"; elif [ $st = 77 ]; then echo "skip  test_named_attributes_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_named_attributes_wgpu"; grep -v "^Warning" build/test/test_named_attributes_wgpu.log; fail=1; fi
    # (the same with every attribute in its own buffer: named per-vertex attributes are interleaved with the geometry's by default)
    set +e; T3_TEST_WGPU_SEPARATE=1 ./build/test/test_named_attributes_wgpu > build/test/test_named_attributes_wgpu_separate.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_named_attributes_wgpu_separate"; elif [ $st = 77 ]; then echo "skip  test_named_attributes_wgpu_separate (no WebGPU adapter)"
    else echo "FAIL  test_named_attributes_wgpu_separate"; grep -v "^Warning" build/test/test_named_attributes_wgpu_separate.log; fail=1; fi
    set +e; T3_TEST_CONTROL=1 ./build/test/test_named_attributes_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 1 ]; then echo "ok    test_named_attributes_wgpu_control"; elif [ $st = 77 ]; then echo "skip  test_named_attributes_wgpu_control (no WebGPU adapter)"
    else echo "FAIL  test_named_attributes_wgpu_control (the control passed)"; fail=1; fi
  fi
  # MRT on a core WebGPU device (t3_external_target's mrt attachments; the GLES run is above); the control must fail
  if [ -f build/test/mrttab/mrttab_wgpu.c ]; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_mrt.c build/test/mrttab/mrttab_wgpu.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_mrt_wgpu
    set +e; ./build/test/test_mrt_wgpu > build/test/test_mrt_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_mrt_wgpu"; elif [ $st = 77 ]; then echo "skip  test_mrt_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_mrt_wgpu"; grep -v "^Warning" build/test/test_mrt_wgpu.log; fail=1; fi
    set +e; T3_TEST_CONTROL=1 ./build/test/test_mrt_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 1 ]; then echo "ok    test_mrt_wgpu_control"; elif [ $st = 77 ]; then echo "skip  test_mrt_wgpu_control (no WebGPU adapter)"
    else echo "FAIL  test_mrt_wgpu_control (the control passed)"; fail=1; fi
  fi
  # colour draws over the prepass tested depth EQUAL (table peqtab, above); controls must fail
  if [ -f build/test/peqtab/peqtab_wgpu.c ]; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_prepass_equal.c build/test/peqtab/peqtab_wgpu.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_prepass_equal_wgpu
    set +e; ./build/test/test_prepass_equal_wgpu > build/test/test_prepass_equal_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_prepass_equal_wgpu"; elif [ $st = 77 ]; then echo "skip  test_prepass_equal_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_prepass_equal_wgpu"; grep -v "^Warning" build/test/test_prepass_equal_wgpu.log; fail=1; fi
    for c in 2 3 0; do
      set +e; T3_TEST_PREPASS_EQUAL=$c ./build/test/test_prepass_equal_wgpu > /dev/null 2>&1; st=$?; set -e
      if [ $st = 77 ]; then echo "skip  test_prepass_equal_wgpu_control_$c (no WebGPU adapter)"
      elif [ $st = 1 ]; then echo "ok    test_prepass_equal_wgpu_control_$c"; else echo "FAIL  test_prepass_equal_wgpu_control_$c (the control passed)"; fail=1; fi
    done
  fi
  # material.alpha_to_coverage on WebGPU (the pipeline's alphaToCoverageEnabled); the control must fail
  if [ -f build/test/a2ctab/a2ctab_wgpu.c ]; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_alpha_coverage.c build/test/a2ctab/a2ctab_wgpu.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_alpha_coverage_wgpu
    set +e; ./build/test/test_alpha_coverage_wgpu > build/test/test_alpha_coverage_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_alpha_coverage_wgpu"; elif [ $st = 77 ]; then echo "skip  test_alpha_coverage_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_alpha_coverage_wgpu"; grep -v "^Warning" build/test/test_alpha_coverage_wgpu.log; fail=1; fi
    set +e; T3_TEST_CONTROL=1 ./build/test/test_alpha_coverage_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 1 ]; then echo "ok    test_alpha_coverage_wgpu_control"; elif [ $st = 77 ]; then echo "skip  test_alpha_coverage_wgpu_control (no WebGPU adapter)"
    else echo "FAIL  test_alpha_coverage_wgpu_control (the control passed)"; fail=1; fi
    for bits in 16 32; do
      for level in compat core; do
        name=test_alpha_coverage_wgpu_${bits}_$level
        set +e
        ( if [ "$level" = core ]; then export T3_TEST_CORE=1; fi
          T3_TEST_FLOAT=$bits ./build/test/test_alpha_coverage_wgpu ) > "build/test/$name.log" 2>&1
        st=$?; set -e
        if [ $st = 0 ]; then echo "ok    $name"; elif [ $st = 77 ]; then echo "skip  $name (no $level adapter)"
        else echo "FAIL  $name"; grep -v "^Warning" "build/test/$name.log"; fail=1; fi
      done
    done
  fi
  # an extension program filled at run time, on WebGPU (the GLES run is in the loop above)
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_extension.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_extension_wgpu
  set +e; ./build/test/test_extension_wgpu > build/test/test_extension_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_extension_wgpu"; elif [ $st = 77 ]; then echo "skip  test_extension_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_extension_wgpu"; grep -v '^Warning' build/test/test_extension_wgpu.log; fail=1; fi
  set +e; T3_TEST_BC_WRONG=1 ./build/test/test_extension_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 77 ]; then echo "skip  test_extension_wgpu_bc_control (no WebGPU adapter)"
  elif [ $st != 0 ]; then echo "ok    test_extension_wgpu_bc_control"; else echo "FAIL  test_extension_wgpu_bc_control (the control passed)"; fail=1; fi
  if [ -f build/test/exttab/exttab_wgpu.c ]; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_extension_batch.c \
      build/test/exttab/exttab_gl.c build/test/exttab/exttab_wgpu.c build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn \
      -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_extension_batch_wgpu
    set +e; ./build/test/test_extension_batch_wgpu > build/test/test_extension_batch_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_extension_batch_wgpu"; elif [ $st = 77 ]; then echo "skip  test_extension_batch_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_extension_batch_wgpu"; grep -v '^Warning' build/test/test_extension_batch_wgpu.log; fail=1; fi
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_extension_slots.c \
      build/test/exttab/exttab_gl.c build/test/exttab/exttab_wgpu.c build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn \
      -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_extension_slots_wgpu
    set +e; ./build/test/test_extension_slots_wgpu > build/test/test_extension_slots_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_extension_slots_wgpu"; elif [ $st = 77 ]; then echo "skip  test_extension_slots_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_extension_slots_wgpu"; grep -v '^Warning' build/test/test_extension_slots_wgpu.log; fail=1; fi
    set +e; T3_TEST_CONTROL=1 ./build/test/test_extension_slots_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 77 ]; then echo "skip  test_extension_slots_wgpu_control (no WebGPU adapter)"
    elif [ $st != 0 ]; then echo "ok    test_extension_slots_wgpu_control"; else echo "FAIL  test_extension_slots_wgpu_control (the control passed)"; fail=1; fi
    if [ -f build/test/exttabr/exttabr_wgpu.c ]; then
      "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_extension_render.c \
        build/test/exttabr/exttabr_gl.c build/test/exttabr/exttabr_wgpu.c build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn \
        -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_extension_render_wgpu
      set +e; ./build/test/test_extension_render_wgpu > build/test/test_extension_render_wgpu.log 2>&1; st=$?; set -e
      if [ $st = 0 ]; then echo "ok    test_extension_render_wgpu"; elif [ $st = 77 ]; then echo "skip  test_extension_render_wgpu (no WebGPU adapter)"
      else echo "FAIL  test_extension_render_wgpu"; grep -v '^Warning' build/test/test_extension_render_wgpu.log; fail=1; fi
      set +e; T3_TEST_EXT_RENDER_ONCE=1 ./build/test/test_extension_render_wgpu > /dev/null 2>&1; st=$?; set -e
      if [ $st = 77 ]; then echo "skip  test_extension_render_wgpu_control (no WebGPU adapter)"
      elif [ $st != 0 ]; then echo "ok    test_extension_render_wgpu_control"; else echo "FAIL  test_extension_render_wgpu_control (the control passed)"; fail=1; fi
    fi
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_material_hook.c \
      build/test/exttab/exttab_gl.c build/test/exttab/exttab_wgpu.c build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn \
      -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_material_hook_wgpu
    set +e; ./build/test/test_material_hook_wgpu > build/test/test_material_hook_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_material_hook_wgpu"; elif [ $st = 77 ]; then echo "skip  test_material_hook_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_material_hook_wgpu"; grep -v '^Warning' build/test/test_material_hook_wgpu.log; fail=1; fi
    set +e; T3_TEST_MATERIAL_HOOK_ONCE=1 ./build/test/test_material_hook_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 77 ]; then echo "skip  test_material_hook_wgpu_control (no WebGPU adapter)"
    elif [ $st != 0 ]; then echo "ok    test_material_hook_wgpu_control"; else echo "FAIL  test_material_hook_wgpu_control (the control passed)"; fail=1; fi
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_prepass_depth.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_prepass_depth_wgpu
    set +e; ./build/test/test_prepass_depth_wgpu > build/test/test_prepass_depth_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_prepass_depth_wgpu"; elif [ $st = 77 ]; then echo "skip  test_prepass_depth_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_prepass_depth_wgpu"; grep -v "^Warning" build/test/test_prepass_depth_wgpu.log; fail=1; fi
    set +e; T3_TEST_PREPASS_PLAIN_CASTER=1 ./build/test/test_prepass_depth_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 77 ]; then echo "skip  test_prepass_depth_wgpu_control (no WebGPU adapter)"
    elif [ $st != 0 ]; then echo "ok    test_prepass_depth_wgpu_control"; else echo "FAIL  test_prepass_depth_wgpu_control (the control passed)"; fail=1; fi
    for c in LOADED_ALL DEPTH_WRITE; do
      set +e; env T3_TEST_PREPASS_$c=1 ./build/test/test_prepass_depth_wgpu > /dev/null 2>&1; st=$?; set -e
      if [ $st = 77 ]; then echo "skip  test_prepass_depth_wgpu_$c (no WebGPU adapter)"
      elif [ $st != 0 ]; then echo "ok    test_prepass_depth_wgpu_$c (control)"; else echo "FAIL  test_prepass_depth_wgpu_$c (the control passed)"; fail=1; fi
    done
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_cast_batch.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_cast_batch_wgpu
    set +e; ./build/test/test_cast_batch_wgpu > build/test/test_cast_batch_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_cast_batch_wgpu"; elif [ $st = 77 ]; then echo "skip  test_cast_batch_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_cast_batch_wgpu"; grep -v "^Warning" build/test/test_cast_batch_wgpu.log; fail=1; fi
    set +e; T3_TEST_CONTROL=1 ./build/test/test_cast_batch_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 77 ]; then echo "skip  test_cast_batch_wgpu_control (no WebGPU adapter)"
    elif [ $st != 0 ]; then echo "ok    test_cast_batch_wgpu_control"; else echo "FAIL  test_cast_batch_wgpu_control (the control passed)"; fail=1; fi
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_shadow_geometry.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_shadow_geometry_wgpu
    set +e; ./build/test/test_shadow_geometry_wgpu > build/test/test_shadow_geometry_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_shadow_geometry_wgpu"; elif [ $st = 77 ]; then echo "skip  test_shadow_geometry_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_shadow_geometry_wgpu"; grep -v "^Warning" build/test/test_shadow_geometry_wgpu.log; fail=1; fi
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_instance_geometry.c \
      build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_instance_geometry_wgpu
    set +e; ./build/test/test_instance_geometry_wgpu > build/test/test_instance_geometry_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_instance_geometry_wgpu"; elif [ $st = 77 ]; then echo "skip  test_instance_geometry_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_instance_geometry_wgpu"; grep -v "^Warning" build/test/test_instance_geometry_wgpu.log; fail=1; fi
    for c in T3_TEST_IREC_ADDRESS T3_TEST_FREED_BOUNDS; do
      set +e; env $c=1 ./build/test/test_instance_geometry_wgpu > /dev/null 2>&1; st=$?; set -e
      if [ $st = 77 ]; then echo "skip  test_instance_geometry_wgpu_$c (no WebGPU adapter)"
      elif [ $st != 0 ]; then echo "ok    test_instance_geometry_wgpu_$c (control)"; else echo "FAIL  test_instance_geometry_wgpu_$c (the control passed)"; fail=1; fi
    done
    set +e; T3_TEST_SHADOW_GEOMETRY_OFF=1 ./build/test/test_shadow_geometry_wgpu > /dev/null 2>&1; st=$?; set -e
    if [ $st = 77 ]; then echo "skip  test_shadow_geometry_wgpu_control (no WebGPU adapter)"
    elif [ $st != 0 ]; then echo "ok    test_shadow_geometry_wgpu_control"; else echo "FAIL  test_shadow_geometry_wgpu_control (the control passed)"; fail=1; fi
    if [ -f build/test/arrtab/arrtab_wgpu.c ]; then
      "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_uniform_array.c \
        build/test/arrtab/arrtab_gl.c build/test/arrtab/arrtab_wgpu.c build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn \
        -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_uniform_array_wgpu
      set +e; ./build/test/test_uniform_array_wgpu > build/test/test_uniform_array_wgpu.log 2>&1; st=$?; set -e
      if [ $st = 0 ]; then echo "ok    test_uniform_array_wgpu"; elif [ $st = 77 ]; then echo "skip  test_uniform_array_wgpu (no WebGPU adapter)"
      else echo "FAIL  test_uniform_array_wgpu"; grep -v '^Warning' build/test/test_uniform_array_wgpu.log; fail=1; fi
      set +e; T3_TEST_CONTROL=1 ./build/test/test_uniform_array_wgpu > /dev/null 2>&1; st=$?; set -e
      if [ $st = 77 ]; then echo "skip  test_uniform_array_wgpu_control (no WebGPU adapter)"
      elif [ $st != 0 ]; then echo "ok    test_uniform_array_wgpu_control"; else echo "FAIL  test_uniform_array_wgpu_control (the control passed)"; fail=1; fi
    fi
  fi
  # render objects: twenty frames of changes a game makes between renders draw what every draw chosen and planned in
  # full draws (T3_TEST_RO_OFF=1), also with every reuse checked (T3_TEST_RO_VERIFY=1); the control leaves the material
  # out of the signature (T3_TEST_RO_VERIFY=2) and must fail. Its programs: a table of its own (test/render-objects-states.txt)
  mkdir -p build/test/rotab
  if node tools/gen-project-table.mjs --name rotab --out build/test/rotab --states test/render-objects-states.txt \
       --cache build/test/rotab/cache --extend tools/extensions/tint.mjs >/dev/null 2>&1; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_render_objects.c \
      build/test/rotab/rotab_gl.c build/test/rotab/rotab_wgpu.c build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn \
      -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_render_objects
    set +e; T3_TEST_RO_OFF=1 T3_TEST_WGPU_MEMO_OFF=1 ./build/test/test_wgpu_render_objects --write build/test/ro-full.bin > build/test/test_wgpu_render_objects.log 2>&1; st=$?
    if [ $st = 0 ]; then ./build/test/test_wgpu_render_objects --compare build/test/ro-full.bin >> build/test/test_wgpu_render_objects.log 2>&1; st=$?; fi
    if [ $st = 0 ]; then T3_TEST_RO_VERIFY=1 ./build/test/test_wgpu_render_objects --compare build/test/ro-full.bin >> build/test/test_wgpu_render_objects.log 2>&1; st=$?; fi; set -e
    if [ $st = 0 ]; then echo "ok    test_wgpu_render_objects"; elif [ $st = 77 ]; then echo "skip  test_wgpu_render_objects (no WebGPU adapter)"
    else echo "FAIL  test_wgpu_render_objects"; grep -v '^Warning' build/test/test_wgpu_render_objects.log; fail=1; fi
    set +e; T3_TEST_RO_VERIFY=2 ./build/test/test_wgpu_render_objects --compare build/test/ro-full.bin > build/test/test_wgpu_render_objects_control.log 2>&1; st=$?; set -e
    if [ $st = 77 ]; then echo "skip  test_wgpu_render_objects_control (no WebGPU adapter)"
    elif [ $st != 0 ] && grep -q "the picture differs from the one drawn in full" build/test/test_wgpu_render_objects_control.log; then echo "ok    test_wgpu_render_objects_control"
    else echo "FAIL  test_wgpu_render_objects_control (the control passed)"; fail=1; fi
  else
    echo "FAIL  test_wgpu_render_objects (gen-project-table)"; fail=1
  fi
  # a WebGPU renderer makes no GL call when destroyed (a dual cart traps on one); the control, a GLES renderer, must fail
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_wgpu_destroy.c \
    build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_wgpu_destroy
  set +e; ./build/test/test_wgpu_destroy > build/test/test_wgpu_destroy.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_wgpu_destroy"; elif [ $st = 77 ]; then echo "skip  test_wgpu_destroy (no WebGPU adapter)"
  else echo "FAIL  test_wgpu_destroy"; grep -v '^Warning' build/test/test_wgpu_destroy.log; fail=1; fi
  run test_wgpu_destroy_control sh -c "! T3_TEST_CONTROL=1 EGL_PLATFORM=surfaceless ./build/test/test_wgpu_destroy >/dev/null 2>&1"
  # every optional vertex attribute on WebGPU (a compatibility-mode device: 8 vertex buffers), against the GLES frame
  if [ -f build/test/vbtab/vbtab_wgpu.c ]; then
    "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_vertex_buffers.c \
      build/test/vbtab/vbtab_gl.c build/test/vbtab/vbtab_wgpu.c build/native-wgpu/libthree.a -L "$ND/lib" -lwebgpu_dawn \
      -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_vertex_buffers_wgpu
    set +e; ./build/test/test_vertex_buffers_wgpu build/test/vertex-buffers-wgpu.rgba build/test/vertex-buffers-gles.rgba > build/test/test_vertex_buffers_wgpu.log 2>&1; st=$?; set -e
    if [ $st = 0 ]; then echo "ok    test_vertex_buffers_wgpu"; elif [ $st = 77 ]; then echo "skip  test_vertex_buffers_wgpu (no WebGPU adapter)"
    else echo "FAIL  test_vertex_buffers_wgpu"; grep -v '^Warning' build/test/test_vertex_buffers_wgpu.log; fail=1; fi
  fi
  # t3_renderer_set_cover on WebGPU (the GLES run is above); the control must fail
  [ -f build/native-wgpu_core/libthree.a ] || WGPU=1 T3_TABLE=core ./build.sh >/dev/null 2>&1 || true
  "$CC" -std=c99 -O2 -w -c -DT3_WGPU -I include -I src -I "$ND/include" -Dt3_gen_base_wgpu=t3_full_wgpu src/gen/programs_wgpu.c -o build/test/full_wgpu.o
  "$CC" -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I "$ND/include" test/test_cover.c build/test/full_wgpu.o \
    build/native-wgpu_core/libthree.a -L "$ND/lib" -lwebgpu_dawn -Wl,-rpath,"$ND/lib" -lEGL -lGLESv2 -lz -lm -o build/test/test_cover_wgpu
  set +e; ./build/test/test_cover_wgpu > build/test/test_cover_wgpu.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_cover_wgpu"; elif [ $st = 77 ]; then echo "skip  test_cover_wgpu (no WebGPU adapter)"
  else echo "FAIL  test_cover_wgpu"; grep -v '^Warning' build/test/test_cover_wgpu.log; fail=1; fi
  set +e; T3_TEST_CONTROL=1 ./build/test/test_cover_wgpu > /dev/null 2>&1; st=$?; set -e
  if [ $st = 1 ]; then echo "ok    test_cover_wgpu_control"; elif [ $st = 77 ]; then echo "skip  test_cover_wgpu_control (no WebGPU adapter)"
  else echo "FAIL  test_cover_wgpu_control (cover off drew everything)"; fail=1; fi
  # ... and on a compatibility-mode device (as wasmcart gives carts): a texture binds only with the view dimension it was made with
  set +e; ./build/test/test_extension_wgpu compat > build/test/test_extension_wgpu_compat.log 2>&1; st=$?; set -e
  if [ $st = 0 ]; then echo "ok    test_extension_wgpu_compat"; elif [ $st = 77 ]; then echo "skip  test_extension_wgpu_compat (no WebGPU adapter)"
  else echo "FAIL  test_extension_wgpu_compat"; grep -v '^Warning' build/test/test_extension_wgpu_compat.log; fail=1; fi
else
  echo "skip  test_wgpu_external, test_extension_wgpu (no WGPU=1 build or no native-dawn)"
  # (CI sets T3_REQUIRE_WGPU=1: the WebGPU tests must run there, not be skipped unseen)
  if [ -n "${T3_REQUIRE_WGPU:-}" ]; then echo "FAIL  the WebGPU tests did not run (T3_REQUIRE_WGPU)"; fail=1; fi
fi
exit $fail
