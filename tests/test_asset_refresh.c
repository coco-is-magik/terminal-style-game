#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdint.h>
#include <cmocka.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define test_mkdir(path) _mkdir(path)
#else
#define test_mkdir(path) mkdir(path, 0700)
#endif
#include <unistd.h>

#include "../src/asset_refresh.h"
#include "../src/asset_loader.h"
#include "../src/config.h"

static char root[] = "build/tsg_asset_refresh_XXXXXX";
static char palettes[1024];
static char materials[1024];
static char decals[1024];
static char objects[1024];
static char sprites[1024];

static void make_path(char *out, size_t capacity, const char *directory,
                      const char *name) {
    assert_true(snprintf(out, capacity, "%s/%s", directory, name) > 0);
}

static void write_file(const char *path, const char *content) {
    FILE *file = fopen(path, "w");
    assert_non_null(file);
    assert_true(fputs(content, file) >= 0);
    assert_int_equal(fclose(file), 0);
}

static int setup(void **state) {
    char path[1024];
    (void)state;
    memcpy(root, "build/tsg_asset_refresh_XXXXXX",
           sizeof("build/tsg_asset_refresh_XXXXXX"));
    if (!mkdtemp(root)) return -1;
    make_path(palettes, sizeof(palettes), root, "palettes");
    make_path(materials, sizeof(materials), root, "materials");
    make_path(decals, sizeof(decals), root, "decals");
    make_path(objects, sizeof(objects), root, "objects");
    make_path(sprites, sizeof(sprites), root, "sprites");
    if (test_mkdir(palettes) != 0 || test_mkdir(materials) != 0 ||
        test_mkdir(decals) != 0 || test_mkdir(objects) != 0 ||
        test_mkdir(sprites) != 0) return -1;
    make_path(path, sizeof(path), palettes, "1.txt");
    write_file(path, "near=10,20,30,255\nmid=10,20,30,255\nfar=10,20,30,255\n");
    make_path(path, sizeof(path), materials, "1.txt");
    write_file(path, "palette=1\nglyphs=####\n");
    asset_refresh_set_registry_init_failure_for_test(false);
    return 0;
}

static int teardown(void **state) {
    char path[1024];
    const char *material_files[] = {"1.txt", "brick.txt", "50000.txt"};
    const char *decal_files[] = {"1.txt", "2.txt"};
    const char *object_files[] = {"1.txt", "2.txt"};
    const char *sprite_files[] = {"5.txt"};
    const char *animation_dirs[] = {"6", "7", "8", "9"};
    (void)state;
    asset_refresh_set_registry_init_failure_for_test(false);
    for (size_t i = 0U; i < sizeof(material_files) / sizeof(material_files[0]); i++) {
        make_path(path, sizeof(path), materials, material_files[i]);
        (void)unlink(path);
    }
    for (size_t i = 0U; i < sizeof(decal_files) / sizeof(decal_files[0]); i++) {
        make_path(path, sizeof(path), decals, decal_files[i]);
        (void)unlink(path);
    }
    for (size_t i = 0U; i < sizeof(object_files) / sizeof(object_files[0]); i++) {
        make_path(path, sizeof(path), objects, object_files[i]);
        (void)unlink(path);
    }
    for (size_t i = 0U; i < sizeof(sprite_files) / sizeof(sprite_files[0]); i++) {
        make_path(path, sizeof(path), sprites, sprite_files[i]);
        (void)unlink(path);
    }
    for (size_t i = 0U; i < sizeof(animation_dirs) / sizeof(animation_dirs[0]); i++) {
        char directory[1024];
        const char *files[] = {"animation.txt", "first.txt", "second.txt"};
        make_path(directory, sizeof(directory), sprites, animation_dirs[i]);
        for (size_t j = 0U; j < sizeof(files) / sizeof(files[0]); j++) {
            make_path(path, sizeof(path), directory, files[j]);
            (void)unlink(path);
        }
        (void)rmdir(directory);
    }
    {
        const char *palette_files[] = {"1.txt", "2.txt"};
        for (size_t i = 0U; i < sizeof(palette_files) / sizeof(palette_files[0]); i++) {
            make_path(path, sizeof(path), palettes, palette_files[i]);
            (void)unlink(path);
        }
    }
    (void)rmdir(palettes);
    (void)rmdir(materials);
    (void)rmdir(decals);
    (void)rmdir(objects);
    (void)rmdir(sprites);
    (void)rmdir(root);
    return 0;
}

static void load_initial_registry(AssetRegistry *registry) {
    assert_true(asset_registry_init(registry));
    assert_true(asset_loader_load_registry(registry, root));
    assert_true(material_id_is_loaded(registry, 1));
}

