/**
 * test_unified_editor.c — Unified editor controller (Phases 4–5)
 *
 * Phase 4: init/destroy, load, mode toggle, hover, select, Escape hierarchy.
 * Phase 5: material validation, apply via command history, undo/redo/save,
 *          picker navigation, unsaveable ID reporting.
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
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define test_mkdir(path) _mkdir(path)
#else
#define test_mkdir(path) mkdir(path, 0700)
#endif
#include <unistd.h>

#include "../src/unified_editor.h"
#include "../src/ui_editor_presentation.h"
#include "../src/unified_editor_test.h"
#include "../src/ui_app_theme_adapter.h"
#include "../src/ui_theme.h"
#include "../src/unified_editor_internal.h"
#include "../src/asset_refresh.h"

/* Editor behavior tests use the production logical viewport height. */
#define unified_editor_update(editor, input, camera, delta) \
    unified_editor_update((editor), (input), (camera), (delta), 160, 40)
#include "../src/assets.h"
#include "../src/camera.h"
#include "../src/config.h"
#include "../src/math.h"

/* ===================================================================
 *  Temp helpers
 * =================================================================== */

static char g_tmpdir[] = "build/tsg_unified_ed_XXXXXX";
static int g_tmpdir_ready = 0;

static int make_tmpdir(void) {
    memcpy(g_tmpdir, "build/tsg_unified_ed_XXXXXX", sizeof("build/tsg_unified_ed_XXXXXX"));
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
    if (fclose(fp) != 0) return -1;
    return 0;
}

static int read_text_file(const char *path, char *out, size_t out_sz) {
    FILE *fp = fopen(path, "rb");
    size_t n;
    if (!fp) return -1;
    n = fread(out, 1, out_sz - 1, fp);
    out[n] = '\0';
    fclose(fp);
    return 0;
}

static void assert_save_committed(SceneSaveResult result) {
    assert_true(result == SCENE_SAVE_OK ||
                result == SCENE_SAVE_OK_DURABILITY_WARNING);
}

static void assert_saved_status(EditorStatus status) {
    assert_true(status == EDITOR_STATUS_SAVED ||
                status == EDITOR_STATUS_DURABILITY_WARNING);
}

static void assert_sprite_saved_status(EditorStatus status) {
    assert_true(status == EDITOR_STATUS_SPRITE_PATTERN_SAVED ||
                status == EDITOR_STATUS_DURABILITY_WARNING);
}

static void assert_flow_save_committed(FlowDocumentResult result) {
    assert_true(result == FLOW_DOCUMENT_OK ||
                result == FLOW_DOCUMENT_OK_DURABILITY_WARNING);
}

static void rm_rf_tmpdir(void) {
    if (!g_tmpdir_ready) return;
    char path[512];
    path_in_tmpdir(path, sizeof(path), "map.txt");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "bad.txt");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "map_saved.txt");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "a_current.txt");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "b_target.txt");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "r2_legacy.txt");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "r2_native.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "r2_saved.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "native_with_content.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "decal_shortlist.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "light_pick.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "new_interactive.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "import_interactive.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "dirty_saved.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "shortcut_saved.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "exit_saved.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "phase6_saved.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "open_a.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "open_b.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "r8_i5.tscene");
    remove(path);
    path_in_tmpdir(path, sizeof(path), "game.flow");
    remove(path);
    rmdir(g_tmpdir);
    g_tmpdir_ready = 0;
}

/* 5x5: open center, wall on east edge at (4,2) material 1 */
static const char *VALID_MAP =
    "00000\n"
    "00000\n"
    "00001\n"
    "00000\n"
    "00000\n";

static const char *SECOND_MAP =
    "222\n"
    "202\n"
    "222\n";

static const char *NATIVE_SCENE =
    "scene_type = terminal_scene\nscene_version = 3\nname = \"workflow\"\n"
    "width = 3\nheight = 3\norigin_x = 0\norigin_y = 0\n"
    "next_instance_id = 1\nambient_intensity = 0.25\n"
    "spawn = 1.5,1.5,0\neast_growth = -\nsouth_growth = -\n\n"
    "[occupancy]\n1 1 1\n1 0 1\n1 1 1\n\n"
    "[wall_materials]\n001 001 001\n001 001 001\n001 001 001\n\n"
    "[floor_materials]\n001 001 001\n001 001 001\n001 001 001\n\n"
    "[ceiling_materials]\n001 001 001\n001 001 001\n001 001 001\n";


static const char *NATIVE_SCENE_WITH_PICKABLE_LIGHT =
    "scene_type = terminal_scene\nscene_version = 3\nname = \"light_pick\"\n"
    "width = 5\nheight = 5\norigin_x = 0\norigin_y = 0\n"
    "next_instance_id = 12\nambient_intensity = 0.2\n"
    "spawn = 1.5,2.5,0\neast_growth = -\nsouth_growth = -\n\n"
    "[occupancy]\n1 1 1 1 1\n1 0 0 0 1\n1 0 0 0 1\n"
    "1 0 0 0 1\n1 1 1 1 1\n\n"
    "[wall_materials]\n001 001 001 001 001\n001 001 001 001 001\n"
    "001 001 001 001 001\n001 001 001 001 001\n001 001 001 001 001\n\n"
    "[floor_materials]\n001 001 001 001 001\n001 001 001 001 001\n"
    "001 001 001 001 001\n001 001 001 001 001\n001 001 001 001 001\n\n"
    "[ceiling_materials]\n001 001 001 001 001\n001 001 001 001 001\n"
    "001 001 001 001 001\n001 001 001 001 001\n001 001 001 001 001\n\n"
    "[light 11]\nposition = 2.5,2.5\n"
    "color = 255,255,255,255\nintensity = 1\nradius = 3\n";

static const char *NATIVE_SCENE_WITH_CONTENT =
    "scene_type = terminal_scene\nscene_version = 3\nname = \"content\"\n"
    "width = 3\nheight = 3\norigin_x = 0\norigin_y = 0\n"
    "next_instance_id = 3\nambient_intensity = 0.3\n"
    "spawn = 1.5,1.5,0\neast_growth = -\nsouth_growth = -\n\n"
    "[occupancy]\n1 1 1\n1 0 1\n1 1 1\n\n"
    "[wall_materials]\n001 001 001\n001 001 001\n001 001 001\n\n"
    "[floor_materials]\n001 001 001\n001 001 001\n001 001 001\n\n"
    "[ceiling_materials]\n001 001 001\n001 001 001\n001 001 001\n\n"
    "[light 1]\n"
    "position = 1.5,1.5\n"
    "color = 255,255,255,255\n"
    "intensity = 1\n"
    "radius = 4\n\n"
    "[decal_instance 2]\n"
    "asset_kind = decal_pattern\n"
    "asset_id = 6\n"
    "surface = floor\n"
    "position = 1.5,1.5,0\n"
    "size = 0.5,0.5\n"
    "glyph_step = 0,0\n"
    "depth = 0.1\n"
    "rotation = 0\n";

static const char *NATIVE_SCENE_WITH_DECAL_SHORTLIST =
    "scene_type = terminal_scene\nscene_version = 3\nname = \"decals\"\n"
    "width = 3\nheight = 3\norigin_x = 0\norigin_y = 0\n"
    "next_instance_id = 5\nambient_intensity = 0.3\n"
    "spawn = 1.5,1.5,0\neast_growth = -\nsouth_growth = -\n\n"
    "[occupancy]\n1 1 1\n1 0 1\n1 1 1\n\n"
    "[wall_materials]\n001 001 001\n001 001 001\n001 001 001\n\n"
    "[floor_materials]\n001 001 001\n001 001 001\n001 001 001\n\n"
    "[ceiling_materials]\n001 001 001\n001 001 001\n001 001 001\n\n"
    "[decal_instance 2]\nasset_kind = decal_pattern\nasset_id = 50000\n"
    "surface = floor\nposition = 1.5,1.5,0\nsize = 1,1\n"
    "glyph_step = 0,0\ndepth = 0\nrotation = 0\n\n"
    "[decal_instance 3]\nasset_kind = decal_pattern\nasset_id = 6\n"
    "surface = floor\nposition = 1.5,1.5,0\nsize = 1,1\n"
    "glyph_step = 0,0\ndepth = 0\nrotation = 0\n\n"
    "[decal_instance 4]\nasset_kind = decal_pattern\nasset_id = 6\n"
    "surface = ceiling\nposition = 1.5,1.5,0\nsize = 1,1\n"
    "glyph_step = 0,0\ndepth = 0\nrotation = 0\n";

static AssetRegistry g_assets;

static void mark_material_loaded(int id, const char *name) {
    g_assets.materials[id].id = id;
    snprintf(g_assets.material_names[id],
             sizeof(g_assets.material_names[id]),
             "%s", name);
}

static void restore_baseline_assets(void) {
    PatternCell cell = {'A', 1};
    asset_registry_clear(&g_assets);
    assert_true(asset_registry_init(&g_assets));
    mark_material_loaded(1, "mat1");
    mark_material_loaded(2, "mat2");
    mark_material_loaded(12, "mat12");
    g_assets.material_count = 3U;
    assert_true(asset_registry_set_decal_pattern(&g_assets, 6, 1, 1, &cell));
}

static int group_setup(void **state) {
    (void)state;
    config_init_defaults();
    if (make_tmpdir() != 0) return -1;
    memset(&g_assets, 0, sizeof(g_assets));
    restore_baseline_assets();
    return 0;
}

static int group_teardown(void **state) {
    (void)state;
    rm_rf_tmpdir();
    return 0;
}

static void zero_input(InputState *in) {
    memset(in, 0, sizeof(*in));
}

static void select_east_wall(UnifiedEditorState *ed) {
    ed->selection.type = SELECTION_WALL_FACE;
    ed->selection.value.wall_face.map_x = 4;
    ed->selection.value.wall_face.map_y = 2;
    ed->selection.value.wall_face.face = WALL_FACE_WEST;
    ed->inspector_open = true;
    ed->inspector_kind = EDITOR_INSPECTOR_WALL_MATERIAL;
}

static void select_native_east_wall(UnifiedEditorState *ed) {
    ed->selection.type = SELECTION_WALL_FACE;
    ed->selection.value.wall_face.map_x = 2;
    ed->selection.value.wall_face.map_y = 1;
    ed->selection.value.wall_face.face = WALL_FACE_WEST;
    ed->inspector_open = true;
    ed->inspector_kind = EDITOR_INSPECTOR_WALL_MATERIAL;
}

static MaterialId wall_mat(const UnifiedEditorState *ed) {
    MaterialId mat = 0;
    WallMaterialRef ref =
        editor_wall_face_to_material_ref(ed->selection.value.wall_face);
    scene_document_get_wall_material(&ed->document, ref, &mat);
    return mat;
}

static MaterialId east_wall_mat(const UnifiedEditorState *ed) {
    MaterialId mat = 0;
    WallMaterialRef ref = {4, 2};

    scene_document_get_wall_material(&ed->document, ref, &mat);
    return mat;
}

static bool grid_contains_text(const Grid *grid, const char *text) {
    size_t text_len;

    if (!grid || !text) return false;
    text_len = strlen(text);
    if (text_len == 0 || text_len > (size_t)grid->width) return false;

    for (int y = 0; y < grid->height; y++) {
        for (int x = 0; x <= grid->width - (int)text_len; x++) {
            size_t i;
            for (i = 0; i < text_len; i++) {
                if (grid->cells[y * grid->width + x + (int)i].glyph !=
                    (uint8_t)text[i]) {
                    break;
                }
            }
            if (i == text_len) return true;
        }
    }
    return false;
}

/* The edit-mode submenus are panels in the corner of the frame, not pause menus: they
   own a bed in the corner and leave the world the rest of the frame. The bed is black,
   so the panel reads as a darker area of the frame without any border being drawn for
   it -- the material froths where the panel ends. Locks the placement (column 1, bed
   from row 4), that the panel is bounded, and the identity: no cell of the panel
   carries a hue outside black, white and the primaries (2026-10-13 direction). */
static bool cell_has_colour(const Cell *cell, uint8_t r, uint8_t g, uint8_t b) {
    return cell->fg.r == r && cell->fg.g == g && cell->fg.b == b;
}

static void assert_corner_panel(const Grid *grid) {
    const uint8_t canvas[3] = {0x05U, 0x08U, 0x0aU};
    int top = -1;
    int bottom = -1;
    int y;
    assert_true(grid->width > 8);
    /* The bed is the run of cleared cells that starts at column 1: the material's
       splash may paint a cell or two past the panel, so a row only counts as bed when
       the whole left edge of it is the panel's. */
    for (y = 4; y < grid->height; y++) {
        int cleared = 0;
        int x;
        for (x = 1; x < 9; x++) {
            const Cell *cell = &grid->cells[y * grid->width + x];
            if (cell->bg.r != canvas[0] || cell->bg.g != canvas[1] ||
                cell->bg.b != canvas[2])
                break;
            cleared++;
        }
        if (cleared == 8) {
            if (top < 0) top = y;
            bottom = y;
        }
    }
    assert_int_equal(top, 4);
    assert_true(bottom > top);
    /* The panel is bounded: it never becomes the whole frame, so the world keeps rows of
       its own. (The editor's frame is 160 rows high and the panel fits inside it; these
       tests render into 30 and 40, so a long list can reach the foot of the fixture.) */
    assert_true(bottom - top + 1 < grid->height);
    for (y = top; y <= bottom; y++) {
        int x;
        for (x = 1; x < grid->width; x++) {
            const Cell *cell = &grid->cells[y * grid->width + x];
            /* Every cell the panel painted carries a glyph, never a zero: the editor
               layer is copied cell by cell and a zero glyph is skipped as "nothing
               here", so a zero-glyph bed would not reach the frame at all. */
            if (cell->bg.r == canvas[0] && cell->bg.g == canvas[1] &&
                cell->bg.b == canvas[2])
                assert_true(cell->glyph != 0U);
            /* Not the editor interface's faint blue-grey border, not its warning
               yellow, not the mint it used to mark focus with. */
            assert_false(cell_has_colour(cell, 0x64U, 0x75U, 0x7cU));
            assert_false(cell_has_colour(cell, 0xffU, 0xd1U, 0x66U));
            assert_false(cell_has_colour(cell, 0xa8U, 0xffU, 0xe1U));
        }
    }
}

static bool grid_find_text(const Grid *grid, const char *text, int *out_x,
                           int *out_y);

/* The panel's body is not flat black: the material draws the swell across it as a dark
   ripple, so some cell inside the panel carries a mark in a dark shade of the fabric's
   own neutral (owner direction, 2026-10-13: "lets keep it dark and have it ripple out
   radially from the middle using darker colors"). Counts only marks that are darker than
   any text or foam, so it fails if the ripple stops being drawn. */
static void assert_panel_body_ripples(const Grid *grid) {
    int marks = 0;
    int y;
    for (y = 4; y < grid->height; y++) {
        int x;
        for (x = 1; x < grid->width; x++) {
            const Cell *cell = &grid->cells[y * grid->width + x];
            if (cell->glyph == 0U || cell->glyph == ' ') continue;
            if (cell->fg.r > 0x08U && cell->fg.r < 0x50U && cell->fg.g < 0x60U &&
                cell->fg.b < 0x60U)
                marks++;
        }
    }
    assert_true(marks > 0);
}

/* True for a cell foreground that is one of the identity's three additive primaries: the
   shared chromatic chase, and the only colour a moving frame carries. */
static bool is_primary_colour(SDL_Color colour) {
    const uint8_t high = 0x60U;
    if (colour.r >= high && colour.g <= high && colour.b <= high) return true;
    if (colour.g >= high && colour.r <= high && colour.b <= high) return true;
    if (colour.b >= high && colour.r <= high && colour.g <= high) return true;
    return false;
}

/* Count the panel's focus frames and how many of them carry a chase, so "exactly one
   indicator moves" can be checked while a submenu is open: a frame is a '+' corner with
   another two rows below it and a run of '-' between them, which is the shape the shared
   perimeter draws around one entry. */
static int count_frames_with_band(const Grid *grid, int *out_frames) {
    int frames = 0;
    int moving = 0;
    int y;
    for (y = 4; y + 2 < grid->height; y++) {
        int x;
        for (x = 1; x + 1 < grid->width; x++) {
            int last_dash = x;
            int right;
            bool band = false;
            int i;
            if (grid->cells[y * grid->width + x].glyph != '+') continue;
            if (grid->cells[(y + 2) * grid->width + x].glyph != '+') continue;
            /* The frame's top edge runs right to its far corner. */
            while (last_dash + 1 < grid->width &&
                   grid->cells[y * grid->width + last_dash + 1].glyph == '-')
                last_dash++;
            right = last_dash + 1;
            if (right >= grid->width) continue;
            if (grid->cells[y * grid->width + right].glyph != '+') continue;
            if (grid->cells[(y + 2) * grid->width + right].glyph != '+') continue;
            frames++;
            for (i = 0; i < 3 && !band; i++) {
                int j;
                for (j = 0; j <= right - x; j++) {
                    const Cell *cell = &grid->cells[(y + i) * grid->width + x + j];
                    if (cell->glyph == 0U) continue;
                    if (is_primary_colour(cell->fg)) {
                        band = true;
                        break;
                    }
                }
            }
            if (band) moving++;
        }
    }
    *out_frames = frames;
    return moving;
}

/* Cells of one rectangle whose foreground is one of the material's additive primaries: the
   material's own colour, which may never appear on the sprite painter's canvas. */
static int count_material_cells_in_box(const Grid *grid, int box_x, int box_y,
                                       int columns, int rows) {
    int count = 0;
    int y;
    for (y = box_y; y < box_y + rows; y++) {
        int x;
        if (y < 0 || y >= grid->height) continue;
        for (x = box_x; x < box_x + columns; x++) {
            const Cell *cell;
            if (x < 0 || x >= grid->width) continue;
            cell = &grid->cells[y * grid->width + x];
            if (cell->glyph == 0U) continue;
            if (is_primary_colour(cell->fg)) count++;
        }
    }
    return count;
}

/* How far a detail sits from the left edge of its label in the panel. The panel aligns
   its details in one column, so this is the same number for every entry however long
   the labels are -- which is what the panel was rebuilt to get right. */
static int panel_detail_offset(const Grid *grid, const char *label,
                               const char *detail) {
    int label_x = 0;
    int label_y = 0;
    int detail_x = 0;
    int detail_y = 0;
    assert_true(grid_find_text(grid, label, &label_x, &label_y));
    assert_true(grid_find_text(grid, detail, &detail_x, &detail_y));
    assert_int_equal(label_y, detail_y);
    assert_true(detail_x > label_x);
    return detail_x - label_x;
}

static bool grid_find_text(const Grid *grid, const char *text,
                           int *out_x, int *out_y) {
    size_t text_len;
    int y;
    int x;
    if (!grid || !text) return false;
    text_len = strlen(text);
    if (text_len == 0U || text_len > (size_t)grid->width) return false;
    for (y = 0; y < grid->height; y++) {
        for (x = 0; x <= grid->width - (int)text_len; x++) {
            size_t i;
            for (i = 0U; i < text_len; i++) {
                if (grid->cells[y * grid->width + x + (int)i].glyph !=
                    (uint8_t)text[i]) break;
            }
            if (i == text_len) {
                if (out_x) *out_x = x;
                if (out_y) *out_y = y;
                return true;
            }
        }
    }
    return false;
}

static int load_editor(UnifiedEditorState *ed, const char *name) {
    char path[512];
    path_in_tmpdir(path, sizeof(path), name);
    if (write_text_file(path, VALID_MAP) != 0) return -1;
    if (!unified_editor_init(ed, &g_assets)) return -1;
    if (unified_editor_load_scene(ed, path) != SCENE_LOAD_OK) {
        unified_editor_destroy(ed);
        return -1;
    }
    return 0;
}

static EditorInputConsumption update_with(
    UnifiedEditorState *ed,
    Camera *cam,
    InputState *in
) {
    return unified_editor_update(ed, in, cam, 0.016);
}

static void set_horizontal_hover(
    UnifiedEditorState *ed, SelectionType type, int map_x, int map_y
) {
    ed->hover.valid = true;
    ed->hover.target.type = type;
    ed->hover.target.value.horizontal = (HorizontalSurfaceRef){map_x, map_y};
}

static void set_wall_hover(
    UnifiedEditorState *ed, int map_x, int map_y, WallFace face
) {
    ed->hover.valid = true;
    ed->hover.target.type = SELECTION_WALL_FACE;
    ed->hover.target.value.wall_face = (WallFaceRef){map_x, map_y, face};
}

static void set_scene_root(UnifiedEditorState *ed, const char *root) {
    free(ed->scene_root);
    ed->scene_root = strdup(root);
    assert_non_null(ed->scene_root);
}

static void enter_save_name_and_confirm(UnifiedEditorState *ed, Camera *cam,
                                        const char *name) {
    InputState in;

    assert_int_equal(ed->modal, EDITOR_MENU_SAVE);
    zero_input(&in);
    snprintf(in.text_input, sizeof(in.text_input), "%s", name);
    in.text_input_len = (int)strlen(in.text_input);
    update_with(ed, cam, &in);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(ed, cam, &in);
}

static int prepare_catalog_maps(char *first, size_t first_size,
                                char *second, size_t second_size) {
    path_in_tmpdir(first, first_size, "a_current.txt");
    path_in_tmpdir(second, second_size, "b_target.txt");
    if (write_text_file(first, VALID_MAP) != 0) return -1;
    if (write_text_file(second, SECOND_MAP) != 0) return -1;
    return 0;
}

static bool colour_is_one_of(const SDL_Color *colour, const SDL_Color *roles,
                             size_t role_count) {
    size_t i;
    for (i = 0U; i < role_count; i++) {
        if (colour->r == roles[i].r && colour->g == roles[i].g &&
            colour->b == roles[i].b && colour->a == roles[i].a)
            return true;
    }
    return false;
}

/* True when a colour is one of the theme's role values or one of the additive
   decorative material tokens: the allowed sources for any editor-interface
   colour (§2, §3.1, §5.2 rejection 2). */
static bool colour_is_token(UiThemeColor colour) {
    const UiThemePalette *palette = &ui_theme_provisional_tokens()->palette;
    const UiThemeColor *material = ui_theme_material_palette();
    const UiThemeColor *roles[16];
    size_t count = 0U;
    size_t i;

    roles[count++] = &palette->canvas;
    roles[count++] = &palette->panel;
    roles[count++] = &palette->elevated;
    roles[count++] = &palette->text_primary;
    roles[count++] = &palette->text_secondary;
    roles[count++] = &palette->border;
    roles[count++] = &palette->accent;
    roles[count++] = &palette->focus;
    roles[count++] = &palette->selection_background;
    roles[count++] = &palette->disabled_text;
    roles[count++] = &palette->disabled_background;
    roles[count++] = &palette->warning;
    roles[count++] = &palette->error;
    roles[count++] = &palette->success;
    roles[count++] = &palette->destructive;
    roles[count++] = &palette->editor_selection;
    for (i = 0U; i < count; i++) {
        if (colour.red == roles[i]->red && colour.green == roles[i]->green &&
            colour.blue == roles[i]->blue && colour.alpha == roles[i]->alpha)
            return true;
    }
    for (i = 0U; i < UI_THEME_MATERIAL_COLOR_COUNT; i++) {
        if (colour.red == material[i].red && colour.green == material[i].green &&
            colour.blue == material[i].blue && colour.alpha == material[i].alpha)
            return true;
    }
    return false;
}

/* Mirrors the browser's content-fitted row count. */
static int ed_listed_rows(size_t total) {
    if (total == 0U) return 1;
    return total < 9U ? (int)total : 9;
}

/* The scene browser is a display surface laid out like an authored menu screen:
   the living-field material fills the display, the focused entry brightens and
   takes the shared focus perimeter, and every colour in it is a theme role or a
   material token. See docs/reviews/2026-10-08-editor-scene-browser.md. */
static void test_scene_browser_panel_is_palette_driven(void **state) {
    UnifiedEditorState ed;
    UiAppWorkbenchPalette palette;
    Grid *grid;
    char first[512];
    char second[512];
    const MapCatalogEntry *selected_entry;
    int listed;
    int block;
    int title_row;
    int first_row;
    int label_columns;
    int label_x;
    int hint_row;
    int row;
    int column;
    bool material = false;

    (void)state;
    assert_int_equal(prepare_catalog_maps(first, sizeof(first), second,
                                          sizeof(second)), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_begin_legacy_import(&ed, g_tmpdir),
                     MAP_CATALOG_OK);
    assert_true(ui_app_theme_workbench_palette(&palette));
    grid = grid_create(260, 160);
    assert_non_null(grid);

    /* The screen geometry the renderer uses. */
    listed = ed_listed_rows(ed.map_catalog.count);
    block = listed * 3;
    title_row = grid->height / 2 - (block + 4) / 2;
    first_row = title_row + 3;
    hint_row = title_row + block + 2;

    unified_editor_render_text_overlay(&ed, grid, 0.0, false);

    /* Title, count and hint are on the surface. */
    assert_true(grid_contains_text(grid, "IMPORT LEGACY MAP"));
    assert_true(grid_contains_text(grid, "Esc=cancel"));
    assert_memory_equal(&grid->cells[title_row * grid->width + 130 -
                                     (int)strlen("IMPORT LEGACY MAP") / 2].fg,
                        &palette.primary_text, sizeof(SDL_Color));

    /* The hint is part of the centred block, not a footer line: a display surface
       larger than the screen is centred and cropped by the compositor, so a hint
       authored at the surface's foot would be cut off. It must stay within the
       middle band with the title and the entries, centred on the hint row. */
    assert_true(hint_row < grid->height * 3 / 4);
    {
        const char *hint = "Up/Down  Enter=import  Ctrl+O=open  Esc=cancel";
        const int hint_x = 130 - (int)strlen(hint) / 2;
        int i;
        for (i = 0; hint[i] != '\0'; i++)
            assert_int_equal(grid->cells[hint_row * grid->width + hint_x + i].glyph,
                             (uint8_t)hint[i]);
        assert_memory_equal(&grid->cells[hint_row * grid->width + hint_x].fg,
                            &palette.secondary_text, sizeof(SDL_Color));
    }

    /* The focused entry brightens and takes the perimeter. At now_ms 0 the chase
       sits at the perimeter's first cells, so the bottom-right corner is the
       frame's own focus-coloured corner. */
    selected_entry = map_catalog_get(&ed.map_catalog, ed.map_chooser_index);
    assert_non_null(selected_entry);
    label_columns = (int)strlen(selected_entry->name) + 2;
    label_x = 130 - label_columns / 2;
    assert_memory_equal(&grid->cells[first_row * grid->width + 130 -
                                     (int)strlen(selected_entry->name) / 2].fg,
                        &palette.primary_text, sizeof(SDL_Color));
    assert_int_equal(grid->cells[(first_row + 1) * grid->width + label_x +
                                 label_columns].glyph, (uint8_t)'+');
    assert_memory_equal(&grid->cells[(first_row + 1) * grid->width + label_x +
                                     label_columns].fg,
                        &palette.focus, sizeof(SDL_Color));

    /* Every colour on the surface is a theme role or a material token, and the
       material is actually present. */
    for (row = 0; row < grid->height; row++) {
        for (column = 0; column < grid->width; column++) {
            const Cell *cell = &grid->cells[row * grid->width + column];
            /* Untouched cells are the empty frame; drawn cells must be tokens. */
            if (cell->glyph == 0U) continue;
            assert_true(colour_is_token((UiThemeColor){cell->fg.r, cell->fg.g,
                                                       cell->fg.b, cell->fg.a}));
            assert_true(colour_is_token((UiThemeColor){cell->bg.r, cell->bg.g,
                                                       cell->bg.b, cell->bg.a}));
            if (cell->glyph != ' ' &&
                !colour_is_one_of(&cell->fg, &palette.primary_text, 1U) &&
                !colour_is_one_of(&cell->fg, &palette.secondary_text, 1U) &&
                !colour_is_one_of(&cell->fg, &palette.focus, 1U))
                material = true;
        }
    }
    assert_true(material);
    grid_destroy(grid);
    unified_editor_destroy(&ed);
}

static void test_initial_chooser_load_and_escape(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char first[512];
    char second[512];
    (void)state;

    assert_int_equal(prepare_catalog_maps(first, sizeof(first), second,
                                          sizeof(second)), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_begin_map_open(&ed, g_tmpdir), MAP_CATALOG_OK);
    assert_false(unified_editor_has_document(&ed));
    assert_int_equal(ed.modal, EDITOR_MODAL_MAP_CHOOSER);
    camera_init(&cam, 7.0, 8.0, 0.25, PI / 2.0);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_true(unified_editor_has_document(&ed));
    /* Legacy-current chooser now imports through the SceneDocument boundary. */
    assert_null(ed.document.path);
    assert_string_equal(scene_document_get_legacy_source_path(&ed.document),
                        first);
    assert_true(scene_document_is_imported_unsaved(&ed.document));
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_float_equal(cam.transform.pos.x, 7.0, 0.0001);

    unified_editor_destroy(&ed);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_begin_map_open(&ed, g_tmpdir), MAP_CATALOG_OK);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    update_with(&ed, &cam, &in);
    assert_true(ed.request_exit_to_main_menu);
    assert_false(unified_editor_has_document(&ed));
    unified_editor_destroy(&ed);
    remove(first);
    remove(second);
}

static void test_ctrl_o_and_catalog_failure_preserve_document(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char first[512];
    char second[512];
    char native_first[512];
    char native_second[512];
    char missing_root[512];
    char *root_before;
    SelectionTarget selection_before;
    (void)state;

    assert_int_equal(prepare_catalog_maps(first, sizeof(first), second,
                                          sizeof(second)), 0);
    path_in_tmpdir(native_first, sizeof(native_first), "open_a.tscene");
    path_in_tmpdir(native_second, sizeof(native_second), "open_b.tscene");
    assert_int_equal(write_text_file(native_first, NATIVE_SCENE), 0);
    assert_int_equal(write_text_file(native_second, NATIVE_SCENE), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, first), SCENE_LOAD_OK);
    assert_int_equal(unified_editor_begin_native_open(&ed, g_tmpdir),
                     MAP_CATALOG_OK);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    camera_init(&cam, 4.0, 5.0, 0.5, PI / 2.0);
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);

    select_east_wall(&ed);
    selection_before = ed.selection;
    zero_input(&in);
    in.editor_open_pressed = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_MAP_CHOOSER);
    assert_int_equal(ed.map_catalog.count, 2);
    assert_int_equal(ed.chooser_kind, EDITOR_CHOOSER_NATIVE_OPEN);
    assert_string_equal(ed.map_catalog.entries[0].name, "open_a.tscene");

    root_before = ed.scene_root;
    path_in_tmpdir(missing_root, sizeof(missing_root), "missing-directory");
    assert_int_equal(unified_editor_begin_native_open(&ed, missing_root),
                     MAP_CATALOG_OPEN_FAILED);
    assert_int_equal(ed.modal, EDITOR_MODAL_MAP_CHOOSER);
    assert_int_equal(ed.status, EDITOR_STATUS_CATALOG_FAILED);
    assert_ptr_equal(ed.scene_root, root_before);
    assert_string_equal(ed.scene_root, g_tmpdir);
    assert_int_equal(ed.map_catalog.count, 2);
    assert_string_equal(ed.document.path, first);
    assert_memory_equal(&ed.selection, &selection_before,
                        sizeof(selection_before));
    assert_true(ed.inspector_open);
    assert_float_equal(cam.transform.pos.x, 4.0, 0.0001);

    unified_editor_destroy(&ed);
    remove(first);
    remove(second);
    remove(native_first);
    remove(native_second);
}

