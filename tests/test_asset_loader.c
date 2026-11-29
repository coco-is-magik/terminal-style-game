#define _POSIX_C_SOURCE 200809L

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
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

#include <cmocka.h>

#include "../src/asset_loader.h"

static char root[] = "build/tsg_asset_loader_XXXXXX";

static void path_for(char *out, size_t capacity, const char *suffix) {
    int written = snprintf(out, capacity, "%s/%s", root, suffix);
    assert_true(written >= 0 && (size_t)written < capacity);
}

static void make_dir(const char *suffix) {
    char path[512];
    path_for(path, sizeof(path), suffix);
    assert_int_equal(test_mkdir(path), 0);
}

static void write_text(const char *suffix, const char *text) {
    char path[512];
    FILE *file;
    path_for(path, sizeof(path), suffix);
    file = fopen(path, "w");
    assert_non_null(file);
    assert_true(fputs(text, file) >= 0);
    assert_int_equal(fclose(file), 0);
}

static int setup(void **state) {
    (void)state;
    memcpy(root, "build/tsg_asset_loader_XXXXXX",
           sizeof("build/tsg_asset_loader_XXXXXX"));
    if (!mkdtemp(root)) return -1;
    make_dir("palettes");
    make_dir("materials");
    return 0;
}

static int teardown(void **state) {
    char path[512];
    const char *files[] = {
        "palettes/1.txt", "palettes/2.txt", "materials/5.txt",
        "materials/alpha.txt", "materials/beta.txt",
        "materials/abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijkl.txt"
    };
    (void)state;
    for (size_t i = 0U; i < sizeof(files) / sizeof(files[0]); i++) {
        path_for(path, sizeof(path), files[i]);
        (void)remove(path);
    }
    path_for(path, sizeof(path), "materials"); (void)rmdir(path);
    path_for(path, sizeof(path), "palettes"); (void)rmdir(path);
    return rmdir(root);
}

static void test_valid_and_deterministic_registry_load(void **state) {
    AssetRegistry assets;
    (void)state;
    write_text("palettes/1.txt",
               "near=10,20,30,255\nmid=4,5,6,255\nfar=1,2,3,255\n");
    write_text("materials/5.txt", "palette=1\nglyphs=5555\n");
    write_text("materials/beta.txt", "palette=1\nglyphs=BBBB\n");
    write_text("materials/alpha.txt", "palette=1\nglyphs=AAAA\n");
    assert_true(asset_registry_init(&assets));
    assert_true(asset_loader_load_registry(&assets, root));
    assert_int_equal(assets.generation, 1U);
    assert_string_equal(material_name_by_id(&assets, 1), "alpha");
    assert_string_equal(material_name_by_id(&assets, 2), "beta");
    assert_string_equal(material_name_by_id(&assets, 5), "5");
    assert_int_equal(assets.material_count, 3U);
    assert_int_equal(assets.palettes[1].near_color.r, 10U);
    asset_registry_clear(&assets);
}

static void test_malformed_assets_are_isolated(void **state) {
    AssetRegistry assets;
    (void)state;
    write_text("palettes/1.txt",
               "near=10,20,30,255\nmid=4,5,6,255\nfar=1,2,3,255\n");
    write_text("palettes/2.txt",
               "near=not-a-color\nmid=4,5,6,255\nfar=1,2,3,255\n");
    write_text("materials/5.txt", "palette=broken\nglyphs=XXXX\n");
    write_text("materials/alpha.txt", "palette=1\nglyphs=AAAA\n");
    assert_true(asset_registry_init(&assets));
    assert_true(asset_loader_load_registry(&assets, root));
    assert_int_equal(assets.generation, 1U);
    assert_true(material_id_is_loaded(&assets, 1));
    assert_false(material_id_is_loaded(&assets, 5));
    assert_int_equal(assets.palettes[1].near_color.r, 10U);
    assert_int_equal(assets.palettes[2].near_color.r, 0U);
    asset_registry_clear(&assets);
}

static void test_missing_paths_and_invalid_inputs_preserve_registry(void **state) {
    AssetRegistry assets;
    AssetRegistry uninitialized = {0};
    (void)state;
    assert_true(asset_registry_init(&assets));
    asset_registry_set_palette(&assets, 9, (SDL_Color){9, 8, 7, 255},
                               (SDL_Color){9, 8, 7, 255},
                               (SDL_Color){9, 8, 7, 255});
    assert_false(asset_loader_load_registry(&assets, "/tmp/tsg_missing_asset_root"));
    assert_int_equal(assets.generation, 0U);
    assert_int_equal(assets.palettes[9].near_color.r, 9U);
    assert_false(asset_loader_load_registry(NULL, root));
    assert_false(asset_loader_load_registry(&uninitialized, root));
    assert_false(asset_loader_load_registry(&assets, ""));
    asset_registry_clear(&assets);
}