static void test_material_save_refresh_resolves_without_scene_history_change(
    void **state
) {
    AssetRegistry registry;
    SceneDocument scene;
    MaterialDocument material;
    SceneDiagnostic diagnostic;
    DocumentStateId current;
    DocumentStateId saved;
    uint32_t generation;
    const uint16_t glyphs[4] = {'A', 'B', 'C', 'D'};
    const uint16_t changed[4] = {'W', 'X', 'Y', 'Z'};
    (void)state;
    load_initial_registry(&registry);
    scene_document_init(&scene);
    assert_int_equal(scene_document_create_new(&scene), SCENE_LOAD_OK);
    scene.authored_cells[0].floor_material = 2U;
    assert_int_equal(scene_document_refresh_repair_diagnostics(
                         &scene, &registry, &diagnostic), SCENE_LOAD_OK);
    assert_true(scene_document_is_repair_required(&scene));
    current = scene.current_state;
    saved = scene.saved_state;
    generation = registry.generation;
    material_document_init(&material);
    assert_int_equal(material_document_create(
                         &material, &registry, "brick", 1U, glyphs),
                     MATERIAL_DOCUMENT_OK);
    assert_int_equal(asset_refresh_save_material_as(
                         &material, &registry, &scene, materials, root,
                         &diagnostic), ASSET_REFRESH_OK);
    assert_true(material_id_is_loaded(&registry, 2));
    assert_string_equal(material_name_by_id(&registry, 2), "brick");
    assert_int_equal(registry.generation, generation + 1U);
    assert_false(scene_document_is_repair_required(&scene));
    assert_int_equal(scene.current_state, current);
    assert_int_equal(scene.saved_state, saved);
    assert_false(material_document_is_dirty(&material));
    assert_int_equal(material_document_set_glyphs(&material, changed),
                     MATERIAL_DOCUMENT_OK);
    assert_int_equal(asset_refresh_save_material(
                         &material, &registry, &scene, root, &diagnostic),
                     ASSET_REFRESH_OK);
    assert_false(material_document_is_dirty(&material));
    assert_memory_equal(registry.materials[2].glyphs, changed, sizeof(registry.materials[2].glyphs));
    material_document_destroy(&material);
    scene_document_destroy(&scene);
    asset_registry_clear(&registry);
}

static void test_decal_save_refresh_resolves_without_scene_history_change(
    void **state
) {
    AssetRegistry registry;
    SceneDocument scene;
    DecalDocument decal;
    SceneDiagnostic diagnostic;
    SceneDecalInstance instance;
    DocumentStateId current;
    (void)state;
    load_initial_registry(&registry);
    scene_document_init(&scene);
    assert_int_equal(scene_document_create_new(&scene), SCENE_LOAD_OK);
    memset(&instance, 0, sizeof(instance));
    instance.id = 1U;
    instance.asset.kind = SCENE_ASSET_KIND_DECAL_PATTERN;
    instance.asset.id = 1U;
    scene.decals = malloc(sizeof(instance));
    assert_non_null(scene.decals);
    scene.decals[0] = instance;
    scene.decal_count = 1U;
    scene.decal_capacity = 1U;
    assert_int_equal(scene_document_refresh_repair_diagnostics(
                         &scene, &registry, &diagnostic), SCENE_LOAD_OK);
    assert_true(scene_document_is_repair_required(&scene));
    current = scene.current_state;
    decal_document_init(&decal);
    assert_int_equal(decal_document_create(&decal, &registry, 1U, 1U),
                     DECAL_DOCUMENT_OK);
    assert_int_equal(decal_document_paint_cell(
                         &decal, &registry, 0U, 0U,
                         (PatternCell){(uint8_t)'D', UINT16_C(1)}),
                     DECAL_DOCUMENT_OK);
    assert_int_equal(asset_refresh_save_decal_as(
                         &decal, &registry, &scene, decals, root, &diagnostic),
                     ASSET_REFRESH_OK);
    assert_non_null(asset_registry_get_decal_pattern(&registry, 1));
    assert_false(scene_document_is_repair_required(&scene));
    assert_int_equal(scene.current_state, current);
    assert_false(decal_document_is_dirty(&decal));
    assert_int_equal(decal_document_paint_cell(
                         &decal, &registry, 0U, 0U,
                         (PatternCell){(uint8_t)'E', UINT16_C(1)}),
                     DECAL_DOCUMENT_OK);
    assert_int_equal(asset_refresh_save_decal(
                         &decal, &registry, &scene, root, &diagnostic),
                     ASSET_REFRESH_OK);
    assert_int_equal(asset_registry_get_decal_pattern(
                         &registry, 1)->pattern[0].glyph, 'E');
    decal_document_destroy(&decal);
    scene_document_destroy(&scene);
    asset_registry_clear(&registry);
}