static void test_native_open_and_legacy_import_chooser_switch(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    Grid *grid;
    char legacy[512];
    char native[512];
    (void)state;

    path_in_tmpdir(legacy, sizeof(legacy), "a_current.txt");
    path_in_tmpdir(native, sizeof(native), "open_a.tscene");
    assert_int_equal(write_text_file(legacy, VALID_MAP), 0);
    assert_int_equal(write_text_file(native, NATIVE_SCENE), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_begin_legacy_import(&ed, g_tmpdir),
                     MAP_CATALOG_OK);
    assert_int_equal(unified_editor_begin_native_open(&ed, g_tmpdir),
                     MAP_CATALOG_OK);
    camera_init(&cam, 1.5, 1.5, 0.0, PI / 2.0);

    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "OPEN SCENE"));
    assert_true(grid_contains_text(grid, "open_a.tscene"));
    grid_destroy(grid);

    zero_input(&in);
    in.editor_import_pressed = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_int_equal(ed.chooser_kind, EDITOR_CHOOSER_LEGACY_IMPORT);
    assert_int_equal(ed.map_catalog.count, 1);
    assert_string_equal(ed.map_catalog.entries[0].name, "a_current.txt");

    zero_input(&in);
    in.editor_open_pressed = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_int_equal(ed.chooser_kind, EDITOR_CHOOSER_NATIVE_OPEN);
    assert_int_equal(ed.map_catalog.count, 1);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_string_equal(scene_document_get_path(&ed.document), native);
    assert_false(scene_document_is_imported_unsaved(&ed.document));

    unified_editor_destroy(&ed);
    remove(legacy);
    remove(native);
}

static void test_r2_typed_workflows_transactional(void **state) {
    UnifiedEditorState ed;
    char legacy[512];
    char native[512];
    char saved[512];
    MapCell *old_cells;
    (void)state;
    path_in_tmpdir(legacy, sizeof(legacy), "r2_legacy.txt");
    path_in_tmpdir(native, sizeof(native), "r2_native.tscene");
    path_in_tmpdir(saved, sizeof(saved), "r2_saved.tscene");
    assert_int_equal(write_text_file(legacy, "11\n10\n"), 0);
    assert_int_equal(write_text_file(native, NATIVE_SCENE), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    assert_true(unified_editor_has_document(&ed));
    assert_null(ed.document.path);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(ed.document.map.width, 10);
    assert_int_equal(ed.runtime_world.num_lights, 0);
    old_cells = ed.document.map.cells;
    assert_int_not_equal(unified_editor_open_native(&ed, legacy), SCENE_LOAD_OK);
    assert_ptr_equal(ed.document.map.cells, old_cells);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(unified_editor_import_legacy(&ed, legacy), SCENE_LOAD_OK);
    assert_true(unified_editor_has_document(&ed));
    assert_true(scene_document_is_imported_unsaved(&ed.document));
    assert_null(ed.document.path);
    assert_string_equal(ed.document.legacy_source_path, legacy);
    assert_int_equal(unified_editor_save(&ed), SCENE_SAVE_NO_PATH);
    assert_save_committed(unified_editor_save_as(&ed, saved, "converted"));
    assert_string_equal(ed.document.path, saved);
    assert_string_equal(ed.document.name, "converted");
    assert_false(scene_document_is_imported_unsaved(&ed.document));
    assert_false(scene_document_is_dirty(&ed.document));
    assert_saved_status(ed.status);
    assert_int_equal(unified_editor_open_native(&ed, native), SCENE_LOAD_OK);
    assert_string_equal(ed.document.name, "workflow");
    assert_true(scene_document_is_dirty(&ed.document));
    unified_editor_destroy(&ed);
}

static void save_pathless_document_through_shortcut(UnifiedEditorState *ed,
                                                    Camera *cam,
                                                    const char *name,
                                                    const char *expected_path) {
    InputState in;
    Grid *grid;

    free(ed->scene_root);
    ed->scene_root = strdup(g_tmpdir);
    assert_non_null(ed->scene_root);

    zero_input(&in);
    in.editor_save_pressed = true;
    assert_true(update_with(ed, cam, &in).keyboard_consumed);
    assert_int_equal(ed->modal, EDITOR_MENU_SAVE);
    assert_int_equal(ed->save_menu_stage, EDITOR_SAVE_MENU_EDIT_NAME);
    assert_true(scene_document_is_dirty(&ed->document));

    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "SAVE SCENE"));
    assert_true(grid_contains_text(grid, "Backspace=delete"));
    grid_destroy(grid);

    zero_input(&in);
    snprintf(in.text_input, sizeof(in.text_input), "%s", name);
    in.text_input_len = (int)strlen(in.text_input);
    assert_true(update_with(ed, cam, &in).keyboard_consumed);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    assert_true(update_with(ed, cam, &in).keyboard_consumed);
    assert_int_equal(ed->modal, EDITOR_MODAL_NONE);
    assert_saved_status(ed->status);
    assert_false(scene_document_is_dirty(&ed->document));
    assert_string_equal(scene_document_get_path(&ed->document), expected_path);
    assert_int_equal(access(expected_path, F_OK), 0);
}

static void test_save_menu_backspace_and_empty_name_feedback(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    Grid *grid;
    (void)state;

    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    camera_init(&cam, 1.5, 1.5, 0.0, PI / 2.0);

    zero_input(&in);
    in.editor_save_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    memcpy(in.text_input, "ab", 3U);
    in.text_input_len = 2;
    update_with(&ed, &cam, &in);
    assert_string_equal(ed.save_as_name, "ab");
    zero_input(&in);
    in.editor_text_backspace_pressed = true;
    update_with(&ed, &cam, &in);
    assert_string_equal(ed.save_as_name, "a");
    zero_input(&in);
    in.editor_text_backspace_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    assert_int_equal(ed.status, EDITOR_STATUS_INVALID_SCENE_NAME);

    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Status: Invalid scene name"));
    grid_destroy(grid);
    unified_editor_destroy(&ed);
}

static void test_dirty_import_save_then_new_continues(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char legacy[512];
    char saved[512];
    char source_before[64];
    char source_after[64];
    (void)state;

    path_in_tmpdir(legacy, sizeof(legacy), "r2_legacy.txt");
    path_in_tmpdir(saved, sizeof(saved), "new_interactive.tscene");
    remove(saved);
    assert_int_equal(write_text_file(legacy, "11\n10\n"), 0);
    assert_int_equal(read_text_file(legacy, source_before,
                                    sizeof(source_before)), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_import_legacy(&ed, legacy), SCENE_LOAD_OK);
    free(ed.scene_root);
    ed.scene_root = strdup(g_tmpdir);
    assert_non_null(ed.scene_root);
    camera_init(&cam, 1.5, 1.5, 0.0, PI / 2.0);

    zero_input(&in);
    in.editor_new_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_DIRTY_OPEN_PROMPT);
    assert_int_equal(ed.pending_action, EDITOR_PENDING_NEW);
    zero_input(&in);
    in.editor_next_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.dirty_open_choice, EDITOR_DIRTY_OPEN_SAVE);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    assert_int_equal(ed.save_return_menu, EDITOR_MODAL_DIRTY_OPEN_PROMPT);

    zero_input(&in);
    memcpy(in.text_input, "new_interactive", sizeof("new_interactive"));
    in.text_input_len = (int)strlen(in.text_input);
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);

    assert_int_equal(access(saved, F_OK), 0);
    assert_int_equal(read_text_file(legacy, source_after,
                                    sizeof(source_after)), 0);
    assert_string_equal(source_after, source_before);
    assert_int_equal(ed.pending_action, EDITOR_PENDING_NONE);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_null(ed.document.path);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(ed.document.map.width, 10);
    assert_int_equal(ed.document.map.height, 6);
    unified_editor_destroy(&ed);
}

static void test_save_menu_overwrite_and_cancel_are_visible(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    Grid *grid;
    char existing[512];
    (void)state;

    path_in_tmpdir(existing, sizeof(existing), "overwrite_target.tscene");
    remove(existing);
    assert_int_equal(write_text_file(existing, "existing"), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    set_scene_root(&ed, g_tmpdir);
    camera_init(&cam, 1.5, 1.5, 0.0, PI / 2.0);

    zero_input(&in);
    in.editor_save_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    memcpy(in.text_input, "overwrite_target", sizeof("overwrite_target"));
    in.text_input_len = (int)strlen(in.text_input);
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    assert_int_equal(ed.save_menu_stage,
                     EDITOR_SAVE_MENU_CONFIRM_OVERWRITE);

    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "File exists:"));
    /* A dialog's choice is a framed panel row, not a literal '>' printed through the
       panel: the marker is the shared focus perimeter's job. */
    assert_true(grid_contains_text(grid, "Overwrite"));
    assert_false(grid_contains_text(grid, "> Overwrite"));
    {
        int frames = 0;
        assert_int_equal(count_frames_with_band(grid, &frames), 1);
        assert_int_equal(frames, 1);
    }
    grid_destroy(grid);

    zero_input(&in);
    in.editor_next_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.save_choice, EDITOR_SAVE_EDIT_NAME);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.save_menu_stage, EDITOR_SAVE_MENU_EDIT_NAME);
    assert_string_equal(ed.save_as_name, "overwrite_target");
    zero_input(&in);
    in.editor_cancel_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_int_equal(ed.pending_action, EDITOR_PENDING_NONE);
    assert_true(scene_document_is_dirty(&ed.document));

    unified_editor_destroy(&ed);
    remove(existing);
}

static void test_native_ctrl_s_menu_saves_existing_destination(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char native[512];
    char contents[2048];
    (void)state;

    path_in_tmpdir(native, sizeof(native), "r2_native.tscene");
    assert_int_equal(write_text_file(native, NATIVE_SCENE), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, native), SCENE_LOAD_OK);
    select_native_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 12), CMD_RESULT_OK);
    assert_int_not_equal(ed.status, EDITOR_STATUS_UNSAVABLE_MATERIAL_ID);
    camera_init(&cam, 1.5, 1.5, 0.0, PI / 2.0);

    zero_input(&in);
    in.editor_save_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    assert_string_equal(ed.save_as_name, "workflow");
    assert_false(ed.save_force_new_path);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);

    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_saved_status(ed.status);
    assert_false(scene_document_is_dirty(&ed.document));
    assert_string_equal(scene_document_get_path(&ed.document), native);
    assert_int_equal(read_text_file(native, contents, sizeof(contents)), 0);
    assert_non_null(strstr(contents, "000C"));
    unified_editor_destroy(&ed);
    remove(native);
}

static void test_pathless_ctrl_s_routes_to_interactive_save_as(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    char legacy[512];
    char new_saved[512];
    char imported_saved[512];
    (void)state;

    path_in_tmpdir(legacy, sizeof(legacy), "r2_legacy.txt");
    path_in_tmpdir(new_saved, sizeof(new_saved), "new_interactive.tscene");
    path_in_tmpdir(imported_saved, sizeof(imported_saved),
                   "import_interactive.tscene");
    assert_int_equal(write_text_file(legacy, "11\n10\n"), 0);
    camera_init(&cam, 1.5, 1.5, 0.0, PI / 2.0);

    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    save_pathless_document_through_shortcut(&ed, &cam, "new_interactive",
                                            new_saved);
    unified_editor_destroy(&ed);

    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_import_legacy(&ed, legacy), SCENE_LOAD_OK);
    save_pathless_document_through_shortcut(&ed, &cam, "import_interactive",
                                            imported_saved);
    unified_editor_destroy(&ed);
}


static void test_light_hover_selection_uses_stable_id(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    Grid *grid;
    char path[512];
    (void)state;

    path_in_tmpdir(path, sizeof(path), "light_pick.tscene");
    assert_int_equal(write_text_file(path, NATIVE_SCENE_WITH_PICKABLE_LIGHT), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, path), SCENE_LOAD_OK);
    camera_init(&cam, 1.5, 2.5, 0.0, PI / 2.0);

    zero_input(&in);
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.hover.valid);
    assert_int_equal(ed.hover.target.type, SELECTION_LIGHT);
    assert_int_equal(ed.hover.target.value.light.id, 11U);

    zero_input(&in);
    in.editor_select_pressed = true;
    assert_true(unified_editor_update(&ed, &in, &cam, 0.016)
                    .keyboard_consumed);
    assert_int_equal(ed.selection.type, SELECTION_LIGHT);
    assert_int_equal(ed.selection.value.light.id, 11U);
    assert_true(ed.inspector_open);
    assert_int_equal(ed.inspector_kind, EDITOR_INSPECTOR_LIGHT);
    assert_int_equal(ed.light_field, EDITOR_LIGHT_FIELD_X);

    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Select light:11"));
    assert_true(grid_contains_text(grid, "Inspector: light"));
    /* Every inspector is the same corner panel now, not a ragged marked-up list. */
    assert_corner_panel(grid);
    assert_false(grid_contains_text(grid, "> X"));
    grid_destroy(grid);

    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.selection.type, SELECTION_NONE);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);

    unified_editor_destroy(&ed);
    remove(path);
}

static void test_light_inspector_edits_through_history_and_runtime(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    const SceneLight *light;
    char path[512];
    (void)state;

    path_in_tmpdir(path, sizeof(path), "light_pick.tscene");
    assert_int_equal(write_text_file(path, NATIVE_SCENE_WITH_PICKABLE_LIGHT), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, path), SCENE_LOAD_OK);
    assert_save_committed(unified_editor_save(&ed));
    assert_save_committed(unified_editor_save(&ed));
    camera_init(&cam, 1.5, 2.5, 0.0, PI / 2.0);
    zero_input(&in);
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_select_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);

    zero_input(&in);
    in.editor_increase_pressed = true;
    assert_true(unified_editor_update(&ed, &in, &cam, 0.016)
                    .keyboard_consumed);
    light = scene_document_find_light(&ed.document, 11U);
    assert_non_null(light);
    assert_true(light->x == 2.75);
    assert_true(ed.runtime_world.lights[0].pos.x == 2.75);
    assert_int_equal(ed.history.count, 1U);
    assert_true(scene_document_is_dirty(&ed.document));

    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.light_field, EDITOR_LIGHT_FIELD_Y);
    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.light_field, EDITOR_LIGHT_FIELD_RED);
    zero_input(&in);
    in.editor_decrease_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    light = scene_document_find_light(&ed.document, 11U);
    assert_int_equal(light->red, 254U);
    assert_int_equal(ed.runtime_world.lights[0].color.r, 254U);
    assert_int_equal(ed.history.count, 2U);

    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(scene_document_find_light(&ed.document, 11U)->red, 255U);
    assert_int_equal(ed.runtime_world.lights[0].color.r, 255U);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_true(scene_document_find_light(&ed.document, 11U)->x == 2.5);
    assert_true(ed.runtime_world.lights[0].pos.x == 2.5);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_true(ed.runtime_world.lights[0].pos.x == 2.75);

    ed.light_field = EDITOR_LIGHT_FIELD_TYPE;
    zero_input(&in); in.editor_increase_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.runtime_world.lights[0].type, SCENE_LIGHT_SPOT);
    ed.light_field = EDITOR_LIGHT_FIELD_DIRECTION;
    zero_input(&in); strcpy(in.text_input, "1.25"); in.text_input_len = 4;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in); in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    ed.light_field = EDITOR_LIGHT_FIELD_CONE;
    zero_input(&in); strcpy(in.text_input, "0.75"); in.text_input_len = 4;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in); in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    ed.light_field = EDITOR_LIGHT_FIELD_FALLOFF;
    zero_input(&in); strcpy(in.text_input, "2"); in.text_input_len = 1;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in); in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.runtime_world.lights[0].direction == 1.25);
    assert_true(ed.runtime_world.lights[0].cone == 0.75);
    assert_true(ed.runtime_world.lights[0].falloff == 2.0);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_true(ed.runtime_world.lights[0].falloff == 1.0);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_true(ed.runtime_world.lights[0].falloff == 2.0);
    assert_int_equal(ed.runtime_world.lights[0].type, SCENE_LIGHT_SPOT);

    assert_save_committed(unified_editor_save(&ed));
    assert_false(scene_document_is_dirty(&ed.document));
    unified_editor_destroy(&ed);

    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, path), SCENE_LOAD_OK);
    light = scene_document_find_light(&ed.document, 11U);
    assert_non_null(light);
    assert_true(light->x == 2.75);
    assert_int_equal(light->red, 255U);
    assert_true(ed.runtime_world.lights[0].pos.x == 2.75);
    assert_int_equal(light->type, SCENE_LIGHT_SPOT);
    assert_true(light->direction == 1.25 && light->cone == 0.75 && light->falloff == 2.0);
    assert_int_equal(ed.runtime_world.lights[0].type, SCENE_LIGHT_SPOT);

    unified_editor_destroy(&ed);
    remove(path);
}

static void open_pickable_light(UnifiedEditorState *ed, Camera *cam,
                                const char *path) {
    InputState in;
    assert_int_equal(write_text_file(path, NATIVE_SCENE_WITH_PICKABLE_LIGHT), 0);
    assert_true(unified_editor_init(ed, &g_assets));
    assert_int_equal(unified_editor_open_native(ed, path), SCENE_LOAD_OK);
    camera_init(cam, 1.5, 2.5, 0.0, PI / 2.0);
    zero_input(&in);
    unified_editor_update(ed, &in, cam, 0.016);
    zero_input(&in);
    in.editor_select_pressed = true;
    unified_editor_update(ed, &in, cam, 0.016);
}

static void test_light_inspector_numeric_entry_commit_cancel_and_validation(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char path[512];
    Grid *grid;
    (void)state;
    path_in_tmpdir(path, sizeof(path), "light_numeric.tscene");
    open_pickable_light(&ed, &cam, path);
    ed.light_field = EDITOR_LIGHT_FIELD_INTENSITY;

    zero_input(&in);
    strcpy(in.text_input, "2.5"); in.text_input_len = 3;
    assert_true(unified_editor_update(&ed, &in, &cam, 0.016)
                    .keyboard_consumed);
    assert_true(ed.light_value_editing);
    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "[2.5_]"));
    assert_true(grid_contains_text(grid, "RGBA weights colored surface illumination"));
    grid_destroy(grid);

    zero_input(&in); in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_false(ed.light_value_editing);
    assert_true(scene_document_find_light(&ed.document, 11U)->intensity == 2.5);
    assert_true(ed.runtime_world.lights[0].intensity == 2.5);

    ed.light_field = EDITOR_LIGHT_FIELD_ALPHA;
    zero_input(&in); strcpy(in.text_input, "128"); in.text_input_len = 3;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in); in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(scene_document_find_light(&ed.document, 11U)->alpha, 128U);
    assert_int_equal(ed.runtime_world.lights[0].color.a, 128U);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(scene_document_find_light(&ed.document, 11U)->alpha, 255U);
    assert_int_equal(ed.runtime_world.lights[0].color.a, 255U);

    ed.light_field = EDITOR_LIGHT_FIELD_INTENSITY;
    zero_input(&in); strcpy(in.text_input, "999"); in.text_input_len = 3;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in); in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.light_value_editing);
    assert_int_equal(ed.status, EDITOR_STATUS_INVALID_NUMERIC_VALUE);
    zero_input(&in); in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_false(ed.light_value_editing);
    assert_true(ed.inspector_open);

    unified_editor_destroy(&ed);
    remove(path);
}

static void test_light_inspector_held_arrow_repeats_after_delay(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char path[512];
    (void)state;
    path_in_tmpdir(path, sizeof(path), "light_repeat.tscene");
    open_pickable_light(&ed, &cam, path);

    zero_input(&in);
    in.editor_increase_pressed = true;
    in.held_arrow_right = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(scene_document_find_light(&ed.document, 11U)->x == 2.75);
    zero_input(&in); in.held_arrow_right = true;
    unified_editor_update(&ed, &in, &cam, 0.20);
    assert_true(scene_document_find_light(&ed.document, 11U)->x == 2.75);
    zero_input(&in); in.held_arrow_right = true;
    unified_editor_update(&ed, &in, &cam, 0.16);
    assert_true(scene_document_find_light(&ed.document, 11U)->x == 3.0);

    unified_editor_destroy(&ed);
    remove(path);
}

static void test_overlay_includes_new_scene_shortcut(void **state) {
    UnifiedEditorState ed;
    Grid *grid;
    (void)state;

    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    grid = grid_create(260, 20);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Ctrl+N=new"));
    assert_true(grid_contains_text(grid, "L=place light"));
    grid_destroy(grid);
    unified_editor_destroy(&ed);
}

static void assert_new_light_defaults(
    const UnifiedEditorState *ed, double x, double y
) {
    const SceneLight *light;
    assert_int_equal(ed->document.light_count, 1U);
    light = &ed->document.lights[0];
    assert_true(light->x == x && light->y == y);
    assert_int_equal(light->red, 255U);
    assert_int_equal(light->green, 255U);
    assert_int_equal(light->blue, 255U);
    assert_int_equal(light->alpha, 255U);
    assert_true(light->intensity == 1.0);
    assert_true(light->radius == 5.0);
    assert_int_equal(ed->selection.type, SELECTION_LIGHT);
    assert_int_equal(ed->selection.value.light.id, light->id);
    assert_true(ed->inspector_open);
    assert_int_equal(ed->inspector_kind, EDITOR_INSPECTOR_LIGHT);
    assert_int_equal(ed->light_field, EDITOR_LIGHT_FIELD_X);
}

static void test_light_place_floor_ceiling_centers_and_fresh_selection(void **state) {
    UnifiedEditorState ed;
    SceneInstanceId first_id;
    (void)state;
    assert_int_equal(load_editor(&ed, "place_horizontal.txt"), 0);

    set_horizontal_hover(&ed, SELECTION_FLOOR, 1, 2);
    assert_int_equal(unified_editor_place_light(&ed), CMD_RESULT_OK);
    assert_new_light_defaults(&ed, 1.5, 2.5);
    first_id = ed.document.lights[0].id;
    assert_int_equal(ed.runtime_world.num_lights, 1);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.light_count, 0U);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.lights[0].id, first_id);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);

    set_horizontal_hover(&ed, SELECTION_CEILING, 3, 1);
    assert_int_equal(unified_editor_place_light(&ed), CMD_RESULT_OK);
    assert_new_light_defaults(&ed, 3.5, 1.5);
    assert_true(ed.document.lights[0].id > first_id);
    unified_editor_destroy(&ed);
}

static void test_light_place_wall_adjacent_and_oob_rejection(void **state) {
    UnifiedEditorState ed;
    const struct {
        WallFace face;
        double x;
        double y;
    } cases[] = {
        {WALL_FACE_NORTH, 2.5, 1.5},
        {WALL_FACE_SOUTH, 2.5, 3.5},
        {WALL_FACE_EAST, 3.5, 2.5},
        {WALL_FACE_WEST, 1.5, 2.5}
    };
    (void)state;
    assert_int_equal(load_editor(&ed, "place_wall.txt"), 0);
    for (size_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); i++) {
        set_wall_hover(&ed, 2, 2, cases[i].face);
        assert_int_equal(unified_editor_place_light(&ed), CMD_RESULT_OK);
        assert_new_light_defaults(&ed, cases[i].x, cases[i].y);
        assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    }
    {
        size_t history_count = ed.history.count;
        SceneInstanceId next_id = ed.document.next_instance_id;
        set_wall_hover(&ed, 0, 0, WALL_FACE_NORTH);
        assert_int_equal(unified_editor_place_light(&ed), CMD_RESULT_INVALID_TARGET);
        assert_int_equal(ed.document.light_count, 0U);
        assert_int_equal(ed.document.next_instance_id, next_id);
        assert_int_equal(ed.history.count, history_count);
    }
    ed.hover.valid = false;
    assert_int_equal(unified_editor_place_light(&ed), CMD_RESULT_INVALID_TARGET);
    unified_editor_destroy(&ed);
}

static void test_light_place_capacity_and_runtime_failure_are_atomic(void **state) {
    UnifiedEditorState ed;
    SceneInstanceId next_id;
    size_t history_count;
    (void)state;
    assert_int_equal(load_editor(&ed, "place_capacity.txt"), 0);
    set_horizontal_hover(&ed, SELECTION_FLOOR, 1, 1);
    ed.document.lights = calloc(SCENE_MAX_LIGHTS, sizeof(*ed.document.lights));
    assert_non_null(ed.document.lights);
    ed.document.light_count = ed.document.light_capacity = SCENE_MAX_LIGHTS;
    for (size_t i = 0U; i < SCENE_MAX_LIGHTS; i++) {
        ed.document.lights[i] = (SceneLight){
            .id = i + 1U, .x = 0.5, .y = 0.5, .radius = 1.0};
    }
    ed.document.next_instance_id = 100U;
    assert_int_equal(unified_editor_place_light(&ed), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(ed.document.next_instance_id, 100U);
    assert_int_equal(ed.document.light_count, SCENE_MAX_LIGHTS);
    assert_int_equal(ed.history.count, 0U);

    ed.document.light_count = 0U;
    next_id = ed.document.next_instance_id;
    history_count = ed.history.count;
    unified_editor_set_runtime_build_failure_for_test(true);
    assert_int_equal(unified_editor_place_light(&ed), CMD_RESULT_OUT_OF_MEMORY);
    unified_editor_set_runtime_build_failure_for_test(false);
    assert_int_equal(ed.document.light_count, 0U);
    assert_int_equal(ed.document.next_instance_id, next_id);
    assert_int_equal(ed.history.count, history_count);
    assert_int_equal(ed.history.cursor, 0U);
    unified_editor_destroy(&ed);
}

static void test_light_remove_prompt_cancel_confirm_and_undo_redo(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char path[512];
    (void)state;
    path_in_tmpdir(path, sizeof(path), "light_remove.tscene");
    open_pickable_light(&ed, &cam, path);
    ed.light_field = EDITOR_LIGHT_FIELD_REMOVE;

    zero_input(&in);
    in.editor_increase_pressed = true;
    in.held_arrow_right = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_int_equal(ed.status, EDITOR_STATUS_NONE);
    assert_false(ed.light_value_editing);
    assert_int_equal(ed.history.count, 0U);

    zero_input(&in);
    strcpy(in.text_input, "9");
    in.text_input_len = 1;
    update_with(&ed, &cam, &in);
    assert_false(ed.light_value_editing);
    assert_int_equal(ed.history.count, 0U);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_LIGHT_REMOVE_PROMPT);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_non_null(scene_document_find_light(&ed.document, 11U));

    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_LIGHT_REMOVE_PROMPT);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_null(scene_document_find_light(&ed.document, 11U));
    assert_int_equal(ed.selection.type, SELECTION_NONE);
    assert_false(ed.inspector_open);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_non_null(scene_document_find_light(&ed.document, 11U));
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_null(scene_document_find_light(&ed.document, 11U));
    unified_editor_destroy(&ed);
    remove(path);
}

static void test_placed_light_native_save_reopen_round_trip(void **state) {
    UnifiedEditorState ed;
    UnifiedEditorState *reopened;
    SceneDiagnostic diagnostic;
    SceneInstanceId id;
    char path[512];
    const SceneLight *light;
    (void)state;
    assert_int_equal(load_editor(&ed, "light_round_source.txt"), 0);
    set_horizontal_hover(&ed, SELECTION_CEILING, 2, 3);
    assert_int_equal(unified_editor_place_light(&ed), CMD_RESULT_OK);
    id = ed.document.lights[0].id;
    path_in_tmpdir(path, sizeof(path), "light_round_trip.tscene");
    assert_save_committed(unified_editor_save_as(
        &ed, path, "light_round_trip"));
    reopened = malloc(sizeof(*reopened));
    assert_non_null(reopened);
    assert_true(unified_editor_init(reopened, &g_assets));
    assert_int_equal(scene_document_load_native(
        &reopened->document, path, &diagnostic), SCENE_LOAD_OK);
    light = scene_document_find_light(&reopened->document, id);
    assert_non_null(light);
    assert_true(light->x == 2.5 && light->y == 3.5);
    assert_int_equal(light->red, 255U);
    assert_int_equal(light->alpha, 255U);
    assert_true(light->intensity == 1.0 && light->radius == 5.0);
    assert_true(reopened->document.next_instance_id > id);
    unified_editor_destroy(reopened);
    free(reopened);
    unified_editor_destroy(&ed);
    remove(path);
}