static void test_missing_subdirectories_are_tolerated(void **state) {
    AssetRegistry assets;
    char path[512];
    (void)state;
    path_for(path, sizeof(path), "materials"); assert_int_equal(rmdir(path), 0);
    path_for(path, sizeof(path), "palettes"); assert_int_equal(rmdir(path), 0);
    assert_true(asset_registry_init(&assets));
    assert_true(asset_loader_load_registry(&assets, root));
    assert_int_equal(assets.generation, 1U);
    assert_int_equal(assets.material_count, 0U);
    asset_registry_clear(&assets);
    assert_int_equal(test_mkdir(path), 0);
    path_for(path, sizeof(path), "materials"); assert_int_equal(test_mkdir(path), 0);
}

static void test_overlong_material_name_is_ignored_without_partial_state(void **state) {
    AssetRegistry assets;
    (void)state;
    write_text("materials/abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijkl.txt",
               "palette=1\nglyphs=LONG\n");
    write_text("materials/alpha.txt", "palette=1\nglyphs=AAAA\n");
    assert_true(asset_registry_init(&assets));
    assert_true(asset_loader_load_registry(&assets, root));
    assert_int_equal(assets.material_count, 1U);
    assert_string_equal(material_name_by_id(&assets, 1), "alpha");
    assert_int_equal(assets.generation, 1U);
    asset_registry_clear(&assets);
}

/* V1-7 I1: a material's four bands are cell references now, and both the canonical and the legacy form load.
   The canonical value here is U+3042 (あ) — a codepoint no byte could ever have carried, which is the point of
   the change: before this, a material could only name Latin-1. */
static void test_material_bands_accept_both_forms_and_unicode(void **state) {
    AssetRegistry assets;
    (void)state;
    write_text("palettes/1.txt",
               "near=10,20,30,255\nmid=4,5,6,255\nfar=1,2,3,255\n");
    write_text("materials/alpha.txt", "palette=1\nglyphs=U+3042,U+0042,U+002E,U+0020\n");
    write_text("materials/beta.txt", "palette=1\nglyphs=#@:.\n");
    assert_true(asset_registry_init(&assets));
    assert_true(asset_loader_load_registry(&assets, root));

    /* alpha sorts first, so it takes slot 1; beta takes slot 2. */
    assert_int_equal(assets.materials[1].glyphs[0], 0x3042U);
    assert_int_equal(assets.materials[1].glyphs[1], 0x0042U);
    assert_int_equal(assets.materials[1].glyphs[3], 0x0020U);
    assert_int_equal(assets.materials[2].glyphs[0], 0x0023U);
    assert_int_equal(assets.materials[2].glyphs[3], 0x002EU);
    asset_registry_clear(&assets);
}

/* A malformed band list refuses that material rather than loading a half-interpreted one: mixed forms, a fifth
   band, and an unreadable reference are all defects in the file, not things to guess past. */
static void test_malformed_glyph_bands_refuse_the_material(void **state) {
    AssetRegistry assets;
    (void)state;
    write_text("palettes/1.txt",
               "near=10,20,30,255\nmid=4,5,6,255\nfar=1,2,3,255\n");
    write_text("materials/alpha.txt", "palette=1\nglyphs=U+0023,##\n");
    write_text("materials/5.txt", "palette=1\nglyphs=U+0023,U+0024,U+0025,U+0026,U+0027\n");
    write_text("materials/beta.txt", "palette=1\nglyphs=U+GGGG\n");
    assert_true(asset_registry_init(&assets));
    assert_true(asset_loader_load_registry(&assets, root));
    assert_false(material_id_is_loaded(&assets, 1));
    assert_false(material_id_is_loaded(&assets, 5));
    assert_false(material_id_is_loaded(&assets, 2));
    assert_int_equal(assets.material_count, 0U);
    asset_registry_clear(&assets);
}

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_valid_and_deterministic_registry_load,
                                        setup, teardown),
        cmocka_unit_test_setup_teardown(test_malformed_assets_are_isolated,
                                        setup, teardown),
        cmocka_unit_test_setup_teardown(
            test_missing_paths_and_invalid_inputs_preserve_registry, setup, teardown),
        cmocka_unit_test_setup_teardown(test_missing_subdirectories_are_tolerated,
                                        setup, teardown),
        cmocka_unit_test_setup_teardown(
            test_overlong_material_name_is_ignored_without_partial_state,
            setup, teardown),
        cmocka_unit_test_setup_teardown(test_material_bands_accept_both_forms_and_unicode,
                                        setup, teardown),
        cmocka_unit_test_setup_teardown(test_malformed_glyph_bands_refuse_the_material,
                                        setup, teardown)
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
