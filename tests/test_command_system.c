/**
 * test_command_system.c — CommandHistory undo/redo and state-ID invariants
 *
 * File I/O uses an isolated temp directory. Checked-in assets are never written.
 */

#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdint.h>
#include <cmocka.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/command_system.h"
#include "../src/scene_document_internal.h"
#include "../src/scene_document.h"
#include "../src/config.h"

/* Test hooks from command_system.c */
void command_history_set_allocator_for_test(
    void *(*alloc_fn)(size_t),
    void *(*realloc_fn)(void *, size_t),
    void (*free_fn)(void *)
);
void command_history_reset_allocator_for_test(void);

/* ===================================================================
 *  Temp helpers
 * =================================================================== */

static char g_tmpdir[] = "build/tsg_cmd_sys_XXXXXX";
static int g_tmpdir_ready = 0;

static int make_tmpdir(void) {
    memcpy(g_tmpdir, "build/tsg_cmd_sys_XXXXXX", sizeof("build/tsg_cmd_sys_XXXXXX"));
    if (!mkdtemp(g_tmpdir)) return -1;
    g_tmpdir_ready = 1;
    return 0;
}

static void path_in_tmpdir(char *out, size_t out_sz, const char *name) {
    snprintf(out, out_sz, "%s/%s", g_tmpdir, name);
}

static int write_text_file(const char *path, const char *text) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    size_t len = strlen(text);
    if (fwrite(text, 1, len, fp) != len) {
        fclose(fp);
        return -1;
    }
    return fclose(fp) == 0 ? 0 : -1;
}

static void rm_rf_tmpdir(void) {
    if (!g_tmpdir_ready) return;
    /* Only a few known files; remove by pattern via shell-free unlink of known names. */
    char path[512];
    const char *names[] = {
        "map.txt", "save_after_undo.txt", NULL
    };
    for (int i = 0; names[i]; i++) {
        path_in_tmpdir(path, sizeof(path), names[i]);
        remove(path);
    }
    rmdir(g_tmpdir);
    g_tmpdir_ready = 0;
}

static int group_setup(void **state) {
    (void)state;
    config_init_defaults();
    command_history_reset_allocator_for_test();
    if (make_tmpdir() != 0) return -1;
    return 0;
}

static int group_teardown(void **state) {
    (void)state;
    command_history_reset_allocator_for_test();
    rm_rf_tmpdir();
    return 0;
}

/* Load a simple 2x2 map: materials 1 2 / 3 0 */
static void load_fixture(SceneDocument *doc) {
    char path[512];
    path_in_tmpdir(path, sizeof(path), "map.txt");
    assert_int_equal(write_text_file(path, "12\n30\n"), 0);
    scene_document_init(doc);
    assert_int_equal(scene_document_load(doc, path), SCENE_LOAD_OK);
    assert_int_equal(doc->current_state, 1);
    assert_int_equal(doc->saved_state, 1);
}

static MaterialId read_mat(const SceneDocument *doc, int x, int y) {
    MaterialId m = -999;
    WallMaterialRef ref = {x, y};
    assert_true(scene_document_get_wall_material(doc, ref, &m));
    return m;
}

static MaterialId read_surface(
    const SceneDocument *doc, int x, int y, SceneSurfaceKind surface
) {
    MaterialId material = -999;
    assert_true(scene_document_get_surface_material(
        doc, x, y, surface, &material));
    return material;
}

static SceneCellOccupancy read_occupancy(
    const SceneDocument *doc, int x, int y
) {
    SceneCellOccupancy occupancy = SCENE_CELL_OCCUPANCY_WALL;
    assert_true(scene_document_get_cell_occupancy(doc, x, y, &occupancy));
    return occupancy;
}

static void mark_material_loaded(AssetRegistry *assets, int id) {
    asset_registry_set_material_ascii(assets, id, 1, "#");
    assert_true(snprintf(assets->material_names[id],
                         sizeof(assets->material_names[id]), "%d", id) > 0);
    assets->material_count++;
}

static void add_two_lights(SceneDocument *doc) {
    doc->lights = calloc(2U, sizeof(*doc->lights));
    assert_non_null(doc->lights);
    doc->light_count = 2U;
    doc->light_capacity = 2U;
    doc->lights[0] = (SceneLight){
        .id = 11U, .x = 0.5, .y = 0.5,
        .red = 10U, .green = 20U, .blue = 30U, .alpha = 255U,
        .intensity = 1.0, .radius = 2.0
    };
    doc->lights[1] = (SceneLight){
        .id = 12U, .x = 1.5, .y = 0.5,
        .red = 40U, .green = 50U, .blue = 60U, .alpha = 255U,
        .intensity = 2.0, .radius = 3.0
    };
}

static SceneLight read_light(const SceneDocument *doc, SceneInstanceId id) {
    const SceneLight *light = scene_document_find_light(doc, id);
    assert_non_null(light);
    return *light;
}

static SceneLight light_prototype(double x, double y) {
    return (SceneLight){
        .x = x, .y = y,
        .red = 255U, .green = 255U, .blue = 255U, .alpha = 255U,
        .intensity = 1.0, .radius = 5.0
    };
}

static SceneDecalInstance decal_prototype(SceneDecalSurface surface) {
    SceneDecalInstance decal = {
        .asset = {SCENE_ASSET_KIND_DECAL_PATTERN, 6U},
        .surface = surface, .x = 0.5, .y = 0.5,
        .width = 1.0, .height = 1.0, .depth = 0.1
    };
    if (surface == SCENE_DECAL_SURFACE_WALL) {
        decal.map_x = 0; decal.map_y = 0; decal.side = 0;
        decal.u = 0.25; decal.v = 0.25;
    }
    return decal;
}

/* ===================================================================
 *  Failing allocator
 * =================================================================== */

static int g_fail_realloc = 0;

static void *failing_realloc(void *ptr, size_t size) {
    (void)size;
    if (g_fail_realloc) {
        return NULL;
    }
    return realloc(ptr, size);
}

static void *passthrough_alloc(size_t size) { return malloc(size); }
static void passthrough_free(void *ptr) { free(ptr); }
static int g_fail_optical_realloc = 0;
static void *failing_optical_realloc(void *ptr, size_t size) {
    if (g_fail_optical_realloc) return NULL;
    return realloc(ptr, size);
}

/* ===================================================================
 *  Tests
 * =================================================================== */

static void test_init_lazy_no_alloc(void **state) {
    (void)state;
    CommandHistory h;
    command_history_init(&h, 1);
    assert_null(h.commands);
    assert_int_equal(h.count, 0);
    assert_int_equal(h.cursor, 0);
    assert_int_equal(h.capacity, 0);
    assert_int_equal(h.next_state_id, 2);
    command_history_destroy(&h);
    command_history_destroy(&h); /* idempotent */
}