static void test_sprite_p_creates_canvas_and_pattern_workflow(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    Grid *grid;
    const SceneSpriteInstance *sprite;
    PatternCell alternate = {(uint8_t)'B', UINT16_C(2)};
    uint16_t created_id;
    char sprite_dir[512];
    char created_path[512];
    char created_frame_path[512];
    char alternate_dir[512];
    char alternate_manifest[512];
    char alternate_path[512];
    char map_path[512];
    int pattern_x;
    int pattern_y;
    int load_x;
    int load_y;
    int edit_y;
    int remove_y;
    (void)state;

    assert_int_equal(load_editor(&ed, "sprite_canvas.txt"), 0);
    assert_true(unified_editor_set_asset_root(&ed, g_tmpdir));
    path_in_tmpdir(sprite_dir, sizeof(sprite_dir), "sprites");
    assert_int_equal(test_mkdir(sprite_dir), 0);
    assert_true(asset_registry_set_sprite(&g_assets, 2U, 1, 1, &alternate));
    assert_true(snprintf(alternate_dir, sizeof(alternate_dir),
                         "%s/2", sprite_dir) > 0);
    assert_int_equal(test_mkdir(alternate_dir), 0);
    assert_true(snprintf(alternate_manifest, sizeof(alternate_manifest),
                         "%s/animation.txt", alternate_dir) > 0);
    assert_int_equal(write_text_file(alternate_manifest, "static\n"), 0);
    assert_true(snprintf(alternate_path, sizeof(alternate_path),
                         "%s/frame_000.txt", alternate_dir) > 0);
    assert_int_equal(write_text_file(
        alternate_path,
        "cols=1\nrows=1\ndefault_material=2\npattern_0=B\nmaterial_0=2\n"), 0);

    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&in);
    in.editor_place_sprite_pressed = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_int_equal(ed.document.sprite_count, 1U);
    sprite = &ed.document.sprites[0];
    created_id = sprite->asset.id;
    assert_true(created_id > 0U && created_id != 2U);
    assert_true(sprite->x == 3.5 && sprite->y == 2.5);
    assert_int_equal(ed.selection.type, SELECTION_SPRITE);
    assert_int_equal(ed.selection.value.sprite.id, sprite->id);
    assert_int_equal(ed.inspector_kind, EDITOR_INSPECTOR_SPRITE);
    assert_int_equal(ed.sprite_field, EDITOR_SPRITE_FIELD_PATTERN);
    assert_true(ed.sprite_menu_open);
    assert_int_equal(ed.sprite_document.cols, 8U);
    assert_int_equal(ed.sprite_document.rows, 8U);
    assert_non_null(asset_registry_get_sprite(&g_assets, created_id));
    assert_true(snprintf(created_path, sizeof(created_path),
                         "%s/%u/animation.txt", sprite_dir, (unsigned)created_id) > 0);
    assert_int_equal(access(created_path, F_OK), 0);
    assert_true(snprintf(created_frame_path, sizeof(created_frame_path),
                         "%s/%u/frame_000.txt", sprite_dir,
                         (unsigned)created_id) > 0);
    assert_int_equal(access(created_frame_path, F_OK), 0);

    grid = grid_create(160, 160);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Pattern..."));
    assert_true(grid_contains_text(grid, "Load existing..."));
    assert_true(grid_contains_text(grid, "Edit/Paint"));
    assert_true(grid_contains_text(grid, "P=new sprite canvas"));
    assert_true(grid_find_text(grid, "Pattern...", &pattern_x, &pattern_y));
    assert_true(grid_find_text(grid, "Edit/Paint", NULL, &edit_y));
    assert_true(grid_find_text(grid, "Load existing...", &load_x, &load_y));
    assert_true(grid_find_text(grid, "Remove", NULL, &remove_y));
    /* The panel is one column: the field labels and the submenu's entries all start in it,
       and their order is the order they are collected in. */
    assert_int_equal(load_x, pattern_x);
    assert_true(pattern_y < load_y && load_y < edit_y && edit_y < remove_y);
    assert_int_not_equal(grid->cells[pattern_y * grid->width + pattern_x - 1].glyph,
                         (uint8_t)'>');
    /* The sprite inspector is the same corner panel as the others, and the focused entry --
       the open submenu's own cursor -- takes the shared perimeter, never a '>' marker. */
    assert_corner_panel(grid);
    assert_int_equal(grid->cells[(edit_y - 1) * grid->width + 2].glyph, (uint8_t)'+');
    grid_destroy(grid);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_int_equal(ed.sprite_menu_stage, EDITOR_SPRITE_MENU_PAINT);
    zero_input(&in);
    in.forward = true;
    in.mouse_dx = 5.0f;
    in.text_input[0] = 'w';
    in.text_input[1] = '\0';
    in.text_input_len = 1;
    {
        double before_x = cam.transform.pos.x;
        double before_y = cam.transform.pos.y;
        double before_angle = cam.transform.angle;
        assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
        assert_true(cam.transform.pos.x == before_x && cam.transform.pos.y == before_y);
        assert_true(cam.transform.angle != before_angle);
    }
    assert_true(ed.sprite_document.dirty);
    assert_int_equal(asset_registry_get_sprite(
        &g_assets, created_id)->pattern[0].glyph, 0U);
    zero_input(&in);
    in.editor_save_pressed = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_false(ed.sprite_document.dirty);
    assert_int_equal(asset_registry_get_sprite(
        &g_assets, created_id)->pattern[0].glyph, (uint8_t)'w');
    assert_sprite_saved_status(ed.status);

    zero_input(&in);
    in.editor_cancel_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.sprite_menu_stage, EDITOR_SPRITE_MENU_ACTIONS);
    ed.sprite_menu_index = 0U;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.sprite_menu_stage, EDITOR_SPRITE_MENU_LOAD);
    assert_int_equal(ed.sprite_shortlist_count, 2U);
    ed.sprite_menu_index = ed.sprite_shortlist[0] == 2U ? 0U : 1U;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.document.sprites[0].asset.id, 2U);
    assert_int_equal(ed.status, EDITOR_STATUS_SPRITE_PATTERN_LOADED);

    ed.sprite_menu_index = 0U;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.sprite_menu_stage, EDITOR_SPRITE_MENU_LOAD);
    ed.sprite_menu_index = ed.sprite_shortlist[0] == 2U ? 0U : 1U;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.status, EDITOR_STATUS_SPRITE_PATTERN_LOADED);
    assert_int_equal(ed.sprite_menu_stage, EDITOR_SPRITE_MENU_ACTIONS);

    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.sprites[0].asset.id, created_id);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.sprites[0].asset.id, 2U);

    g_assets.sprite_animations[4].frames = calloc(
        2U, sizeof(*g_assets.sprite_animations[4].frames));
    assert_non_null(g_assets.sprite_animations[4].frames);
    g_assets.sprite_animations[4].frame_count = 2U;
    g_assets.sprite_animations[4].frames_per_second = 4.0;
    g_assets.sprite_animations[4].loop = true;
    for (size_t i = 0U; i < 2U; i++) {
        g_assets.sprite_animations[4].frames[i].cols = 1;
        g_assets.sprite_animations[4].frames[i].rows = 1;
        g_assets.sprite_animations[4].frames[i].pattern = malloc(sizeof(PatternCell));
        assert_non_null(g_assets.sprite_animations[4].frames[i].pattern);
        g_assets.sprite_animations[4].frames[i].pattern[0] =
            (PatternCell){i == 0U ? (uint8_t)'A' : (uint8_t)'B', UINT16_C(1)};
    }
    ed.sprite_menu_open = true;
    ed.sprite_menu_stage = EDITOR_SPRITE_MENU_ACTIONS;
    ed.sprite_menu_index = 0U;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.sprite_menu_stage, EDITOR_SPRITE_MENU_LOAD);
    for (size_t i = 0U; i < ed.sprite_shortlist_count; i++) {
        if (ed.sprite_shortlist[i] == 4U) ed.sprite_menu_index = i;
    }
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.document.sprites[0].asset.id, 4U);
    assert_true(ed.sprite_menu_open);
    assert_int_equal(ed.sprite_document.frame_count, 2U);
    assert_int_equal(ed.runtime_world.sprites[0].animation_frame, 0U);
    assert_int_equal(ed.status, EDITOR_STATUS_SPRITE_PATTERN_LOADED);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.sprites[0].asset.id, 2U);

    unified_editor_destroy(&ed);
    path_in_tmpdir(map_path, sizeof(map_path), "sprite_canvas.txt");
    remove(map_path);
    remove(created_path);
    remove(created_frame_path);
    {
        char created_dir[512];
        assert_true(snprintf(created_dir, sizeof(created_dir), "%s/%u", sprite_dir,
                             (unsigned)created_id) > 0);
        rmdir(created_dir);
    }
    remove(alternate_manifest);
    remove(alternate_path);
    rmdir(alternate_dir);
    rmdir(sprite_dir);
    free(g_assets.sprites[created_id].pattern);
    memset(&g_assets.sprites[created_id], 0, sizeof(g_assets.sprites[created_id]));
    free(g_assets.sprites[2].pattern);
    memset(&g_assets.sprites[2], 0, sizeof(g_assets.sprites[2]));
    for (size_t i = 0U; i < g_assets.sprite_animations[4].frame_count; i++)
        free(g_assets.sprite_animations[4].frames[i].pattern);
    free(g_assets.sprite_animations[4].frames);
    memset(&g_assets.sprite_animations[4], 0,
           sizeof(g_assets.sprite_animations[4]));
}

static void test_managed_sprite_directory_is_typed_and_state_preserving(void **state) {
    UnifiedEditorState editor;
    UnifiedEditorState *before;
    char directory[512];
    char output[512];
    struct stat metadata;
    (void)state;
    assert_int_equal(load_editor(&editor, "managed_sprite_directory.txt"), 0);
    assert_true(unified_editor_set_asset_root(&editor, g_tmpdir));
    path_in_tmpdir(directory, sizeof(directory), "sprites");
    (void)rmdir(directory);
    (void)remove(directory);
    before = malloc(sizeof(*before));
    assert_non_null(before);
    *before = editor;
    memset(output, 0x5a, sizeof(output));
    assert_false(unified_editor_internal_ensure_sprite_directory(
        &editor, output, sizeof(output), PLATFORM_FS_FAULT_ENSURE_DIRECTORY));
    assert_memory_equal(&editor, before, sizeof(editor));
    assert_int_equal(access(directory, F_OK), -1);
    assert_true(unified_editor_internal_ensure_sprite_directory(
        &editor, output, sizeof(output), PLATFORM_FS_FAULT_NONE));
    assert_string_equal(output, directory);
    assert_int_equal(stat(directory, &metadata), 0);
    assert_true(S_ISDIR(metadata.st_mode));
    assert_true(unified_editor_internal_ensure_sprite_directory(
        &editor, output, sizeof(output), PLATFORM_FS_FAULT_NONE));
    assert_memory_equal(&editor, before, sizeof(editor));
    assert_int_equal(rmdir(directory), 0);
    assert_int_equal(write_text_file(directory, "not a directory\n"), 0);
    assert_false(unified_editor_internal_ensure_sprite_directory(
        &editor, output, sizeof(output), PLATFORM_FS_FAULT_NONE));
    assert_memory_equal(&editor, before, sizeof(editor));
    assert_int_equal(remove(directory), 0);
    free(before);
    unified_editor_destroy(&editor);
}

static void test_sprite_warning_commit_updates_registry_and_editor_status(void **state) {
    UnifiedEditorState editor;
    PatternCell original = {(uint8_t)'A', UINT16_C(1)};
    char directory[512];
    char target[600];
    char path[700];
    uint16_t id;
    (void)state;
    assert_int_equal(load_editor(&editor, "sprite_warning_commit.txt"), 0);
    assert_true(unified_editor_set_asset_root(&editor, g_tmpdir));
    path_in_tmpdir(directory, sizeof(directory), "sprites");
    (void)platform_fs_ensure_directory(directory, 0700U, NULL);
    assert_true(asset_registry_set_sprite(&g_assets, 10U, 1, 1, &original));
    assert_int_equal(sprite_document_open_loaded(
                         &editor.sprite_document, &g_assets, 10U, directory),
                     SPRITE_DOCUMENT_OK);
    assert_int_equal(sprite_document_paint_cell(
                         &editor.sprite_document, &g_assets, 0U, 0U,
                         (PatternCell){(uint8_t)'B', UINT16_C(1)}),
                     SPRITE_DOCUMENT_OK);
    id = editor.sprite_document.id;
    assert_true(unified_editor_internal_save_sprite_document(
        &editor, SPRITE_DOCUMENT_SAVE_FAULT_DURABILITY));
    assert_false(editor.sprite_document.dirty);
    assert_int_equal(editor.status, EDITOR_STATUS_DURABILITY_WARNING);
    assert_int_equal(asset_registry_get_sprite(
                         &g_assets, id)->pattern[0].glyph, 'B');
    assert_true(snprintf(target, sizeof(target), "%s/%u", directory,
                         (unsigned)id) > 0);
    unified_editor_destroy(&editor);
    assert_true(snprintf(path, sizeof(path), "%s/animation.txt", target) > 0);
    assert_int_equal(unlink(path), 0);
    assert_true(snprintf(path, sizeof(path), "%s/frame_000.txt", target) > 0);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(target), 0);
    assert_int_equal(rmdir(directory), 0);
    free(g_assets.sprites[id].pattern);
    memset(&g_assets.sprites[id], 0, sizeof(g_assets.sprites[id]));
}

static void test_sprite_animation_painter_focus_frames_save_and_discard(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    SpriteAsset frames[2];
    /* Two frames of a 2x2 pattern with one cell painted: the painted cell proves the
       content lands *inside* the grid, and the three empty ones prove the drawable area is
       a blank black background with a lattice around it -- not a mark in every cell. */
    PatternCell first[4] = {{(uint8_t)'A', UINT16_C(1)}, {0U, 0U}, {0U, 0U}, {0U, 0U}};
    PatternCell second[4] = {{(uint8_t)'B', UINT16_C(1)}, {0U, 0U}, {0U, 0U}, {0U, 0U}};
    UiAppWorkbenchPalette palette;
    int panel_x = 0;
    int panel_y = 0;
    int canvas_x = 0;
    int canvas_y = 0;
    char sprite_root[512];
    char sprite_directory[512];
    char path[512];
    (void)state;

    assert_int_equal(load_editor(&editor, "sprite_animation_painter.txt"), 0);
    assert_true(unified_editor_set_asset_root(&editor, g_tmpdir));
    path_in_tmpdir(sprite_root, sizeof(sprite_root), "sprites");
    assert_int_equal(test_mkdir(sprite_root), 0);
    frames[0] = (SpriteAsset){2, 2, first};
    frames[1] = (SpriteAsset){2, 2, second};
    assert_true(asset_registry_set_sprite_animation(
        &g_assets, 4U, frames, 2U, 4.0, true));
    set_horizontal_hover(&editor, SELECTION_FLOOR, 3, 2);
    assert_int_equal(unified_editor_place_sprite(&editor, 4U), CMD_RESULT_OK);
    assert_int_equal(sprite_document_open_loaded(
        &editor.sprite_document, &g_assets, 4U, sprite_root), SPRITE_DOCUMENT_OK);
    editor.sprite_field = EDITOR_SPRITE_FIELD_PATTERN;
    editor.sprite_menu_open = true;
    editor.sprite_menu_stage = EDITOR_SPRITE_MENU_PAINT;
    editor.sprite_paint_material = 1U;
    editor.sprite_paint_focus = EDITOR_SPRITE_PAINT_FOCUS_CANVAS;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    assert_true(editor.inspector_open);
    assert_int_equal(editor.inspector_kind, EDITOR_INSPECTOR_SPRITE);
    assert_int_equal(editor.selection.type, SELECTION_SPRITE);
    assert_int_equal(editor.sprite_document.frame_count, 2U);
    assert_int_equal(editor.sprite_menu_stage, EDITOR_SPRITE_MENU_PAINT);

    grid = grid_create(160, 160);
    assert_non_null(grid);
    /* The screen shows the first 130 columns of the frame at the owner's 200% UI scale
       (user.ini), and 80 of its 160 rows. The compositor draws this layer at the UI scale
       and crops what does not fit, so everything asserted below has to be inside that. */
    unified_editor_set_interface_viewport(&editor, 130, 80);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    /* Painting is a canvas screen of its own: the canvas, the frames beside it and its own
       action column. The fields panel belongs to the inspector's list stages, so it is not
       drawn under the canvas. */
    assert_false(grid_contains_text(grid, "Pattern..."));
    assert_true(grid_contains_text(grid, "SPRITE PAINT"));
    assert_true(grid_contains_text(grid, "Add frame"));
    /* The controls are the panel at the frame's top left, and the canvases are right-aligned
       at the top of the *screen* region, a padding margin in from its right edge. Owner
       direction, 2026-10-13: "Lets try having the menu top left aligned, canvas/previews top
       right aligned. Dont press right up on the edge of the screen, have some padding and
       arrange it neatly with good alignment. The canvas should have a frame around the
       drawable area in bright white. The previews on either side of it should have a dimmer
       frame". The block is right-aligned to the region the screen shows rather than to the
       frame's own far edge, because that edge is cropped at a raised UI scale: at 200% a
       canvas pinned to it is not drawn at all. */
    assert_true(ui_app_theme_workbench_palette(&palette));
    assert_true(grid_find_text(grid, "SPRITE PAINT", &panel_x, &panel_y));
    assert_true(panel_x < grid->width / 4);
    assert_true(panel_y < 8);
    {
        int preview_x = -1;
        int rightmost = 0;
        int x;
        int y;
        bool dotted = false;
        canvas_y = 5;
        for (x = 0; x < grid->width; x++)
            if (grid->cells[canvas_y * grid->width + x].glyph == 'A') canvas_x = x;
        assert_true(canvas_x > panel_x);
        /* The active canvas is framed in bright white; the preview to its left is framed
           dimmer, and no cell of the canvas carries the material's colour: the canvas is the
           work. */
        assert_int_equal(grid->cells[(canvas_y - 1) * grid->width + canvas_x - 1].glyph,
                         (uint8_t)'+');
        assert_memory_equal(&grid->cells[(canvas_y - 1) * grid->width + canvas_x - 1].fg,
                            &palette.primary_text, sizeof(SDL_Color));
        for (x = 0; x + 2 < canvas_x; x++)
            if (grid->cells[(canvas_y - 1) * grid->width + x].glyph == '+')
                preview_x = x;
        assert_true(preview_x >= 0);
        assert_memory_equal(&grid->cells[(canvas_y - 1) * grid->width + preview_x].fg,
                            &palette.secondary_text, sizeof(SDL_Color));
        assert_int_equal(count_material_cells_in_box(grid, canvas_x - 1, canvas_y - 1,
                                                     5, 5), 0);
        /* The drawable area is a lattice, not a field of marks. The cell the pattern painted
           holds its glyph; the intersection between cells is a '+' of the divider role; the
           empty cells are *blank* -- a space, never a '.' -- so the canvas reads as a grid of
           cells on a blank black background (owner, 2026-10-14: "The canvas also is filled
           with dots, not a grid, which is wrong"). */
        assert_int_equal(grid->cells[canvas_y * grid->width + canvas_x].glyph, (uint8_t)'A');
        assert_int_equal(grid->cells[(canvas_y + 1) * grid->width + canvas_x + 1].glyph,
                         (uint8_t)'+');
        assert_memory_equal(&grid->cells[(canvas_y + 1) * grid->width + canvas_x + 1].fg,
                            &palette.border, sizeof(SDL_Color));
        assert_int_equal(grid->cells[canvas_y * grid->width + canvas_x + 2].glyph, (uint8_t)' ');
        assert_int_equal(grid->cells[(canvas_y + 2) * grid->width + canvas_x].glyph, (uint8_t)' ');
        for (y = canvas_y - 1; y <= canvas_y + 3; y++)
            for (x = canvas_x - 1; x <= canvas_x + 3; x++)
                if (grid->cells[y * grid->width + x].glyph == '.') dotted = true;
        assert_false(dotted);
        /* The block -- preview, canvas and the frame beyond it -- is inside the columns the
           screen shows, and its right edge is the padding margin in from their edge: 130
           columns shown, two columns of padding, so the last drawn column is 127. */
        for (x = 0; x < grid->width; x++)
            if (grid->cells[(canvas_y - 1) * grid->width + x].glyph == '+')
                rightmost = x;
        assert_true(rightmost > canvas_x);
        assert_int_equal(rightmost, 127);
    }
    grid_destroy(grid);

    /* The menu is the canvas's only neighbour on the screen, so either horizontal key that
       would leave the canvas enters it and either horizontal key returns; the canvas's own
       far edge still enters the menu too. */
    zero_input(&input);
    input.editor_decrease_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.sprite_paint_focus, EDITOR_SPRITE_PAINT_FOCUS_MENU);
    zero_input(&input);
    input.editor_increase_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.sprite_paint_focus, EDITOR_SPRITE_PAINT_FOCUS_CANVAS);
    /* Walk to the canvas's own far column, then off it: the far edge enters the menu. */
    assert_int_equal(editor.sprite_paint_x, 0U);
    zero_input(&input);
    input.editor_increase_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.sprite_paint_x, 1U);
    assert_int_equal(editor.sprite_paint_focus, EDITOR_SPRITE_PAINT_FOCUS_CANVAS);
    zero_input(&input);
    input.editor_increase_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.sprite_paint_focus, EDITOR_SPRITE_PAINT_FOCUS_MENU);
    zero_input(&input);
    strcpy(input.text_input, "X");
    input.text_input_len = 1;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.sprite_document.cells[0].glyph, 'A');

    editor.sprite_paint_menu_index = 3U;
    zero_input(&input);
    input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.sprite_document.frame_count, 1U);
    assert_int_equal(editor.sprite_document.cells[0].glyph, 'B');
    /* The canvas sits in the same columns whether or not it is flanked by previews: it must not
       move when a frame is added or removed (owner, 2026-10-14: "The canvas shouldnt move when
       adding more frames. It should be in the same location no matter what. The location its in
       when there are frames added ... should be the location it always sits"). The block is
       three fixed slots and the canvas being painted always takes the middle one, so with the
       second frame gone the canvas has not moved a column and the slots either side of it are
       empty. */
    {
        Grid *alone = grid_create(160, 160);
        int found = -1;
        int x;
        assert_non_null(alone);
        unified_editor_set_interface_viewport(&editor, 130, 80);
        unified_editor_render_text_overlay(&editor, alone, 0.0, false);
        for (x = 0; x < alone->width; x++)
            if (alone->cells[canvas_y * alone->width + x].glyph == 'B') found = x;
        assert_int_equal(found, canvas_x);
        for (x = canvas_x - 8; x < canvas_x - 1; x++)
            assert_int_equal(alone->cells[(canvas_y - 1) * alone->width + x].glyph, 0U);
        for (x = canvas_x + 4; x <= canvas_x + 10; x++)
            assert_int_equal(alone->cells[(canvas_y - 1) * alone->width + x].glyph, 0U);
        grid_destroy(alone);
    }
    zero_input(&input);
    input.editor_save_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.sprite_document.dirty);
    assert_null(asset_registry_get_sprite_animation(&g_assets, 4));
    assert_int_equal(asset_registry_get_sprite(&g_assets, 4)->pattern[0].glyph, 'B');

    editor.sprite_paint_menu_index = 2U;
    zero_input(&input);
    input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.sprite_document.frame_count, 2U);
    assert_true(editor.sprite_document.dirty);
    zero_input(&input);
    input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.sprite_menu_stage, EDITOR_SPRITE_MENU_ACTIONS);
    assert_int_equal(editor.sprite_document.frame_count, 1U);
    assert_false(editor.sprite_document.dirty);

    unified_editor_destroy(&editor);
    path_in_tmpdir(path, sizeof(path), "sprite_animation_painter.txt");
    remove(path);
    assert_true(snprintf(sprite_directory, sizeof(sprite_directory), "%s/4",
                         sprite_root) > 0);
    assert_true(snprintf(path, sizeof(path), "%s/animation.txt", sprite_directory) > 0);
    remove(path);
    assert_true(snprintf(path, sizeof(path), "%s/frame_000.txt", sprite_directory) > 0);
    remove(path);
    rmdir(sprite_directory);
    rmdir(sprite_root);
    free(g_assets.sprites[4].pattern);
    memset(&g_assets.sprites[4], 0, sizeof(g_assets.sprites[4]));
}

static void test_object_place_runtime_edit_undo_and_remove(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    PatternCell pattern = {(uint8_t)'O', UINT16_C(1)};
    SceneInstanceId id;
    (void)state;
    assert_int_equal(load_editor(&editor, "object.txt"), 0);
    assert_true(asset_registry_set_sprite(&g_assets, 1U, 1, 1, &pattern));
    g_assets.objects[1] = (ObjectAsset){.name = "crate", .sprite_id = 1U,
        .front_direction = 0.0, .attributes = OBJECT_ATTRIBUTE_SIMPLE, .loaded = true};
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input);
    input.editor_place_object_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.document.object_count, 1U);
    assert_int_equal(editor.runtime_world.num_objects, 1);
    assert_int_equal(editor.runtime_world.num_sprites, 1);
    assert_int_equal(editor.selection.type, SELECTION_OBJECT);
    id = editor.document.objects[0].id;
    editor.object_field = EDITOR_OBJECT_FIELD_DIRECTION;
    zero_input(&input); input.editor_increase_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(scene_document_find_object(&editor.document, id)->front_direction == 0.25);
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_true(scene_document_find_object(&editor.document, id)->front_direction == 0.0);
    assert_int_equal(unified_editor_remove_object(&editor, id), CMD_RESULT_OK);
    assert_int_equal(editor.document.object_count, 0U);
    unified_editor_destroy(&editor);
}

static void test_text_entry_submenus_block_movement_select_and_letter_actions(
    void **state
) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    PatternCell glyph = {(uint8_t)'S', UINT16_C(1)};
    SelectionTarget original;
    double x;
    double y;
    size_t light_count;
    size_t sprite_count;
    size_t trigger_count;
    size_t object_count;
    char light_path[512];
    (void)state;

    assert_int_equal(load_editor(&editor, "text_lock_material.txt"), 0);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    select_east_wall(&editor);
    original = editor.selection;
    editor.material_picker_open = true;
    x = camera.transform.pos.x;
    y = camera.transform.pos.y;
    light_count = editor.document.light_count;
    sprite_count = editor.document.sprite_count;
    trigger_count = editor.document.trigger_count;
    object_count = editor.document.object_count;
    zero_input(&input);
    input.forward = true;
    input.editor_select_pressed = true;
    input.editor_place_light_pressed = true;
    input.editor_place_sprite_pressed = true;
    input.editor_place_trigger_pressed = true;
    input.editor_place_object_pressed = true;
    strcpy(input.text_input, "e");
    input.text_input_len = 1;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(camera.transform.pos.x == x && camera.transform.pos.y == y);
    assert_memory_equal(&editor.selection, &original, sizeof(original));
    assert_string_equal(editor.material_search_text, "e");
    assert_int_equal(editor.document.light_count, light_count);
    assert_int_equal(editor.document.sprite_count, sprite_count);
    assert_int_equal(editor.document.trigger_count, trigger_count);
    assert_int_equal(editor.document.object_count, object_count);
    unified_editor_destroy(&editor);

    assert_int_equal(load_editor(&editor, "text_lock_object.txt"), 0);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    select_east_wall(&editor);
    original = editor.selection;
    editor.object_picker_open = true;
    x = camera.transform.pos.x;
    y = camera.transform.pos.y;
    zero_input(&input);
    input.forward = true;
    input.editor_select_pressed = true;
    strcpy(input.text_input, "e");
    input.text_input_len = 1;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(camera.transform.pos.x == x && camera.transform.pos.y == y);
    assert_memory_equal(&editor.selection, &original, sizeof(original));
    assert_string_equal(editor.object_search_text, "e");
    unified_editor_destroy(&editor);

    path_in_tmpdir(light_path, sizeof(light_path), "text_lock_light.tscene");
    open_pickable_light(&editor, &camera, light_path);
    original = editor.selection;
    editor.light_value_editing = true;
    editor.light_value_text[0] = '\0';
    editor.light_value_text_length = 0U;
    x = camera.transform.pos.x;
    y = camera.transform.pos.y;
    zero_input(&input);
    input.forward = true;
    input.editor_select_pressed = true;
    strcpy(input.text_input, "2");
    input.text_input_len = 1;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(camera.transform.pos.x == x && camera.transform.pos.y == y);
    assert_memory_equal(&editor.selection, &original, sizeof(original));
    assert_string_equal(editor.light_value_text, "2");
    unified_editor_destroy(&editor);
    remove(light_path);

    assert_int_equal(load_editor(&editor, "text_lock_paint.txt"), 0);
    assert_true(asset_registry_set_sprite(&g_assets, 1U, 1, 1, &glyph));
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    select_east_wall(&editor);
    original = editor.selection;
    assert_int_equal(sprite_document_create(
        &editor.sprite_document, &g_assets, 1U, 1U), SPRITE_DOCUMENT_OK);
    editor.sprite_menu_open = true;
    editor.sprite_menu_stage = EDITOR_SPRITE_MENU_PAINT;
    editor.sprite_paint_material = 1U;
    zero_input(&input);
    input.editor_select_pressed = true;
    strcpy(input.text_input, "e");
    input.text_input_len = 1;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_memory_equal(&editor.selection, &original, sizeof(original));
    assert_int_equal(editor.sprite_document.cells[0].glyph, (uint8_t)'e');
    unified_editor_destroy(&editor);
    free(g_assets.sprites[1].pattern);
    memset(&g_assets.sprites[1], 0, sizeof(g_assets.sprites[1]));
}

static void test_object_sprite_picker_assignment_and_undo(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    PatternCell first = {(uint8_t)'1', UINT16_C(1)};
    PatternCell second = {(uint8_t)'2', UINT16_C(1)};
    (void)state;
    assert_int_equal(load_editor(&editor, "object_picker.txt"), 0);
    assert_true(asset_registry_set_sprite(&g_assets, 1U, 1, 1, &first));
    assert_true(asset_registry_set_sprite(&g_assets, 2U, 1, 1, &second));
    g_assets.objects[1] = (ObjectAsset){.name = "crate", .sprite_id = 1U,
        .attributes = OBJECT_ATTRIBUTE_SIMPLE, .loaded = true};
    g_assets.objects[2] = (ObjectAsset){.name = "barrel", .sprite_id = 2U,
        .attributes = OBJECT_ATTRIBUTE_SIMPLE, .loaded = true};
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input);
    update_with(&editor, &camera, &input);
    assert_int_equal(unified_editor_place_object(&editor, 1U), CMD_RESULT_OK);
    assert_int_equal(editor.document.objects[0].sprite_asset, 1U);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Sprite"));
    assert_true(grid_contains_text(grid, "Remove"));
    assert_false(grid_contains_text(grid, "Create def"));
    grid_destroy(grid);

    editor.object_field = EDITOR_OBJECT_FIELD_ASSET;
    zero_input(&input); input.editor_confirm_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.object_picker_open);
    zero_input(&input); snprintf(input.text_input, sizeof(input.text_input), "2");
    input.text_input_len = 1;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.object_search_result_count, 1U);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.object_picker_open);
    assert_int_equal(editor.document.objects[0].sprite_asset, 2U);
    assert_int_equal(editor.document.objects[0].asset.id, 1U);
    assert_int_equal(editor.runtime_world.objects[0].sprite_id, 2U);
    assert_int_equal(editor.runtime_world.sprites[0].sprite_id, 2U);
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_int_equal(editor.document.objects[0].sprite_asset, 1U);
    unified_editor_destroy(&editor);
    free(g_assets.sprites[1].pattern);
    memset(&g_assets.sprites[1], 0, sizeof(g_assets.sprites[1]));
    free(g_assets.sprites[2].pattern);
    memset(&g_assets.sprites[2], 0, sizeof(g_assets.sprites[2]));
}

static void test_trigger_place_inspect_runtime_remove_and_round_trip(void **state) {
    UnifiedEditorState ed;
    SceneDocument reopened;
    SceneDiagnostic diagnostic;
    Camera cam;
    InputState in;
    Grid *grid;
    SceneInstanceId id;
    DocumentStateId authored_state;
    char path[512];
    (void)state;
    assert_int_equal(load_editor(&ed, "trigger_workflow.txt"), 0);
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    set_horizontal_hover(&ed, SELECTION_FLOOR, 3, 2);
    zero_input(&in);
    in.editor_place_trigger_pressed = true;
    assert_true(update_with(&ed, &cam, &in).keyboard_consumed);
    assert_int_equal(ed.document.trigger_count, 1U);
    id = ed.document.triggers[0].id;
    assert_int_equal(ed.selection.type, SELECTION_TRIGGER);
    assert_int_equal(ed.inspector_kind, EDITOR_INSPECTOR_TRIGGER);
    assert_true(ed.document.triggers[0].min_x == 3.0);
    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Inspector: trigger"));
    assert_true(grid_contains_text(grid, "Min X"));
    grid_destroy(grid);

    ed.trigger_field = EDITOR_TRIGGER_FIELD_PAYLOAD;
    zero_input(&in);
    in.editor_increase_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.document.triggers[0].flag_id, 2U);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.triggers[0].flag_id, 1U);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.triggers[0].flag_id, 2U);

    authored_state = ed.document.current_state;
    cam.transform.pos.x = 3.5;
    cam.transform.pos.y = 2.5;
    zero_input(&in);
    update_with(&ed, &cam, &in);
    assert_true(entity_trigger_session_flag(&ed.trigger_session, 2U));
    assert_int_equal(ed.document.current_state, authored_state);

    path_in_tmpdir(path, sizeof(path), "trigger_workflow.tscene");
    assert_save_committed(unified_editor_save_as(
        &ed, path, "trigger_workflow"));
    scene_document_init(&reopened);
    assert_int_equal(scene_document_load_native(&reopened, path, &diagnostic), SCENE_LOAD_OK);
    assert_non_null(scene_document_find_trigger(&reopened, id));
    scene_document_destroy(&reopened);

    ed.trigger_field = EDITOR_TRIGGER_FIELD_REMOVE;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_TRIGGER_REMOVE_PROMPT);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.document.trigger_count, 0U);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_non_null(scene_document_find_trigger(&ed.document, id));
    unified_editor_destroy(&ed);
    remove(path);
}

static void select_surface_direct(
    UnifiedEditorState *ed, SelectionType type, int x, int y
) {
    ed->selection.type = type;
    ed->selection.value.horizontal = (HorizontalSurfaceRef){x, y};
    ed->inspector_open = true;
    ed->inspector_kind = editor_domain_inspector_kind(ed->selection);
    ed->surface_field = EDITOR_SURFACE_FIELD_DECALS;
    assert_true(editor_selection_set_reset(&ed->selection_set, ed->selection));
}

static void select_wall_face_direct(
    UnifiedEditorState *ed, int x, int y, WallFace face
) {
    ed->selection.type = SELECTION_WALL_FACE;
    ed->selection.value.wall_face = (WallFaceRef){x, y, face};
    ed->inspector_open = true;
    ed->inspector_kind = EDITOR_INSPECTOR_WALL_MATERIAL;
    ed->surface_field = EDITOR_SURFACE_FIELD_DECALS;
    assert_true(editor_selection_set_reset(&ed->selection_set, ed->selection));
}

static void add_horizontal_selection(
    UnifiedEditorState *ed, SelectionType type, int x, int y
) {
    SelectionTarget target = {0};
    target.type = type;
    target.value.horizontal = (HorizontalSurfaceRef){x, y};
    assert_true(editor_selection_set_add(&ed->selection_set, target));
    ed->selection = target;
}