static void test_transitive_missing_material_dependency_is_reported(void **state) {
    AssetRegistry registry;
    SceneDocument scene;
    SceneDiagnostic diagnostic;
    SceneDecalInstance instance;
    const SceneDiagnostic *repairs;
    size_t count;
    char path[1024];
    (void)state;
    make_path(path, sizeof(path), decals, "1.txt");
    write_file(path, "pattern_cols=1\npattern_rows=1\ndefault_material=50000\n"
                     "pattern_0=X\nmaterial_0=50000\n");
    load_initial_registry(&registry);
    scene_document_init(&scene);
    assert_int_equal(scene_document_create_new(&scene), SCENE_LOAD_OK);
    memset(&instance, 0, sizeof(instance));
    instance.id = 44U;
    instance.asset.kind = SCENE_ASSET_KIND_DECAL_PATTERN;
    instance.asset.id = 1U;
    scene.decals = malloc(sizeof(instance));
    assert_non_null(scene.decals);
    scene.decals[0] = instance;
    scene.decal_count = 1U;
    scene.decal_capacity = 1U;
    assert_int_equal(scene_document_refresh_repair_diagnostics(
                         &scene, &registry, &diagnostic), SCENE_LOAD_OK);
    repairs = scene_document_get_repair_diagnostics(&scene, &count);
    assert_int_equal(count, 1U);
    assert_non_null(repairs);
    assert_string_equal(repairs[0].field, "pattern_material");
    assert_string_equal(repairs[0].detail,
                        "material asset 50000 is not loaded");
    assert_int_equal(repairs[0].instance_id, 44U);
    scene_document_destroy(&scene);
    asset_registry_clear(&registry);
}

static void test_refresh_rollback_and_scene_save_asset_history_boundary(void **state) {
    AssetRegistry registry;
    SceneDocument scene;
    MaterialDocument material;
    SceneDiagnostic diagnostic;
    Palette *palettes_before;
    uint32_t generation;
    char scene_path[1024];
    const uint16_t glyphs[4] = {'#', '#', '#', '#'};
    (void)state;
    load_initial_registry(&registry);
    scene_document_init(&scene);
    assert_int_equal(scene_document_create_new(&scene), SCENE_LOAD_OK);
    scene.authored_cells[0].floor_material = 2U;
    assert_int_equal(scene_document_refresh_repair_diagnostics(
                         &scene, &registry, &diagnostic), SCENE_LOAD_OK);
    palettes_before = registry.palettes;
    generation = registry.generation;
    asset_refresh_set_registry_init_failure_for_test(true);
    assert_int_equal(asset_refresh_after_commit(
                         &registry, &scene, root, &diagnostic),
                     ASSET_REFRESH_OUT_OF_MEMORY);
    assert_ptr_equal(registry.palettes, palettes_before);
    assert_int_equal(registry.generation, generation);
    assert_true(scene_document_is_repair_required(&scene));
    asset_refresh_set_registry_init_failure_for_test(false);
    assert_int_equal(asset_refresh_after_commit(
                         &registry, &scene, "/tmp/tsg_missing_asset_root",
                         &diagnostic), ASSET_REFRESH_INVALID_ARGUMENT);
    assert_ptr_equal(registry.palettes, palettes_before);
    assert_int_equal(registry.generation, generation);
    assert_true(scene_document_is_repair_required(&scene));

    material_document_init(&material);
    assert_int_equal(material_document_create(
                         &material, &registry, "brick", 1U, glyphs),
                     MATERIAL_DOCUMENT_OK);
    make_path(scene_path, sizeof(scene_path), root, "scene.tscene");
    assert_int_equal(scene_document_save_as_native(
                         &scene, scene_path, "scene", &diagnostic), SCENE_SAVE_REPAIR_BLOCKED);
    assert_true(material_document_is_dirty(&material));
    assert_null(material.path);
    material_document_destroy(&material);
    scene_document_destroy(&scene);
    asset_registry_clear(&registry);
    (void)unlink(scene_path);
}

static void test_object_asset_requires_complete_simple_definition(void **state) {
    AssetRegistry registry;
    char path[1024];
    (void)state;
    make_path(path, sizeof(path), objects, "1.txt");
    write_file(path, "name=crate\nsprite_id=1\nfront_direction=0\nattributes=simple\n");
    make_path(path, sizeof(path), objects, "2.txt");
    write_file(path, "name=bad\nsprite_id=1\nattributes=script\n");
    assert_true(asset_registry_init(&registry));
    assert_true(asset_loader_load_registry(&registry, root));
    assert_true(registry.objects[1].loaded);
    assert_string_equal(registry.objects[1].name, "crate");
    assert_int_equal(registry.objects[1].attributes, OBJECT_ATTRIBUTE_SIMPLE);
    assert_false(registry.objects[2].loaded);
    asset_registry_clear(&registry);
}