static void test_first_command_states(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);

    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(read_mat(&doc, 0, 0), 1);
    assert_int_equal(
        command_history_set_wall_material(&h, &doc, ref, 5),
        CMD_RESULT_OK);

    assert_int_equal(h.count, 1);
    assert_int_equal(h.cursor, 1);
    assert_int_equal(h.commands[0].before_state, 1);
    assert_int_equal(h.commands[0].after_state, 2);
    assert_int_equal(h.commands[0].mutations[0].data.wall_material.before, 1);
    assert_int_equal(h.commands[0].mutations[0].data.wall_material.after, 5);
    assert_int_equal(doc.current_state, 2);
    assert_int_equal(read_mat(&doc, 0, 0), 5);
    assert_int_equal(h.next_state_id, 3);
    assert_true(scene_document_is_dirty(&doc));

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_undo_first_restores_state_one(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 5), CMD_RESULT_OK);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);

    assert_int_equal(doc.current_state, 1);
    assert_int_equal(read_mat(&doc, 0, 0), 1);
    assert_int_equal(h.cursor, 0);
    assert_int_equal(h.count, 1); /* redo still available */
    assert_false(scene_document_is_dirty(&doc)); /* back to saved_state */

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_redo_restores_new_material(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {1, 0};
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 7), CMD_RESULT_OK);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);

    assert_int_equal(read_mat(&doc, 1, 0), 7);
    assert_int_equal(doc.current_state, 2);
    assert_int_equal(h.cursor, 1);
    assert_true(scene_document_is_dirty(&doc));

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_no_change_assignment(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {0, 0};
    MaterialId cur = read_mat(&doc, 0, 0);
    assert_int_equal(
        command_history_set_wall_material(&h, &doc, ref, cur),
        CMD_RESULT_NO_CHANGE);

    assert_null(h.commands);
    assert_int_equal(h.count, 0);
    assert_int_equal(h.cursor, 0);
    assert_int_equal(h.next_state_id, 2);
    assert_int_equal(doc.current_state, 1);
    assert_false(scene_document_is_dirty(&doc));

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_invalid_coordinates(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef bad = {99, 99};
    assert_int_equal(
        command_history_set_wall_material(&h, &doc, bad, 4),
        CMD_RESULT_INVALID_TARGET);

    assert_int_equal(h.count, 0);
    assert_int_equal(h.cursor, 0);
    assert_int_equal(doc.current_state, 1);
    assert_int_equal(read_mat(&doc, 0, 0), 1);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_empty_cell_is_not_a_wall_target(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef empty = {1, 1};
    assert_int_equal(read_mat(&doc, 1, 1), 0);
    assert_int_equal(
        command_history_set_wall_material(&h, &doc, empty, 4),
        CMD_RESULT_INVALID_TARGET);
    assert_int_equal(read_mat(&doc, 1, 1), 0);
    assert_int_equal(h.count, 0);
    assert_int_equal(h.cursor, 0);
    assert_int_equal(doc.current_state, 1);
    assert_false(scene_document_is_dirty(&doc));

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_undo_at_zero(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_NOTHING_TO_UNDO);
    assert_int_equal(doc.current_state, 1);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_redo_at_count(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_NOTHING_TO_REDO);

    WallMaterialRef ref = {0, 1};
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 8), CMD_RESULT_OK);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_NOTHING_TO_REDO);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_execute_after_undo_discards_redo(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef a = {0, 0};
    WallMaterialRef b = {1, 0};

    assert_int_equal(command_history_set_wall_material(&h, &doc, a, 4), CMD_RESULT_OK);
    DocumentStateId after_first = doc.current_state; /* 2 */
    assert_int_equal(command_history_set_wall_material(&h, &doc, b, 5), CMD_RESULT_OK);
    DocumentStateId after_second = doc.current_state; /* 3 */
    DocumentStateId next_after_two = h.next_state_id; /* 4 */

    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(h.cursor, 1);
    assert_int_equal(h.count, 2);

    /* Branch: new command at cursor 1 discards second command. */
    assert_int_equal(command_history_set_wall_material(&h, &doc, a, 6), CMD_RESULT_OK);

    assert_int_equal(h.count, 2);
    assert_int_equal(h.cursor, 2);
    assert_int_equal(doc.current_state, next_after_two); /* 4 — discarded IDs not reused */
    assert_int_equal(h.commands[1].after_state, next_after_two);
    assert_int_equal(h.commands[1].before_state, after_first);
    assert_int_equal(read_mat(&doc, 0, 0), 6);
    assert_int_equal(read_mat(&doc, 1, 0), 2); /* second command undone and discarded */

    /* Discarded after_second (3) must not appear as next_state_id. */
    assert_true(h.next_state_id > after_second);
    assert_int_equal(h.next_state_id, next_after_two + 1);

    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_NOTHING_TO_REDO);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_discarded_state_ids_never_reused(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 2), CMD_RESULT_OK); /* ->2 */
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 3), CMD_RESULT_OK); /* ->3 */
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 4), CMD_RESULT_OK); /* ->4 */

    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK); /* cursor 2, state 3 */
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK); /* cursor 1, state 2 */

    DocumentStateId next_before = h.next_state_id; /* 5 */
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 9), CMD_RESULT_OK);

    assert_int_equal(doc.current_state, next_before); /* 5, not 3 or 4 */
    assert_int_equal(h.commands[1].after_state, next_before);
    assert_int_equal(h.count, 2);
    assert_int_equal(h.next_state_id, next_before + 1);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_undo_to_saved_reports_clean(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 5), CMD_RESULT_OK);
    assert_true(scene_document_is_dirty(&doc));
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_false(scene_document_is_dirty(&doc));
    assert_int_equal(doc.current_state, doc.saved_state);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_redo_away_from_saved_reports_dirty(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 5), CMD_RESULT_OK);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_false(scene_document_is_dirty(&doc));
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_true(scene_document_is_dirty(&doc));

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_save_after_undo_marks_historical_clean(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 5), CMD_RESULT_OK);
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 6), CMD_RESULT_OK);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    /* current_state == 2, material 5, saved still 1 */
    assert_true(scene_document_is_dirty(&doc));
    assert_int_equal(doc.current_state, 2);

    assert_int_equal(scene_document_save(&doc), SCENE_SAVE_OK);
    assert_int_equal(doc.saved_state, 2);
    assert_false(scene_document_is_dirty(&doc));

    /* History unchanged by save. */
    assert_int_equal(h.count, 2);
    assert_int_equal(h.cursor, 1);

    /* Redo makes dirty again. */
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_true(scene_document_is_dirty(&doc));
    assert_int_equal(doc.current_state, 3);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_allocation_failure_unchanged(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    g_fail_realloc = 1;
    command_history_set_allocator_for_test(
        passthrough_alloc, failing_realloc, passthrough_free);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(
        command_history_set_wall_material(&h, &doc, ref, 5),
        CMD_RESULT_OUT_OF_MEMORY);

    assert_null(h.commands);
    assert_int_equal(h.count, 0);
    assert_int_equal(h.cursor, 0);
    assert_int_equal(h.capacity, 0);
    assert_int_equal(h.next_state_id, 2);
    assert_int_equal(doc.current_state, 1);
    assert_int_equal(read_mat(&doc, 0, 0), 1);
    assert_false(scene_document_is_dirty(&doc));

    g_fail_realloc = 0;
    command_history_reset_allocator_for_test();

    /*
     * Grow failure at capacity: fill until cursor == capacity, then fail
     * realloc. Invariant cursor <= count <= capacity means grow is never
     * required while a redo branch exists (cursor < count implies
     * cursor < capacity), so redo-preservation on OOM is structural.
     */
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 5), CMD_RESULT_OK);
    while (h.cursor < h.capacity) {
        MaterialId cur = read_mat(&doc, 0, 0);
        MaterialId next = (MaterialId)((cur % 9) + 1);
        assert_int_equal(
            command_history_set_wall_material(&h, &doc, ref, next),
            CMD_RESULT_OK);
    }
    assert_int_equal(h.cursor, h.capacity);

    size_t cursor_before = h.cursor;
    size_t count_before = h.count;
    size_t cap_before = h.capacity;
    DocumentStateId next_before = h.next_state_id;
    DocumentStateId cur_before = doc.current_state;
    MaterialId mat_before = read_mat(&doc, 0, 0);

    g_fail_realloc = 1;
    command_history_set_allocator_for_test(
        passthrough_alloc, failing_realloc, passthrough_free);

    assert_int_equal(
        command_history_set_wall_material(&h, &doc, ref, 8),
        CMD_RESULT_OUT_OF_MEMORY);

    assert_int_equal(h.cursor, cursor_before);
    assert_int_equal(h.count, count_before);
    assert_int_equal(h.capacity, cap_before);
    assert_int_equal(h.next_state_id, next_before);
    assert_int_equal(doc.current_state, cur_before);
    assert_int_equal(read_mat(&doc, 0, 0), mat_before);

    g_fail_realloc = 0;
    command_history_reset_allocator_for_test();
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}