static void test_decal_place_each_surface_defaults_and_undo_redo(void **state) {
    UnifiedEditorState ed;
    const SceneDecalInstance *decal;
    SceneInstanceId id;
    (void)state;
    assert_int_equal(load_editor(&ed, "decal_surfaces.txt"), 0);
    select_surface_direct(&ed, SELECTION_FLOOR, 1, 2);
    assert_int_equal(unified_editor_place_decal(&ed, 6U, 1.0, 0.5), CMD_RESULT_OK);
    decal = &ed.document.decals[0];
    assert_int_equal(decal->surface, SCENE_DECAL_SURFACE_FLOOR);
    assert_true(decal->x == 1.5 && decal->y == 2.5 && decal->z == 0.0);
    assert_true(decal->rotation == 0.0 && decal->depth == 0.1);
    assert_int_equal(ed.runtime_world.num_decals, 1);
    id = decal->id;
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.decal_count, 0U);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.decals[0].id, id);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);

    select_surface_direct(&ed, SELECTION_CEILING, 3, 1);
    assert_int_equal(unified_editor_place_decal(&ed, 6U, 0.5, 1.0), CMD_RESULT_OK);
    decal = &ed.document.decals[0];
    assert_int_equal(decal->surface, SCENE_DECAL_SURFACE_CEILING);
    assert_true(decal->x == 3.5 && decal->y == 1.5 && decal->z == 1.0);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);

    {
        const struct { WallFace face; int anchor_x; int anchor_y; int side; double rotation; } cases[] = {
            {WALL_FACE_EAST, 2, 2, 0, 0.0},
            {WALL_FACE_WEST, 1, 2, 0, PI},
            {WALL_FACE_SOUTH, 2, 2, 1, PI * 0.5},
            {WALL_FACE_NORTH, 2, 1, 1, -PI * 0.5}
        };
        for (size_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); i++) {
            select_wall_face_direct(&ed, 2, 2, cases[i].face);
            assert_int_equal(unified_editor_place_decal(
                &ed, 6U, 0.5, 0.5), CMD_RESULT_OK);
            decal = &ed.document.decals[0];
            assert_int_equal(decal->surface, SCENE_DECAL_SURFACE_WALL);
            assert_int_equal(decal->map_x, cases[i].anchor_x);
            assert_int_equal(decal->map_y, cases[i].anchor_y);
            assert_int_equal(decal->side, cases[i].side);
            assert_true(decal->rotation == cases[i].rotation);
            assert_true(decal->u == 0.25 && decal->v == 0.25);
            assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
        }
    }
    unified_editor_destroy(&ed);
}

static void test_decal_surface_menu_selects_stable_id(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    SceneInstanceId first;
    SceneInstanceId second;
    Grid *grid;
    (void)state;
    assert_int_equal(load_editor(&ed, "decal_menu.txt"), 0);
    select_surface_direct(&ed, SELECTION_FLOOR, 1, 1);
    assert_int_equal(unified_editor_place_decal(&ed, 6U, 1.0, 1.0), CMD_RESULT_OK);
    first = ed.document.decals[0].id;
    select_surface_direct(&ed, SELECTION_FLOOR, 1, 1);
    assert_int_equal(unified_editor_place_decal(&ed, 6U, 0.5, 0.5), CMD_RESULT_OK);
    second = ed.document.decals[1].id;
    (void)second;
    select_surface_direct(&ed, SELECTION_FLOOR, 1, 1);
    camera_init(&cam, 1.5, 1.5, 0.0, PI / 2.0);
    zero_input(&in); in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_true(ed.decal_menu_open);
    assert_int_equal(ed.decal_menu_stage, EDITOR_DECAL_MENU_LIST);
    grid = grid_create(260, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Add decal..."));
    assert_true(grid_contains_text(grid, "decal:"));
    assert_corner_panel(grid);
    grid_destroy(grid);
    zero_input(&in); in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.selection.type, SELECTION_DECAL);
    assert_int_equal(ed.selection.value.decal.id, first);
    assert_int_equal(ed.inspector_kind, EDITOR_INSPECTOR_DECAL);
    unified_editor_destroy(&ed);
}

static void test_decal_wall_surface_menu_excludes_opposite_face(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    SceneInstanceId east_id;
    (void)state;
    assert_int_equal(load_editor(&ed, "decal_wall_faces.txt"), 0);
    select_wall_face_direct(&ed, 2, 2, WALL_FACE_EAST);
    assert_int_equal(unified_editor_place_decal(&ed, 6U, 0.5, 0.5), CMD_RESULT_OK);
    east_id = ed.document.decals[0].id;
    select_wall_face_direct(&ed, 3, 2, WALL_FACE_WEST);
    assert_int_equal(unified_editor_place_decal(&ed, 6U, 0.5, 0.5), CMD_RESULT_OK);
    select_wall_face_direct(&ed, 2, 2, WALL_FACE_EAST);
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&in); in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in); in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.selection.type, SELECTION_DECAL);
    assert_int_equal(ed.selection.value.decal.id, east_id);
    unified_editor_destroy(&ed);
}

static void test_decal_edit_remove_prompt_and_round_trip(void **state) {
    UnifiedEditorState ed;
    UnifiedEditorState *reopened;
    Camera cam;
    InputState in;
    SceneInstanceId id;
    char path[512];
    const SceneDecalInstance *decal;
    (void)state;
    assert_int_equal(load_editor(&ed, "decal_edit.txt"), 0);
    select_surface_direct(&ed, SELECTION_FLOOR, 2, 2);
    assert_int_equal(unified_editor_place_decal(&ed, 6U, 1.0, 1.0), CMD_RESULT_OK);
    id = ed.document.decals[0].id;
    assert_int_equal(unified_editor_set_decal_field_value(
        &ed, EDITOR_DECAL_FIELD_WIDTH, 2.0), CMD_RESULT_OK);
    assert_int_equal(unified_editor_set_decal_field_value(
        &ed, EDITOR_DECAL_FIELD_ROTATION, 1.25), CMD_RESULT_OK);
    assert_true(scene_document_find_decal(&ed.document, id)->width == 2.0);
    assert_true(ed.runtime_world.decals[0].rotation == 1.25);
    ed.decal_field = EDITOR_DECAL_FIELD_REMOVE;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&in); in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_DECAL_REMOVE_PROMPT);
    zero_input(&in); in.editor_cancel_pressed = true;
    update_with(&ed, &cam, &in);
    assert_non_null(scene_document_find_decal(&ed.document, id));
    zero_input(&in); in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in); in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_null(scene_document_find_decal(&ed.document, id));
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    decal = scene_document_find_decal(&ed.document, id);
    assert_non_null(decal);
    assert_true(decal->width == 2.0 && decal->rotation == 1.25);
    path_in_tmpdir(path, sizeof(path), "decal_round_trip.tscene");
    assert_save_committed(unified_editor_save_as(
        &ed, path, "decal_round_trip"));
    reopened = malloc(sizeof(*reopened));
    assert_non_null(reopened);
    assert_true(unified_editor_init(reopened, &g_assets));
    assert_int_equal(unified_editor_open_native(reopened, path), SCENE_LOAD_OK);
    decal = scene_document_find_decal(&reopened->document, id);
    assert_non_null(decal);
    assert_true(decal->width == 2.0 && decal->rotation == 1.25);
    unified_editor_destroy(reopened);
    free(reopened);
    unified_editor_destroy(&ed);
    remove(path);
}

static void test_decal_create_empty_flow_saves_refreshes_and_places(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char palettes[512];
    char materials[512];
    char decals[512];
    char path[512];
    uint16_t new_asset;
    (void)state;
    assert_int_equal(load_editor(&ed, "decal_create_empty.txt"), 0);
    path_in_tmpdir(palettes, sizeof(palettes), "palettes");
    path_in_tmpdir(materials, sizeof(materials), "materials");
    path_in_tmpdir(decals, sizeof(decals), "decals");
    assert_int_equal(test_mkdir(palettes), 0);
    assert_int_equal(test_mkdir(materials), 0);
    assert_int_equal(test_mkdir(decals), 0);
    assert_true(snprintf(path, sizeof(path), "%s/1.txt", palettes) > 0);
    assert_int_equal(write_text_file(path,
        "near=10,20,30,255\nmid=10,20,30,255\nfar=10,20,30,255\n"), 0);
    assert_true(snprintf(path, sizeof(path), "%s/1.txt", materials) > 0);
    assert_int_equal(write_text_file(path, "palette=1\nglyphs=####\n"), 0);
    assert_true(unified_editor_set_asset_root(&ed, g_tmpdir));
    select_surface_direct(&ed, SELECTION_CEILING, 1, 1);
    ed.decal_menu_open = true;
    ed.decal_menu_stage = EDITOR_DECAL_MENU_CREATE_DIMENSIONS;
    ed.decal_create_cols = 3U;
    ed.decal_create_rows = 2U;
    camera_init(&cam, 1.5, 1.5, 0.0, PI / 2.0);
    new_asset = asset_registry_allocate_decal_pattern_id(&g_assets);
    assert_true(snprintf(path, sizeof(path), "%s/%u.txt", decals,
                         (unsigned)new_asset) > 0);
    zero_input(&in); in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(access(path, F_OK), 0);
    assert_non_null(asset_registry_get_decal_pattern(&g_assets, new_asset));
    assert_int_equal(asset_registry_get_decal_pattern(&g_assets, new_asset)->cols, 3);
    assert_int_equal(asset_registry_get_decal_pattern(&g_assets, new_asset)->rows, 2);
    assert_int_equal(ed.document.decal_count, 1U);
    assert_int_equal(ed.document.decals[0].asset.id, new_asset);
    unified_editor_destroy(&ed);
    remove(path);
    assert_true(snprintf(path, sizeof(path), "%s/1.txt", palettes) > 0); remove(path);
    assert_true(snprintf(path, sizeof(path), "%s/1.txt", materials) > 0); remove(path);
    rmdir(palettes); rmdir(materials); rmdir(decals);
    restore_baseline_assets();
}

static void test_decal_capacity_and_runtime_edit_failure_are_atomic(void **state) {
    UnifiedEditorState ed;
    SceneInstanceId next_id;
    size_t history_count;
    double width;
    (void)state;
    assert_int_equal(load_editor(&ed, "decal_atomic.txt"), 0);
    select_surface_direct(&ed, SELECTION_FLOOR, 1, 1);
    ed.document.decals = calloc(SCENE_MAX_DECALS, sizeof(*ed.document.decals));
    assert_non_null(ed.document.decals);
    ed.document.decal_count = ed.document.decal_capacity = SCENE_MAX_DECALS;
    for (size_t i = 0U; i < SCENE_MAX_DECALS; i++)
        ed.document.decals[i].id = i + 1U;
    ed.document.next_instance_id = 300U;
    assert_int_equal(unified_editor_place_decal(
        &ed, 6U, 1.0, 1.0), CMD_RESULT_INVALID_TARGET);
    assert_int_equal(ed.document.next_instance_id, 300U);
    assert_int_equal(ed.history.count, 0U);
    ed.document.decal_count = 0U;
    assert_int_equal(unified_editor_place_decal(
        &ed, 6U, 1.0, 1.0), CMD_RESULT_OK);
    width = ed.document.decals[0].width;
    history_count = ed.history.count;
    next_id = ed.document.next_instance_id;
    unified_editor_set_runtime_build_failure_for_test(true);
    assert_int_equal(unified_editor_set_decal_field_value(
        &ed, EDITOR_DECAL_FIELD_WIDTH, 2.0), CMD_RESULT_OUT_OF_MEMORY);
    unified_editor_set_runtime_build_failure_for_test(false);
    assert_true(ed.document.decals[0].width == width);
    assert_int_equal(ed.history.count, history_count);
    assert_int_equal(ed.history.cursor, history_count);
    assert_int_equal(ed.document.next_instance_id, next_id);
    unified_editor_destroy(&ed);
}

static void test_clean_switch_and_failed_load_preserve(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char first[512];
    char second[512];
    SelectionTarget selection_before;
    (void)state;

    assert_int_equal(prepare_catalog_maps(first, sizeof(first), second,
                                          sizeof(second)), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, first), SCENE_LOAD_OK);
    assert_int_equal(unified_editor_begin_map_open(&ed, g_tmpdir), MAP_CATALOG_OK);
    ed.map_chooser_index = 1;
    camera_init(&cam, 4.0, 5.0, 0.5, PI / 2.0);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    /* Switching via the legacy-current chooser now imports the target. */
    assert_null(ed.document.path);
    assert_string_equal(scene_document_get_legacy_source_path(&ed.document),
                        second);
    assert_true(scene_document_is_imported_unsaved(&ed.document));
    assert_int_equal(ed.document.map.width, 3);
    assert_int_equal(ed.history.count, 0);
    assert_float_equal(cam.transform.pos.y, 5.0, 0.0001);

    assert_int_equal(unified_editor_load_scene(&ed, first), SCENE_LOAD_OK);
    select_east_wall(&ed);
    selection_before = ed.selection;
    assert_int_equal(unified_editor_begin_map_open(&ed, g_tmpdir), MAP_CATALOG_OK);
    ed.map_chooser_index = 1;
    assert_int_equal(remove(second), 0);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_MAP_CHOOSER);
    assert_int_equal(ed.status, EDITOR_STATUS_LOAD_FAILED);
    /* The previously loaded first document (legacy load) is preserved. */
    assert_string_equal(ed.document.path, first);
    assert_memory_equal(&ed.selection, &selection_before,
                        sizeof(selection_before));
    assert_true(ed.inspector_open);
    assert_float_equal(cam.transform.pos.x, 4.0, 0.0001);

    unified_editor_destroy(&ed);
    remove(first);
}

static void test_dirty_switch_cancel_discard_and_failure(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char first[512];
    char second[512];
    (void)state;

    assert_int_equal(prepare_catalog_maps(first, sizeof(first), second,
                                          sizeof(second)), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, first), SCENE_LOAD_OK);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_int_equal(unified_editor_begin_map_open(&ed, g_tmpdir), MAP_CATALOG_OK);
    ed.map_chooser_index = 1;
    camera_init(&cam, 3.0, 3.0, 0.0, PI / 2.0);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_DIRTY_OPEN_PROMPT);
    assert_int_equal(ed.dirty_open_choice, EDITOR_DIRTY_OPEN_CANCEL);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_MAP_CHOOSER);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_string_equal(ed.document.path, first);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_previous_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.dirty_open_choice, EDITOR_DIRTY_OPEN_DISCARD);
    assert_int_equal(remove(second), 0);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_MAP_CHOOSER);
    /* Load failed; original legacy-loaded first document is preserved. */
    assert_true(scene_document_is_dirty(&ed.document));
    assert_string_equal(ed.document.path, first);
    assert_int_equal(east_wall_mat(&ed), 2);
    assert_int_equal(ed.history.count, 1);

    assert_int_equal(write_text_file(second, SECOND_MAP), 0);
    assert_int_equal(unified_editor_begin_map_open(&ed, NULL), MAP_CATALOG_OK);
    ed.map_chooser_index = 1;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_previous_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    /* Successful switch through legacy-current chooser imports second. */
    assert_null(ed.document.path);
    assert_string_equal(scene_document_get_legacy_source_path(&ed.document),
                        second);
    assert_true(scene_document_is_imported_unsaved(&ed.document));
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(ed.selection.type, SELECTION_NONE);
    assert_int_equal(ed.history.count, 0);

    unified_editor_destroy(&ed);
    remove(first);
    remove(second);
}

static void test_dirty_save_success_then_switch_and_save_failure(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char first[512];
    char second[512];
    char saved[4096];
    char native_saved[512];
    (void)state;

    assert_int_equal(prepare_catalog_maps(first, sizeof(first), second,
                                          sizeof(second)), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    set_scene_root(&ed, g_tmpdir);
    path_in_tmpdir(native_saved, sizeof(native_saved), "dirty_saved.tscene");
    remove(native_saved);
    assert_int_equal(unified_editor_load_scene(&ed, first), SCENE_LOAD_OK);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_int_equal(unified_editor_begin_map_open(&ed, g_tmpdir), MAP_CATALOG_OK);
    ed.map_chooser_index = 1;
    camera_init(&cam, 3.0, 3.0, 0.0, PI / 2.0);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_next_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.dirty_open_choice, EDITOR_DIRTY_OPEN_SAVE);
    assert_int_equal(remove(second), 0);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    enter_save_name_and_confirm(&ed, &cam, "dirty_saved");
    assert_int_equal(ed.modal, EDITOR_MODAL_MAP_CHOOSER);
    assert_int_equal(ed.status, EDITOR_STATUS_LOAD_FAILED);
    /* Original legacy-loaded first document is preserved; save succeeded. */
    assert_string_equal(ed.document.path, native_saved);
    assert_false(scene_document_is_dirty(&ed.document));
    assert_int_equal(east_wall_mat(&ed), 2);
    assert_int_equal(ed.history.count, 1);
    assert_int_equal(read_text_file(native_saved, saved, sizeof(saved)), 0);
    assert_non_null(strstr(saved, "002"));

    assert_int_equal(write_text_file(second, SECOND_MAP), 0);
    assert_int_equal(unified_editor_begin_map_open(&ed, NULL), MAP_CATALOG_OK);
    ed.map_chooser_index = 1;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    /* Switch imports second through the SceneDocument boundary. */
    assert_null(ed.document.path);
    assert_string_equal(scene_document_get_legacy_source_path(&ed.document),
                        second);
    assert_true(scene_document_is_imported_unsaved(&ed.document));

    assert_int_equal(unified_editor_load_scene(&ed, first), SCENE_LOAD_OK);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 12), CMD_RESULT_OK);
    {
        char missing_root[512];
        path_in_tmpdir(missing_root, sizeof(missing_root), "missing-save-root");
        set_scene_root(&ed, missing_root);
    }
    assert_int_equal(unified_editor_begin_map_open(&ed, NULL), MAP_CATALOG_OK);
    ed.map_chooser_index = 1;
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_next_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    enter_save_name_and_confirm(&ed, &cam, "cannot_save");
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    assert_int_equal(ed.status, EDITOR_STATUS_SAVE_FAILED);
    assert_string_equal(ed.document.path, first);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(east_wall_mat(&ed), 12);
    assert_int_equal(ed.history.count, 1);

    unified_editor_destroy(&ed);
    remove(native_saved);
    remove(first);
    remove(second);
}

static void test_authoritative_map_updates_without_state_reset(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);

    Map *map_before = scene_document_get_map_for_runtime(&ed.document);
    AssetRegistry *assets_before = ed.assets;
    SelectionTarget selection_before = ed.selection;

    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_ptr_equal(scene_document_get_map_for_runtime(&ed.document), map_before);
    assert_ptr_equal(ed.assets, assets_before);
    assert_int_equal(map_get(map_before, 4, 2)->material_id, 2);
    assert_memory_equal(&ed.selection, &selection_before, sizeof(selection_before));
    assert_true(ed.inspector_open);

    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_ptr_equal(scene_document_get_map_for_runtime(&ed.document), map_before);
    assert_int_equal(map_get(map_before, 4, 2)->material_id, 1);

    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_ptr_equal(scene_document_get_map_for_runtime(&ed.document), map_before);
    assert_int_equal(map_get(map_before, 4, 2)->material_id, 2);

    unified_editor_destroy(&ed);
}

static void test_overlay_marks_unloaded_selected_material_missing(void **state) {
    (void)state;
    char path[512];
    UnifiedEditorState ed;
    Grid *grid;

    path_in_tmpdir(path, sizeof(path), "map.txt");
    assert_int_equal(write_text_file(path, "333\n303\n333\n"), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, path), SCENE_LOAD_OK);
    ed.selection.type = SELECTION_WALL_FACE;
    ed.selection.value.wall_face = (WallFaceRef){0, 0, WALL_FACE_WEST};

    grid = grid_create(100, 30);
    assert_non_null(grid);
    unified_editor_render_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "mat:3 (missing)"));

    grid_destroy(grid);
    unified_editor_destroy(&ed);
}

/* ===================================================================
 *  Phase 4 tests
 * =================================================================== */

static void test_init_destroy(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_true(ed.active);
    assert_int_equal(ed.mode, EDITOR_MODE_WALK);
    assert_int_equal(ed.selection.type, SELECTION_NONE);
    assert_false(ed.hover.valid);
    assert_ptr_equal(ed.assets, &g_assets);
    unified_editor_destroy(&ed);
    assert_false(ed.active);
}

static void test_r8_i3_walk_step_block_and_document_reset(void **state) {
    UnifiedEditorState ed;
    Camera camera;
    InputState input;
    size_t first;
    size_t second;
    (void)state;
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    camera_init(&camera, 2.98, 2.5, 0.0, PI / 2.0);
    first = 2U * (size_t)ed.document.map.width + 3U;
    second = 2U * (size_t)ed.document.map.width + 4U;
    ed.document.authored_cells[first].floor_height_step = UINT16_C(0x0040);
    ed.document.authored_cells[first].ceiling_height_step = UINT16_C(0x0140);
    ed.document.authored_cells[second].floor_height_step = UINT16_C(0x00C0);
    ed.document.authored_cells[second].ceiling_height_step = UINT16_C(0x01C0);
    memset(&input, 0, sizeof(input));
    input.forward = true;
    (void)unified_editor_update(&ed, &input, &camera, 0.016);
    assert_true(camera.transform.pos.x > 3.0);
    assert_float_equal(camera.z, 0.75, 0.000001);
    assert_true(ed.vertical_physics.grounded);

    camera.transform.pos.x = 3.98;
    (void)unified_editor_update(&ed, &input, &camera, 0.016);
    assert_float_equal(camera.transform.pos.x, 3.98, 0.000001);
    assert_float_equal(camera.z, 0.75, 0.000001);
    assert_int_equal(ed.status, EDITOR_STATUS_PLAYER_BLOCKED);

    ed.vertical_physics.velocity_z = -4.0;
    ed.vertical_physics.initialized = true;
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    assert_false(ed.vertical_physics.initialized);
    assert_float_equal(ed.vertical_physics.velocity_z, 0.0, 0.000001);
    unified_editor_destroy(&ed);
}

static void test_r8_i4_jump_and_air_control_adapter(void **state) {
    UnifiedEditorState ed;
    Camera camera;
    InputState input;
    double before_x;
    double first_velocity;
    (void)state;
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    ed.document.movement.air_control_scale = 0.5;
    memset(&input, 0, sizeof(input));
    input.forward = true;
    input.editor_jump_pressed = true;
    before_x = camera.transform.pos.x;
    (void)unified_editor_update(&ed, &input, &camera, 0.016);
    assert_false(ed.vertical_physics.grounded);
    assert_true(camera.z > 0.5);
    assert_float_equal(camera.transform.pos.x - before_x, 0.024, 0.000001);
    first_velocity = ed.vertical_physics.velocity_z;
    (void)unified_editor_update(&ed, &input, &camera, 0.016);
    assert_true(ed.vertical_physics.velocity_z < first_velocity);

    unified_editor_destroy(&ed);
}

static void test_r8_i5_vertical_authoring_tuning_overlay_and_round_trip(void **state) {
    UnifiedEditorState editor;
    UnifiedEditorState *reopened;
    Camera camera;
    InputState input;
    Grid *grid;
    char path[512];
    size_t index;
    (void)state;
    assert_true(unified_editor_init(&editor, &g_assets));
    assert_int_equal(unified_editor_new_scene(&editor), SCENE_LOAD_OK);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    select_surface_direct(&editor, SELECTION_FLOOR, 3, 2);
    index = 2U * (size_t)editor.document.map.width + 3U;
    editor.document.authored_cells[index].wall_material = 0U;

    editor.surface_field = EDITOR_SURFACE_FIELD_HEIGHT;
    memset(&input, 0, sizeof(input));
    input.editor_increase_pressed = true;
    assert_true(unified_editor_update(&editor, &input, &camera, 0.016)
                    .keyboard_consumed);
    assert_int_equal(editor.document.authored_cells[index].floor_height_step,
                     UINT16_C(0x0040));
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_int_equal(editor.document.authored_cells[index].floor_height_step,
                     SCENE_DEFAULT_FLOOR_HEIGHT_STEP);
    assert_int_equal(unified_editor_redo(&editor), CMD_RESULT_OK);

    add_horizontal_selection(&editor, SELECTION_FLOOR, 4, 2);
    assert_int_equal(unified_editor_step_selected_height(&editor, 1), CMD_RESULT_OK);
    assert_int_equal(editor.document.authored_cells[index].floor_height_step,
                     UINT16_C(0x0080));
    assert_int_equal(editor.document.authored_cells[index + 1U].floor_height_step,
                     UINT16_C(0x0040));
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_int_equal(editor.document.authored_cells[index].floor_height_step,
                     UINT16_C(0x0040));
    assert_int_equal(editor.document.authored_cells[index + 1U].floor_height_step,
                     SCENE_DEFAULT_FLOOR_HEIGHT_STEP);
    select_surface_direct(&editor, SELECTION_FLOOR, 3, 2);

    editor.surface_field = EDITOR_SURFACE_FIELD_REMOVE;
    memset(&input, 0, sizeof(input));
    input.editor_confirm_pressed = true;
    (void)unified_editor_update(&editor, &input, &camera, 0.016);
    assert_false(editor.document.authored_cells[index].floor_present);
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_true(editor.document.authored_cells[index].floor_present);
    assert_int_equal(unified_editor_redo(&editor), CMD_RESULT_OK);
    assert_false(editor.document.authored_cells[index].floor_present);

    editor.surface_field = EDITOR_SURFACE_FIELD_GRAVITY_DIRECTION;
    memset(&input, 0, sizeof(input));
    input.editor_increase_pressed = true;
    (void)unified_editor_update(&editor, &input, &camera, 0.016);
    assert_int_equal(editor.document.authored_cells[index].gravity_orientation,
                     SCENE_GRAVITY_DOWN);
    editor.surface_field = EDITOR_SURFACE_FIELD_GRAVITY_SCALE;
    (void)unified_editor_update(&editor, &input, &camera, 0.016);
    assert_int_equal(editor.document.authored_cells[index].gravity_scale_step,
                     UINT16_C(0x0040));

    editor.surface_field = EDITOR_SURFACE_FIELD_MOVEMENT;
    memset(&input, 0, sizeof(input));
    input.editor_confirm_pressed = true;
    (void)unified_editor_update(&editor, &input, &camera, 0.016);
    assert_true(editor.movement_menu_open);
    memset(&input, 0, sizeof(input));
    input.editor_decrease_pressed = true;
    (void)unified_editor_update(&editor, &input, &camera, 0.016);
    assert_true(editor.document.movement.gravity_magnitude == 9.3);

    grid = grid_create(260, 80);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    /* The panel's label column separates the label from its value, so the detail is
       the value and the keys rather than a second column hand-padded in the source. */
    assert_true(grid_contains_text(grid, "Height"));
    assert_true(grid_contains_text(grid, "0.25  Left/Right"));
    assert_true(grid_contains_text(grid, "Surface"));
    assert_true(grid_contains_text(grid, "removed"));
    assert_true(grid_contains_text(grid, "MOVEMENT"));
    assert_true(grid_contains_text(grid, "Cell grav dir"));
    assert_true(grid_contains_text(grid, "Map movement"));
    assert_true(grid_contains_text(grid, "Traversal:"));
    grid_destroy(grid);

    path_in_tmpdir(path, sizeof(path), "r8_i5.tscene");
    assert_save_committed(unified_editor_save_as(&editor, path, "r8_i5"));
    reopened = malloc(sizeof(*reopened));
    assert_non_null(reopened);
    assert_true(unified_editor_init(reopened, &g_assets));
    assert_int_equal(unified_editor_open_native(reopened, path), SCENE_LOAD_OK);
    assert_int_equal(reopened->document.authored_cells[index].floor_height_step,
                     UINT16_C(0x0040));
    assert_false(reopened->document.authored_cells[index].floor_present);
    assert_int_equal(reopened->document.authored_cells[index].gravity_scale_step,
                     UINT16_C(0x0040));
    assert_true(reopened->document.movement.gravity_magnitude == 9.3);
    unified_editor_destroy(reopened);
    free(reopened);
    unified_editor_destroy(&editor);
}

static void test_init_null_rejects(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_false(unified_editor_init(NULL, &g_assets));
    assert_false(unified_editor_init(&ed, NULL));
}

static void test_load_success_resets_history_and_selection(void **state) {
    (void)state;
    char path[512];
    path_in_tmpdir(path, sizeof(path), "map.txt");
    assert_int_equal(write_text_file(path, VALID_MAP), 0);

    UnifiedEditorState ed;
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, path), SCENE_LOAD_OK);

    ed.selection.type = SELECTION_WALL_FACE;
    ed.selection.value.wall_face.map_x = 4;
    ed.selection.value.wall_face.map_y = 2;
    ed.selection.value.wall_face.face = WALL_FACE_WEST;
    ed.inspector_open = true;
    ed.inspector_kind = EDITOR_INSPECTOR_WALL_MATERIAL;
    ed.hover.valid = true;
    ed.mode = EDITOR_MODE_EDIT;
    assert_int_equal(command_history_set_ambient_intensity(
        &ed.history, &ed.document, 0.21), CMD_RESULT_OK);
    assert_int_equal(command_history_set_ambient_intensity(
        &ed.history, &ed.document, 0.30), CMD_RESULT_OK);
    assert_int_equal(command_history_set_ambient_intensity(
        &ed.history, &ed.document, 0.40), CMD_RESULT_OK);
    assert_int_equal(command_history_undo(&ed.history, &ed.document), CMD_RESULT_OK);
    assert_int_equal(ed.history.count, 3U);
    assert_int_equal(ed.history.cursor, 2U);

    assert_int_equal(unified_editor_load_scene(&ed, path), SCENE_LOAD_OK);
    assert_int_equal(ed.selection.type, SELECTION_NONE);
    assert_false(ed.hover.valid);
    assert_false(ed.inspector_open);
    assert_int_equal(ed.inspector_kind, EDITOR_INSPECTOR_NONE);
    assert_int_equal(ed.history.count, 0);
    assert_int_equal(ed.history.cursor, 0);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_int_equal(ed.status, EDITOR_STATUS_NONE);
    assert_false(scene_document_is_dirty(&ed.document));

    unified_editor_destroy(&ed);
}

static void test_new_generated_scene_installs_generated_map(void **state) {
    UnifiedEditorState ed;
    MapgenParameters parameters = mapgen_parameters_default();
    (void)state;
    assert_true(unified_editor_init(&ed, &g_assets));
    parameters.seed = UINT64_C(31);
    assert_int_equal(unified_editor_new_generated_scene(&ed, &parameters),
                     SCENE_LOAD_OK);
    assert_true(unified_editor_has_document(&ed));
    /* The generated document is an ordinary scene: no path, dirty, saveable. */
    assert_null(ed.document.path);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(ed.document.map.width, parameters.width);
    assert_int_equal(ed.document.map.height, parameters.height);
    /* Every generated cell names a known material: rock where the generator said rock, void
       elsewhere. A generated scene must never reference a material that does not exist. */
    for (int i = 0; i < ed.document.map.width * ed.document.map.height; i++) {
        int material = ed.document.map.cells[i].material_id;
        assert_true(material == 0 || material == parameters.solid_material);
    }
    /* The runtime world was rebuilt from the new document: spawn from the document, no lights
       because the generator places none. */
    assert_float_equal(ed.runtime_world.spawn_pos.x, 1.5, 0.0);
    assert_float_equal(ed.runtime_world.spawn_pos.y, 1.5, 0.0);
    assert_int_equal(ed.runtime_world.num_lights, 0);
    assert_int_equal(ed.status, EDITOR_STATUS_NONE);
    unified_editor_destroy(&ed);
}