static void test_sprite_folders_load_static_and_animation_strictly(
    void **state
) {
    AssetRegistry registry;
    const SpriteAnimationAsset *animation;
    char path[1024];
    char directory[1024];
    const char *first = "cols=1\nrows=1\ndefault_material=1\npattern_0=A\nmaterial_0=1\n";
    const char *second = "cols=1\nrows=1\ndefault_material=1\npattern_0=B\nmaterial_0=1\n";
    (void)state;

    make_path(path, sizeof(path), sprites, "5.txt");
    write_file(path, first);
    make_path(directory, sizeof(directory), sprites, "6");
    assert_int_equal(test_mkdir(directory), 0);
    make_path(path, sizeof(path), directory, "animation.txt");
    write_file(path, "static\n");
    make_path(path, sizeof(path), directory, "first.txt"); write_file(path, first);

    make_path(directory, sizeof(directory), sprites, "7");
    assert_int_equal(test_mkdir(directory), 0);
    make_path(path, sizeof(path), directory, "animation.txt");
    write_file(path, "fps=8\nframe=second.txt\nframe=first.txt\n");
    make_path(path, sizeof(path), directory, "first.txt"); write_file(path, first);
    make_path(path, sizeof(path), directory, "second.txt"); write_file(path, second);

    make_path(directory, sizeof(directory), sprites, "8");
    assert_int_equal(test_mkdir(directory), 0);
    make_path(path, sizeof(path), directory, "animation.txt");
    write_file(path, "fps=8\nframe=first.txt\n");
    make_path(path, sizeof(path), directory, "first.txt"); write_file(path, first);

    make_path(directory, sizeof(directory), sprites, "9");
    assert_int_equal(test_mkdir(directory), 0);
    make_path(path, sizeof(path), directory, "animation.txt");
    write_file(path, "static\n");
    make_path(path, sizeof(path), directory, "first.txt"); write_file(path, first);
    make_path(path, sizeof(path), directory, "second.txt"); write_file(path, second);

    assert_true(asset_registry_init(&registry));
    assert_true(asset_loader_load_registry(&registry, root));
    assert_false(sprite_id_is_loaded(&registry, 5));
    assert_non_null(asset_registry_get_sprite(&registry, 6));
    assert_null(asset_registry_get_sprite_animation(&registry, 6));
    assert_int_equal(asset_registry_get_sprite(&registry, 6)->pattern[0].glyph, 'A');
    animation = asset_registry_get_sprite_animation(&registry, 7);
    assert_non_null(animation);
    assert_int_equal(animation->frame_count, 2U);
    assert_true(animation->loop);
    assert_true(animation->frames_per_second == 8.0);
    assert_int_equal(asset_registry_get_sprite_frame(&registry, 7, 0U)->pattern[0].glyph,
                     'B');
    assert_int_equal(asset_registry_get_sprite_frame(&registry, 7, 1U)->pattern[0].glyph,
                     'A');
    assert_false(sprite_id_is_loaded(&registry, 8));
    assert_false(sprite_id_is_loaded(&registry, 9));
    asset_registry_clear(&registry);
}

static void test_malformed_palette_color_skips_only_that_asset(void **state) {
    AssetRegistry registry;
    char path[1024];
    (void)state;

    make_path(path, sizeof(path), palettes, "2.txt");
    write_file(path,
        "near=256,20,30,255\nmid=10,20,30,255\nfar=10,20,30,255\n");
    assert_true(asset_registry_init(&registry));
    assert_true(asset_loader_load_registry(&registry, root));
    assert_int_equal(registry.palettes[1].near_color.r, 10U);
    assert_int_equal(registry.palettes[1].near_color.a, 255U);
    assert_int_equal(registry.palettes[2].near_color.a, 0U);
    asset_registry_clear(&registry);
}

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(
            test_material_save_refresh_resolves_without_scene_history_change,
            setup, teardown),
        cmocka_unit_test_setup_teardown(
            test_decal_save_refresh_resolves_without_scene_history_change,
            setup, teardown),
        cmocka_unit_test_setup_teardown(
            test_transitive_missing_material_dependency_is_reported,
            setup, teardown),
        cmocka_unit_test_setup_teardown(
            test_refresh_rollback_and_scene_save_asset_history_boundary,
            setup, teardown),
        cmocka_unit_test_setup_teardown(
            test_object_asset_requires_complete_simple_definition,
            setup, teardown),
        cmocka_unit_test_setup_teardown(
            test_sprite_folders_load_static_and_animation_strictly,
            setup, teardown),
        cmocka_unit_test_setup_teardown(
            test_malformed_palette_color_skips_only_that_asset,
            setup, teardown)
    };
    config_init_defaults();
    return cmocka_run_group_tests(tests, NULL, NULL);
}