static void test_state_id_exhaustion(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);

    CommandHistory h;
    command_history_init(&h, UINT64_MAX);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(
        command_history_set_wall_material(&h, &doc, ref, 5),
        CMD_RESULT_STATE_ID_EXHAUSTED);

    assert_null(h.commands);
    assert_int_equal(h.count, 0);
    assert_int_equal(doc.current_state, 1);
    assert_int_equal(read_mat(&doc, 0, 0), 1);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_multiple_undo_redo_chain(void **state) {
    (void)state;
    SceneDocument doc;
    load_fixture(&doc);
    CommandHistory h;
    command_history_init(&h, doc.current_state);

    WallMaterialRef ref = {0, 0};
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 2), CMD_RESULT_OK);
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 3), CMD_RESULT_OK);
    assert_int_equal(command_history_set_wall_material(&h, &doc, ref, 4), CMD_RESULT_OK);

    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_mat(&doc, 0, 0), 3);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_mat(&doc, 0, 0), 2);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_mat(&doc, 0, 0), 1);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_NOTHING_TO_UNDO);

    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_mat(&doc, 0, 0), 2);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_mat(&doc, 0, 0), 3);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_mat(&doc, 0, 0), 4);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_NOTHING_TO_REDO);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_light_command_undo_redo_and_no_change(void **state) {
    SceneDocument doc;
    CommandHistory h;
    SceneLight before;
    SceneLight after;
    (void)state;

    load_fixture(&doc);
    add_two_lights(&doc);
    command_history_init(&h, doc.current_state);
    before = read_light(&doc, 11U);
    after = before;
    after.x = 1.25;
    after.red = 200U;
    after.intensity = -0.5;
    after.radius = 4.5;

    assert_int_equal(command_history_set_light(&h, &doc, 11U, &after), CMD_RESULT_OK);
    assert_true(read_light(&doc, 11U).x == 1.25);
    assert_int_equal(read_light(&doc, 11U).red, 200U);
    assert_true(read_light(&doc, 11U).intensity == -0.5);
    assert_int_equal(h.count, 1U);
    assert_int_equal(h.commands[0].mutation_count, 1U);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_true(read_light(&doc, 11U).x == before.x);
    assert_int_equal(read_light(&doc, 11U).red, before.red);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_true(read_light(&doc, 11U).radius == 4.5);
    assert_int_equal(command_history_set_light(&h, &doc, 11U, &after),
                     CMD_RESULT_NO_CHANGE);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_group_is_one_atomic_undo_step(void **state) {
    SceneDocument doc;
    CommandHistory h;
    EditorMutationRequest requests[2] = {0};
    SceneLight first_before;
    SceneLight second_before;
    (void)state;

    load_fixture(&doc);
    add_two_lights(&doc);
    command_history_init(&h, doc.current_state);
    first_before = read_light(&doc, 11U);
    second_before = read_light(&doc, 12U);
    requests[0].type = EDITOR_MUTATION_SET_LIGHT;
    requests[0].data.light.id = 11U;
    requests[0].data.light.value = first_before;
    requests[0].data.light.value.intensity = 3.5;
    requests[0].data.light.value.radius = 5.0;
    requests[1].type = EDITOR_MUTATION_SET_LIGHT;
    requests[1].data.light.id = 12U;
    requests[1].data.light.value = second_before;
    requests[1].data.light.value.green = 220U;
    requests[1].data.light.value.radius = 6.0;

    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_OK);
    assert_int_equal(h.count, 1U);
    assert_int_equal(h.commands[0].mutation_count, 2U);
    assert_true(read_light(&doc, 11U).intensity == 3.5);
    assert_int_equal(read_light(&doc, 12U).green, 220U);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_true(read_light(&doc, 11U).intensity == first_before.intensity);
    assert_int_equal(read_light(&doc, 12U).green, second_before.green);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_NOTHING_TO_UNDO);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_true(read_light(&doc, 11U).radius == 5.0);
    assert_true(read_light(&doc, 12U).radius == 6.0);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_group_validation_and_oom_leave_state_unchanged(void **state) {
    SceneDocument doc;
    CommandHistory h;
    EditorMutationRequest requests[2] = {0};
    SceneLight before;
    (void)state;

    load_fixture(&doc);
    add_two_lights(&doc);
    command_history_init(&h, doc.current_state);
    before = read_light(&doc, 11U);
    requests[0].type = EDITOR_MUTATION_SET_LIGHT;
    requests[0].data.light.id = 11U;
    requests[0].data.light.value = before;
    requests[0].data.light.value.radius = 4.0;
    requests[1] = requests[0];
    requests[1].data.light.value.radius = 5.0;
    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_INVALID_TARGET);
    assert_true(read_light(&doc, 11U).radius == before.radius);
    assert_int_equal(h.count, 0U);

    requests[1].data.light.id = 12U;
    requests[1].data.light.value = read_light(&doc, 12U);
    requests[1].data.light.value.radius = 0.0;
    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_INVALID_TARGET);
    assert_true(read_light(&doc, 11U).radius == before.radius);
    assert_int_equal(h.count, 0U);

    requests[1].data.light.value.radius = 5.0;
    g_fail_realloc = 1;
    command_history_set_allocator_for_test(
        passthrough_alloc, failing_realloc, passthrough_free);
    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_OUT_OF_MEMORY);
    assert_true(read_light(&doc, 11U).radius == before.radius);
    assert_true(read_light(&doc, 12U).radius == 3.0);
    assert_int_equal(h.count, 0U);
    assert_int_equal(doc.current_state, 1U);
    g_fail_realloc = 0;
    command_history_reset_allocator_for_test();

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_undo_failure_rolls_back_partial_group(void **state) {
    SceneDocument doc;
    CommandHistory h;
    EditorMutationRequest requests[2] = {0};
    SceneLight first;
    SceneLight second;
    (void)state;

    load_fixture(&doc);
    add_two_lights(&doc);
    command_history_init(&h, doc.current_state);
    first = read_light(&doc, 11U);
    second = read_light(&doc, 12U);
    requests[0].type = EDITOR_MUTATION_SET_LIGHT;
    requests[0].data.light.id = 12U;
    requests[0].data.light.value = second;
    requests[0].data.light.value.radius = 7.0;
    requests[1].type = EDITOR_MUTATION_SET_LIGHT;
    requests[1].data.light.id = 11U;
    requests[1].data.light.value = first;
    requests[1].data.light.value.radius = 6.0;
    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_OK);

    doc.light_count = 1U;
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_INVALID_TARGET);
    assert_true(read_light(&doc, 11U).radius == 6.0);
    assert_int_equal(h.cursor, 1U);
    assert_int_equal(doc.current_state, 2U);
    doc.light_count = 2U;

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_redo_failure_rolls_back_partial_group(void **state) {
    SceneDocument doc;
    CommandHistory h;
    EditorMutationRequest requests[2] = {0};
    SceneLight first;
    SceneLight second;
    (void)state;

    load_fixture(&doc);
    add_two_lights(&doc);
    command_history_init(&h, doc.current_state);
    first = read_light(&doc, 11U);
    second = read_light(&doc, 12U);
    requests[0].type = EDITOR_MUTATION_SET_LIGHT;
    requests[0].data.light.id = 11U;
    requests[0].data.light.value = first;
    requests[0].data.light.value.radius = 6.0;
    requests[1].type = EDITOR_MUTATION_SET_LIGHT;
    requests[1].data.light.id = 12U;
    requests[1].data.light.value = second;
    requests[1].data.light.value.radius = 7.0;
    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_OK);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);

    doc.light_count = 1U;
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_INVALID_TARGET);
    assert_true(read_light(&doc, 11U).radius == first.radius);
    assert_int_equal(h.cursor, 0U);
    assert_int_equal(doc.current_state, 1U);
    doc.light_count = 2U;

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_typed_surfaces_restore_exactly(void **state) {
    SceneDocument doc;
    CommandHistory h;
    AssetRegistry assets;
    CommandExecutionContext context = {0};
    (void)state;
    load_fixture(&doc);
    assert_true(asset_registry_init(&assets));
    mark_material_loaded(&assets, 1);
    mark_material_loaded(&assets, 7);
    context.assets = &assets;
    command_history_init(&h, doc.current_state);

    assert_int_equal(command_history_set_surface_material(
        &h, &doc, 1, 1, SCENE_SURFACE_FLOOR, 7, &context), CMD_RESULT_OK);
    assert_int_equal(command_history_set_surface_material(
        &h, &doc, 1, 1, SCENE_SURFACE_CEILING, 7, &context), CMD_RESULT_OK);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_FLOOR), 7);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_CEILING), 7);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_EMPTY);
    assert_int_equal(command_history_undo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_CEILING), 1);
    assert_int_equal(command_history_undo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_FLOOR), 1);
    assert_int_equal(command_history_redo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(command_history_redo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_FLOOR), 7);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_CEILING), 7);

    assert_int_equal(command_history_set_surface_material(
        &h, &doc, 1, 1, SCENE_SURFACE_FLOOR, 7, &context), CMD_RESULT_NO_CHANGE);
    assert_int_equal(command_history_set_surface_material(
        &h, &doc, 99, 1, SCENE_SURFACE_FLOOR, 7, &context),
        CMD_RESULT_INVALID_TARGET);
    assert_int_equal(command_history_set_surface_material(
        &h, &doc, 1, 1, SCENE_SURFACE_FLOOR, 8, &context),
        CMD_RESULT_MATERIAL_NOT_LOADED);
    assert_int_equal(command_history_set_surface_material(
        &h, &doc, 1, 1, SCENE_SURFACE_WALL, 7, &context),
        CMD_RESULT_INVALID_TARGET);

    command_history_destroy(&h);
    asset_registry_clear(&assets);
    scene_document_destroy(&doc);
}