static void test_new_generated_scene_refuses_bad_requests(void **state) {
    UnifiedEditorState ed;
    MapgenParameters bad = mapgen_parameters_default();
    MapCell *installed_cells;
    (void)state;
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    installed_cells = ed.document.map.cells;
    assert_non_null(installed_cells);
    /* Invalid parameters are refused before anything is allocated or replaced. */
    assert_int_equal(unified_editor_new_generated_scene(&ed, NULL),
                     SCENE_LOAD_VALIDATION_FAILED);
    bad.width = MAPGEN_MIN_DIMENSION - 1;
    assert_int_equal(unified_editor_new_generated_scene(&ed, &bad),
                     SCENE_LOAD_VALIDATION_FAILED);
    /* A failed request leaves the open document exactly where it was. */
    assert_ptr_equal(ed.document.map.cells, installed_cells);
    assert_int_equal(ed.document.map.width, 10);
    unified_editor_destroy(&ed);
}

static void test_request_new_generated_captures_parameters(void **state) {
    UnifiedEditorState ed;
    MapgenParameters parameters = mapgen_parameters_default();
    (void)state;
    assert_true(unified_editor_init(&ed, &g_assets));
    parameters.seed = UINT64_C(77);
    parameters.width = 20;
    parameters.height = 12;
    assert_true(mapgen_parameters_valid(&parameters));
    /* No document is open, so the request executes immediately rather than prompting. */
    unified_editor_request_new_generated(&ed, &parameters);
    assert_true(unified_editor_has_document(&ed));
    assert_int_equal(ed.document.map.width, 20);
    assert_int_equal(ed.document.map.height, 12);
    unified_editor_destroy(&ed);
}

static void test_load_failure_preserves_state(void **state) {
    (void)state;
    char good[512];
    char bad[512];
    path_in_tmpdir(good, sizeof(good), "map.txt");
    path_in_tmpdir(bad, sizeof(bad), "missing_nope.txt");
    assert_int_equal(write_text_file(good, VALID_MAP), 0);

    UnifiedEditorState ed;
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, good), SCENE_LOAD_OK);

    ed.selection.type = SELECTION_WALL_FACE;
    ed.selection.value.wall_face.map_x = 4;
    ed.selection.value.wall_face.map_y = 2;
    ed.selection.value.wall_face.face = WALL_FACE_WEST;
    ed.inspector_open = true;
    ed.inspector_kind = EDITOR_INSPECTOR_WALL_MATERIAL;
    ed.mode = EDITOR_MODE_EDIT;
    DocumentStateId cur = ed.document.current_state;
    DocumentStateId saved = ed.document.saved_state;
    size_t hist_count = ed.history.count;
    DocumentStateId next_id = ed.history.next_state_id;

    SceneLoadResult r = unified_editor_load_scene(&ed, bad);
    assert_int_not_equal(r, SCENE_LOAD_OK);
    assert_int_equal(ed.status, EDITOR_STATUS_LOAD_FAILED);
    assert_int_equal(ed.selection.type, SELECTION_WALL_FACE);
    assert_int_equal(ed.selection.value.wall_face.map_x, 4);
    assert_true(ed.inspector_open);
    assert_int_equal(ed.inspector_kind, EDITOR_INSPECTOR_WALL_MATERIAL);
    assert_int_equal(ed.mode, EDITOR_MODE_EDIT);
    assert_int_equal(ed.document.current_state, cur);
    assert_int_equal(ed.document.saved_state, saved);
    assert_int_equal(ed.history.count, hist_count);
    assert_int_equal(ed.history.next_state_id, next_id);

    unified_editor_destroy(&ed);
}

static void test_tab_toggles_mode_without_moving_camera(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    double x0 = cam.transform.pos.x;
    double y0 = cam.transform.pos.y;
    double a0 = cam.transform.angle;
    double p0 = cam.pitch;

    InputState in;
    zero_input(&in);
    in.editor_toggle_mode_pressed = true;
    in.forward = true;
    in.mouse_dx = 40.0f;

    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.mode, EDITOR_MODE_EDIT);
    assert_float_equal(cam.transform.pos.x, x0, 0.0001);
    assert_float_equal(cam.transform.pos.y, y0, 0.0001);
    assert_float_equal(cam.transform.angle, a0, 0.0001);
    assert_float_equal(cam.pitch, p0, 0.0001);

    zero_input(&in);
    in.editor_toggle_mode_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.mode, EDITOR_MODE_WALK);

    unified_editor_destroy(&ed);
}

static void test_hover_invalidated_each_frame(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, PI, PI / 2.0);

    ed.hover.valid = true;
    ed.hover.target.type = SELECTION_WALL_FACE;
    ed.hover.target.value.wall_face.map_x = 99;

    InputState in;
    zero_input(&in);
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_false(ed.hover.valid);

    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&in);
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.hover.valid);
    assert_int_equal(ed.hover.target.value.wall_face.map_x, 4);
    assert_int_equal(ed.hover.target.value.wall_face.map_y, 2);

    unified_editor_destroy(&ed);
}

static void test_select_copies_valid_hover(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);

    InputState in;
    zero_input(&in);
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.hover.valid);

    zero_input(&in);
    in.editor_select_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.selection.type, SELECTION_WALL_FACE);
    assert_int_equal(ed.selection.value.wall_face.map_x, 4);
    assert_int_equal(ed.selection.value.wall_face.map_y, 2);
    assert_int_equal(ed.selection.value.wall_face.face, WALL_FACE_WEST);
    assert_true(ed.inspector_open);
    assert_int_equal(ed.status, EDITOR_STATUS_NONE);
    /* Picker should land on current wall material (1). */
    assert_int_equal(ed.highlighted_material, 1);

    unified_editor_destroy(&ed);
}

static void test_invalid_select_preserves_prior(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);

    select_east_wall(&ed);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, PI, PI / 2.0);

    InputState in;
    zero_input(&in);
    in.editor_select_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.status, EDITOR_STATUS_INVALID_SELECTION);
    assert_int_equal(ed.selection.type, SELECTION_WALL_FACE);
    assert_int_equal(ed.selection.value.wall_face.map_x, 4);
    assert_int_equal(ed.selection.value.wall_face.map_y, 2);
    assert_true(ed.inspector_open);

    unified_editor_destroy(&ed);
}

static void test_input_consumption_blocks_multi_layer(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);

    ed.modal = EDITOR_MODAL_EXIT_PROMPT;
    ed.selection.type = SELECTION_NONE;

    InputState in;
    zero_input(&in);
    in.editor_select_pressed = true;
    in.editor_toggle_mode_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.selection.type, SELECTION_NONE);
    assert_int_equal(ed.mode, EDITOR_MODE_WALK);
    assert_int_equal(ed.modal, EDITOR_MODAL_EXIT_PROMPT);

    zero_input(&in);
    in.editor_cancel_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);

    unified_editor_destroy(&ed);
}

static void test_escape_hierarchy_inspector_before_exit(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);

    select_east_wall(&ed);

    InputState in;
    zero_input(&in);
    in.editor_cancel_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_false(ed.inspector_open);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_int_equal(ed.selection.type, SELECTION_NONE);

    zero_input(&in);
    in.editor_cancel_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_EXIT_PROMPT);

    zero_input(&in);
    in.editor_cancel_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_false(ed.request_exit_to_main_menu);

    unified_editor_destroy(&ed);
}

static void test_edit_mode_consumes_pointer(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    ed.mode = EDITOR_MODE_EDIT;

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    InputState in;
    zero_input(&in);
    in.mouse_dx = 10.0f;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.pointer_consumed);

    unified_editor_destroy(&ed);
}

/* ===================================================================
 *  Phase 5 tests
 * =================================================================== */

static void test_set_material_requires_selection(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);

    CommandResult r = unified_editor_set_wall_material(&ed, 2);
    assert_int_equal(r, CMD_RESULT_INVALID_TARGET);
    assert_int_equal(ed.status, EDITOR_STATUS_INVALID_SELECTION);
    assert_false(scene_document_is_dirty(&ed.document));

    unified_editor_destroy(&ed);
}

static void test_set_material_rejects_unloaded(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);

    CommandResult r = unified_editor_set_wall_material(&ed, 99);
    assert_int_equal(r, CMD_RESULT_INVALID_TARGET);
    assert_int_equal(ed.status, EDITOR_STATUS_INVALID_MATERIAL);
    assert_int_equal(wall_mat(&ed), 1);
    assert_false(scene_document_is_dirty(&ed.document));
    assert_int_equal(ed.history.count, 0);

    unified_editor_destroy(&ed);
}

static void test_set_material_applies_and_dirties(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);

    assert_int_equal(wall_mat(&ed), 1);
    CommandResult r = unified_editor_set_wall_material(&ed, 2);
    assert_int_equal(r, CMD_RESULT_OK);
    assert_int_equal(wall_mat(&ed), 2);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(ed.history.count, 1);
    assert_int_equal(ed.history.cursor, 1);
    assert_int_equal(ed.status, EDITOR_STATUS_NONE);

    /* No-change assignment: no new history entry. */
    r = unified_editor_set_wall_material(&ed, 2);
    assert_int_equal(r, CMD_RESULT_NO_CHANGE);
    assert_int_equal(ed.history.count, 1);

    unified_editor_destroy(&ed);
}

static void test_undo_redo_via_wrappers(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);

    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_int_equal(wall_mat(&ed), 2);

    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(wall_mat(&ed), 1);
    assert_false(scene_document_is_dirty(&ed.document));

    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_int_equal(wall_mat(&ed), 2);
    assert_true(scene_document_is_dirty(&ed.document));

    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_NOTHING_TO_UNDO);

    unified_editor_destroy(&ed);
}

static void test_unsaveable_material_id_status(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);

    CommandResult r = unified_editor_set_wall_material(&ed, 12);
    assert_int_equal(r, CMD_RESULT_OK);
    assert_int_equal(wall_mat(&ed), 12);
    assert_int_equal(ed.status, EDITOR_STATUS_UNSAVABLE_MATERIAL_ID);
    assert_true(scene_document_is_dirty(&ed.document));

    SceneSaveResult sr = unified_editor_save(&ed);
    assert_int_equal(sr, SCENE_SAVE_UNREPRESENTABLE_MATERIAL);
    assert_int_equal(ed.status, EDITOR_STATUS_UNSAVABLE_MATERIAL_ID);
    /* History and edit preserved after failed save. */
    assert_int_equal(ed.history.count, 1);
    assert_int_equal(wall_mat(&ed), 12);
    assert_true(scene_document_is_dirty(&ed.document));

    /* Undo restores savable state and clears unsaveable status. */
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(wall_mat(&ed), 1);
    assert_int_not_equal(ed.status, EDITOR_STATUS_UNSAVABLE_MATERIAL_ID);

    unified_editor_destroy(&ed);
}

static void test_save_success_clears_dirty(void **state) {
    (void)state;
    UnifiedEditorState ed;
    char path[512];
    char buf[4096];

    path_in_tmpdir(path, sizeof(path), "map_saved.txt");
    assert_int_equal(write_text_file(path, VALID_MAP), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, path), SCENE_LOAD_OK);
    select_east_wall(&ed);

    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_true(scene_document_is_dirty(&ed.document));

    assert_save_committed(unified_editor_save(&ed));
    assert_saved_status(ed.status);
    assert_false(scene_document_is_dirty(&ed.document));

    assert_int_equal(read_text_file(path, buf, sizeof(buf)), 0);
    assert_non_null(strstr(buf, "2"));

    unified_editor_destroy(&ed);
}

static void test_picker_next_prev_and_confirm(void **state) {
    (void)state;
    UnifiedEditorState ed;
    Grid *grid;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);

    /* Select wall so inspector opens with material 1 highlighted. */
    InputState in;
    zero_input(&in);
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_select_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.inspector_open);
    assert_int_equal(ed.highlighted_material, 1);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_int_equal(unified_editor_set_wall_material(&ed, 1), CMD_RESULT_OK);
    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Inspector: wall surface"));
    assert_true(grid_contains_text(grid, "Up/Down=choose"));
    grid_destroy(grid);

    /* Enter opens the material submenu; Down moves within it. */
    zero_input(&in);
    in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.material_picker_open);
    zero_input(&in);
    in.editor_next_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.highlighted_material, 2);

    /* Prev wraps to material 1. */
    zero_input(&in);
    in.editor_previous_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.highlighted_material, 1);
    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.highlighted_material, 2);

    /* Confirm applies highlighted material. */
    zero_input(&in);
    in.editor_confirm_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(wall_mat(&ed), 2);
    assert_false(ed.material_picker_open);
    assert_true(scene_document_is_dirty(&ed.document));

    unified_editor_destroy(&ed);
}

static void test_material_shortlist_prefix_search(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    Grid *grid;
    (void)state;
    assert_int_equal(load_editor(&ed, "i2_search.txt"), 0);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_int_equal(unified_editor_set_wall_material(&ed, 1), CMD_RESULT_OK);
    assert_int_equal(unified_editor_material_shortlist_count(&ed), 2U);
    assert_int_equal(unified_editor_material_shortlist_at(&ed, 0U), 1);
    assert_int_equal(unified_editor_material_shortlist_at(&ed, 1U), 2);
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    ed.material_picker_open = true;
    zero_input(&in);
    snprintf(in.text_input, sizeof(in.text_input), "mat2");
    in.text_input_len = 4;
    update_with(&ed, &cam, &in);
    assert_string_equal(ed.material_search_text, "mat2");
    assert_int_equal(ed.material_search_result_count, 1U);
    assert_int_equal(ed.highlighted_material, 2);
    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Search: mat2_"));
    assert_true(grid_contains_text(grid, "mat2"));
    grid_destroy(grid);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(wall_mat(&ed), 2);
    unified_editor_destroy(&ed);
}

static void test_material_picker_renders_only_four_rows(void **state) {
    UnifiedEditorState ed;
    Grid *grid;
    bool has_mat1;
    bool has_mat2;
    bool has_row3;
    bool has_row4;
    bool has_row5;
    int id;
    (void)state;
    for (id = 3; id <= 5; id++) {
        g_assets.materials[id].id = id;
        snprintf(g_assets.material_names[id], MATERIAL_NAME_CAPACITY, "row%d", id);
    }
    assert_int_equal(load_editor(&ed, "i2_rows.txt"), 0);
    select_east_wall(&ed);
    for (id = 2; id <= 5; id++) {
        assert_int_equal(unified_editor_set_wall_material(&ed, id), CMD_RESULT_OK);
    }
    assert_int_equal(unified_editor_set_wall_material(&ed, 1), CMD_RESULT_OK);
    ed.material_picker_open = true;
    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    has_mat1 = grid_contains_text(grid, "mat1");
    has_mat2 = grid_contains_text(grid, "mat2");
    has_row3 = grid_contains_text(grid, "row3");
    has_row4 = grid_contains_text(grid, "row4");
    has_row5 = grid_contains_text(grid, "row5");
    grid_destroy(grid);
    unified_editor_destroy(&ed);
    for (id = 3; id <= 5; id++) {
        memset(&g_assets.materials[id], 0, sizeof(g_assets.materials[id]));
        g_assets.material_names[id][0] = '\0';
    }
    assert_true(has_mat1);
    assert_true(has_mat2);
    assert_true(has_row3);
    assert_true(has_row4);
    assert_false(has_row5);
}

static void test_material_search_empty_creates_saves_and_applies(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    Grid *grid;
    char path[512];
    char palette_dir[512];
    char material_dir[512];
    char decal_dir[512];
    char asset_file[512];
    SDL_Color color = {20U, 30U, 40U, 255U};
    (void)state;
    asset_registry_set_palette(&g_assets, 1, color, color, color);
    assert_int_equal(load_editor(&ed, "i2_create.txt"), 0);
    path_in_tmpdir(palette_dir, sizeof(palette_dir), "palettes");
    path_in_tmpdir(material_dir, sizeof(material_dir), "materials");
    path_in_tmpdir(decal_dir, sizeof(decal_dir), "decals");
    assert_int_equal(test_mkdir(palette_dir), 0);
    assert_int_equal(test_mkdir(material_dir), 0);
    assert_int_equal(test_mkdir(decal_dir), 0);
    assert_true(snprintf(asset_file, sizeof(asset_file), "%s/1.txt", palette_dir) > 0);
    assert_int_equal(write_text_file(
        asset_file, "near=20,30,40,255\nmid=20,30,40,255\nfar=20,30,40,255\n"), 0);
    assert_true(snprintf(asset_file, sizeof(asset_file), "%s/1.txt", material_dir) > 0);
    assert_int_equal(write_text_file(asset_file, "palette=1\nglyphs=####\n"), 0);
    assert_true(snprintf(asset_file, sizeof(asset_file), "%s/2.txt", material_dir) > 0);
    assert_int_equal(write_text_file(asset_file, "palette=1\nglyphs=@@@@\n"), 0);
    assert_true(unified_editor_set_material_root(&ed, material_dir));
    assert_true(unified_editor_set_asset_root(&ed, g_tmpdir));
    select_east_wall(&ed);
    ed.material_picker_open = true;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&in);
    snprintf(in.text_input, sizeof(in.text_input), "fresh_material");
    in.text_input_len = (int)strlen(in.text_input);
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.material_search_result_count, 0U);
    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Create new material..."));
    grid_destroy(grid);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_true(material_id_is_loaded(&g_assets, 3));
    assert_string_equal(material_name_by_id(&g_assets, 3), "fresh_material");
    assert_int_equal(wall_mat(&ed), 3);
    assert_int_equal(unified_editor_material_shortlist_count(&ed), 2U);
    assert_true(snprintf(path, sizeof(path), "%s/fresh_material.txt", material_dir) > 0);
    assert_int_equal(access(path, F_OK), 0);
    unified_editor_destroy(&ed);
    remove(path);
    assert_true(snprintf(asset_file, sizeof(asset_file), "%s/1.txt", palette_dir) > 0);
    remove(asset_file);
    assert_true(snprintf(asset_file, sizeof(asset_file), "%s/1.txt", material_dir) > 0);
    remove(asset_file);
    assert_true(snprintf(asset_file, sizeof(asset_file), "%s/2.txt", material_dir) > 0);
    remove(asset_file);
    rmdir(palette_dir);
    rmdir(material_dir);
    rmdir(decal_dir);
    memset(&g_assets.materials[3], 0, sizeof(g_assets.materials[3]));
    g_assets.material_names[3][0] = '\0';
    mark_material_loaded(1, "mat1");
    mark_material_loaded(2, "mat2");
    mark_material_loaded(12, "mat12");
    g_assets.material_count = 3U;
    {
        PatternCell cell = {'A', 1};
        assert_true(asset_registry_set_decal_pattern(&g_assets, 6, 1, 1,
                                                     &cell));
    }
}

static void prepare_material_collision_editor(
    UnifiedEditorState *ed,
    Camera *cam,
    char *palette_dir,
    size_t palette_dir_size,
    char *material_dir,
    size_t material_dir_size,
    char *decal_dir,
    size_t decal_dir_size
) {
    char path[512];
    SDL_Color color = {20U, 30U, 40U, 255U};
    asset_registry_set_palette(&g_assets, 1, color, color, color);
    assert_int_equal(load_editor(ed, "material_collision.txt"), 0);
    path_in_tmpdir(palette_dir, palette_dir_size, "palettes");
    path_in_tmpdir(material_dir, material_dir_size, "materials");
    path_in_tmpdir(decal_dir, decal_dir_size, "decals");
    assert_int_equal(test_mkdir(palette_dir), 0);
    assert_int_equal(test_mkdir(material_dir), 0);
    assert_int_equal(test_mkdir(decal_dir), 0);
    assert_true(snprintf(path, sizeof(path), "%s/1.txt", palette_dir) > 0);
    assert_int_equal(write_text_file(
        path, "near=20,30,40,255\nmid=20,30,40,255\nfar=20,30,40,255\n"), 0);
    assert_true(snprintf(path, sizeof(path), "%s/1.txt", material_dir) > 0);
    assert_int_equal(write_text_file(path, "palette=1\nglyphs=####\n"), 0);
    assert_true(snprintf(path, sizeof(path), "%s/existing_disk.txt", material_dir) > 0);
    assert_int_equal(write_text_file(
        path, "id=2\npalette=1\nglyphs=ABCD\n"), 0);
    assert_true(unified_editor_set_material_root(ed, material_dir));
    assert_true(unified_editor_set_asset_root(ed, g_tmpdir));
    assert_int_equal(asset_refresh_after_commit(
                         &g_assets, &ed->document, g_tmpdir,
                         &ed->last_scene_diagnostic), ASSET_REFRESH_OK);
    select_east_wall(ed);
    ed->material_picker_open = true;
    camera_init(cam, 2.5, 2.5, 0.0, PI / 2.0);
}

static void cleanup_material_collision_editor(
    UnifiedEditorState *ed,
    const char *palette_dir,
    const char *material_dir,
    const char *decal_dir,
    const char *extra_name
) {
    char path[512];
    unified_editor_destroy(ed);
    assert_true(snprintf(path, sizeof(path), "%s/1.txt", palette_dir) > 0);
    remove(path);
    assert_true(snprintf(path, sizeof(path), "%s/1.txt", material_dir) > 0);
    remove(path);
    assert_true(snprintf(path, sizeof(path), "%s/existing_disk.txt", material_dir) > 0);
    remove(path);
    if (extra_name) {
        assert_true(snprintf(path, sizeof(path), "%s/%s.txt",
                             material_dir, extra_name) > 0);
        remove(path);
    }
    rmdir(palette_dir);
    rmdir(material_dir);
    rmdir(decal_dir);
    asset_registry_clear(&g_assets);
    assert_true(asset_registry_init(&g_assets));
    mark_material_loaded(1, "mat1");
    mark_material_loaded(2, "mat2");
    mark_material_loaded(12, "mat12");
    g_assets.material_count = 3U;
    {
        PatternCell cell = {'A', 1};
        assert_true(asset_registry_set_decal_pattern(&g_assets, 6, 1, 1, &cell));
    }
}

static void enter_material_collision(UnifiedEditorState *ed, Camera *cam) {
    InputState in;
    zero_input(&in);
    snprintf(in.text_input, sizeof(in.text_input), "existing_disk");
    in.text_input_len = (int)strlen(in.text_input);
    update_with(ed, cam, &in);
    assert_int_equal(ed->material_search_result_count, 0U);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(ed, cam, &in);
    assert_int_equal(ed->modal, EDITOR_MODAL_MATERIAL_COLLISION);
}

static void test_material_collision_load_and_no(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    Grid *grid;
    char palette_dir[512], material_dir[512], decal_dir[512];
    (void)state;
    prepare_material_collision_editor(
        &ed, &cam, palette_dir, sizeof(palette_dir), material_dir,
        sizeof(material_dir), decal_dir, sizeof(decal_dir));
    enter_material_collision(&ed, &cam);
    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(
        grid, "Material 'existing_disk' already exists in assets. Load material?"));
    assert_true(grid_contains_text(
        grid, "Enter=Yes  Esc=No  O=Overwrite"));
    grid_destroy(grid);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_int_equal(wall_mat(&ed), 1U);
    assert_false(scene_document_is_dirty(&ed.document));

    ed.material_picker_open = true;
    ed.material_search_text[0] = '\0';
    ed.material_search_text_length = 0U;
    enter_material_collision(&ed, &cam);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_int_equal(wall_mat(&ed), 2U);
    assert_true(scene_document_is_dirty(&ed.document));
    cleanup_material_collision_editor(
        &ed, palette_dir, material_dir, decal_dir, NULL);
}

static void test_material_collision_overwrite_requires_confirmation(void **state) {
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char palette_dir[512], material_dir[512], decal_dir[512];
    char path[512], content[256];
    (void)state;
    prepare_material_collision_editor(
        &ed, &cam, palette_dir, sizeof(palette_dir), material_dir,
        sizeof(material_dir), decal_dir, sizeof(decal_dir));
    enter_material_collision(&ed, &cam);
    zero_input(&in);
    in.editor_overwrite_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_MATERIAL_OVERWRITE_PROMPT);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_MATERIAL_COLLISION);
    assert_int_equal(wall_mat(&ed), 1U);
    assert_true(snprintf(path, sizeof(path), "%s/existing_disk.txt", material_dir) > 0);
    assert_int_equal(read_text_file(path, content, sizeof(content)), 0);
    assert_non_null(strstr(content, "glyphs=ABCD"));

    zero_input(&in);
    in.editor_overwrite_pressed = true;
    update_with(&ed, &cam, &in);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    update_with(&ed, &cam, &in);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_int_equal(wall_mat(&ed), 2U);
    assert_int_equal(read_text_file(path, content, sizeof(content)), 0);
    assert_non_null(strstr(content, "id=2"));
    assert_non_null(strstr(content, "glyphs=U+0023,U+0023,U+0023,U+0023"));
    cleanup_material_collision_editor(
        &ed, palette_dir, material_dir, decal_dir, NULL);
}

static void test_input_undo_redo_save_shortcuts(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    InputState in;
    char saved[512];
    set_scene_root(&ed, g_tmpdir);
    path_in_tmpdir(saved, sizeof(saved), "shortcut_saved.tscene");

    zero_input(&in);
    in.editor_undo_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(wall_mat(&ed), 1);

    zero_input(&in);
    in.editor_redo_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(wall_mat(&ed), 2);

    zero_input(&in);
    in.editor_save_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    enter_save_name_and_confirm(&ed, &cam, "shortcut_saved");
    assert_saved_status(ed.status);
    assert_false(scene_document_is_dirty(&ed.document));

    unified_editor_destroy(&ed);
    remove(saved);
}

static void test_reload_prompt_when_dirty(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    InputState in;

    zero_input(&in);
    in.editor_reload_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_RELOAD_PROMPT);
    /* Edit still present until confirmed. */
    assert_int_equal(wall_mat(&ed), 2);

    /* Confirm reload discards dirty edit. */
    zero_input(&in);
    in.editor_confirm_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    /* Reload of a legacy .txt source re-imports through the SceneDocument
       boundary, so the document is imported and unsaved. */
    assert_null(ed.document.path);
    assert_true(scene_document_is_imported_unsaved(&ed.document));
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(ed.selection.type, SELECTION_NONE);

    unified_editor_destroy(&ed);
}

/* ===================================================================
 *  Phase 6 — exit prompt + vertical-slice acceptance
 * =================================================================== */

static void test_exit_resume_default_does_not_discard(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    InputState in;

    /* Close inspector, then open exit prompt. */
    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.modal, EDITOR_MODAL_EXIT_PROMPT);
    assert_int_equal(ed.exit_choice, EDITOR_EXIT_RESUME);

    /* Enter on Resume: stay in editor, keep dirty edit. */
    zero_input(&in);
    in.editor_confirm_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_false(ed.request_exit_to_main_menu);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(east_wall_mat(&ed), 2);

    unified_editor_destroy(&ed);
}

static void test_exit_save_and_exit_persists(void **state) {
    (void)state;
    UnifiedEditorState ed;
    char path[512];
    char buf[4096];
    char saved[512];

    path_in_tmpdir(path, sizeof(path), "map_saved.txt");
    assert_int_equal(write_text_file(path, VALID_MAP), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    set_scene_root(&ed, g_tmpdir);
    path_in_tmpdir(saved, sizeof(saved), "exit_saved.tscene");
    assert_int_equal(unified_editor_load_scene(&ed, path), SCENE_LOAD_OK);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    InputState in;

    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.modal, EDITOR_MODAL_EXIT_PROMPT);

    /* Navigate Resume -> Save and Exit */
    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.exit_choice, EDITOR_EXIT_SAVE_AND_EXIT);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    enter_save_name_and_confirm(&ed, &cam, "exit_saved");
    assert_true(ed.request_exit_to_main_menu);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_false(scene_document_is_dirty(&ed.document));
    assert_saved_status(ed.status);

    assert_int_equal(read_text_file(saved, buf, sizeof(buf)), 0);
    assert_non_null(strstr(buf, "002"));

    unified_editor_destroy(&ed);
    remove(saved);
}

static void test_exit_discard_and_exit_does_not_write(void **state) {
    (void)state;
    UnifiedEditorState ed;
    char path[512];
    char buf[4096];

    path_in_tmpdir(path, sizeof(path), "map_saved.txt");
    assert_int_equal(write_text_file(path, VALID_MAP), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, path), SCENE_LOAD_OK);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    InputState in;

    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);

    /* Resume -> Save and Exit -> Discard and Exit */
    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.exit_choice, EDITOR_EXIT_DISCARD_AND_EXIT);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_true(ed.request_exit_to_main_menu);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);

    /* File on disk unchanged (still material 1). */
    assert_int_equal(read_text_file(path, buf, sizeof(buf)), 0);
    assert_null(strstr(buf, "2"));
    assert_non_null(strstr(buf, "1"));

    unified_editor_destroy(&ed);
}

static void test_exit_save_failure_blocks_exit(void **state) {
    (void)state;
    UnifiedEditorState ed;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 12), CMD_RESULT_OK);

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    InputState in;
    Grid *grid;
    char missing_root[512];
    path_in_tmpdir(missing_root, sizeof(missing_root), "missing-save-root");
    set_scene_root(&ed, missing_root);

    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);

    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.exit_choice, EDITOR_EXIT_SAVE_AND_EXIT);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    enter_save_name_and_confirm(&ed, &cam, "cannot_save");
    assert_false(ed.request_exit_to_main_menu);
    assert_int_equal(ed.modal, EDITOR_MENU_SAVE);
    assert_int_equal(ed.status, EDITOR_STATUS_SAVE_FAILED);
    assert_int_equal(ed.last_scene_diagnostic.code,
                     SCENE_DIAGNOSTIC_ENV_TEMP_CREATE);
    assert_true(scene_document_is_dirty(&ed.document));
    assert_int_equal(east_wall_mat(&ed), 12);

    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&ed, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "TSG-SCENE-ENV-0003"));
    assert_true(grid_contains_text(grid, "temporary file creation failed"));
    grid_destroy(grid);

    unified_editor_destroy(&ed);
}

static void test_phase6_vertical_slice_acceptance(void **state) {
    (void)state;
    /*
     * Headless acceptance of plan §9 / Phase 6 checklist items that are
     * engine-boundary testable without SDL interactive play:
     *   open scene → hover → select → apply material → undo/redo →
     *   save → reload → dirty exit choices → failed-save blocks exit.
     */
    UnifiedEditorState ed;
    char path[512];
    char buf[4096];
    MaterialId mat = 0;
    WallMaterialRef ref;

    path_in_tmpdir(path, sizeof(path), "map_saved.txt");
    assert_int_equal(write_text_file(path, VALID_MAP), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_load_scene(&ed, path), SCENE_LOAD_OK);
    assert_false(scene_document_is_dirty(&ed.document));

    Camera cam;
    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    InputState in;
    char native_saved[512];
    set_scene_root(&ed, g_tmpdir);
    path_in_tmpdir(native_saved, sizeof(native_saved), "phase6_saved.tscene");

    /* Hover + select wall under crosshair. */
    zero_input(&in);
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.hover.valid);
    zero_input(&in);
    in.editor_select_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.selection.type, SELECTION_WALL_FACE);
    assert_true(ed.inspector_open);
    assert_int_equal(ed.highlighted_material, 1);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_int_equal(unified_editor_set_wall_material(&ed, 1), CMD_RESULT_OK);

    /* Apply material 2 via Enter-opened picker. */
    zero_input(&in);
    in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.material_picker_open);
    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.highlighted_material, 2);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(wall_mat(&ed), 2);
    assert_true(scene_document_is_dirty(&ed.document));

    /* Undo / redo. */
    zero_input(&in);
    in.editor_undo_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(wall_mat(&ed), 1);
    assert_true(scene_document_is_dirty(&ed.document));
    zero_input(&in);
    in.editor_redo_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(wall_mat(&ed), 2);
    assert_true(scene_document_is_dirty(&ed.document));

    /* Save clears dirty and persists. */
    zero_input(&in);
    in.editor_save_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    enter_save_name_and_confirm(&ed, &cam, "phase6_saved");
    assert_saved_status(ed.status);
    assert_false(scene_document_is_dirty(&ed.document));
    assert_int_equal(read_text_file(native_saved, buf, sizeof(buf)), 0);
    assert_non_null(strstr(buf, "002"));

    /* Dirty again, then reload prompt discards. */
    assert_int_equal(unified_editor_set_wall_material(&ed, 1), CMD_RESULT_OK);
    assert_true(scene_document_is_dirty(&ed.document));
    zero_input(&in);
    in.editor_reload_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.modal, EDITOR_MODAL_RELOAD_PROMPT);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    /* Reload uses the native destination established by Save. */
    assert_string_equal(ed.document.path, native_saved);
    assert_false(scene_document_is_imported_unsaved(&ed.document));
    assert_false(scene_document_is_dirty(&ed.document));
    /* Native file still has material 2 from prior save. */
    ref.map_x = 4;
    ref.map_y = 2;
    assert_true(scene_document_get_wall_material(&ed.document, ref, &mat));
    assert_int_equal(mat, 2);

    /* Dirty exit: Resume keeps edit; Discard exits without write. */
    select_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 1), CMD_RESULT_OK);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.exit_choice, EDITOR_EXIT_RESUME);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_false(ed.request_exit_to_main_menu);
    assert_true(scene_document_is_dirty(&ed.document));

    zero_input(&in);
    in.editor_cancel_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    zero_input(&in);
    in.editor_next_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_int_equal(ed.exit_choice, EDITOR_EXIT_DISCARD_AND_EXIT);
    zero_input(&in);
    in.editor_confirm_pressed = true;
    unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(ed.request_exit_to_main_menu);
    assert_int_equal(read_text_file(path, buf, sizeof(buf)), 0);
    assert_null(strstr(buf, "2")); /* legacy source is never overwritten */
    assert_int_equal(read_text_file(native_saved, buf, sizeof(buf)), 0);
    assert_non_null(strstr(buf, "002")); /* native destination retains Save */

    unified_editor_destroy(&ed);
    remove(native_saved);
}

static bool path_ends_with(const char *path, const char *suffix) {
    size_t plen = path ? strlen(path) : 0;
    size_t slen = strlen(suffix);
    return plen >= slen && strcmp(path + plen - slen, suffix) == 0;
}

static void test_native_reload_preserves_light_decal_ambient(void **state) {
    (void)state;
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char path[512];

    path_in_tmpdir(path, sizeof(path), "native_with_content.tscene");
    assert_int_equal(write_text_file(path, NATIVE_SCENE_WITH_CONTENT), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, path), SCENE_LOAD_OK);
    assert_save_committed(unified_editor_save(&ed));

    assert_string_equal(ed.document.name, "content");
    assert_non_null(scene_document_get_path(&ed.document));
    assert_string_equal(scene_document_get_path(&ed.document), path);
    assert_false(scene_document_is_imported_unsaved(&ed.document));
    assert_false(scene_document_is_dirty(&ed.document));
    assert_double_equal(scene_document_get_ambient_intensity(&ed.document),
                        0.3, 0.0001);
    assert_int_equal(ed.runtime_world.num_lights, 1);
    assert_int_equal(ed.runtime_world.num_decals, 1);

    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);
    select_native_east_wall(&ed);
    assert_int_equal(unified_editor_set_wall_material(&ed, 2), CMD_RESULT_OK);
    assert_true(scene_document_is_dirty(&ed.document));

    /* F5 reload of a dirty native scene prompts before reloading. */
    zero_input(&in);
    in.editor_reload_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_RELOAD_PROMPT);

    zero_input(&in);
    in.editor_confirm_pressed = true;
    c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);

    /* Native reload must keep the .tscene path and all authored content.
       The old buggy path ran through the legacy digit-grid loader and would
       drop lights, decals, ambient, and name. */
    assert_string_equal(scene_document_get_path(&ed.document), path);
    assert_false(scene_document_is_imported_unsaved(&ed.document));
    assert_false(scene_document_is_dirty(&ed.document));
    assert_string_equal(ed.document.name, "content");
    assert_double_equal(scene_document_get_ambient_intensity(&ed.document),
                        0.3, 0.0001);
    assert_int_equal(ed.runtime_world.num_lights, 1);
    assert_int_equal(ed.runtime_world.num_decals, 1);

    unified_editor_destroy(&ed);
    remove(path);
}

static void test_native_reload_clean_preserves_content(void **state) {
    (void)state;
    UnifiedEditorState ed;
    Camera cam;
    InputState in;
    char path[512];

    path_in_tmpdir(path, sizeof(path), "native_with_content.tscene");
    assert_int_equal(write_text_file(path, NATIVE_SCENE_WITH_CONTENT), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, path), SCENE_LOAD_OK);
    assert_save_committed(unified_editor_save(&ed));

    assert_string_equal(ed.document.name, "content");
    assert_int_equal(ed.runtime_world.num_lights, 1);
    assert_int_equal(ed.runtime_world.num_decals, 1);

    camera_init(&cam, 2.5, 2.5, 0.0, PI / 2.0);

    /* Clean F5 reload happens immediately without a prompt. */
    zero_input(&in);
    in.editor_reload_pressed = true;
    EditorInputConsumption c = unified_editor_update(&ed, &in, &cam, 0.016);
    assert_true(c.keyboard_consumed);
    assert_int_equal(ed.modal, EDITOR_MODAL_NONE);
    assert_false(scene_document_is_dirty(&ed.document));
    assert_string_equal(scene_document_get_path(&ed.document), path);
    assert_string_equal(ed.document.name, "content");
    assert_int_equal(ed.runtime_world.num_lights, 1);
    assert_int_equal(ed.runtime_world.num_decals, 1);

    unified_editor_destroy(&ed);
    remove(path);
}

static void test_decal_shortlist_is_scene_scoped_sorted_and_repair_visible(
    void **state
) {
    UnifiedEditorState ed;
    char path[512];
    (void)state;
    path_in_tmpdir(path, sizeof(path), "decal_shortlist.tscene");
    assert_int_equal(write_text_file(path, NATIVE_SCENE_WITH_DECAL_SHORTLIST), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, path), SCENE_LOAD_OK);
    assert_true(scene_document_is_repair_required(&ed.document));
    assert_int_equal(unified_editor_decal_shortlist_count(&ed), 2U);
    assert_int_equal(unified_editor_decal_shortlist_at(&ed, 0U), 6U);
    assert_int_equal(unified_editor_decal_shortlist_at(&ed, 1U), 50000U);
    assert_int_equal(unified_editor_decal_shortlist_at(&ed, 2U), 0U);
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    assert_int_equal(unified_editor_decal_shortlist_count(&ed), 0U);
    unified_editor_destroy(&ed);
    remove(path);
}

static void test_editor_documents_never_hold_legacy_save_path(void **state) {
    (void)state;
    UnifiedEditorState ed;
    char legacy[512];
    char saved[512];

    path_in_tmpdir(legacy, sizeof(legacy), "r2_legacy.txt");
    path_in_tmpdir(saved, sizeof(saved), "r2_saved.tscene");
    assert_int_equal(write_text_file(legacy, "11\n10\n"), 0);

    /* New scene has no path. */
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_new_scene(&ed), SCENE_LOAD_OK);
    assert_null(ed.document.path);
    assert_true(scene_document_is_dirty(&ed.document));
    unified_editor_destroy(&ed);

    /* Legacy import has provenance but no native path; Save is routed to Save As. */
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_import_legacy(&ed, legacy), SCENE_LOAD_OK);
    assert_null(ed.document.path);
    assert_non_null(scene_document_get_legacy_source_path(&ed.document));
    assert_true(scene_document_is_imported_unsaved(&ed.document));
    assert_int_equal(unified_editor_save(&ed), SCENE_SAVE_NO_PATH);
    assert_save_committed(unified_editor_save_as(&ed, saved, "converted"));
    assert_true(path_ends_with(ed.document.path, ".tscene"));
    assert_false(scene_document_is_imported_unsaved(&ed.document));
    assert_false(scene_document_is_dirty(&ed.document));
    unified_editor_destroy(&ed);

    /* Native open keeps a .tscene path and is not imported/unsaved. */
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, saved), SCENE_LOAD_OK);
    assert_true(path_ends_with(ed.document.path, ".tscene"));
    assert_false(scene_document_is_imported_unsaved(&ed.document));
    assert_false(scene_document_is_dirty(&ed.document));
    unified_editor_destroy(&ed);

    remove(legacy);
    remove(saved);
}

static void test_r4_increment_b_controller_commands_and_safety(void **state) {
    UnifiedEditorState ed;
    Camera camera;
    InputState input;
    char path[512];
    MaterialId material = 0;
    (void)state;
    path_in_tmpdir(path, sizeof(path), "r4_b_controller.tscene");
    assert_int_equal(write_text_file(path, NATIVE_SCENE), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, path), SCENE_LOAD_OK);

    camera_init(&camera, 1.5, 1.5, 0.0, PI / 2.0);
    zero_input(&input);
    update_with(&ed, &camera, &input);
    assert_true(ed.has_player_cell);
    assert_int_equal(ed.player_map_x, 1);
    assert_int_equal(ed.player_map_y, 1);
    assert_int_equal(unified_editor_place_wall(&ed, 1, 1),
                     CMD_RESULT_SPAWN_BLOCKED);
    assert_int_equal(ed.status, EDITOR_STATUS_SPAWN_BLOCKED);

    ed.document.spawn_x = 0.5;
    ed.document.spawn_y = 0.5;
    assert_int_equal(unified_editor_place_wall(&ed, 1, 1),
                     CMD_RESULT_PLAYER_BLOCKED);
    assert_int_equal(ed.status, EDITOR_STATUS_PLAYER_BLOCKED);
    camera.transform.pos.x = 0.5;
    camera.transform.pos.y = 0.5;
    update_with(&ed, &camera, &input);
    assert_int_equal(unified_editor_place_wall(&ed, 1, 1), CMD_RESULT_OK);
    assert_int_equal(ed.document.map.cells[4].material_id, 1);
    assert_int_equal(unified_editor_set_surface_material(
        &ed, 1, 1, SCENE_SURFACE_WALL, 2), CMD_RESULT_OK);
    assert_true(scene_document_get_surface_material(
        &ed.document, 1, 1, SCENE_SURFACE_WALL, &material));
    assert_int_equal(material, 2);
    assert_int_equal(ed.document.map.cells[4].material_id, 2);
    assert_int_equal(unified_editor_remove_wall(&ed, 1, 1), CMD_RESULT_OK);
    assert_int_equal(ed.document.map.cells[4].material_id, 0);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.map.cells[4].material_id, 2);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.map.cells[4].material_id, 0);

    assert_int_equal(unified_editor_set_ambient_intensity(&ed, 0.8), CMD_RESULT_OK);
    assert_true(ed.document.ambient_intensity == 0.8);
    assert_true(ed.runtime_world.ambient_intensity == 0.8);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_true(ed.document.ambient_intensity == 0.25);
    assert_true(ed.runtime_world.ambient_intensity == 0.25);
    assert_int_equal(unified_editor_set_surface_material(
        &ed, 1, 1, SCENE_SURFACE_FLOOR, 9),
        CMD_RESULT_MATERIAL_NOT_LOADED);
    assert_int_equal(ed.status, EDITOR_STATUS_INVALID_MATERIAL);

    unified_editor_destroy(&ed);
    remove(path);
}

static void test_r4_increment_c_horizontal_hover_and_selection(void **state) {
    UnifiedEditorState ed;
    Camera camera;
    InputState input;
    char path[512];
    (void)state;
    path_in_tmpdir(path, sizeof(path), "r4_c_selection.tscene");
    assert_int_equal(write_text_file(path, NATIVE_SCENE_WITH_PICKABLE_LIGHT), 0);
    assert_true(unified_editor_init(&ed, &g_assets));
    assert_int_equal(unified_editor_open_native(&ed, path), SCENE_LOAD_OK);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    camera.pitch = -70.0;
    zero_input(&input);
    update_with(&ed, &camera, &input);
    assert_true(ed.hover.valid);
    assert_int_equal(ed.hover.target.type, SELECTION_FLOOR);
    assert_true(editor_selection_is_valid_for_map(
        ed.hover.target, scene_document_get_map(&ed.document)));

    zero_input(&input);
    input.editor_select_pressed = true;
    update_with(&ed, &camera, &input);
    assert_int_equal(ed.selection.type, SELECTION_FLOOR);
    assert_true(ed.inspector_open);
    assert_int_equal(ed.inspector_kind, EDITOR_INSPECTOR_FLOOR_SURFACE);

    camera.pitch = 70.0;
    zero_input(&input);
    update_with(&ed, &camera, &input);
    assert_true(ed.hover.valid);
    assert_int_equal(ed.hover.target.type, SELECTION_CEILING);
    zero_input(&input);
    input.editor_select_pressed = true;
    update_with(&ed, &camera, &input);
    assert_int_equal(ed.selection.type, SELECTION_CEILING);
    assert_true(ed.inspector_open);
    assert_int_equal(ed.inspector_kind, EDITOR_INSPECTOR_CEILING_SURFACE);
    unified_editor_destroy(&ed);
    remove(path);
}

static void open_horizontal_inspector(
    UnifiedEditorState *editor,
    Camera *camera,
    const char *path,
    const char *scene_text,
    double pitch
) {
    InputState input;
    assert_int_equal(write_text_file(path, scene_text), 0);
    assert_true(unified_editor_init(editor, &g_assets));
    assert_int_equal(unified_editor_open_native(editor, path), SCENE_LOAD_OK);
    camera_init(camera, 1.5, 1.5, 0.0, PI / 2.0);
    camera->pitch = pitch;
    zero_input(&input);
    update_with(editor, camera, &input);
    assert_true(editor->hover.valid);
    zero_input(&input);
    input.editor_select_pressed = true;
    update_with(editor, camera, &input);
    assert_true(editor->inspector_open);
}

static void test_r4_increment_d_surface_material_and_construction_ui(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    char path[512];
    MaterialId material = 0;
    DocumentStateId state_before;
    size_t history_before;
    int x;
    int y;
    (void)state;
    path_in_tmpdir(path, sizeof(path), "r4_d_surface.tscene");
    open_horizontal_inspector(
        &editor, &camera, path, NATIVE_SCENE_WITH_PICKABLE_LIGHT, -70.0);
    editor.selection.type = SELECTION_FLOOR;
    editor.selection.value.horizontal = (HorizontalSurfaceRef){2, 1};
    editor.inspector_kind = EDITOR_INSPECTOR_FLOOR_SURFACE;
    editor.surface_field = EDITOR_SURFACE_FIELD_MATERIAL;
    assert_int_equal(editor.inspector_kind, EDITOR_INSPECTOR_FLOOR_SURFACE);
    x = editor.selection.value.horizontal.map_x;
    y = editor.selection.value.horizontal.map_y;
    assert_true(scene_document_get_surface_material(
        &editor.document, x, y, SCENE_SURFACE_FLOOR, &material));
    assert_int_equal(material, 1);
    assert_int_equal(unified_editor_set_surface_material(
        &editor, x, y, SCENE_SURFACE_FLOOR, 2), CMD_RESULT_OK);
    assert_int_equal(unified_editor_set_surface_material(
        &editor, x, y, SCENE_SURFACE_FLOOR, 1), CMD_RESULT_OK);

    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.material_picker_open);
    zero_input(&input); input.editor_next_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.highlighted_material, 2);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(scene_document_get_surface_material(
        &editor.document, x, y, SCENE_SURFACE_FLOOR, &material));
    assert_int_equal(material, 2);

    /* The same UI command must reject the authored spawn cell atomically. */
    history_before = editor.history.count;
    editor.selection.value.horizontal = (HorizontalSurfaceRef){1, 2};
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.surface_field, EDITOR_SURFACE_FIELD_CONSTRUCTION);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.last_command_result, CMD_RESULT_SPAWN_BLOCKED);
    assert_int_equal(editor.status, EDITOR_STATUS_SPAWN_BLOCKED);
    assert_int_equal(editor.document.map.cells[2 * editor.document.map.width + 1].material_id,
                     0);
    assert_int_equal(editor.history.count, history_before);
    assert_true(editor.inspector_open);
    assert_int_equal(editor.selection.type, SELECTION_FLOOR);

    /* A distinct empty, non-spawn, non-player cell succeeds through history. */
    editor.selection.value.horizontal = (HorizontalSurfaceRef){x, y};
    state_before = editor.document.current_state;
    unified_editor_set_runtime_build_failure_for_test(true);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    unified_editor_set_runtime_build_failure_for_test(false);
    assert_int_equal(editor.last_command_result, CMD_RESULT_OUT_OF_MEMORY);
    assert_int_equal(editor.status, EDITOR_STATUS_OUT_OF_MEMORY);
    assert_int_equal(editor.document.map.cells[y * editor.document.map.width + x].material_id,
                     0);
    assert_int_equal(editor.document.current_state, state_before);
    assert_int_equal(editor.history.count, history_before);
    assert_true(editor.inspector_open);
    assert_int_equal(editor.selection.type, SELECTION_FLOOR);

    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.last_command_result, CMD_RESULT_OK);
    assert_int_equal(editor.document.map.cells[y * editor.document.map.width + x].material_id,
                     1);
    assert_int_equal(editor.history.count, history_before + 1U);
    assert_true(scene_document_is_dirty(&editor.document));
    assert_false(editor.inspector_open);
    assert_int_equal(editor.selection.type, SELECTION_NONE);
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_int_equal(editor.document.map.cells[y * editor.document.map.width + x].material_id,
                     0);

    grid = grid_create(260, 30);
    assert_non_null(grid);
    editor.selection.type = SELECTION_FLOOR;
    editor.selection.value.horizontal = (HorizontalSurfaceRef){x, y};
    editor.inspector_kind = EDITOR_INSPECTOR_FLOOR_SURFACE;
    editor.inspector_open = true;
    editor.surface_field = EDITOR_SURFACE_FIELD_CONSTRUCTION;
    editor.material_picker_open = true;
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Inspector: floor surface"));
    assert_true(grid_contains_text(grid, "Place Wall"));
    assert_true(grid_contains_text(grid, "Ambient"));
    /* The surface inspector keeps its corner (it is not a pause menu) and wears the
       menu styling: a black bed where the menu is, no drawn border (the material froths
       where it ends), and focus carried by the shared perimeter and the bright role
       rather than a '>' marker. */
    assert_corner_panel(grid);
    assert_panel_body_ripples(grid);
    assert_false(grid_contains_text(grid, "> Place Wall"));
    /* Entries are two aligned columns: labels of different lengths put their values in
       the same column. */
    assert_int_equal(panel_detail_offset(grid, "Place Wall", "Enter=apply"),
                     panel_detail_offset(grid, "Decals",
                                         "surface list  Enter=open"));
    grid_destroy(grid);
    unified_editor_destroy(&editor);
    remove(path);
}

/* Every editor dialog is one block on the shared panel: the heading, the notice and the
   choices are drawn inside the visible region the compositor shows, the selected choice
   takes the focus perimeter instead of a literal '>' printed through the panel, and the
   block never covers the editor's two footer rows. */
static void test_edit_dialogs_share_panel_and_visible_region(void **state) {
    UnifiedEditorState ed;
    UiAppWorkbenchPalette palette;
    Grid *grid;
    const EditorModal modals[] = {
        EDITOR_MODAL_EXIT_PROMPT, EDITOR_MODAL_DIRTY_OPEN_PROMPT,
        EDITOR_MODAL_RELOAD_PROMPT, EDITOR_MODAL_MATERIAL_OVERWRITE_PROMPT,
        EDITOR_MODAL_LIGHT_REMOVE_PROMPT, EDITOR_MENU_SAVE
    };
    size_t i;
    (void)state;
    assert_int_equal(load_editor(&ed, "map.txt"), 0);
    assert_true(ui_app_theme_workbench_palette(&palette));
    grid = grid_create(260, 160);
    assert_non_null(grid);
    unified_editor_set_interface_viewport(&ed, 130, 80);
    for (i = 0U; i < sizeof(modals) / sizeof(modals[0]); i++) {
        int x;
        int y;
        int frames = 0;
        ed.modal = modals[i];
        ed.save_menu_stage = EDITOR_SAVE_MENU_CONFIRM_OVERWRITE;
        (void)snprintf(ed.save_as_path, sizeof(ed.save_as_path), "%s",
                       "assets/scenes/a_long_existing_scene_name.tscene");
        grid_clear(grid, palette.canvas);
        unified_editor_render_text_overlay(&ed, grid, 0.0, false);
        assert_true(grid_contains_text(grid, i == 0U ? "Exit editor" :
                     i == 1U ? "Unsaved changes" :
                     i == 2U ? "Reload scene?" :
                     i == 3U ? "Overwrite" :
                     i == 4U ? "Remove selected light?" : "SAVE SCENE"));
        /* The block stops short of the editor's keys: the last two rows still hold them. */
        assert_true(grid_contains_text(grid, "Ctrl+Z/Y=undo/redo"));
        /* The dialog is a pane of the editor's own frame, never wider than it. */
        for (y = 4; y < 78; y++) {
            for (x = 130; x < grid->width; x++) {
                const Cell *cell = &grid->cells[y * grid->width + x];
                assert_false(cell->glyph != ' ' && cell->glyph != 0U);
            }
        }
        if (i == 0U || i == 1U || i == 5U) {
            assert_int_equal(count_frames_with_band(grid, &frames), 1);
            assert_int_equal(frames, 1);
        }
        /* The marker is the perimeter's job, so the literal is gone. */
        assert_false(grid_contains_text(grid, "> Resume"));
        assert_false(grid_contains_text(grid, "> Overwrite"));
    }
    /* Reduced motion leaves the same single perimeter, at rest. */
    ed.modal = EDITOR_MODAL_EXIT_PROMPT;
    grid_clear(grid, palette.canvas);
    unified_editor_render_text_overlay(&ed, grid, 110.0, true);
    assert_true(grid_contains_text(grid, "Resume"));
    {
        int frames = 0;
        assert_int_equal(count_frames_with_band(grid, &frames), 0);
        assert_int_equal(frames, 1);
    }
    grid_destroy(grid);
    unified_editor_destroy(&ed);
}


/* The graph is a control surface, not a picture: clicking a node box selects that node,
   exactly like Up/Down does, and pointing at it never edits the flow. A click that lands
   on the workspace's own chrome, or outside the visible region the pointer host reports,
   leaves the selection alone. */
static void test_flow_graph_pointer_selects_the_node_under_it(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    UiAppWorkbenchPalette palette;
    FlowDocument flow;
    FlowNodeId scene;
    FlowNodeId menu;
    FlowEdgeId edge;
    char path[512];
    char box_label[32];
    int box_x = 0;
    int box_y = 0;
    size_t menu_index = 0U;
    size_t i;
    (void)state;
    assert_int_equal(load_editor(&editor, "flow_workspace_scene.txt"), 0);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    flow_document_init(&flow);
    assert_int_equal(flow_document_add_node(&flow, FLOW_NODE_SCENE, "mission", &scene),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_add_node(&flow, FLOW_NODE_MENU, "missions", &menu),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, 1U, "start", scene, &edge),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, scene, "exit", menu, &edge),
                     FLOW_DOCUMENT_OK);
    path_in_tmpdir(path, sizeof(path), "game.flow");
    assert_flow_save_committed(flow_document_save_as(&flow, path));
    assert_int_equal(unified_editor_load_flow_workspace(&editor, path),
                     FLOW_WORKSPACE_OK);
    assert_true(editor.flow_workspace.active);
    /* Leave the inspector for the graph itself: the boxes are only on screen in NODES. */
    zero_input(&input);
    input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);
    assert_false(editor.flow_inspector);

    grid = grid_create(260, 160);
    assert_non_null(grid);
    /* Wide enough that every box of this three-layer graph is drawn whole, so the label
       the test clicks is the box's own copy and not a clipped fragment. */
    unified_editor_set_interface_viewport(&editor, 200, 80);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "GAME FLOW"));
    for (i = 0U; i < editor.flow_workspace.document.node_count; i++)
        if (editor.flow_workspace.document.nodes[i].id == menu)
            menu_index = i;
    assert_int_equal(editor.flow_workspace.node_index, 0U);
    /* The box prints "[id] MENU"; the left-hand NODES list spells the same node
       "Menu: missions", so the caps heading is the box's own, unambiguous label. */
    (void)snprintf(box_label, sizeof(box_label), "[%u] MENU",
                   (unsigned)editor.flow_workspace.document.nodes[menu_index].id);
    assert_true(grid_find_text(grid, box_label, &box_x, &box_y));

    /* Clicking the painted box selects the node it draws. */
    zero_input(&input);
    input.mouse_left_pressed = true;
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x;
    input.mouse_grid_y = box_y;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_int_equal(editor.flow_workspace.node_index, menu_index);
    assert_false(flow_workspace_is_dirty(&editor.flow_workspace));

    /* The header belongs to the workspace, not to the graph. */
    zero_input(&input);
    input.mouse_left_pressed = true;
    input.mouse_grid_valid = true;
    input.mouse_grid_x = 1;
    input.mouse_grid_y = 1;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_int_equal(editor.flow_workspace.node_index, menu_index);

    /* Outside the reported visible region nothing is under the pointer. */
    zero_input(&input);
    input.mouse_left_pressed = true;
    input.mouse_grid_valid = true;
    input.mouse_grid_x = 210;
    input.mouse_grid_y = box_y;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_int_equal(editor.flow_workspace.node_index, menu_index);

    /* Hover: moving over a box without pressing neither selects it nor edits the flow,
       and the painter gives that box the bright role instead of the secondary one. */
    zero_input(&input);
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x;
    input.mouse_grid_y = box_y;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_true(editor.flow_hover_valid);
    assert_int_equal(editor.flow_hover_index, menu_index);
    assert_int_equal(editor.flow_workspace.node_index, menu_index);
    assert_false(flow_workspace_is_dirty(&editor.flow_workspace));
    assert_true(ui_app_theme_workbench_palette(&palette));
    {
        Cell frame;
        grid_clear(grid, palette.canvas);
        unified_editor_render_text_overlay(&editor, grid, 0.0, false);
        assert_true(grid_get(grid, box_x - 1, box_y - 1, &frame));
        assert_int_equal(frame.glyph, '+');
        assert_memory_equal(&frame.fg, &palette.primary_text, sizeof(SDL_Color));
    }

    /* A grabbed drag pans the view and survives frame boundaries; the flow is never
       edited by it, because node positions stay derived. */
    zero_input(&input);
    input.mouse_left_pressed = true;
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x;
    input.mouse_grid_y = box_y;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_true(editor.flow_pan_grabbed);
    zero_input(&input);
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x + 4;
    input.mouse_grid_y = box_y + 2;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_true(editor.flow_pan_grabbed);
    assert_int_equal(editor.flow_pan_x, 4);
    assert_int_equal(editor.flow_pan_y, 2);
    zero_input(&input);
    input.mouse_left_released = true;
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x + 4;
    input.mouse_grid_y = box_y + 2;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_false(editor.flow_pan_grabbed);
    assert_int_equal(editor.flow_pan_x, 4);
    assert_false(flow_workspace_is_dirty(&editor.flow_workspace));

    /* Escape during a grab restores the view it started from, and the workspace stays
       open: the grip owns Escape until it ends. */
    zero_input(&input);
    input.mouse_left_pressed = true;
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x + 4;
    input.mouse_grid_y = box_y + 2;
    update_with(&editor, &camera, &input);
    zero_input(&input);
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x + 10;
    input.mouse_grid_y = box_y + 6;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_pan_x, 10);
    zero_input(&input);
    input.editor_cancel_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_false(editor.flow_pan_grabbed);
    assert_int_equal(editor.flow_pan_x, 4);
    assert_int_equal(editor.flow_pan_y, 2);
    assert_true(editor.flow_workspace.active);

    /* The pointer works wherever the graph is drawn: with the inspector open, a press on
       a box still selects that box and grips the view. The box has moved with the view's
       pan, so the press goes where it is painted now -- the hit test follows the pan. */
    zero_input(&input);
    editor.flow_inspector = true;
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x + editor.flow_pan_x;
    input.mouse_grid_y = box_y + editor.flow_pan_y;
    input.mouse_left_pressed = true;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_true(editor.flow_pan_grabbed);
    zero_input(&input);
    input.mouse_left_released = true;
    input.mouse_grid_valid = true;
    input.mouse_grid_x = box_x + editor.flow_pan_x;
    input.mouse_grid_y = box_y + editor.flow_pan_y;
    update_with(&editor, &camera, &input);
    assert_false(editor.flow_pan_grabbed);

    /* Right pans the view and never enters a mode, even with the inspector open: it used
       to activate the focused inspector row, which opened the destination dialog. */
    {
        const int pan_before = editor.flow_pan_x;
        zero_input(&input);
        input.editor_increase_pressed = true;
        assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
        assert_int_equal(editor.flow_pan_x, pan_before + 4);
        assert_true(editor.flow_inspector);
        assert_int_not_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_TARGETS);
    }

    grid_destroy(grid);
    unified_editor_destroy(&editor);
    remove(path);
}


/* With a submenu open, exactly one indicator moves: the submenu's own cursor. The entry
   whose submenu is open keeps its frame, but that frame carries no chromatic chase, so a
   panel showing both draws two frames and one band. Owner direction, 2026-10-13: "when
   selecting submenus ... both the top level and submenu selection indicator have the same
   selector. Can we adjust so that only the submenu selector is moving and the top level
   one stays still." */
static void test_edit_mode_submenu_moves_only_the_cursor(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    Grid *grid;
    char path[512];
    int frames = 0;
    int moving;
    (void)state;
    path_in_tmpdir(path, sizeof(path), "submenu_cursor.tscene");
    open_horizontal_inspector(&editor, &camera, path, NATIVE_SCENE, -70.0);
    /* The material row takes the frame as the owner of the open picker, and the picker's
       own selection takes another. */
    editor.surface_field = EDITOR_SURFACE_FIELD_MATERIAL;
    editor.material_picker_open = true;
    grid = grid_create(260, 80);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    moving = count_frames_with_band(grid, &frames);
    assert_int_equal(frames, 2);
    assert_int_equal(moving, 1);
    grid_destroy(grid);
    unified_editor_destroy(&editor);
    remove(path);
}

static void test_r4_increment_d_ambient_step_numeric_undo_redo_and_escape(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    char path[512];
    (void)state;
    path_in_tmpdir(path, sizeof(path), "r4_d_ambient.tscene");
    open_horizontal_inspector(&editor, &camera, path, NATIVE_SCENE, -70.0);
    editor.surface_field = EDITOR_SURFACE_FIELD_AMBIENT;
    zero_input(&input); input.editor_confirm_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.light_value_editing);

    zero_input(&input); strcpy(input.text_input, "0.80"); input.text_input_len = 4;
    update_with(&editor, &camera, &input);
    assert_true(editor.light_value_editing);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.light_value_editing);
    assert_true(editor.document.ambient_intensity == 0.80);
    assert_true(editor.runtime_world.ambient_intensity == 0.80);
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_true(editor.document.ambient_intensity == 0.25);
    assert_int_equal(unified_editor_redo(&editor), CMD_RESULT_OK);
    assert_true(editor.document.ambient_intensity == 0.80);

    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); strcpy(input.text_input, "9"); input.text_input_len = 1;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.light_value_editing);
    assert_int_equal(editor.status, EDITOR_STATUS_INVALID_NUMERIC_VALUE);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.light_value_editing);
    assert_true(editor.inspector_open);
    unified_editor_destroy(&editor);
    remove(path);
}