static void test_wall_material_never_changes_occupancy(void **state) {
    SceneDocument doc;
    CommandHistory h;
    (void)state;
    load_fixture(&doc);
    command_history_init(&h, doc.current_state);
    assert_int_equal(command_history_set_wall_material(
        &h, &doc, (WallMaterialRef){0, 0}, 9), CMD_RESULT_OK);
    assert_int_equal(read_occupancy(&doc, 0, 0), SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(read_surface(&doc, 0, 0, SCENE_SURFACE_WALL), 9);
    assert_int_equal(read_mat(&doc, 0, 0), 9);
    assert_int_equal(command_history_set_wall_material(
        &h, &doc, (WallMaterialRef){0, 0}, 0), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(read_occupancy(&doc, 0, 0), SCENE_CELL_OCCUPANCY_WALL);
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_ambient_command_range_and_history(void **state) {
    SceneDocument doc;
    CommandHistory h;
    double before;
    (void)state;
    load_fixture(&doc);
    command_history_init(&h, doc.current_state);
    before = scene_document_get_ambient_intensity(&doc);
    assert_int_equal(command_history_set_ambient_intensity(&h, &doc, 0.625),
                     CMD_RESULT_OK);
    assert_true(scene_document_get_ambient_intensity(&doc) == 0.625);
    assert_int_equal(command_history_set_ambient_intensity(&h, &doc, 0.625),
                     CMD_RESULT_NO_CHANGE);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_true(scene_document_get_ambient_intensity(&doc) == before);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_true(scene_document_get_ambient_intensity(&doc) == 0.625);
    assert_int_equal(command_history_set_ambient_intensity(&h, &doc, -0.01),
                     CMD_RESULT_INVALID_TARGET);
    assert_int_equal(command_history_set_ambient_intensity(&h, &doc, 1.01),
                     CMD_RESULT_INVALID_TARGET);
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_vertical_and_movement_commands_undo_redo_and_validate(void **state) {
    SceneDocument doc;
    CommandHistory history;
    CommandExecutionContext context = {0};
    SceneCellVertical before;
    SceneCellVertical after;
    SceneMovementParameters movement;
    (void)state;
    load_fixture(&doc);
    command_history_init(&history, doc.current_state);
    assert_true(scene_document_get_cell_vertical(&doc, 1, 1, &before));
    after = before;
    after.floor_height_step = UINT16_C(0x0040);
    after.ceiling_height_step = UINT16_C(0x0140);
    after.gravity_scale_step = UINT16_C(0x0080);
    after.gravity_orientation = SCENE_GRAVITY_UP;
    assert_int_equal(command_history_set_cell_vertical(
        &history, &doc, 1, 1, &after, &context), CMD_RESULT_OK);
    assert_memory_equal(&doc.authored_cells[3].floor_height_step,
                        &after.floor_height_step, sizeof(after.floor_height_step));
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    {
        SceneCellVertical restored;
        assert_true(scene_document_get_cell_vertical(&doc, 1, 1, &restored));
        assert_memory_equal(&restored, &before, sizeof(before));
    }
    assert_int_equal(command_history_redo(&history, &doc), CMD_RESULT_OK);

    after.ceiling_height_step = after.floor_height_step;
    assert_int_equal(command_history_set_cell_vertical(
        &history, &doc, 1, 1, &after, &context), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(history.cursor, 1U);

    movement = doc.movement;
    movement.gravity_magnitude = 4.0;
    movement.air_control_scale = 0.5;
    assert_int_equal(command_history_set_movement_parameters(
        &history, &doc, &movement), CMD_RESULT_OK);
    assert_true(doc.movement.gravity_magnitude == 4.0);
    assert_true(doc.movement.air_control_scale == 0.5);
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_true(doc.movement.gravity_magnitude == 9.8);
    assert_int_equal(command_history_redo(&history, &doc), CMD_RESULT_OK);
    movement.air_control_scale = 2.0;
    assert_int_equal(command_history_set_movement_parameters(
        &history, &doc, &movement), CMD_RESULT_INVALID_TARGET);

    context.has_player_cell = true;
    context.player_map_x = 1;
    context.player_map_y = 1;
    assert_true(scene_document_get_cell_vertical(&doc, 1, 1, &after));
    after.ceiling_height_step = after.floor_height_step + SCENE_MIN_CLEARANCE_STEP;
    assert_int_equal(command_history_set_cell_vertical(
        &history, &doc, 1, 1, &after, &context), CMD_RESULT_PLAYER_BLOCKED);
    command_history_destroy(&history);
    scene_document_destroy(&doc);
}

static void test_place_remove_preserve_latent_surfaces(void **state) {
    SceneDocument doc;
    CommandHistory h;
    (void)state;
    load_fixture(&doc);
    doc.spawn_x = 0.5;
    doc.spawn_y = 0.5;
    command_history_init(&h, doc.current_state);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_WALL), 1);
    assert_int_equal(command_history_place_wall(&h, &doc, 1, 1, NULL),
                     CMD_RESULT_OK);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(read_mat(&doc, 1, 1), 1);
    assert_int_equal(command_history_place_wall(&h, &doc, 1, 1, NULL),
                     CMD_RESULT_NO_CHANGE);
    assert_int_equal(command_history_remove_wall(&h, &doc, 1, 1, NULL),
                     CMD_RESULT_OK);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_EMPTY);
    assert_int_equal(read_mat(&doc, 1, 1), 0);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_WALL), 1);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_EMPTY);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_EMPTY);
    assert_int_equal(command_history_remove_wall(&h, &doc, 1, 1, NULL),
                     CMD_RESULT_NO_CHANGE);
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_east_edge_growth_shrink_undo_redo_and_content_guard(void **state) {
    SceneDocument doc;
    CommandHistory h;
    CommandExecutionContext context = {0};
    SceneCellOccupancy occupancy;
    (void)state;
    load_fixture(&doc);
    doc.spawn_x = 0.5;
    doc.spawn_y = 0.5;
    command_history_init(&h, doc.current_state);

    assert_int_equal(command_history_remove_wall(&h, &doc, 1, 0, &context),
                     CMD_RESULT_OK);
    assert_int_equal(doc.map.width, 3);
    assert_int_equal(doc.map.height, 2);
    assert_int_equal(doc.east_growth_count, 1U);
    assert_int_equal(doc.east_growth[0], 0);
    assert_int_equal(read_occupancy(&doc, 1, 0), SCENE_CELL_OCCUPANCY_EMPTY);
    assert_int_equal(read_surface(&doc, 2, 0, SCENE_SURFACE_WALL), 2);
    assert_int_equal(read_occupancy(&doc, 2, 0), SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(read_occupancy(&doc, 2, 1), SCENE_CELL_OCCUPANCY_EMPTY);

    assert_int_equal(command_history_undo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(doc.map.width, 2);
    assert_int_equal(doc.east_growth_count, 0U);
    assert_int_equal(read_occupancy(&doc, 1, 0), SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(command_history_redo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(doc.map.width, 3);
    assert_int_equal(read_occupancy(&doc, 1, 0), SCENE_CELL_OCCUPANCY_EMPTY);

    doc.authored_cells[2].floor_height_step = UINT16_C(0x0040);
    assert_int_equal(command_history_place_wall(&h, &doc, 1, 0, &context),
                     CMD_RESULT_RESIZE_BLOCKED);
    assert_int_equal(doc.map.width, 3);
    doc.authored_cells[2].floor_height_step =
        doc.authored_cells[1].floor_height_step;

    doc.lights = calloc(1U, sizeof(*doc.lights));
    assert_non_null(doc.lights);
    doc.light_count = doc.light_capacity = 1U;
    doc.lights[0] = (SceneLight){.id = 7U, .x = 2.5, .y = 0.5,
        .alpha = 255U, .intensity = 1.0, .radius = 1.0};
    assert_int_equal(command_history_place_wall(&h, &doc, 1, 0, &context),
                     CMD_RESULT_RESIZE_BLOCKED);
    assert_true(scene_document_get_cell_occupancy(&doc, 1, 0, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_EMPTY);
    doc.light_count = 0U;
    assert_int_equal(command_history_place_wall(&h, &doc, 1, 0, &context),
                     CMD_RESULT_OK);
    assert_int_equal(doc.map.width, 2);
    assert_int_equal(doc.east_growth_count, 0U);
    assert_int_equal(read_occupancy(&doc, 1, 0), SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(command_history_undo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(doc.map.width, 3);
    assert_int_equal(read_occupancy(&doc, 1, 0), SCENE_CELL_OCCUPANCY_EMPTY);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_construction_spawn_player_and_attachment_safety(void **state) {
    SceneDocument doc;
    CommandHistory h;
    CommandExecutionContext context = {0};
    (void)state;
    load_fixture(&doc);
    command_history_init(&h, doc.current_state);

    assert_int_equal(command_history_place_wall(&h, &doc, 1, 1, &context),
                     CMD_RESULT_SPAWN_BLOCKED);
    doc.spawn_x = 0.5;
    doc.spawn_y = 0.5;
    context.has_player_cell = true;
    context.player_map_x = 1;
    context.player_map_y = 1;
    assert_int_equal(command_history_place_wall(&h, &doc, 1, 1, &context),
                     CMD_RESULT_PLAYER_BLOCKED);
    context.has_player_cell = false;
    assert_int_equal(command_history_place_wall(&h, &doc, 1, 1, &context),
                     CMD_RESULT_OK);
    assert_int_equal(command_history_undo_checked(&h, &doc, &context), CMD_RESULT_OK);
    context.has_player_cell = true;
    assert_int_equal(command_history_redo_checked(&h, &doc, &context),
                     CMD_RESULT_PLAYER_BLOCKED);
    assert_int_equal(h.cursor, 0U);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_EMPTY);
    context.has_player_cell = false;
    assert_int_equal(command_history_redo_checked(&h, &doc, &context), CMD_RESULT_OK);

    assert_int_equal(command_history_remove_wall(&h, &doc, 1, 1, &context),
                     CMD_RESULT_OK);
    context.has_player_cell = true;
    assert_int_equal(command_history_undo_checked(&h, &doc, &context),
                     CMD_RESULT_PLAYER_BLOCKED);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_EMPTY);
    assert_int_equal(h.cursor, 2U);
    context.has_player_cell = false;
    assert_int_equal(command_history_undo_checked(&h, &doc, &context), CMD_RESULT_OK);

    doc.decals = calloc(1U, sizeof(*doc.decals));
    assert_non_null(doc.decals);
    doc.decal_count = doc.decal_capacity = 1U;
    doc.decals[0].surface = SCENE_DECAL_SURFACE_WALL;
    doc.decals[0].map_x = 1;
    doc.decals[0].map_y = 1;
    doc.decals[0].id = 27U;
    assert_int_equal(command_history_remove_wall(&h, &doc, 1, 1, &context),
                     CMD_RESULT_OK);
    assert_int_equal(doc.decal_count, 0U);
    assert_int_equal(command_history_undo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(doc.decal_count, 1U);
    assert_int_equal(doc.decals[0].id, 27U);
    assert_int_equal(command_history_redo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(doc.decal_count, 0U);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_surface_group_duplicate_and_oom_are_atomic(void **state) {
    SceneDocument doc;
    CommandHistory h;
    EditorMutationRequest requests[2] = {0};
    (void)state;
    load_fixture(&doc);
    command_history_init(&h, doc.current_state);
    requests[0].type = EDITOR_MUTATION_SET_FLOOR_MATERIAL;
    requests[0].data.surface_material.map_x = 1;
    requests[0].data.surface_material.map_y = 1;
    requests[0].data.surface_material.material = 7;
    requests[1] = requests[0];
    requests[1].data.surface_material.material = 8;
    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_INVALID_TARGET);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_FLOOR), 1);

    requests[0].type = EDITOR_MUTATION_PLACE_WALL;
    requests[0].data.occupancy.map_x = 1;
    requests[0].data.occupancy.map_y = 1;
    requests[1].type = EDITOR_MUTATION_REMOVE_WALL;
    requests[1].data.occupancy = requests[0].data.occupancy;
    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_INVALID_TARGET);
    assert_int_equal(read_occupancy(&doc, 1, 1), SCENE_CELL_OCCUPANCY_EMPTY);

    requests[0].type = EDITOR_MUTATION_SET_FLOOR_MATERIAL;
    requests[0].data.surface_material.map_x = 1;
    requests[0].data.surface_material.map_y = 1;
    requests[0].data.surface_material.material = 7;
    requests[1].type = EDITOR_MUTATION_SET_CEILING_MATERIAL;
    requests[1].data.surface_material.map_x = 1;
    requests[1].data.surface_material.map_y = 1;
    requests[1].data.surface_material.material = 8;
    g_fail_realloc = 1;
    command_history_set_allocator_for_test(
        passthrough_alloc, failing_realloc, passthrough_free);
    assert_int_equal(command_history_execute_group(&h, &doc, requests, 2U),
                     CMD_RESULT_OUT_OF_MEMORY);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_FLOOR), 1);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_CEILING), 1);
    assert_int_equal(h.cursor, 0U);
    assert_int_equal(doc.current_state, 1U);
    g_fail_realloc = 0;
    command_history_reset_allocator_for_test();
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_undo_restores_missing_material_and_repair_state(void **state) {
    SceneDocument doc;
    CommandHistory h;
    AssetRegistry assets;
    CommandExecutionContext context = {0};
    (void)state;
    load_fixture(&doc);
    asset_registry_init(&assets);
    mark_material_loaded(&assets, 7);
    context.assets = &assets;
    command_history_init(&h, doc.current_state);
    doc.repair_diagnostics = calloc(12U, sizeof(*doc.repair_diagnostics));
    assert_non_null(doc.repair_diagnostics);
    doc.repair_diagnostic_capacity = 12U;
    assert_int_equal(command_history_set_surface_material(
        &h, &doc, 1, 1, SCENE_SURFACE_FLOOR, 7, &context), CMD_RESULT_OK);
    assert_int_equal(command_history_undo_checked(&h, &doc, &context), CMD_RESULT_OK);
    assert_int_equal(read_surface(&doc, 1, 1, SCENE_SURFACE_FLOOR), 1);
    assert_true(scene_document_is_repair_required(&doc));
    assert_int_equal(h.cursor, 0U);
    command_history_destroy(&h);
    asset_registry_clear(&assets);
    scene_document_destroy(&doc);
}

static void test_light_insert_remove_undo_redo_stable_ids_and_order(void **state) {
    SceneDocument doc;
    CommandHistory h;
    SceneLight prototype = light_prototype(1.5, 1.5);
    SceneInstanceId inserted = SCENE_INSTANCE_ID_INVALID;
    (void)state;
    load_fixture(&doc);
    add_two_lights(&doc);
    doc.next_instance_id = 13U;
    command_history_init(&h, doc.current_state);

    assert_int_equal(command_history_insert_light(
        &h, &doc, &prototype, &inserted), CMD_RESULT_OK);
    assert_int_equal(inserted, 13U);
    assert_int_equal(doc.next_instance_id, 14U);
    assert_int_equal(doc.light_count, 3U);
    assert_int_equal(doc.lights[0].id, 11U);
    assert_int_equal(doc.lights[1].id, 12U);
    assert_int_equal(doc.lights[2].id, 13U);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.light_count, 2U);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.lights[2].id, 13U);

    assert_int_equal(command_history_remove_light(&h, &doc, 12U), CMD_RESULT_OK);
    assert_int_equal(doc.light_count, 2U);
    assert_int_equal(doc.lights[0].id, 11U);
    assert_int_equal(doc.lights[1].id, 13U);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.light_count, 3U);
    assert_int_equal(doc.lights[1].id, 12U);
    assert_int_equal(doc.lights[2].id, 13U);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.lights[1].id, 13U);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_light_insert_failures_do_not_consume_id(void **state) {
    SceneDocument doc;
    CommandHistory h;
    SceneLight prototype = light_prototype(0.5, 0.5);
    SceneInstanceId output = 999U;
    (void)state;
    load_fixture(&doc);
    command_history_init(&h, doc.current_state);
    doc.next_instance_id = 50U;
    doc.lights = calloc(SCENE_MAX_LIGHTS, sizeof(*doc.lights));
    assert_non_null(doc.lights);
    doc.light_count = doc.light_capacity = SCENE_MAX_LIGHTS;
    for (size_t i = 0U; i < SCENE_MAX_LIGHTS; i++) doc.lights[i].id = i + 1U;
    assert_int_equal(command_history_insert_light(
        &h, &doc, &prototype, &output), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(doc.next_instance_id, 50U);
    assert_int_equal(output, 999U);
    assert_int_equal(h.count, 0U);

    doc.light_count = 0U;
    prototype.x = -1.0;
    assert_int_equal(command_history_insert_light(
        &h, &doc, &prototype, &output), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(doc.next_instance_id, 50U);
    g_fail_realloc = 1;
    command_history_set_allocator_for_test(
        passthrough_alloc, failing_realloc, passthrough_free);
    prototype.x = 0.5;
    assert_int_equal(command_history_insert_light(
        &h, &doc, &prototype, &output), CMD_RESULT_OUT_OF_MEMORY);
    g_fail_realloc = 0;
    command_history_reset_allocator_for_test();
    assert_int_equal(doc.next_instance_id, 50U);
    assert_int_equal(doc.light_count, 0U);

    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_mixed_set_remove_light_target_is_rejected_atomically(void **state) {
    SceneDocument doc;
    CommandHistory h;
    EditorMutationRequest requests[2] = {0};
    SceneLight changed;
    (void)state;
    load_fixture(&doc);
    add_two_lights(&doc);
    command_history_init(&h, doc.current_state);
    changed = doc.lights[0];
    changed.radius = 9.0;
    requests[0].type = EDITOR_MUTATION_SET_LIGHT;
    requests[0].data.light.id = 11U;
    requests[0].data.light.value = changed;
    requests[1].type = EDITOR_MUTATION_REMOVE_LIGHT;
    requests[1].data.remove_light.id = 11U;
    assert_int_equal(command_history_execute_group(
        &h, &doc, requests, 2U), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(doc.light_count, 2U);
    assert_true(read_light(&doc, 11U).radius == 2.0);
    assert_int_equal(h.count, 0U);
    requests[0] = requests[1];
    requests[1].type = EDITOR_MUTATION_SET_LIGHT;
    requests[1].data.light.id = 11U;
    requests[1].data.light.value = changed;
    assert_int_equal(command_history_execute_group(
        &h, &doc, requests, 2U), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(doc.light_count, 2U);
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_decal_set_insert_remove_undo_redo_stable_order(void **state) {
    SceneDocument doc;
    CommandHistory h;
    SceneDecalInstance first = decal_prototype(SCENE_DECAL_SURFACE_FLOOR);
    SceneDecalInstance second = decal_prototype(SCENE_DECAL_SURFACE_CEILING);
    SceneInstanceId first_id = 0U;
    SceneInstanceId second_id = 0U;
    (void)state;
    load_fixture(&doc);
    doc.next_instance_id = 30U;
    command_history_init(&h, doc.current_state);
    assert_int_equal(command_history_insert_decal(
        &h, &doc, &first, &first_id), CMD_RESULT_OK);
    assert_int_equal(command_history_insert_decal(
        &h, &doc, &second, &second_id), CMD_RESULT_OK);
    assert_int_equal(first_id, 30U);
    assert_int_equal(second_id, 31U);
    first = *scene_document_find_decal(&doc, first_id);
    first.width = 2.0;
    assert_int_equal(command_history_set_decal(
        &h, &doc, first_id, &first), CMD_RESULT_OK);
    assert_true(scene_document_find_decal(&doc, first_id)->width == 2.0);
    assert_int_equal(command_history_remove_decal(
        &h, &doc, first_id), CMD_RESULT_OK);
    assert_int_equal(doc.decal_count, 1U);
    assert_int_equal(doc.decals[0].id, second_id);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.decals[0].id, first_id);
    assert_int_equal(doc.decals[1].id, second_id);
    assert_true(doc.decals[0].width == 2.0);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.decals[0].id, second_id);
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_decal_insert_failure_does_not_consume_id(void **state) {
    SceneDocument doc;
    CommandHistory h;
    SceneDecalInstance decal = decal_prototype(SCENE_DECAL_SURFACE_FLOOR);
    SceneInstanceId output = 99U;
    (void)state;
    load_fixture(&doc);
    command_history_init(&h, doc.current_state);
    doc.next_instance_id = 40U;
    decal.width = 0.0;
    assert_int_equal(command_history_insert_decal(
        &h, &doc, &decal, &output), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(doc.next_instance_id, 40U);
    assert_int_equal(output, 99U);
    doc.lights = calloc(1U, sizeof(*doc.lights));
    assert_non_null(doc.lights);
    doc.light_count = doc.light_capacity = 1U;
    doc.lights[0] = (SceneLight){.id = 40U, .x = 0.5, .y = 0.5, .radius = 1.0};
    decal.width = 1.0;
    {
        EditorMutationRequest request = {0};
        request.type = EDITOR_MUTATION_INSERT_DECAL;
        request.data.insert_decal.value = decal;
        request.data.insert_decal.value.id = 40U;
        assert_int_equal(command_history_execute_group(
            &h, &doc, &request, 1U), CMD_RESULT_INVALID_TARGET);
    }
    doc.light_count = 0U;
    g_fail_realloc = 1;
    command_history_set_allocator_for_test(
        passthrough_alloc, failing_realloc, passthrough_free);
    assert_int_equal(command_history_insert_decal(
        &h, &doc, &decal, &output), CMD_RESULT_OUT_OF_MEMORY);
    g_fail_realloc = 0;
    command_history_reset_allocator_for_test();
    assert_int_equal(doc.next_instance_id, 40U);
    assert_int_equal(doc.decal_count, 0U);
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_decal_batch_insert_is_one_step_and_rolls_back_ids(void **state) {
    SceneDocument doc;
    CommandHistory h;
    SceneDecalInstance decals[2];
    (void)state;
    load_fixture(&doc);
    command_history_init(&h, doc.current_state);
    doc.next_instance_id = 50U;
    decals[0] = decal_prototype(SCENE_DECAL_SURFACE_FLOOR);
    decals[1] = decal_prototype(SCENE_DECAL_SURFACE_CEILING);
    assert_int_equal(command_history_insert_decals(
        &h, &doc, decals, 2U), CMD_RESULT_OK);
    assert_int_equal(doc.decal_count, 2U);
    assert_int_equal(doc.decals[0].id, 50U);
    assert_int_equal(doc.decals[1].id, 51U);
    assert_int_equal(doc.next_instance_id, 52U);
    assert_int_equal(h.count, 1U);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.decal_count, 0U);
    assert_int_equal(command_history_redo(&h, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.decals[1].id, 51U);
    assert_int_equal(command_history_undo(&h, &doc), CMD_RESULT_OK);
    command_history_destroy(&h);
    command_history_init(&h, doc.current_state);
    g_fail_realloc = 1;
    command_history_set_allocator_for_test(
        passthrough_alloc, failing_realloc, passthrough_free);
    assert_int_equal(command_history_insert_decals(
        &h, &doc, decals, 2U), CMD_RESULT_OUT_OF_MEMORY);
    g_fail_realloc = 0;
    command_history_reset_allocator_for_test();
    assert_int_equal(doc.next_instance_id, 52U);
    assert_int_equal(doc.decal_count, 0U);
    decals[1].width = 0.0;
    assert_int_equal(command_history_insert_decals(
        &h, &doc, decals, 2U), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(doc.next_instance_id, 52U);
    assert_int_equal(doc.decal_count, 0U);
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static void test_history_memory_limit_is_bounded_and_atomic(void **state) {
    SceneDocument doc;
    CommandHistory h;
    CommandResult result = CMD_RESULT_OK;
    size_t accepted = 0U;
    double before;
    (void)state;
    load_fixture(&doc);
    command_history_init(&h, doc.current_state);
    while (accepted < 50000U) {
        double value = (accepted & 1U) == 0U ? 0.25 : 0.75;
        before = scene_document_get_ambient_intensity(&doc);
        result = command_history_set_ambient_intensity(&h, &doc, value);
        if (result == CMD_RESULT_HISTORY_LIMIT) {
            assert_true(scene_document_get_ambient_intensity(&doc) == before);
            break;
        }
        assert_int_equal(result, CMD_RESULT_OK);
        assert_true(command_history_retained_bytes(&h) <=
                    COMMAND_HISTORY_MAX_RETAINED_BYTES);
        accepted++;
    }
    assert_int_equal(result, CMD_RESULT_HISTORY_LIMIT);
    assert_true(accepted > 100U);
    assert_int_equal(h.count, accepted);
    assert_int_equal(h.cursor, accepted);
    assert_true(command_history_retained_bytes(&h) <=
                COMMAND_HISTORY_MAX_RETAINED_BYTES);
    command_history_destroy(&h);
    scene_document_destroy(&doc);
}

static OpticalExtension optical_opacity(uint8_t value) {
    OpticalExtension extension = {0};
    extension.override_mask = OPTICAL_OVERRIDE_OPACITY;
    extension.opacity = value;
    return extension;
}

static void test_optical_material_command_undo_redo_and_inherit(void **state) {
    SceneDocument doc;
    CommandHistory history;
    OpticalExtension value = optical_opacity(96U);
    OpticalExtension inherited = {0};
    OpticalExtension actual;
    uint32_t generation;
    (void)state;
    load_fixture(&doc);
    command_history_init(&history, doc.current_state);
    generation = doc.optical_generation;

    assert_int_equal(command_history_set_optical_material_extension(
        &history, &doc, 12U, &value), CMD_RESULT_OK);
    assert_true(doc.optical_generation != generation);
    assert_true(scene_document_get_optical_material_extension(&doc, 12U, &actual));
    assert_memory_equal(&actual, &value, sizeof(value));
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_material_extension(&doc, 12U, &actual));
    assert_memory_equal(&actual, &inherited, sizeof(inherited));
    assert_int_equal(command_history_redo(&history, &doc), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_material_extension(&doc, 12U, &actual));
    assert_memory_equal(&actual, &value, sizeof(value));
    assert_int_equal(command_history_set_optical_material_extension(
        &history, &doc, 12U, &inherited), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_material_extension(&doc, 12U, &actual));
    assert_int_equal(actual.override_mask, 0U);
    {
        OpticalRuntimeView view;
        uint32_t view_generation;
        assert_false(scene_document_get_optical_view(
            &doc, &view, &view_generation));
    }
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_material_extension(&doc, 12U, &actual));
    assert_memory_equal(&actual, &value, sizeof(value));

    command_history_destroy(&history);
    scene_document_destroy(&doc);
}

static void test_sprite_set_insert_remove_undo_redo_and_capacity(void **state) {
    SceneDocument doc;
    CommandHistory history;
    SceneSpriteInstance prototype = {
        .asset = {SCENE_ASSET_KIND_SPRITE_PATTERN, 7U}, .x = 1.5, .y = 1.5
    };
    SceneSpriteInstance changed;
    SceneInstanceId id = 0U;
    (void)state;
    load_fixture(&doc);
    doc.next_instance_id = 40U;
    command_history_init(&history, doc.current_state);
    assert_int_equal(command_history_insert_sprite(
        &history, &doc, &prototype, &id), CMD_RESULT_OK);
    assert_int_equal(id, 40U);
    assert_int_equal(doc.sprite_count, 1U);
    assert_int_equal(doc.next_instance_id, 41U);
    changed = *scene_document_find_sprite(&doc, id);
    changed.x = 1.75;
    assert_int_equal(command_history_set_sprite(
        &history, &doc, id, &changed), CMD_RESULT_OK);
    assert_true(scene_document_find_sprite(&doc, id)->x == 1.75);
    assert_int_equal(command_history_remove_sprite(
        &history, &doc, id), CMD_RESULT_OK);
    assert_int_equal(doc.sprite_count, 0U);
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_true(scene_document_find_sprite(&doc, id)->x == 1.75);
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_true(scene_document_find_sprite(&doc, id)->x == 1.5);
    assert_int_equal(command_history_redo(&history, &doc), CMD_RESULT_OK);
    assert_true(scene_document_find_sprite(&doc, id)->x == 1.75);
    command_history_destroy(&history);
    scene_document_destroy(&doc);

    load_fixture(&doc);
    command_history_init(&history, doc.current_state);
    doc.next_instance_id = 50U;
    doc.sprites = calloc(SCENE_MAX_SPRITES, sizeof(*doc.sprites));
    assert_non_null(doc.sprites);
    doc.sprite_count = doc.sprite_capacity = SCENE_MAX_SPRITES;
    {
        size_t before = history.count;
        assert_int_equal(command_history_insert_sprite(
            &history, &doc, &prototype, &id), CMD_RESULT_INVALID_TARGET);
        assert_int_equal(doc.next_instance_id, 50U);
        assert_int_equal(history.count, before);
    }
    command_history_destroy(&history);
    scene_document_destroy(&doc);
}

static void test_trigger_set_insert_remove_undo_redo(void **state) {
    SceneDocument doc;
    CommandHistory history;
    SceneTrigger prototype = {.min_x = 1.0, .min_y = 1.0, .max_x = 2.0,
        .max_y = 2.0, .condition = SCENE_TRIGGER_CONDITION_ENTER_REGION,
        .action = SCENE_TRIGGER_ACTION_SET_FLAG, .flag_id = 1U, .flag_value = true};
    SceneTrigger changed;
    SceneInstanceId id = 0U;
    (void)state;
    load_fixture(&doc);
    doc.next_instance_id = 40U;
    command_history_init(&history, doc.current_state);
    assert_int_equal(command_history_insert_trigger(&history, &doc, &prototype, &id),
                     CMD_RESULT_OK);
    assert_int_equal(id, 40U);
    changed = *scene_document_find_trigger(&doc, id);
    changed.flag_id = 2U;
    assert_int_equal(command_history_set_trigger(&history, &doc, id, &changed),
                     CMD_RESULT_OK);
    assert_int_equal(scene_document_find_trigger(&doc, id)->flag_id, 2U);
    assert_int_equal(command_history_remove_trigger(&history, &doc, id), CMD_RESULT_OK);
    assert_null(scene_document_find_trigger(&doc, id));
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_int_equal(scene_document_find_trigger(&doc, id)->flag_id, 2U);
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_int_equal(scene_document_find_trigger(&doc, id)->flag_id, 1U);
    assert_int_equal(command_history_redo(&history, &doc), CMD_RESULT_OK);
    assert_int_equal(scene_document_find_trigger(&doc, id)->flag_id, 2U);
    changed = *scene_document_find_trigger(&doc, id);
    changed.action = SCENE_TRIGGER_ACTION_EXIT_FLOW;
    changed.flag_id = 0U;
    changed.flag_value = false;
    memcpy(changed.flow_port, "exit", sizeof("exit"));
    assert_int_equal(command_history_set_trigger(&history, &doc, id, &changed),
                     CMD_RESULT_OK);
    prototype.action = SCENE_TRIGGER_ACTION_EXIT_FLOW;
    prototype.flag_id = 0U;
    prototype.flag_value = false;
    memcpy(prototype.flow_port, "exit", sizeof("exit"));
    {
        size_t history_count = history.count;
        size_t trigger_count = doc.trigger_count;
        SceneInstanceId next_id = doc.next_instance_id;
        assert_int_equal(command_history_insert_trigger(&history, &doc, &prototype, NULL),
                         CMD_RESULT_INVALID_TARGET);
        assert_int_equal(history.count, history_count);
        assert_int_equal(doc.trigger_count, trigger_count);
        assert_int_equal(doc.next_instance_id, next_id);
    }
    command_history_destroy(&history);
    scene_document_destroy(&doc);
}

static void test_object_set_insert_remove_undo_redo(void **state) {
    SceneDocument doc;
    CommandHistory history;
    SceneObjectInstance prototype = {.asset = {SCENE_ASSET_KIND_OBJECT, 1U},
        .x = 1.5, .y = 1.5, .front_direction = 0.0};
    SceneObjectInstance changed;
    SceneInstanceId id = 0U;
    (void)state;
    load_fixture(&doc);
    doc.next_instance_id = 60U;
    command_history_init(&history, doc.current_state);
    assert_int_equal(command_history_insert_object(&history, &doc, &prototype, &id),
                     CMD_RESULT_OK);
    assert_int_equal(id, 60U);
    changed = *scene_document_find_object(&doc, id);
    changed.front_direction = 1.0;
    assert_int_equal(command_history_set_object(&history, &doc, id, &changed),
                     CMD_RESULT_OK);
    assert_true(scene_document_find_object(&doc, id)->front_direction == 1.0);
    assert_int_equal(command_history_remove_object(&history, &doc, id), CMD_RESULT_OK);
    assert_null(scene_document_find_object(&doc, id));
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_non_null(scene_document_find_object(&doc, id));
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_true(scene_document_find_object(&doc, id)->front_direction == 0.0);
    command_history_destroy(&history);
    scene_document_destroy(&doc);
}

static void test_referenced_light_removal_is_blocked(void **state) {
    SceneDocument doc;
    CommandHistory history;
    SceneTrigger trigger = {.id = 20U, .min_x = 1.0, .min_y = 1.0,
        .max_x = 2.0, .max_y = 2.0,
        .condition = SCENE_TRIGGER_CONDITION_ENTER_REGION,
        .action = SCENE_TRIGGER_ACTION_TOGGLE_LIGHT, .target_id = 11U};
    (void)state;
    load_fixture(&doc);
    add_two_lights(&doc);
    assert_true(scene_document_internal_insert_trigger(&doc, 0U, &trigger));
    command_history_init(&history, doc.current_state);
    assert_int_equal(command_history_remove_light(&history, &doc, 11U),
                     CMD_RESULT_TRIGGER_REFERENCE_BLOCKED);
    assert_non_null(scene_document_find_light(&doc, 11U));
    assert_int_equal(history.count, 0U);
    {
        EditorMutationRequest collision = {0};
        collision.type = EDITOR_MUTATION_INSERT_LIGHT;
        collision.data.insert_light.value = doc.lights[0];
        collision.data.insert_light.value.id = 20U;
        assert_int_equal(command_history_execute_group(
            &history, &doc, &collision, 1U), CMD_RESULT_INVALID_TARGET);
    }
    command_history_destroy(&history);
    scene_document_destroy(&doc);
}

static void test_optical_cell_sparse_order_removal_and_allocation_failure(void **state) {
    SceneDocument doc;
    CommandHistory history;
    OpticalExtension first = optical_opacity(64U);
    OpticalExtension second = optical_opacity(128U);
    OpticalExtension inherited = {0};
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_state;
    (void)state;
    load_fixture(&doc);
    command_history_init(&history, doc.current_state);

    assert_int_equal(command_history_set_optical_cell_extension(
        &history, &doc, 3U, &first), CMD_RESULT_OK);
    assert_int_equal(command_history_set_optical_cell_extension(
        &history, &doc, 1U, &second), CMD_RESULT_OK);
    assert_int_equal(doc.optical_cell_override_count, 2U);
    assert_int_equal(doc.optical_cell_overrides[0].cell_index, 1U);
    assert_int_equal(doc.optical_cell_overrides[1].cell_index, 3U);
    assert_int_equal(command_history_set_optical_cell_extension(
        &history, &doc, 1U, &inherited), CMD_RESULT_OK);
    assert_int_equal(doc.optical_cell_override_count, 1U);
    assert_int_equal(doc.optical_cell_overrides[0].cell_index, 3U);
    g_fail_optical_realloc = 1;
    scene_document_set_optical_allocator_for_test(failing_optical_realloc);
    assert_int_equal(command_history_undo(&history, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.optical_cell_override_count, 2U);
    assert_int_equal(command_history_redo(&history, &doc), CMD_RESULT_OK);
    assert_int_equal(doc.optical_cell_override_count, 1U);
    old_count = history.count;
    old_cursor = history.cursor;
    old_state = doc.current_state;
    assert_int_equal(command_history_set_optical_material_extension(
        &history, &doc, UINT16_MAX, &first), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(history.count, old_count);
    assert_int_equal(history.cursor, old_cursor);
    assert_int_equal(doc.current_state, old_state);
    g_fail_optical_realloc = 0;
    scene_document_reset_optical_allocator_for_test();

    command_history_destroy(&history);
    scene_document_destroy(&doc);
}

static void test_optical_command_invalid_values_are_atomic(void **state) {
    SceneDocument doc;
    CommandHistory history;
    OpticalExtension invalid = optical_opacity(1U);
    OpticalExtension value = optical_opacity(1U);
    (void)state;
    load_fixture(&doc);
    command_history_init(&history, doc.current_state);
    invalid.override_mask |= UINT8_C(0x80);
    assert_int_equal(command_history_set_optical_material_extension(
        &history, &doc, 1U, &invalid), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(command_history_set_optical_cell_extension(
        &history, &doc, 4U, &value), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(history.count, 0U);
    assert_int_equal(doc.optical_cell_override_count, 0U);
    command_history_destroy(&history);
    scene_document_destroy(&doc);
}

/* ===================================================================
 *  Entry
 * =================================================================== */

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_init_lazy_no_alloc),
        cmocka_unit_test(test_first_command_states),
        cmocka_unit_test(test_undo_first_restores_state_one),
        cmocka_unit_test(test_redo_restores_new_material),
        cmocka_unit_test(test_no_change_assignment),
        cmocka_unit_test(test_invalid_coordinates),
        cmocka_unit_test(test_empty_cell_is_not_a_wall_target),
        cmocka_unit_test(test_undo_at_zero),
        cmocka_unit_test(test_redo_at_count),
        cmocka_unit_test(test_execute_after_undo_discards_redo),
        cmocka_unit_test(test_discarded_state_ids_never_reused),
        cmocka_unit_test(test_undo_to_saved_reports_clean),
        cmocka_unit_test(test_redo_away_from_saved_reports_dirty),
        cmocka_unit_test(test_save_after_undo_marks_historical_clean),
        cmocka_unit_test(test_allocation_failure_unchanged),
        cmocka_unit_test(test_state_id_exhaustion),
        cmocka_unit_test(test_multiple_undo_redo_chain),
        cmocka_unit_test(test_light_command_undo_redo_and_no_change),
        cmocka_unit_test(test_group_is_one_atomic_undo_step),
        cmocka_unit_test(test_group_validation_and_oom_leave_state_unchanged),
        cmocka_unit_test(test_undo_failure_rolls_back_partial_group),
        cmocka_unit_test(test_redo_failure_rolls_back_partial_group),
        cmocka_unit_test(test_typed_surfaces_restore_exactly),
        cmocka_unit_test(test_wall_material_never_changes_occupancy),
        cmocka_unit_test(test_ambient_command_range_and_history),
        cmocka_unit_test(test_vertical_and_movement_commands_undo_redo_and_validate),
        cmocka_unit_test(test_place_remove_preserve_latent_surfaces),
        cmocka_unit_test(test_east_edge_growth_shrink_undo_redo_and_content_guard),
        cmocka_unit_test(test_construction_spawn_player_and_attachment_safety),
        cmocka_unit_test(test_surface_group_duplicate_and_oom_are_atomic),
        cmocka_unit_test(test_undo_restores_missing_material_and_repair_state),
        cmocka_unit_test(test_light_insert_remove_undo_redo_stable_ids_and_order),
        cmocka_unit_test(test_light_insert_failures_do_not_consume_id),
        cmocka_unit_test(test_mixed_set_remove_light_target_is_rejected_atomically),
        cmocka_unit_test(test_decal_set_insert_remove_undo_redo_stable_order),
        cmocka_unit_test(test_decal_insert_failure_does_not_consume_id),
        cmocka_unit_test(test_decal_batch_insert_is_one_step_and_rolls_back_ids),
        cmocka_unit_test(test_history_memory_limit_is_bounded_and_atomic),
        cmocka_unit_test(test_sprite_set_insert_remove_undo_redo_and_capacity),
        cmocka_unit_test(test_trigger_set_insert_remove_undo_redo),
        cmocka_unit_test(test_object_set_insert_remove_undo_redo),
        cmocka_unit_test(test_referenced_light_removal_is_blocked),
        cmocka_unit_test(test_optical_material_command_undo_redo_and_inherit),
        cmocka_unit_test(test_optical_cell_sparse_order_removal_and_allocation_failure),
        cmocka_unit_test(test_optical_command_invalid_values_are_atomic),
    };
    return cmocka_run_group_tests(tests, group_setup, group_teardown);
}