static void test_r4_increment_d_empty_missing_and_runtime_failure_atomic(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    AssetRegistry empty_assets;
    Grid *grid;
    char path[512];
    DocumentStateId state_before;
    size_t history_before;
    double ambient_before;
    WorldState runtime_before;
    (void)state;
    path_in_tmpdir(path, sizeof(path), "r4_d_failure.tscene");
    assert_int_equal(write_text_file(path, NATIVE_SCENE), 0);
    asset_registry_init(&empty_assets);
    assert_true(unified_editor_init(&editor, &empty_assets));
    assert_int_equal(unified_editor_open_native(&editor, path), SCENE_LOAD_OK);
    editor.selection.type = SELECTION_FLOOR;
    editor.selection.value.horizontal = (HorizontalSurfaceRef){1, 1};
    editor.inspector_kind = EDITOR_INSPECTOR_FLOOR_SURFACE;
    editor.inspector_open = true;
    editor.surface_field = EDITOR_SURFACE_FIELD_MATERIAL;
    editor.material_picker_open = true;
    grid = grid_create(260, 30);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Material"));
    assert_true(grid_contains_text(grid, "1 (missing)"));
    assert_true(grid_contains_text(grid, "Create new material..."));
    grid_destroy(grid);

    ambient_before = editor.document.ambient_intensity;
    runtime_before = editor.runtime_world;
    state_before = editor.document.current_state;
    history_before = editor.history.count;
    unified_editor_set_runtime_build_failure_for_test(true);
    assert_int_equal(unified_editor_set_ambient_intensity(&editor, 0.75),
                     CMD_RESULT_OUT_OF_MEMORY);
    unified_editor_set_runtime_build_failure_for_test(false);
    assert_true(editor.document.ambient_intensity == ambient_before);
    assert_memory_equal(&editor.runtime_world, &runtime_before, sizeof(runtime_before));
    assert_int_equal(editor.document.current_state, state_before);
    assert_int_equal(editor.history.count, history_before);
    assert_true(editor.inspector_open);
    assert_int_equal(editor.selection.type, SELECTION_FLOOR);

    camera_init(&camera, 0.5, 0.5, 0.0, PI / 2.0);
    zero_input(&input);
    update_with(&editor, &camera, &input);
    unified_editor_destroy(&editor);
    asset_registry_clear(&empty_assets);
    remove(path);
}

static void test_r4_increment_f_checked_in_v2_workflow(void **state) {
    const char *fixture = "assets/scenes/r4_surface_workflow.tscene";
    UnifiedEditorState editor;
    UnifiedEditorState *reopened;
    AssetRegistry fixture_assets;
    Camera camera;
    InputState input;
    char saved_path[512];
    MaterialId material = 0U;
    SceneCellOccupancy occupancy = SCENE_CELL_OCCUPANCY_WALL;
    size_t history_before;
    (void)state;

    path_in_tmpdir(saved_path, sizeof(saved_path), "r4_surface_workflow_saved.tscene");
    fixture_assets = g_assets;
    fixture_assets.materials[3].id = 3;
    fixture_assets.materials[4].id = 4;
    snprintf(fixture_assets.material_names[3],
             sizeof(fixture_assets.material_names[3]), "%s", "mat3");
    snprintf(fixture_assets.material_names[4],
             sizeof(fixture_assets.material_names[4]), "%s", "mat4");
    fixture_assets.material_count = 5;
    assert_true(unified_editor_init(&editor, &fixture_assets));
    assert_int_equal(unified_editor_open_native(&editor, fixture), SCENE_LOAD_OK);
    assert_true(scene_document_is_dirty(&editor.document));
    assert_false(scene_document_is_repair_required(&editor.document));
    assert_string_equal(scene_document_get_name(&editor.document),
                        "r4_surface_workflow");
    assert_int_equal(editor.document.map.width, 6);
    assert_int_equal(editor.document.map.height, 6);
    assert_int_equal(editor.runtime_world.num_lights, 1);
    assert_int_equal(editor.runtime_world.num_decals, 3);
    assert_true(scene_document_get_surface_material(
        &editor.document, 4, 2, SCENE_SURFACE_WALL, &material));
    assert_int_equal(material, 4U);
    assert_true(scene_document_get_surface_material(
        &editor.document, 1, 1, SCENE_SURFACE_FLOOR, &material));
    assert_int_equal(material, 1U);
    assert_true(scene_document_get_surface_material(
        &editor.document, 1, 1, SCENE_SURFACE_CEILING, &material));
    assert_int_equal(material, 4U);

    editor.selection.type = SELECTION_WALL_FACE;
    editor.selection.value.wall_face = (WallFaceRef){4, 2, WALL_FACE_WEST};
    assert_int_equal(unified_editor_set_wall_material(&editor, 2U), CMD_RESULT_OK);
    assert_int_equal(unified_editor_set_surface_material(
        &editor, 1, 1, SCENE_SURFACE_FLOOR, 3U), CMD_RESULT_OK);
    assert_int_equal(unified_editor_set_surface_material(
        &editor, 1, 1, SCENE_SURFACE_CEILING, 2U), CMD_RESULT_OK);
    assert_int_equal(unified_editor_set_ambient_intensity(&editor, 0.6),
                     CMD_RESULT_OK);

    history_before = editor.history.count;
    assert_int_equal(unified_editor_place_wall(&editor, 2, 2), CMD_RESULT_OK);
    assert_true(scene_document_get_cell_occupancy(
        &editor.document, 2, 2, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(editor.history.count, history_before + 1U);
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_true(scene_document_get_cell_occupancy(
        &editor.document, 2, 2, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_EMPTY);
    assert_int_equal(unified_editor_redo(&editor), CMD_RESULT_OK);
    assert_true(scene_document_get_cell_occupancy(
        &editor.document, 2, 2, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(unified_editor_remove_wall(&editor, 2, 2), CMD_RESULT_OK);

    assert_save_committed(unified_editor_save_as(
        &editor, saved_path, "r4_surface_workflow_saved"));
    assert_false(scene_document_is_dirty(&editor.document));
    assert_true(scene_document_get_surface_material(
        &editor.document, 1, 1, SCENE_SURFACE_FLOOR, &material));
    assert_int_equal(material, 3U);

    assert_int_equal(unified_editor_set_ambient_intensity(&editor, 0.2),
                     CMD_RESULT_OK);
    camera_init(&camera, 1.5, 1.5, 0.0, PI / 2.0);
    zero_input(&input);
    input.editor_reload_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.modal, EDITOR_MODAL_RELOAD_PROMPT);
    zero_input(&input);
    input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.modal, EDITOR_MODAL_NONE);
    assert_false(scene_document_is_dirty(&editor.document));
    assert_true(scene_document_get_ambient_intensity(&editor.document) == 0.6);

    reopened = malloc(sizeof(*reopened));
    assert_non_null(reopened);
    assert_true(unified_editor_init(reopened, &fixture_assets));
    assert_int_equal(unified_editor_open_native(reopened, saved_path), SCENE_LOAD_OK);
    assert_false(scene_document_is_repair_required(&reopened->document));
    assert_int_equal(reopened->runtime_world.num_lights, 1);
    assert_int_equal(reopened->runtime_world.num_decals, 3);
    assert_true(scene_document_get_surface_material(
        &reopened->document, 4, 2, SCENE_SURFACE_WALL, &material));
    assert_int_equal(material, 2U);
    assert_true(scene_document_get_surface_material(
        &reopened->document, 1, 1, SCENE_SURFACE_FLOOR, &material));
    assert_int_equal(material, 3U);
    assert_true(scene_document_get_surface_material(
        &reopened->document, 1, 1, SCENE_SURFACE_CEILING, &material));
    assert_int_equal(material, 2U);
    assert_true(scene_document_get_cell_occupancy(
        &reopened->document, 2, 2, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_EMPTY);
    assert_true(scene_document_get_ambient_intensity(&reopened->document) == 0.6);

    unified_editor_destroy(reopened);
    free(reopened);
    unified_editor_destroy(&editor);
    remove(saved_path);
}

static void test_r7_multiselect_batch_material_and_construction(void **state) {
    UnifiedEditorState ed;
    MaterialId material = 0;
    SceneCellOccupancy occupancy;
    (void)state;
    assert_int_equal(load_editor(&ed, "r7_batch_surface.txt"), 0);
    select_surface_direct(&ed, SELECTION_FLOOR, 1, 2);
    add_horizontal_selection(&ed, SELECTION_FLOOR, 2, 2);
    assert_int_equal(ed.selection_set.count, 2U);
    assert_int_equal(unified_editor_apply_material_to_selection(&ed, 2), CMD_RESULT_OK);
    assert_int_equal(ed.history.count, 1U);
    assert_true(scene_document_get_surface_material(
        &ed.document, 1, 2, SCENE_SURFACE_FLOOR, &material));
    assert_int_equal(material, 2);
    assert_true(scene_document_get_surface_material(
        &ed.document, 2, 2, SCENE_SURFACE_FLOOR, &material));
    assert_int_equal(material, 2);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_int_equal(unified_editor_apply_construction_to_selection(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.history.count, 2U);
    assert_true(scene_document_get_cell_occupancy(&ed.document, 1, 2, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_WALL);
    assert_true(scene_document_get_cell_occupancy(&ed.document, 2, 2, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_WALL);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_true(scene_document_get_cell_occupancy(&ed.document, 1, 2, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_EMPTY);
    assert_true(scene_document_get_cell_occupancy(&ed.document, 2, 2, &occupancy));
    assert_int_equal(occupancy, SCENE_CELL_OCCUPANCY_EMPTY);
    unified_editor_destroy(&ed);
}

static void test_r7_multiselect_batch_decals_one_undo_step(void **state) {
    UnifiedEditorState ed;
    SceneInstanceId first;
    SceneInstanceId second;
    (void)state;
    assert_int_equal(load_editor(&ed, "r7_batch_decal.txt"), 0);
    select_surface_direct(&ed, SELECTION_CEILING, 1, 1);
    add_horizontal_selection(&ed, SELECTION_CEILING, 2, 1);
    assert_int_equal(unified_editor_place_decal_on_selection(
        &ed, 6U, 1.0, 1.0), CMD_RESULT_OK);
    assert_int_equal(ed.document.decal_count, 2U);
    assert_int_equal(ed.history.count, 1U);
    first = ed.document.decals[0].id;
    second = ed.document.decals[1].id;
    assert_true(first != second);
    assert_true(ed.document.decals[0].x == 1.5);
    assert_true(ed.document.decals[1].x == 2.5);
    assert_int_equal(unified_editor_undo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.decal_count, 0U);
    assert_int_equal(unified_editor_redo(&ed), CMD_RESULT_OK);
    assert_int_equal(ed.document.decals[0].id, first);
    assert_int_equal(ed.document.decals[1].id, second);
    unified_editor_destroy(&ed);
}

static void test_r7_ctrl_arrow_axis_and_occlusion(void **state) {
    UnifiedEditorState ed;
    Camera camera;
    InputState input;
    (void)state;
    assert_int_equal(load_editor(&ed, "r7_extend.txt"), 0);
    camera_init(&camera, 1.5, 1.5, 0.0, PI / 2.0);
    select_surface_direct(&ed, SELECTION_FLOOR, 1, 1);
    zero_input(&input);
    input.ctrl_right = true;
    assert_true(update_with(&ed, &camera, &input).keyboard_consumed);
    assert_int_equal(ed.selection_set.count, 2U);
    assert_int_equal(ed.selection.value.horizontal.map_x, 2);
    select_wall_face_direct(&ed, 4, 0, WALL_FACE_NORTH);
    assert_false(unified_editor_extend_selection(&ed, &camera, 0, 1));
    assert_int_equal(ed.selection_set.count, 1U);
    unified_editor_destroy(&ed);
}

static void test_r9_i6_optical_authoring_undo_save_reopen(void **state) {
    UnifiedEditorState editor;
    SceneDocument reopened;
    SceneDiagnostic diagnostic;
    OpticalExtension extension;
    char path[512];
    (void)state;
    assert_int_equal(load_editor(&editor, "i6_optical_source.txt"), 0);
    select_surface_direct(&editor, SELECTION_FLOOR, 2, 2);
    editor.optical_scope = EDITOR_OPTICAL_SCOPE_CELL;
    editor.optical_field = EDITOR_OPTICAL_FIELD_OPACITY;
    assert_int_equal(unified_editor_step_selected_optical(&editor, 1), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_cell_extension(
        &editor.document, 12U, &extension));
    assert_int_equal(extension.opacity, 16U);
    assert_true(scene_document_is_dirty(&editor.document));
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_cell_extension(
        &editor.document, 12U, &extension));
    assert_int_equal(extension.override_mask, 0U);
    assert_int_equal(unified_editor_redo(&editor), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_cell_extension(
        &editor.document, 12U, &extension));
    assert_int_equal(extension.opacity, 16U);

    editor.optical_scope = EDITOR_OPTICAL_SCOPE_MATERIAL;
    editor.optical_field = EDITOR_OPTICAL_FIELD_RAY_BLOCKS;
    assert_int_equal(unified_editor_step_selected_optical(&editor, -1), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_material_extension(
        &editor.document, 1U, &extension));
    assert_int_equal(extension.ray_blocks, 0U);
    assert_int_equal(unified_editor_toggle_selected_optical_inherit(&editor),
                     CMD_RESULT_OK);
    assert_true(scene_document_get_optical_material_extension(
        &editor.document, 1U, &extension));
    assert_int_equal(extension.override_mask, 0U);

    path_in_tmpdir(path, sizeof(path), "i6_optical_saved.tscene");
    assert_save_committed(unified_editor_save_as(
        &editor, path, "i6_optical"));
    scene_document_init(&reopened);
    assert_int_equal(scene_document_load_native(
        &reopened, path, &diagnostic), SCENE_LOAD_OK);
    assert_true(scene_document_get_optical_cell_extension(
        &reopened, 12U, &extension));
    assert_int_equal(extension.opacity, 16U);
    scene_document_destroy(&reopened);
    unified_editor_destroy(&editor);
    remove(path);
}

static void test_r9_i6_optical_submenu_input_and_overlay(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    OpticalExtension extension;
    (void)state;
    assert_int_equal(load_editor(&editor, "i6_optical_input.txt"), 0);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    select_surface_direct(&editor, SELECTION_FLOOR, 2, 2);
    editor.surface_field = EDITOR_SURFACE_FIELD_OPTICS;
    zero_input(&input);
    input.editor_confirm_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.optical_menu_open);
    zero_input(&input);
    input.editor_next_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.optical_menu_index, 1U);
    zero_input(&input);
    input.editor_increase_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(scene_document_get_optical_cell_extension(
        &editor.document, 12U, &extension));
    assert_int_equal(extension.player_blocks, 1U);
    zero_input(&input);
    input.editor_confirm_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(scene_document_get_optical_cell_extension(
        &editor.document, 12U, &extension));
    assert_int_equal(extension.override_mask, 0U);
    grid = grid_create(160, 80);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "OPTICS"));
    assert_true(grid_contains_text(grid, "Scope:"));
    assert_true(grid_contains_text(grid, "cell override"));
    grid_destroy(grid);
    unified_editor_destroy(&editor);
}

static void test_r9_transparency_submenu_master_custom_undo_and_round_trip(void **state) {
    UnifiedEditorState editor;
    SceneDocument reopened;
    SceneDiagnostic diagnostic;
    OpticalExtension extension;
    Camera camera;
    InputState input;
    Grid *grid;
    char path[512];
    char value[32];
    (void)state;
    assert_int_equal(load_editor(&editor, "r9_transparency_source.txt"), 0);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    select_surface_direct(&editor, SELECTION_FLOOR, 2, 2);
    editor.surface_field = EDITOR_SURFACE_FIELD_OPTICS;

    zero_input(&input);
    input.editor_confirm_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    zero_input(&input);
    input.editor_next_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    zero_input(&input);
    input.editor_next_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.optical_menu_index, 2U);
    zero_input(&input);
    input.editor_confirm_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.transparency_menu_open);

    zero_input(&input);
    input.editor_decrease_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(scene_document_get_optical_cell_extension(
        &editor.document, 12U, &extension));
    assert_int_equal(extension.opacity, 242U);
    assert_int_equal(extension.transmission, 13U);
    assert_int_equal(extension.ray_blocks, 0U);
    assert_int_equal(extension.light_blocks, 0U);
    assert_int_equal(editor.history.count, 1U);
    assert_int_equal(unified_editor_undo(&editor), CMD_RESULT_OK);
    assert_true(scene_document_get_optical_cell_extension(
        &editor.document, 12U, &extension));
    assert_int_equal(extension.override_mask, 0U);
    assert_int_equal(unified_editor_redo(&editor), CMD_RESULT_OK);

    editor.transparency_field = EDITOR_TRANSPARENCY_FIELD_OPACITY;
    zero_input(&input);
    input.editor_decrease_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor_domain_format_transparency(
        &editor.document, editor.selection, editor.optical_scope,
        value, sizeof(value)));
    assert_string_equal(value, "Custom");

    grid = grid_create(160, 80);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "TRANSPARENCY"));
    assert_true(grid_contains_text(grid, "Transparency"));
    assert_true(grid_contains_text(grid, "Custom"));
    grid_destroy(grid);

    path_in_tmpdir(path, sizeof(path), "r9_transparency_saved.tscene");
    assert_save_committed(unified_editor_save_as(
        &editor, path, "r9_transparency"));
    scene_document_init(&reopened);
    assert_int_equal(scene_document_load_native(
        &reopened, path, &diagnostic), SCENE_LOAD_OK);
    assert_true(scene_document_get_optical_cell_extension(
        &reopened, 12U, &extension));
    assert_int_equal(extension.opacity, 226U);
    assert_int_equal(extension.transmission, 13U);
    assert_int_equal(extension.ray_blocks, 0U);
    assert_int_equal(extension.light_blocks, 0U);
    scene_document_destroy(&reopened);
    unified_editor_destroy(&editor);
    remove(path);
}

static void test_r12_i10_flow_workspace_entry_rewire_discard_and_overlay(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    FlowDocument flow;
    FlowNodeId scene;
    FlowNodeId menu;
    FlowEdgeId start_edge;
    FlowEdgeId edge;
    char path[512];
    double camera_x;
    double camera_y;
    DocumentStateId scene_state;
    (void)state;
    assert_int_equal(load_editor(&editor, "flow_workspace_scene.txt"), 0);
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    flow_document_init(&flow);
    assert_int_equal(flow_document_add_node(&flow, FLOW_NODE_SCENE, "mission", &scene),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_add_node(&flow, FLOW_NODE_MENU, "missions", &menu),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, 1U, "start", scene, &start_edge),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, scene, "exit", menu, &edge),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, menu, "play", scene, &edge),
                     FLOW_DOCUMENT_OK);
    path_in_tmpdir(path, sizeof(path), "game.flow");
    assert_flow_save_committed(flow_document_save_as(&flow, path));
    assert_int_equal(unified_editor_load_flow_workspace(&editor, path),
                     FLOW_WORKSPACE_OK);
    assert_true(editor.flow_workspace.active);
    assert_false(unified_editor_crosshair_visible(&editor));
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "GAME FLOW"));
    assert_true(grid_contains_text(grid, "Start"));
    assert_true(grid_contains_text(grid, "Scene: mission"));
    assert_true(grid_contains_text(grid, "missions"));
    grid_destroy(grid);
    camera_x = camera.transform.pos.x;
    camera_y = camera.transform.pos.y;
    scene_state = editor.document.current_state;
    zero_input(&input);
    input.forward = true;
    assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    assert_true(camera.transform.pos.x == camera_x && camera.transform.pos.y == camera_y);
    assert_int_equal(editor.document.current_state, scene_state);

    /* The workspace opens on the selected node's inspector; go back to the
       node list to drive the selection explicitly. */
    assert_true(editor.flow_inspector);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.flow_inspector);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);

    zero_input(&input); input.editor_confirm_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);
    assert_true(editor.flow_inspector);
    assert_int_equal(editor.flow_inspector_index, 0U);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_TARGETS);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(flow_workspace_selected_target(&editor.flow_workspace)->id, menu);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(flow_workspace_is_dirty(&editor.flow_workspace));
    assert_int_equal(flow_document_find_edge(&editor.flow_workspace.document,
                                             start_edge)->target_id, menu);
    zero_input(&input); input.editor_undo_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(flow_document_find_edge(&editor.flow_workspace.document,
                                             start_edge)->target_id, scene);
    zero_input(&input); input.editor_redo_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(flow_document_find_edge(&editor.flow_workspace.document,
                                             start_edge)->target_id, menu);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_CLOSE_PROMPT);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Unsaved flow changes"));
    grid_destroy(grid);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.close_choice,
                     FLOW_WORKSPACE_CLOSE_DISCARD);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.flow_workspace.active);
    assert_int_equal(flow_document_find_edge(&editor.flow_workspace.document,
                                             start_edge)->target_id, scene);
    assert_true(unified_editor_crosshair_visible(&editor));
    assert_int_equal(editor.document.current_state, scene_state);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.flow_workspace.active);
    assert_true(editor.flow_inspector);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.flow_workspace.active);
    assert_false(editor.flow_inspector);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.flow_workspace.active);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "G=game flow"));
    grid_destroy(grid);
    unified_editor_destroy(&editor);
    remove(path);
}

static void test_r12_i10_g_loads_conventional_flow_transactionally(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    FlowDocument flow;
    FlowNodeId scene;
    FlowEdgeId edge;
    FlowWorkspace *retained;
    char root[512];
    char path[512];
    (void)state;
    assert_int_equal(load_editor(&editor, "flow_workspace_conventional.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "flow_project");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(unified_editor_set_asset_root(&editor, root));
    assert_true(snprintf(path, sizeof(path), "%s/game.flow", root) > 0);
    flow_document_init(&flow);
    assert_int_equal(flow_document_add_node(&flow, FLOW_NODE_SCENE, "mission", &scene),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, 1U, "start", scene, &edge),
                     FLOW_DOCUMENT_OK);
    assert_flow_save_committed(flow_document_save_as(&flow, path));
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.flow_workspace.active);
    assert_string_equal(editor.flow_workspace.document.path, path);
    assert_string_equal(editor.flow_workspace.document.nodes[1].asset_name, "mission");
    assert_true(editor.flow_inspector);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.flow_workspace.active);
    assert_false(editor.flow_inspector);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.flow_workspace.active);
    retained = malloc(sizeof(*retained));
    assert_non_null(retained);
    *retained = editor.flow_workspace;
    flow_workspace_init(&editor.flow_workspace);
    editor.flow_workspace.document = retained->document;
    editor.flow_workspace.saved_document = retained->saved_document;
    editor.flow_workspace.document.path[0] = '\0';
    editor.flow_workspace.saved_document.path[0] = '\0';
    assert_int_equal(write_text_file(path, "flow_version=99\n"), 0);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.flow_workspace.active);
    assert_int_equal(editor.last_flow_result, FLOW_WORKSPACE_INVALID_DOCUMENT);
    assert_int_equal(editor.flow_workspace.document.node_count,
                     retained->document.node_count);
    free(retained);
    unified_editor_destroy(&editor);
    remove(path);
    rmdir(root);
}

static void test_r12_i11_catalog_targets_and_remove_routing(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    DocumentStateId scene_state;
    (void)state;
    assert_int_equal(load_editor(&editor, "flow_workspace_i11.txt"), 0);
    assert_true(unified_editor_set_asset_root(&editor, "assets"));
    scene_state = editor.document.current_state;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.flow_workspace.active);
    assert_non_null(flow_reference_find(editor.flow_workspace.catalog,
                                        FLOW_NODE_MENU, "main_menu"));
    assert_true(editor.flow_inspector);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.flow_inspector);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    editor.flow_workspace.target_index =
        flow_workspace_target_count(&editor.flow_workspace) - 1U;
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "+ Menu: testmenu"));
    grid_destroy(grid);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.last_flow_result, FLOW_WORKSPACE_MUTATION_FAILED);
    assert_int_equal(editor.flow_workspace.last_document_result,
                     FLOW_DOCUMENT_UNREACHABLE_NODE);
    assert_int_equal(editor.flow_workspace.document.node_count, 3U);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "would leave a node unreachable"));
    grid_destroy(grid);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);
    assert_true(editor.flow_inspector);
    zero_input(&input); input.editor_text_backspace_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_int_equal(editor.last_flow_result, FLOW_WORKSPACE_MUTATION_FAILED);
    assert_int_equal(editor.flow_workspace.document.edge_count, 2U);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);
    assert_false(editor.flow_inspector);
    editor.flow_workspace.node_index = 1U;
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "No flow ports: author an exit_flow trigger"));
    grid_destroy(grid);
    editor.flow_workspace.node_index = 2U;
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);
    assert_true(editor.flow_inspector);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    assert_string_equal(flow_workspace_selected_port(
        &editor.flow_workspace), "extra_menu");
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_TARGETS);
    editor.flow_workspace.target_index =
        flow_workspace_target_count(&editor.flow_workspace) - 1U;
    assert_string_equal(flow_workspace_selected_asset(
        &editor.flow_workspace)->name, "testmenu");
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.last_flow_result, FLOW_WORKSPACE_OK);
    assert_int_equal(editor.flow_workspace.document.node_count, 4U);
    assert_int_equal(editor.flow_workspace.document.edge_count, 3U);
    assert_int_equal(flow_reference_validate_document(
        &editor.flow_workspace.document, editor.flow_workspace.catalog),
        FLOW_REFERENCE_OK);
    assert_int_equal(editor.document.current_state, scene_state);
    unified_editor_destroy(&editor);
}

static void test_r12_i10_flow_inspector_ports_actions_and_add(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    (void)state;
    assert_int_equal(load_editor(&editor, "flow_workspace_i11.txt"), 0);
    assert_true(unified_editor_set_asset_root(&editor, "assets"));
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.flow_workspace.active);
    assert_true(editor.flow_inspector);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.flow_inspector);

    /* Select the Menu node and open its inspector. The ports and the named
       actions must be visible together; there is no second "connections"
       screen to discover. */
    editor.flow_workspace.node_index = 2U;
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.flow_inspector);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "INSPECTOR"));
    assert_true(grid_contains_text(grid, "PORTS"));
    assert_true(grid_contains_text(grid, "extra_menu"));
    assert_true(grid_contains_text(grid, "(not connected)"));
    assert_true(grid_contains_text(grid, "Add node..."));
    assert_true(grid_contains_text(grid, "Remove node"));
    grid_destroy(grid);

    /* Down moves to the free port; Enter opens a destination dialog titled
       with the port, and Esc returns to the inspector rather than the old
       CONNECTIONS mode. */
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_inspector_index, 1U);
    assert_string_equal(flow_workspace_selected_port(&editor.flow_workspace),
                        "extra_menu");
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_TARGETS);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "CONNECT 'extra_menu' TO..."));
    assert_true(grid_contains_text(grid, "NEW FROM CATALOG"));
    grid_destroy(grid);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_NODES);
    assert_true(editor.flow_inspector);

    /* A is the same explicit Add action: it takes the free port and preselects
       the first catalog entry that is not in the flow. */
    zero_input(&input); input.editor_flow_connect_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.flow_workspace.mode, FLOW_WORKSPACE_TARGETS);
    assert_non_null(flow_workspace_selected_asset(&editor.flow_workspace));
    assert_int_equal(editor.flow_workspace.target_index,
                     editor.flow_workspace.document.node_count - 1U);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);

    /* The Remove action is a real row, not a key chord hidden in the node list.
       Remove the leaf Scene; the Menu cannot be removed because the Scene is
       only reachable through it. */
    editor.flow_workspace.node_index = 1U;
    editor.flow_inspector_index = 0U;
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.last_flow_result, FLOW_WORKSPACE_OK);
    assert_int_equal(editor.flow_workspace.document.node_count, 2U);
    assert_false(editor.flow_inspector);
    unified_editor_destroy(&editor);
}

static void test_r12_checked_in_main_menu_test_reports_scene_only(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    DocumentStateId scene_state;
    size_t scene_history_count;
    (void)state;
    assert_int_equal(load_editor(&editor, "checked_in_menu_test.txt"), 0);
    assert_true(unified_editor_set_asset_root(&editor, "assets"));
    scene_state = editor.document.current_state;
    scene_history_count = editor.history.count;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_ui_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_string_equal(editor.ui_menu_workspace.document.name, "main_menu");
    zero_input(&input); input.editor_toggle_mode_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.ui_menu_test_mode);
    assert_int_equal(editor.ui_menu_test_reference_result, FLOW_REFERENCE_OK);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.ui_menu_test_mode);
    assert_true(editor.ui_menu_test_target_valid);
    assert_int_equal(editor.ui_menu_test_target_type, FLOW_NODE_SCENE);
    assert_string_equal(editor.ui_menu_test_target_name, "testscene");
    assert_int_equal(editor.document.current_state, scene_state);
    assert_int_equal(editor.history.count, scene_history_count);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "TARGET: Scene:testscene"));
    assert_true(grid_contains_text(grid, "reported only"));
    grid_destroy(grid);
    unified_editor_destroy(&editor);
}

static void test_r12_i11_catalog_failure_opens_retained_graph_visibly(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    Grid *grid;
    char root[512];
    char menus[512];
    char path[512];
    DocumentStateId scene_state;
    (void)state;
    assert_int_equal(load_editor(&editor, "flow_workspace_i11_bad_catalog.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "flow_bad_catalog");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(snprintf(menus, sizeof(menus), "%s/menus", root) > 0);
    assert_int_equal(test_mkdir(menus), 0);
    assert_true(snprintf(path, sizeof(path), "%s/bad.tui", menus) > 0);
    assert_int_equal(write_text_file(path, "ui_version=99\n"), 0);
    assert_true(unified_editor_set_asset_root(&editor, root));
    scene_state = editor.document.current_state;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_flow_workspace_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.flow_workspace.active);
    assert_int_equal(editor.last_flow_result, FLOW_WORKSPACE_CATALOG_FAILED);
    assert_int_equal(editor.flow_workspace.document.node_count, 1U);
    assert_null(editor.flow_workspace.catalog);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Flow catalog failed"));
    grid_destroy(grid);
    assert_int_equal(editor.document.current_state, scene_state);
    unified_editor_destroy(&editor);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(menus), 0);
    assert_int_equal(rmdir(root), 0);
}

static void test_r12_i12_visual_menu_workspace_edit_discard_and_create(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    UiDocument menu;
    UiElementId button;
    Grid *grid;
    char root[512];
    char menus[512];
    char path[512];
    char created[512];
    DocumentStateId scene_state;
    EditorInputConsumption consumption;
    (void)state;
    assert_int_equal(load_editor(&editor, "ui_menu_workspace_i12.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "ui_menu_project");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(snprintf(menus, sizeof(menus), "%s/menus", root) > 0);
    assert_int_equal(test_mkdir(menus), 0);
    assert_true(snprintf(path, sizeof(path), "%s/demo.tui", menus) > 0);
    assert_int_equal(ui_document_create_menu(&menu, "demo"), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_add_element(&menu, UI_DOCUMENT_ELEMENT_BUTTON,
        1U, "play", "PLAY", "play", &button), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_set_layout(&menu, button,
        (UiDocumentLayout){2, 3, 8, 1, UI_DOCUMENT_ANCHOR_START,
                           UI_DOCUMENT_ANCHOR_START, 100}), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_save_as(&menu, path), UI_DOCUMENT_OK);
    assert_true(unified_editor_set_asset_root(&editor, root));
    scene_state = editor.document.current_state;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_ui_workspace_pressed = true;
    assert_true(update_with(&editor, &camera, &input).keyboard_consumed);
    assert_true(editor.ui_menu_workspace.active);
    assert_false(unified_editor_crosshair_visible(&editor));
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.ui_menu_workspace.has_document);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "AUTHORED MENU WORKSPACE"));
    assert_true(grid_contains_text(grid, "Button:play"));
    assert_true(grid_contains_text(grid, ">LAY"));
    grid_destroy(grid);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_PROPERTIES);
    zero_input(&input);
    input.editor_increase_pressed = true;
    input.forward = true;
    input.mouse_dx = 12.0f;
    consumption = update_with(&editor, &camera, &input);
    assert_true(consumption.keyboard_consumed);
    assert_true(consumption.pointer_consumed);
    assert_false(input.forward);
    assert_int_equal(editor.ui_menu_workspace.document.elements[1].layout.x, 3);
    assert_int_equal(editor.document.current_state, scene_state);
    zero_input(&input); input.editor_undo_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.document.elements[1].layout.x, 2);
    zero_input(&input); input.editor_increase_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_CLOSE_PROMPT);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_CHOOSER);
    assert_false(editor.ui_menu_workspace.has_document);
    editor.ui_menu_workspace.chooser_index = editor.ui_menu_workspace.catalog.count;
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_CREATE_NAME);
    zero_input(&input);
    memcpy(input.text_input, "new_ui", sizeof("new_ui"));
    input.text_input_len = strlen(input.text_input);
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_save_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(ui_menu_workspace_is_dirty(&editor.ui_menu_workspace));
    assert_true(snprintf(created, sizeof(created), "%s/new_ui.tui", menus) > 0);
    assert_int_equal(access(created, F_OK), 0);
    unified_editor_destroy(&editor);
    assert_int_equal(unlink(created), 0);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(menus), 0);
    assert_int_equal(rmdir(root), 0);
}

static void test_r12_i13_menu_element_actions_text_remove_and_undo(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    UiDocument menu;
    Grid *grid;
    UiElementId added_id;
    char root[512];
    char menus[512];
    char path[512];
    DocumentStateId scene_state;
    size_t scene_history_count;
    size_t i;
    (void)state;
    assert_int_equal(load_editor(&editor, "ui_menu_workspace_i13.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "ui_menu_i13_project");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(snprintf(menus, sizeof(menus), "%s/menus", root) > 0);
    assert_int_equal(test_mkdir(menus), 0);
    assert_true(snprintf(path, sizeof(path), "%s/demo.tui", menus) > 0);
    assert_int_equal(ui_document_create_menu(&menu, "demo"), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_save_as(&menu, path), UI_DOCUMENT_OK);
    assert_true(unified_editor_set_asset_root(&editor, root));
    scene_state = editor.document.current_state;
    scene_history_count = editor.history.count;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_ui_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_select_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_ACTIONS);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Add Container"));
    assert_true(grid_contains_text(grid, "Add Text"));
    grid_destroy(grid);
    editor.ui_menu_workspace.action_index = UI_MENU_ACTION_ADD_TEXT;
    assert_int_equal(editor.ui_menu_workspace.action_index, UI_MENU_ACTION_ADD_TEXT);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    added_id = ui_menu_workspace_selected_element(&editor.ui_menu_workspace)->id;
    assert_string_equal(ui_menu_workspace_selected_element(
        &editor.ui_menu_workspace)->name, "text_1");
    zero_input(&input); input.editor_select_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.action_index,
                     UI_MENU_ACTION_EDIT_CONTENT);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_EDIT_CONTENT);
    for (i = 0U; i < 4U; i++) {
        zero_input(&input); input.editor_text_backspace_pressed = true;
        update_with(&editor, &camera, &input);
    }
    zero_input(&input);
    memcpy(input.text_input, "HELLO", sizeof("HELLO"));
    input.text_input_len = 5U;
    input.editor_place_light_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_string_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, added_id)->content, "HELLO");
    assert_int_equal(editor.document.current_state, scene_state);
    assert_int_equal(editor.history.count, scene_history_count);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_previous_pressed = true;
    update_with(&editor, &camera, &input);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "HELLO"));
    grid_destroy(grid);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_text_backspace_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_REMOVE_PROMPT);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Remove text_1?"));
    grid_destroy(grid);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_null(ui_document_find_element(&editor.ui_menu_workspace.document, added_id));
    zero_input(&input); input.editor_undo_pressed = true;
    update_with(&editor, &camera, &input);
    assert_non_null(ui_document_find_element(&editor.ui_menu_workspace.document, added_id));
    assert_string_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, added_id)->content, "HELLO");
    assert_int_equal(editor.document.current_state, scene_state);
    assert_int_equal(editor.history.count, scene_history_count);
    unified_editor_destroy(&editor);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(menus), 0);
    assert_int_equal(rmdir(root), 0);
}

static void test_r12_i14_menu_hierarchy_actions_route_and_render(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    UiDocument menu;
    UiElementId first;
    UiElementId second;
    UiElementId text;
    Grid *grid;
    char root[512];
    char menus[512];
    char path[512];
    DocumentStateId scene_state;
    size_t scene_history_count;
    size_t i;
    (void)state;
    assert_int_equal(load_editor(&editor, "ui_menu_workspace_i14.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "ui_menu_i14_project");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(snprintf(menus, sizeof(menus), "%s/menus", root) > 0);
    assert_int_equal(test_mkdir(menus), 0);
    assert_true(snprintf(path, sizeof(path), "%s/demo.tui", menus) > 0);
    assert_int_equal(ui_document_create_menu(&menu, "demo"), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_add_element(&menu, UI_DOCUMENT_ELEMENT_CONTAINER,
        1U, "first", "", "", &first), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_add_element(&menu, UI_DOCUMENT_ELEMENT_CONTAINER,
        1U, "second", "", "", &second), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_add_element(&menu, UI_DOCUMENT_ELEMENT_TEXT,
        first, "label", "TEXT", "", &text), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_save_as(&menu, path), UI_DOCUMENT_OK);
    assert_true(unified_editor_set_asset_root(&editor, root));
    scene_state = editor.document.current_state;
    scene_history_count = editor.history.count;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);

    zero_input(&input); input.editor_ui_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    for (i = 0U; i < 2U; i++) {
        zero_input(&input); input.editor_next_pressed = true;
        update_with(&editor, &camera, &input);
    }
    assert_int_equal(ui_menu_workspace_selected_element(
        &editor.ui_menu_workspace)->id, text);
    zero_input(&input); input.editor_select_pressed = true;
    update_with(&editor, &camera, &input);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Rename"));
    assert_true(grid_contains_text(grid, "Reparent"));
    assert_true(grid_contains_text(grid, "Move Earlier"));
    grid_destroy(grid);
    editor.ui_menu_workspace.action_index = UI_MENU_ACTION_RENAME;
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "RENAME ELEMENT"));
    grid_destroy(grid);
    for (i = 0U; i < 5U; i++) {
        zero_input(&input); input.editor_text_backspace_pressed = true;
        update_with(&editor, &camera, &input);
    }
    zero_input(&input);
    memcpy(input.text_input, "heading", sizeof("heading"));
    input.text_input_len = 7U;
    input.editor_place_light_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_string_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, text)->name, "heading");
    assert_int_equal(editor.document.current_state, scene_state);
    assert_int_equal(editor.history.count, scene_history_count);

    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_select_pressed = true;
    update_with(&editor, &camera, &input);
    editor.ui_menu_workspace.action_index = UI_MENU_ACTION_REPARENT;
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_REPARENT);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.document.elements[
        editor.ui_menu_workspace.reparent_index].id, second);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, text)->parent_id, second);
    assert_int_equal(editor.document.current_state, scene_state);
    assert_int_equal(editor.history.count, scene_history_count);
    unified_editor_destroy(&editor);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(menus), 0);
    assert_int_equal(rmdir(root), 0);
}

static void test_r12_i15_menu_visual_properties_route_render_and_isolate(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    UiDocument menu;
    UiElementId button;
    Grid *grid;
    char root[512];
    char menus[512];
    char path[512];
    DocumentStateId scene_state;
    size_t scene_history_count;
    (void)state;
    assert_int_equal(load_editor(&editor, "ui_menu_workspace_i15.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "ui_menu_i15_project");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(snprintf(menus, sizeof(menus), "%s/menus", root) > 0);
    assert_int_equal(test_mkdir(menus), 0);
    assert_true(snprintf(path, sizeof(path), "%s/demo.tui", menus) > 0);
    assert_int_equal(ui_document_create_menu(&menu, "demo"), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_add_element(&menu, UI_DOCUMENT_ELEMENT_BUTTON,
        1U, "play", "PLAY", "play", &button), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_set_layout(&menu, button,
        (UiDocumentLayout){2, 3, 8, 3, UI_DOCUMENT_ANCHOR_START,
                           UI_DOCUMENT_ANCHOR_START, 100}), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_save_as(&menu, path), UI_DOCUMENT_OK);
    assert_true(unified_editor_set_asset_root(&editor, root));
    scene_state = editor.document.current_state;
    scene_history_count = editor.history.count;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);

    zero_input(&input); input.editor_ui_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_next_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.mode, UI_MENU_WORKSPACE_PROPERTIES);
    editor.ui_menu_workspace.property = UI_MENU_PROPERTY_BORDER_ENABLED;
    zero_input(&input); input.editor_increase_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(ui_document_find_element(
        &editor.ui_menu_workspace.document, button)->visual.border_enabled);
    editor.ui_menu_workspace.property = UI_MENU_PROPERTY_ALIGNMENT;
    zero_input(&input); input.editor_increase_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, button)->visual.align,
        UI_DOCUMENT_ALIGN_CENTER);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "H Anchor"));
    assert_true(grid_contains_text(grid, "Alignment"));
    assert_true(grid_contains_text(grid, "Center"));
    assert_true(grid_contains_text(grid, "Border"));
    assert_true(grid_contains_text(grid, "#"));
    grid_destroy(grid);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_select_pressed = true;
    update_with(&editor, &camera, &input);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "Reparent (none)"));
    grid_destroy(grid);
    zero_input(&input); input.editor_undo_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, button)->visual.align,
        UI_DOCUMENT_ALIGN_LEFT);
    zero_input(&input); input.editor_redo_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, button)->visual.align,
        UI_DOCUMENT_ALIGN_CENTER);
    assert_int_equal(editor.document.current_state, scene_state);
    assert_int_equal(editor.history.count, scene_history_count);
    unified_editor_destroy(&editor);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(menus), 0);
    assert_int_equal(rmdir(root), 0);
}

static void test_r12_menu_edit_preview_uses_authored_root_colors(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    UiDocument menu;
    UiDocumentVisual visual;
    Grid *grid;
    Cell preview;
    SDL_Color expected_fg = {11U, 22U, 33U, 44U};
    SDL_Color expected_bg = {55U, 66U, 77U, 88U};
    char root[512];
    char menus[512];
    char path[512];
    (void)state;
    assert_int_equal(load_editor(&editor, "ui_menu_edit_colors.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "ui_menu_edit_colors_project");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(snprintf(menus, sizeof(menus), "%s/menus", root) > 0);
    assert_int_equal(test_mkdir(menus), 0);
    assert_true(snprintf(path, sizeof(path), "%s/demo.tui", menus) > 0);
    assert_int_equal(ui_document_create_menu(&menu, "demo"), UI_DOCUMENT_OK);
    visual = menu.elements[0].visual;
    visual.fill_enabled = true;
    visual.fill_glyph = '.';
    visual.foreground = (UiDocumentColor){11U, 22U, 33U, 44U};
    visual.background = (UiDocumentColor){55U, 66U, 77U, 88U};
    assert_int_equal(ui_document_set_visual(&menu, 1U, visual), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_save_as(&menu, path), UI_DOCUMENT_OK);
    assert_true(unified_editor_set_asset_root(&editor, root));
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_ui_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    {
        int origin_x = 0;
        int origin_y = 0;
        ui_editor_presentation_preview_origin(160, 40, 80, 25, &origin_x, &origin_y);
        assert_true(grid_get(grid, origin_x, origin_y, &preview));
    }
    assert_int_equal(preview.glyph, '.');
    assert_memory_equal(&preview.fg, &expected_fg, sizeof(preview.fg));
    assert_memory_equal(&preview.bg, &expected_bg, sizeof(preview.bg));
    grid_destroy(grid);
    unified_editor_destroy(&editor);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(menus), 0);
    assert_int_equal(rmdir(root), 0);
}

static void test_r12_i16_menu_pointer_move_resize_cancel_and_isolate(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    UiDocument menu;
    UiElementId button;
    Grid *grid;
    Cell handle;
    char root[512];
    char menus[512];
    char path[512];
    DocumentStateId scene_state;
    size_t scene_history_count;
    size_t menu_history_count;
    (void)state;
    assert_int_equal(load_editor(&editor, "ui_menu_workspace_i16.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "ui_menu_i16_project");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(snprintf(menus, sizeof(menus), "%s/menus", root) > 0);
    assert_int_equal(test_mkdir(menus), 0);
    assert_true(snprintf(path, sizeof(path), "%s/demo.tui", menus) > 0);
    assert_int_equal(ui_document_create_menu(&menu, "demo"), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_add_element(&menu, UI_DOCUMENT_ELEMENT_BUTTON,
        1U, "play", "PLAY", "play", &button), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_set_layout(&menu, button,
        (UiDocumentLayout){2, 3, 8, 3, UI_DOCUMENT_ANCHOR_START,
                           UI_DOCUMENT_ANCHOR_START, 100}), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_save_as(&menu, path), UI_DOCUMENT_OK);
    assert_true(unified_editor_set_asset_root(&editor, root));
    scene_state = editor.document.current_state;
    scene_history_count = editor.history.count;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_ui_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);

    menu_history_count = editor.ui_menu_workspace.change_count;
    {
        int origin_x = 0;
        int origin_y = 0;
        ui_editor_presentation_preview_origin(160, 40, 80, 25, &origin_x, &origin_y);
        zero_input(&input);
        input.mouse_grid_valid = true;
        input.mouse_grid_x = origin_x + 3;
        input.mouse_grid_y = origin_y + 4;
        input.mouse_left = true;
        input.mouse_left_pressed = true;
        assert_true(update_with(&editor, &camera, &input).pointer_consumed);
    }
    assert_int_equal(ui_menu_workspace_selected_element(
        &editor.ui_menu_workspace)->id, button);
    assert_int_equal(editor.ui_menu_workspace.pointer_mode, UI_MENU_POINTER_MOVE);
    {
        int origin_x = 0;
        int origin_y = 0;
        ui_editor_presentation_preview_origin(160, 40, 80, 25, &origin_x, &origin_y);
        zero_input(&input);
        input.mouse_grid_valid = true;
        input.mouse_grid_x = origin_x + 6;
        input.mouse_grid_y = origin_y + 6;
        input.mouse_left = true;
        input.mouse_dx = 1.0f;
        update_with(&editor, &camera, &input);
    }
    assert_int_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, button)->layout.x, 5);
    assert_int_equal(editor.ui_menu_workspace.change_count, menu_history_count);
    zero_input(&input);
    input.mouse_grid_valid = true;
    {
        int origin_x = 0;
        int origin_y = 0;
        ui_editor_presentation_preview_origin(160, 40, 80, 25, &origin_x, &origin_y);
        input.mouse_grid_x = origin_x + 6;
        input.mouse_grid_y = origin_y + 6;
    }
    input.mouse_left_released = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.change_count, menu_history_count + 1U);
    assert_null(editor.ui_menu_workspace.pointer_before);

    grid = grid_create(260, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    {
        int origin_x = 0;
        int origin_y = 0;
        ui_editor_presentation_preview_origin(160, 40, 80, 25, &origin_x, &origin_y);
        assert_true(grid_get(grid, origin_x + 12, origin_y + 7, &handle));
    }
    assert_int_equal(handle.glyph, '+');
    grid_destroy(grid);
    zero_input(&input);
    input.mouse_grid_valid = true;
    {
        int origin_x = 0;
        int origin_y = 0;
        ui_editor_presentation_preview_origin(160, 40, 80, 25, &origin_x, &origin_y);
        input.mouse_grid_x = origin_x + 12;
        input.mouse_grid_y = origin_y + 7;
    }
    input.mouse_left = true;
    input.mouse_left_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.pointer_mode, UI_MENU_POINTER_RESIZE);
    zero_input(&input);
    input.mouse_grid_valid = true;
    {
        int origin_x = 0;
        int origin_y = 0;
        ui_editor_presentation_preview_origin(160, 40, 80, 25, &origin_x, &origin_y);
        input.mouse_grid_x = origin_x + 14;
        input.mouse_grid_y = origin_y + 9;
    }
    input.mouse_left = true;
    input.mouse_dx = 1.0f;
    update_with(&editor, &camera, &input);
    assert_int_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, button)->layout.width, 10);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(ui_document_find_element(
        &editor.ui_menu_workspace.document, button)->layout.width, 8);
    assert_int_equal(editor.ui_menu_workspace.change_count, menu_history_count + 1U);
    assert_int_equal(editor.document.current_state, scene_state);
    assert_int_equal(editor.history.count, scene_history_count);
    unified_editor_destroy(&editor);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(menus), 0);
    assert_int_equal(rmdir(root), 0);
}

static void test_r12_i17_menu_preview_test_target_and_stale_reference(void **state) {
    UnifiedEditorState editor;
    Camera camera;
    InputState input;
    UiDocument demo;
    UiDocument other;
    FlowDocument flow;
    FlowDocument flow_after;
    UiElementId button;
    FlowNodeId demo_node;
    FlowNodeId other_node;
    FlowEdgeId edge;
    Grid *grid;
    char root[512];
    char menus[512];
    char demo_path[512];
    char other_path[512];
    char flow_path[512];
    DocumentStateId scene_state;
    size_t scene_history_count;
    size_t menu_history_count;
    (void)state;
    assert_int_equal(load_editor(&editor, "ui_menu_workspace_i17.txt"), 0);
    path_in_tmpdir(root, sizeof(root), "ui_menu_i17_project");
    assert_int_equal(test_mkdir(root), 0);
    assert_true(snprintf(menus, sizeof(menus), "%s/menus", root) > 0);
    assert_int_equal(test_mkdir(menus), 0);
    assert_true(snprintf(demo_path, sizeof(demo_path), "%s/demo.tui", menus) > 0);
    assert_true(snprintf(other_path, sizeof(other_path), "%s/other.tui", menus) > 0);
    assert_true(snprintf(flow_path, sizeof(flow_path), "%s/game.flow", root) > 0);
    assert_int_equal(ui_document_create_menu(&demo, "demo"), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_add_element(&demo, UI_DOCUMENT_ELEMENT_BUTTON,
        1U, "play", "PLAY", "play", &button), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_set_layout(&demo, button,
        (UiDocumentLayout){2, 3, 8, 3, UI_DOCUMENT_ANCHOR_START,
                           UI_DOCUMENT_ANCHOR_START, 100}), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_save_as(&demo, demo_path), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_create_menu(&other, "other"), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_add_element(&other, UI_DOCUMENT_ELEMENT_BUTTON,
        1U, "back", "BACK", "back", &button), UI_DOCUMENT_OK);
    assert_int_equal(ui_document_save_as(&other, other_path), UI_DOCUMENT_OK);
    flow_document_init(&flow);
    assert_int_equal(flow_document_add_node(&flow, FLOW_NODE_MENU, "demo", &demo_node),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_add_node(&flow, FLOW_NODE_MENU, "other", &other_node),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, 1U, "start", demo_node, &edge),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, demo_node, "play", other_node, &edge),
                     FLOW_DOCUMENT_OK);
    assert_int_equal(flow_document_connect(&flow, other_node, "back", demo_node, &edge),
                     FLOW_DOCUMENT_OK);
    assert_flow_save_committed(flow_document_save_as(&flow, flow_path));
    assert_true(unified_editor_set_asset_root(&editor, root));
    scene_state = editor.document.current_state;
    scene_history_count = editor.history.count;
    camera_init(&camera, 2.5, 2.5, 0.0, PI / 2.0);
    zero_input(&input); input.editor_ui_workspace_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    menu_history_count = editor.ui_menu_workspace.change_count;

    zero_input(&input); input.editor_select_pressed = true;
    update_with(&editor, &camera, &input);
    editor.ui_menu_workspace.action_index = UI_MENU_ACTION_PREVIEW_SETTINGS;
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_decrease_pressed = true;
    update_with(&editor, &camera, &input);
    assert_int_equal(editor.ui_menu_workspace.preview_resolution,
                     UI_MENU_PREVIEW_RESOLUTION_60X20);
    assert_int_equal(editor.ui_menu_workspace.change_count, menu_history_count);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);
    zero_input(&input); input.editor_cancel_pressed = true;
    update_with(&editor, &camera, &input);

    zero_input(&input); input.editor_toggle_mode_pressed = true;
    update_with(&editor, &camera, &input);
    assert_true(editor.ui_menu_test_mode);
    assert_int_equal(editor.ui_menu_test_reference_result, FLOW_REFERENCE_OK);
    assert_int_equal(editor.ui_menu_test_runtime.viewport_width, 60);
    assert_int_equal(editor.ui_menu_test_runtime.viewport_height, 20);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "60x20@100% TEST"));
    assert_true(grid_contains_text(grid, "FLOW: OK"));
    assert_true(grid_contains_text(grid, ">LAY"));
    grid_destroy(grid);
    zero_input(&input); input.editor_confirm_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.ui_menu_test_mode);
    assert_true(editor.ui_menu_test_target_valid);
    assert_int_equal(editor.ui_menu_test_target_type, FLOW_NODE_MENU);
    assert_string_equal(editor.ui_menu_test_target_name, "other");
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "TARGET: Menu:other"));
    assert_true(grid_contains_text(grid, "reported only"));
    grid_destroy(grid);

    assert_int_equal(ui_document_set_flow_port(
        &editor.ui_menu_workspace.document, 2U, "renamed"), UI_DOCUMENT_OK);
    zero_input(&input); input.editor_toggle_mode_pressed = true;
    update_with(&editor, &camera, &input);
    assert_false(editor.ui_menu_test_mode);
    assert_int_equal(editor.ui_menu_test_reference_result, FLOW_REFERENCE_MISSING_PORT);
    assert_false(editor.ui_menu_test_target_valid);
    grid = grid_create(160, 40);
    assert_non_null(grid);
    unified_editor_render_text_overlay(&editor, grid, 0.0, false);
    assert_true(grid_contains_text(grid, "FLOW: missing/stale port"));
    grid_destroy(grid);
    assert_int_equal(flow_document_load(&flow_after, flow_path), FLOW_DOCUMENT_OK);
    assert_int_equal(flow_after.edge_count, flow.edge_count);
    assert_string_equal(flow_after.edges[1].source_port, "play");
    assert_int_equal(editor.document.current_state, scene_state);
    assert_int_equal(editor.history.count, scene_history_count);
    assert_int_equal(editor.ui_menu_workspace.change_count, menu_history_count);
    unified_editor_destroy(&editor);
    assert_int_equal(unlink(flow_path), 0);
    assert_int_equal(unlink(other_path), 0);
    assert_int_equal(unlink(demo_path), 0);
    assert_int_equal(rmdir(menus), 0);
    assert_int_equal(rmdir(root), 0);
}

int main(void) {
    const struct CMUnitTest tests[] = {
        /* R0 current-map open/switch workflow */
        cmocka_unit_test(test_scene_browser_panel_is_palette_driven),
        cmocka_unit_test(test_initial_chooser_load_and_escape),
        cmocka_unit_test(test_ctrl_o_and_catalog_failure_preserve_document),
        cmocka_unit_test(test_native_open_and_legacy_import_chooser_switch),
        cmocka_unit_test(test_r2_typed_workflows_transactional),
        cmocka_unit_test(test_pathless_ctrl_s_routes_to_interactive_save_as),
        cmocka_unit_test(test_save_menu_backspace_and_empty_name_feedback),
        cmocka_unit_test(test_dirty_import_save_then_new_continues),
        cmocka_unit_test(test_save_menu_overwrite_and_cancel_are_visible),
        cmocka_unit_test(test_native_ctrl_s_menu_saves_existing_destination),
        cmocka_unit_test(test_light_hover_selection_uses_stable_id),
        cmocka_unit_test(test_light_inspector_edits_through_history_and_runtime),
        cmocka_unit_test(test_light_inspector_numeric_entry_commit_cancel_and_validation),
        cmocka_unit_test(test_light_inspector_held_arrow_repeats_after_delay),
        cmocka_unit_test(test_overlay_includes_new_scene_shortcut),
        cmocka_unit_test(test_light_place_floor_ceiling_centers_and_fresh_selection),
        cmocka_unit_test(test_light_place_wall_adjacent_and_oob_rejection),
        cmocka_unit_test(test_light_place_capacity_and_runtime_failure_are_atomic),
        cmocka_unit_test(test_light_remove_prompt_cancel_confirm_and_undo_redo),
        cmocka_unit_test(test_placed_light_native_save_reopen_round_trip),
        cmocka_unit_test(test_sprite_p_creates_canvas_and_pattern_workflow),
        cmocka_unit_test(test_sprite_animation_painter_focus_frames_save_and_discard),
        cmocka_unit_test(test_object_place_runtime_edit_undo_and_remove),
        cmocka_unit_test(test_text_entry_submenus_block_movement_select_and_letter_actions),
        cmocka_unit_test(test_trigger_place_inspect_runtime_remove_and_round_trip),
        cmocka_unit_test(test_decal_place_each_surface_defaults_and_undo_redo),
        cmocka_unit_test(test_decal_surface_menu_selects_stable_id),
        cmocka_unit_test(test_decal_wall_surface_menu_excludes_opposite_face),
        cmocka_unit_test(test_decal_edit_remove_prompt_and_round_trip),
        cmocka_unit_test(test_decal_create_empty_flow_saves_refreshes_and_places),
        cmocka_unit_test(test_decal_capacity_and_runtime_edit_failure_are_atomic),
        cmocka_unit_test(test_clean_switch_and_failed_load_preserve),
        cmocka_unit_test(test_dirty_switch_cancel_discard_and_failure),
        cmocka_unit_test(test_dirty_save_success_then_switch_and_save_failure),
        /* Phase 8 contract regressions */
        cmocka_unit_test(test_authoritative_map_updates_without_state_reset),
        cmocka_unit_test(test_overlay_marks_unloaded_selected_material_missing),
        /* Phase 4 */
        cmocka_unit_test(test_init_destroy),
        cmocka_unit_test(test_r8_i3_walk_step_block_and_document_reset),
        cmocka_unit_test(test_r8_i4_jump_and_air_control_adapter),
        cmocka_unit_test(test_r8_i5_vertical_authoring_tuning_overlay_and_round_trip),
        cmocka_unit_test(test_init_null_rejects),
        cmocka_unit_test(test_load_success_resets_history_and_selection),
        cmocka_unit_test(test_load_failure_preserves_state),
        cmocka_unit_test(test_tab_toggles_mode_without_moving_camera),
        cmocka_unit_test(test_hover_invalidated_each_frame),
        cmocka_unit_test(test_select_copies_valid_hover),
        cmocka_unit_test(test_invalid_select_preserves_prior),
        cmocka_unit_test(test_input_consumption_blocks_multi_layer),
        cmocka_unit_test(test_escape_hierarchy_inspector_before_exit),
        cmocka_unit_test(test_edit_mode_consumes_pointer),
        /* Phase 5 */
        cmocka_unit_test(test_set_material_requires_selection),
        cmocka_unit_test(test_set_material_rejects_unloaded),
        cmocka_unit_test(test_set_material_applies_and_dirties),
        cmocka_unit_test(test_undo_redo_via_wrappers),
        cmocka_unit_test(test_unsaveable_material_id_status),
        cmocka_unit_test(test_save_success_clears_dirty),
        cmocka_unit_test(test_picker_next_prev_and_confirm),
        cmocka_unit_test(test_material_shortlist_prefix_search),
        cmocka_unit_test(test_material_picker_renders_only_four_rows),
        cmocka_unit_test(test_material_search_empty_creates_saves_and_applies),
        cmocka_unit_test(test_material_collision_load_and_no),
        cmocka_unit_test(test_material_collision_overwrite_requires_confirmation),
        cmocka_unit_test(test_input_undo_redo_save_shortcuts),
        cmocka_unit_test(test_reload_prompt_when_dirty),
        /* Phase 6 */
        cmocka_unit_test(test_exit_resume_default_does_not_discard),
        cmocka_unit_test(test_exit_save_and_exit_persists),
        cmocka_unit_test(test_exit_discard_and_exit_does_not_write),
        cmocka_unit_test(test_exit_save_failure_blocks_exit),
        cmocka_unit_test(test_phase6_vertical_slice_acceptance),
        /* Increment 9 regression guards */
        cmocka_unit_test(test_native_reload_preserves_light_decal_ambient),
        cmocka_unit_test(test_native_reload_clean_preserves_content),
        cmocka_unit_test(test_decal_shortlist_is_scene_scoped_sorted_and_repair_visible),
        cmocka_unit_test(test_editor_documents_never_hold_legacy_save_path),
        cmocka_unit_test(test_r4_increment_b_controller_commands_and_safety),
        cmocka_unit_test(test_r4_increment_c_horizontal_hover_and_selection),
        cmocka_unit_test(test_r4_increment_d_surface_material_and_construction_ui),
        cmocka_unit_test(test_edit_dialogs_share_panel_and_visible_region),
        cmocka_unit_test(test_flow_graph_pointer_selects_the_node_under_it),
        cmocka_unit_test(test_edit_mode_submenu_moves_only_the_cursor),
        cmocka_unit_test(test_r4_increment_d_ambient_step_numeric_undo_redo_and_escape),
        cmocka_unit_test(test_r4_increment_d_empty_missing_and_runtime_failure_atomic),
        cmocka_unit_test(test_r4_increment_f_checked_in_v2_workflow),
        cmocka_unit_test(test_r7_multiselect_batch_material_and_construction),
        cmocka_unit_test(test_r7_multiselect_batch_decals_one_undo_step),
        cmocka_unit_test(test_r7_ctrl_arrow_axis_and_occlusion),
        cmocka_unit_test(test_r9_i6_optical_authoring_undo_save_reopen),
        cmocka_unit_test(test_r9_i6_optical_submenu_input_and_overlay),
        cmocka_unit_test(test_r9_transparency_submenu_master_custom_undo_and_round_trip),
        cmocka_unit_test(test_r12_i10_flow_workspace_entry_rewire_discard_and_overlay),
        cmocka_unit_test(test_r12_i10_g_loads_conventional_flow_transactionally),
        cmocka_unit_test(test_r12_i11_catalog_targets_and_remove_routing),
        cmocka_unit_test(test_r12_i10_flow_inspector_ports_actions_and_add),
        cmocka_unit_test(test_r12_i11_catalog_failure_opens_retained_graph_visibly),
        cmocka_unit_test(test_r12_checked_in_main_menu_test_reports_scene_only),
        cmocka_unit_test(test_r12_i12_visual_menu_workspace_edit_discard_and_create),
        cmocka_unit_test(test_r12_i13_menu_element_actions_text_remove_and_undo),
        cmocka_unit_test(test_r12_i14_menu_hierarchy_actions_route_and_render),
        cmocka_unit_test(test_r12_i15_menu_visual_properties_route_render_and_isolate),
        cmocka_unit_test(test_r12_menu_edit_preview_uses_authored_root_colors),
        cmocka_unit_test(test_r12_i16_menu_pointer_move_resize_cancel_and_isolate),
        cmocka_unit_test(test_r12_i17_menu_preview_test_target_and_stale_reference),
        cmocka_unit_test(test_managed_sprite_directory_is_typed_and_state_preserving),
        cmocka_unit_test(test_sprite_warning_commit_updates_registry_and_editor_status),
        /* Registry-replacement workflow runs last to avoid cross-test fixture coupling. */
        cmocka_unit_test(test_new_generated_scene_installs_generated_map),
        cmocka_unit_test(test_new_generated_scene_refuses_bad_requests),
        cmocka_unit_test(test_request_new_generated_captures_parameters),
        cmocka_unit_test(test_object_sprite_picker_assignment_and_undo),
    };
    return cmocka_run_group_tests(tests, group_setup, group_teardown);
}

