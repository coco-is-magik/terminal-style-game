/**
 * test_editor_highlight.c — Editor world-outline and crosshair regressions
 */

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdint.h>
#include <cmocka.h>

#include <math.h>
#include <stdio.h>

#include "../src/config.h"
#include "../src/editor_highlight.h"
#include "../src/math.h"
#include "../src/raycast.h"
#include "../src/world.h"

static int group_setup(void **state) {
    (void)state;
    config_init_defaults();
    return 0;
}

static SelectionTarget wall_target(int x, int y, WallFace face) {
    SelectionTarget target = {0};
    target.type = SELECTION_WALL_FACE;
    target.value.wall_face.map_x = x;
    target.value.wall_face.map_y = y;
    target.value.wall_face.face = face;
    return target;
}

static SelectionTarget light_target(SceneInstanceId id) {
    SelectionTarget target = {0};
    target.type = SELECTION_LIGHT;
    target.value.light.id = id;
    return target;
}

static SelectionTarget horizontal_target(SelectionType type, int x, int y) {
    SelectionTarget target = {0};
    target.type = type;
    target.value.horizontal = (HorizontalSurfaceRef){x, y};
    return target;
}

static EditorHit hover_hit(SelectionTarget target) {
    EditorHit hit = {0};
    hit.target = target;
    hit.distance = 1.5;
    hit.valid = true;
    return hit;
}

static void fill_grid(Grid *grid, uint8_t glyph, SDL_Color fg, SDL_Color bg) {
    int x;
    int y;

    for (y = 0; y < grid->height; y++) {
        for (x = 0; x < grid->width; x++) {
            assert_true(grid_set(grid, x, y, glyph, fg, bg));
        }
    }
}

/* True for a cell foreground that is one of the identity's three additive primaries: the
   shared chromatic chase, and the only colour an editor outline carries that is neither
   white nor black. */
static bool is_primary_colour(SDL_Color colour) {
    const uint8_t high = 0x60U;
    if (colour.r >= high && colour.g <= high && colour.b <= high) return true;
    if (colour.g >= high && colour.r <= high && colour.b <= high) return true;
    if (colour.b >= high && colour.r <= high && colour.g <= high) return true;
    return false;
}

static int count_primary_cells(const Grid *grid) {
    int count = 0;
    int i;
    for (i = 0; i < grid->width * grid->height; i++) {
        const Cell *cell = &grid->cells[i];
        if (cell->glyph == 0U) continue;
        if (is_primary_colour(cell->fg)) count++;
    }
    return count;
}

/* Cells that are neither the world fill this test paints nor empty: the outline, whatever
   characters it is shifting through. */
static int count_outline_cells(const Grid *grid) {
    int count = 0;
    int i;
    for (i = 0; i < grid->width * grid->height; i++) {
        const uint8_t glyph = grid->cells[i].glyph;
        if (glyph == 0U || glyph == ' ' || glyph == 'w') continue;
        count++;
    }
    return count;
}

static int count_glyph(const Grid *grid, uint8_t glyph) {
    int count = 0;
    int x;
    int y;

    for (y = 0; y < grid->height; y++) {
        for (x = 0; x < grid->width; x++) {
            const Cell *cell = &grid->cells[y * grid->width + x];
            if (cell->glyph == glyph) {
                count++;
            }
        }
    }
    return count;
}

static Cell first_glyph(const Grid *grid, uint8_t glyph) {
    int x;
    int y;

    for (y = 0; y < grid->height; y++) {
        for (x = 0; x < grid->width; x++) {
            Cell cell = grid->cells[y * grid->width + x];
            if (cell.glyph == glyph) {
                return cell;
            }
        }
    }
    fail_msg("%s", "expected glyph was not rendered");
    return (Cell){0};
}

static void render_cardinal_case(double camera_x, double camera_y,
                                 double angle, int wall_x, int wall_y,
                                 WallFace face) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget selection = wall_target(wall_x, wall_y, face);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};

    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, wall_x, wall_y, 1);
    camera_init(&camera, camera_x, camera_y, angle, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);

    editor_highlight_render(grid, map, &camera, NULL, 0U, selection, hover, 0.0, false);
    assert_true(count_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH) > 0);
    assert_true(count_glyph(grid, 'w') > 0);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_selected_outline_all_cardinal_faces(void **state) {
    (void)state;
    render_cardinal_case(2.5, 3.5, 0.0, 5, 3, WALL_FACE_WEST);
    render_cardinal_case(4.5, 3.5, PI, 1, 3, WALL_FACE_EAST);
    render_cardinal_case(3.5, 2.5, PI / 2.0, 3, 5, WALL_FACE_NORTH);
    render_cardinal_case(3.5, 4.5, -PI / 2.0, 3, 1, WALL_FACE_SOUTH);
}

static void test_hover_is_dashed_and_selection_wins_same_target(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget target = wall_target(5, 3, WALL_FACE_WEST);
    SelectionTarget none = {0};
    EditorHit hover = hover_hit(target);
    SDL_Color dark = {0, 0, 0, 255};

    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 5, 3, 1);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);

    editor_highlight_render(grid, map, &camera, NULL, 0U, none, hover, 0.0, false);
    assert_true(count_glyph(grid, EDITOR_HIGHLIGHT_HOVER_GLYPH) > 0);
    assert_int_equal(count_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH), 0);

    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, target, hover, 0.0, false);
    assert_true(count_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH) > 0);
    assert_int_equal(count_glyph(grid, EDITOR_HIGHLIGHT_HOVER_GLYPH), 0);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_selection_set_marks_members_and_primary_distinctly(void **state) {
    Grid *grid = grid_create(61, 25);
    Map *map = map_create(8, 8);
    Camera camera;
    SelectionTarget targets[2] = {
        wall_target(5, 3, WALL_FACE_WEST),
        wall_target(5, 4, WALL_FACE_WEST)
    };
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 5, 3, 1);
    map_set(map, 5, 4, 1);
    camera_init(&camera, 2.5, 3.8, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render_set(
        grid, map, &camera, NULL, 0U, targets, 2U, 1U, hover, 0.0, false);
    assert_true(count_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH) > 0);
    assert_true(count_glyph(grid, EDITOR_HIGHLIGHT_HOVER_GLYPH) > 0);
    map_destroy(map);
    grid_destroy(grid);
}

static void test_nearer_wall_occludes_target(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget target = wall_target(5, 3, WALL_FACE_WEST);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};

    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 4, 3, 1);
    map_set(map, 5, 3, 1);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);

    editor_highlight_render(grid, map, &camera, NULL, 0U, target, hover, 0.0, false);
    assert_int_equal(count_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH), 0);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_wrong_face_and_invalid_target_draw_nothing(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget wrong_face = wall_target(5, 3, WALL_FACE_EAST);
    SelectionTarget empty = wall_target(4, 3, WALL_FACE_WEST);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};

    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 5, 3, 1);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);

    editor_highlight_render(grid, map, &camera, NULL, 0U, wrong_face, hover, 0.0, false);
    editor_highlight_render(grid, map, &camera, NULL, 0U, empty, hover, 0.0, false);
    assert_int_equal(count_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH), 0);

    map_destroy(map);
    grid_destroy(grid);
}

/* A selected surface's frame is chromatic *throughout* and its characters shift along the
   outline with explicit time: every frame cell carries one of the identity's three additive
   primaries, one tick advances the characters, and Reduced Motion draws the frame still in
   the plain contrast colours. Owner direction, 2026-10-13: "The surface selection rotator
   isnt quite working. its stuttering kinda and its too thin to discern the color
   effectively. Instad of rotating lets try making the whole frame just shift characters
   constantly instead". */
static void test_selected_outline_shifts_its_characters(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget wall = wall_target(5, 3, WALL_FACE_WEST);
    SelectionTarget floor = horizontal_target(SELECTION_FLOOR, 3, 3);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    Cell cell;
    int first_x = 0;
    int first_y = 0;
    int first_glyph = 0;
    int i;
    bool found = false;

    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 5, 3, 1);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);

    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, wall, hover, 0.0, false);
    /* The frame is chromatic throughout: every cell of the outline that is not the world
       carries a primary, so there is no thin band to read. */
    assert_int_equal(count_primary_cells(grid), count_outline_cells(grid));
    assert_true(count_primary_cells(grid) > 0);
    for (i = 0; i < grid->width * grid->height && !found; i++) {
        if (grid->cells[i].glyph == 'w' || grid->cells[i].glyph == 0U ||
            grid->cells[i].glyph == ' ')
            continue;
        found = true;
        first_x = i % grid->width;
        first_y = i / grid->width;
        first_glyph = (int)grid->cells[i].glyph;
    }
    assert_true(found);

    /* Explicit time, not a frame counter: the whole frame advances one character a tick,
       so the very same cell carries the next character. */
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, wall, hover,
                            EDITOR_HIGHLIGHT_SHIFT_MS, false);
    assert_true(grid_get(grid, first_x, first_y, &cell));
    assert_true((int)cell.glyph != first_glyph);

    /* A horizontal surface shifts the same way. */
    camera.pitch = -5.0;
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, floor, hover, 0.0, false);
    assert_int_equal(count_primary_cells(grid), count_outline_cells(grid));
    assert_true(count_outline_cells(grid) > 0);

    /* Reduced Motion: the frame is still drawn, in the plain contrast colours. */
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, wall, hover, 200.0, true);
    assert_true(count_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH) > 0);
    assert_int_equal(count_primary_cells(grid), 0);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_contrast_adapts_to_dark_and_bright_cells(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget target = wall_target(5, 3, WALL_FACE_WEST);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    SDL_Color bright = {255, 255, 255, 255};
    Cell cell;

    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 5, 3, 1);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);

    /* Reduced Motion: this test is about the contrasting outline itself, and the
       chromatic chase deliberately colours one cell of a *selected* outline. */
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, target, hover, 0.0, true);
    cell = first_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH);
    assert_int_equal(cell.fg.r, 255);
    assert_int_equal(cell.bg.r, 0);

    fill_grid(grid, 'w', bright, bright);
    editor_highlight_render(grid, map, &camera, NULL, 0U, target, hover, 0.0, true);
    cell = first_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH);
    assert_int_equal(cell.fg.r, 0);
    assert_int_equal(cell.bg.r, 255);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_render_does_not_mutate_map_or_interior(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget target = wall_target(5, 3, WALL_FACE_WEST);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    Cell center_before;
    Cell center_after;

    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 5, 3, 7);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);
    assert_true(grid_get(grid, grid->width / 2, grid->height / 2,
                         &center_before));

    editor_highlight_render(grid, map, &camera, NULL, 0U, target, hover, 0.0, false);

    assert_int_equal(map_get(map, 5, 3)->material_id, 7);
    assert_true(grid_get(grid, grid->width / 2, grid->height / 2,
                         &center_after));
    assert_int_equal(center_after.glyph, center_before.glyph);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_crosshair_is_centered_and_adaptive(void **state) {
    Grid *grid = grid_create(40, 24);
    SDL_Color dark = {0, 0, 0, 255};
    Cell center;

    (void)state;
    assert_non_null(grid);
    fill_grid(grid, 'w', dark, dark);
    editor_crosshair_render(grid);
    assert_true(grid_get(grid, 20, 12, &center));
    assert_int_equal(center.glyph, EDITOR_CROSSHAIR_GLYPH);
    assert_int_equal(center.fg.r, 255);
    assert_int_equal(count_glyph(grid, EDITOR_CROSSHAIR_GLYPH), 1);
    grid_destroy(grid);
}

static void test_wide_grid_has_no_fixed_width_cutoff(void **state) {
    Grid *grid = grid_create(1100, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget target = wall_target(5, 3, WALL_FACE_WEST);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    int right_half_marks = 0;
    int x;
    int y;

    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 5, 3, 1);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);

    editor_highlight_render(grid, map, &camera, NULL, 0U, target, hover, 0.0, false);
    for (y = 0; y < grid->height; y++) {
        for (x = grid->width / 2; x < grid->width; x++) {
            if (grid->cells[y * grid->width + x].glyph ==
                EDITOR_HIGHLIGHT_SELECTED_GLYPH) {
                right_half_marks++;
            }
        }
    }
    assert_true(right_half_marks > 0);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_extreme_horizon_offsets_clip_safely(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SelectionTarget target = wall_target(5, 3, WALL_FACE_WEST);
    EditorHit hover = hover_hit(target);
    SDL_Color dark = {0, 0, 0, 255};
    (void)state;

    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 5, 3, 1);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);

    fill_grid(grid, 'w', dark, dark);
    camera.pitch = (double)grid->height;
    editor_highlight_render(grid, map, &camera, NULL, 0U, target, hover, 0.0, false);

    fill_grid(grid, 'w', dark, dark);
    camera.pitch = -(double)grid->height;
    editor_highlight_render(grid, map, &camera, NULL, 0U, target, hover, 0.0, false);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_light_marker_resolves_stable_id_and_projects(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SceneLight lights[2] = {
        {.id = 90U, .x = 4.5, .y = 4.5, .radius = 1.0},
        {.id = 11U, .x = 4.5, .y = 3.5, .red = 30U, .green = 80U,
         .blue = 160U, .radius = 1.0}
    };
    SceneLight before[2];
    SelectionTarget selection = light_target(11U);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    Cell marker;
    (void)state;

    assert_non_null(grid);
    assert_non_null(map);
    memcpy(before, lights, sizeof(lights));
    camera_init(&camera, 1.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, lights, 2U,
                            selection, hover, 0.0, false);
    assert_int_equal(count_glyph(
        grid, EDITOR_LIGHT_HIGHLIGHT_SELECTED_GLYPH), 3);
    assert_true(grid_get(grid, grid->width / 2, grid->height / 2, &marker));
    assert_int_equal(marker.glyph, EDITOR_LIGHT_HIGHLIGHT_SELECTED_GLYPH);
    assert_int_equal(marker.fg.r, 30U);
    assert_int_equal(marker.fg.g, 80U);
    assert_int_equal(marker.fg.b, 160U);
    assert_memory_equal(lights, before, sizeof(lights));

    map_destroy(map);
    grid_destroy(grid);
}

static void test_light_hover_and_selection_precedence(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SceneLight light = {.id = 11U, .x = 4.5, .y = 3.5, .radius = 1.0};
    SelectionTarget none = {0};
    SelectionTarget target = light_target(11U);
    EditorHit hover = hover_hit(target);
    SDL_Color dark = {0, 0, 0, 255};
    (void)state;

    assert_non_null(grid);
    assert_non_null(map);
    camera_init(&camera, 1.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, &light, 1U, none, hover, 0.0, false);
    assert_int_equal(count_glyph(grid, EDITOR_LIGHT_HIGHLIGHT_HOVER_GLYPH), 3);

    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, &light, 1U, target, hover, 0.0, false);
    assert_int_equal(count_glyph(
        grid, EDITOR_LIGHT_HIGHLIGHT_SELECTED_GLYPH), 3);
    assert_int_equal(count_glyph(grid, EDITOR_LIGHT_HIGHLIGHT_HOVER_GLYPH), 0);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_light_marker_obeys_wall_occlusion(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SceneLight light = {.id = 11U, .x = 4.5, .y = 3.5, .radius = 1.0};
    SelectionTarget target = light_target(11U);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    (void)state;

    assert_non_null(grid);
    assert_non_null(map);
    map_set(map, 3, 3, 1);
    camera_init(&camera, 1.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, &light, 1U, target, hover, 0.0, false);
    assert_int_equal(count_glyph(
        grid, EDITOR_LIGHT_HIGHLIGHT_SELECTED_GLYPH), 0);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_light_marker_rejects_invalid_or_invisible_targets(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(7, 7);
    Camera camera;
    SceneLight lights[2] = {
        {.id = 11U, .x = 0.5, .y = 3.5, .radius = 1.0},
        {.id = 12U, .x = NAN, .y = 3.5, .radius = 1.0}
    };
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    (void)state;

    assert_non_null(grid);
    assert_non_null(map);
    camera_init(&camera, 1.5, 3.5, 0.0, PI / 2.0);
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, lights, 2U,
                            light_target(99U), hover, 0.0, false);
    editor_highlight_render(grid, map, &camera, lights, 2U,
                            light_target(11U), hover, 0.0, false);
    editor_highlight_render(grid, map, &camera, lights, 2U,
                            light_target(12U), hover, 0.0, false);
    assert_int_equal(count_glyph(
        grid, EDITOR_LIGHT_HIGHLIGHT_SELECTED_GLYPH), 0);

    camera.pitch = (double)grid->height;
    lights[0].x = 4.5;
    editor_highlight_render(grid, map, &camera, lights, 2U,
                            light_target(11U), hover, 0.0, false);
    assert_int_equal(count_glyph(
        grid, EDITOR_LIGHT_HIGHLIGHT_SELECTED_GLYPH), 0);

    map_destroy(map);
    grid_destroy(grid);
}

static void test_horizontal_selected_and_hover_are_distinct(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(9, 9);
    Camera camera;
    SelectionTarget floor = horizontal_target(SELECTION_FLOOR, 4, 3);
    SelectionTarget ceiling = horizontal_target(SELECTION_CEILING, 4, 3);
    EditorHit hover = hover_hit(floor);
    SDL_Color dark = {0, 0, 0, 255};
    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);
    camera.pitch = -5.0;
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(
        grid, map, &camera, NULL, 0U, (SelectionTarget){0}, hover, 0.0, false);
    assert_true(count_glyph(grid, EDITOR_FLOOR_HIGHLIGHT_HOVER_GLYPH) > 0);
    assert_int_equal(count_glyph(grid, EDITOR_FLOOR_HIGHLIGHT_SELECTED_GLYPH), 0);

    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, floor, hover, 0.0, false);
    assert_true(count_glyph(grid, EDITOR_FLOOR_HIGHLIGHT_SELECTED_GLYPH) > 0);
    assert_int_equal(count_glyph(grid, EDITOR_FLOOR_HIGHLIGHT_HOVER_GLYPH), 0);

    camera.pitch = 5.0;
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, ceiling, (EditorHit){0}, 0.0,
                            false);
    assert_true(count_glyph(grid, EDITOR_CEILING_HIGHLIGHT_SELECTED_GLYPH) > 0);
    assert_int_equal(count_glyph(grid, EDITOR_HIGHLIGHT_HOVER_GLYPH), 0);
    map_destroy(map);
    grid_destroy(grid);
}

static void test_horizontal_highlight_occlusion_invalid_and_borrowed_inputs(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(9, 9);
    Camera camera;
    Camera before_camera;
    SelectionTarget floor = horizontal_target(SELECTION_FLOOR, 5, 3);
    EditorHit hover = {0};
    SDL_Color dark = {0, 0, 0, 255};
    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    camera_init(&camera, 1.5, 3.5, 0.0, PI / 2.0);
    camera.pitch = -5.0;
    before_camera = camera;
    map_set(map, 3, 3, 1);
    fill_grid(grid, 'w', dark, dark);
    editor_highlight_render(grid, map, &camera, NULL, 0U, floor, hover, 0.0, false);
    assert_int_equal(count_glyph(grid, EDITOR_FLOOR_HIGHLIGHT_SELECTED_GLYPH), 0);
    assert_memory_equal(&camera, &before_camera, sizeof(camera));
    assert_int_equal(map_get(map, 3, 3)->material_id, 1);

    floor.value.horizontal.map_x = 99;
    editor_highlight_render(grid, map, &camera, NULL, 0U, floor, hover, 0.0, false);
    assert_int_equal(count_glyph(grid, EDITOR_FLOOR_HIGHLIGHT_SELECTED_GLYPH), 0);
    map_destroy(map);
    grid_destroy(grid);
}

static void test_horizontal_highlight_composes_over_authored_material(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(9, 9);
    Camera camera;
    Camera before_camera;
    AssetRegistry assets;
    WorldState world;
    SceneAuthoredCell cells[81] = {0};
    SceneAuthoredCell before_cells[81];
    SceneSurfaceView surfaces = {cells, 81U, 9, 9};
    SelectionTarget floor = horizontal_target(SELECTION_FLOOR, 4, 3);
    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    camera_init(&camera, 2.5, 3.5, 0.0, PI / 2.0);
    camera.pitch = -5.0;
    before_camera = camera;
    assert_true(asset_registry_init(&assets));
    asset_registry_set_palette(
        &assets, 1, (SDL_Color){120, 80, 40, 255},
        (SDL_Color){100, 60, 30, 255}, (SDL_Color){80, 40, 20, 255});
    asset_registry_set_material_ascii(&assets, 1, 1, "ffff");
    assert_true(snprintf(assets.material_names[1],
                         sizeof(assets.material_names[1]), "1") > 0);
    for (size_t i = 0U; i < 81U; i++) {
        cells[i].floor_material = 1U;
        map->light_map[i] = (LightLevel){1.0, 1.0, 1.0};
    }
    memcpy(before_cells, cells, sizeof(cells));
    world_init(&world);

    raycast_render(grid, map, &camera, &assets, &world, &surfaces);
    assert_true(count_glyph(grid, 'f') > 0);
    editor_highlight_render(
        grid, map, &camera, NULL, 0U, floor, (EditorHit){0}, 0.0, false);
    assert_true(count_glyph(grid, EDITOR_FLOOR_HIGHLIGHT_SELECTED_GLYPH) > 0);
    assert_true(count_glyph(grid, 'f') > 0);
    assert_memory_equal(&camera, &before_camera, sizeof(camera));
    assert_memory_equal(cells, before_cells, sizeof(cells));

    world_clear(&world);
    asset_registry_clear(&assets);
    map_destroy(map);
    grid_destroy(grid);
}

static void test_height_aware_wall_outline_matches_raised_span(void **state) {
    Grid *legacy = grid_create(41, 25);
    Grid *raised = grid_create(41, 25);
    Map *map = map_create(9, 9);
    SceneAuthoredCell cells[81] = {0};
    SceneHeightView heights = {
        cells, 81U, 9, 9,
        {9.8, SCENE_GRAVITY_DOWN, 0.25, 3.0, 1.0, 0.5, 0.75}
    };
    Camera camera;
    SelectionTarget wall = wall_target(7, 4, WALL_FACE_WEST);
    SDL_Color dark = {0, 0, 0, 255};
    int legacy_count;
    int raised_count;
    (void)state;
    assert_non_null(legacy);
    assert_non_null(raised);
    assert_non_null(map);
    camera_init(&camera, 4.5, 4.5, 0.0, PI / 2.0);
    map_set(map, 7, 4, 1);
    for (size_t i = 0U; i < 81U; i++) {
        cells[i].floor_height_step = SCENE_DEFAULT_FLOOR_HEIGHT_STEP;
        cells[i].ceiling_height_step = SCENE_DEFAULT_CEILING_HEIGHT_STEP;
        cells[i].floor_present = true;
        cells[i].ceiling_present = true;
    }
    fill_grid(legacy, ' ', dark, dark);
    fill_grid(raised, ' ', dark, dark);
    editor_highlight_render(legacy, map, &camera, NULL, 0U, wall, (EditorHit){0}, 0.0,
                            false);
    legacy_count = count_glyph(legacy, EDITOR_HIGHLIGHT_SELECTED_GLYPH);
    cells[4U * 9U + 7U].floor_height_step = UINT16_C(0x0080);
    cells[4U * 9U + 7U].ceiling_height_step = UINT16_C(0x0180);
    editor_highlight_render_height(
        raised, map, &camera, NULL, 0U, wall, (EditorHit){0}, &heights, 0.0, false);
    raised_count = count_glyph(raised, EDITOR_HIGHLIGHT_SELECTED_GLYPH);
    assert_true(legacy_count > 0);
    assert_true(raised_count > 0);
    assert_int_equal(raised_count, legacy_count);
    assert_memory_not_equal(
        raised->cells, legacy->cells,
        (size_t)raised->width * (size_t)raised->height * sizeof(*raised->cells));
    map_destroy(map);
    grid_destroy(raised);
    grid_destroy(legacy);
}

static void test_null_inputs_are_safe(void **state) {
    SelectionTarget none = {0};
    EditorHit hover = {0};

    (void)state;
    editor_highlight_render(NULL, NULL, NULL, NULL, 0U, none, hover, 0.0, false);
    editor_crosshair_render(NULL);
}

static void test_trigger_region_highlight_is_visible_and_borrowed(void **state) {
    Grid *grid = grid_create(41, 25);
    Map *map = map_create(9, 9);
    Camera camera;
    SceneTrigger trigger = {.id = 7U, .min_x = 5.0, .min_y = 4.0,
        .max_x = 6.0, .max_y = 5.0};
    SceneTrigger before = trigger;
    SelectionTarget selection = {0};
    SDL_Color dark = {0, 0, 0, 255};
    (void)state;
    assert_non_null(grid);
    assert_non_null(map);
    camera_init(&camera, 3.5, 4.5, 0.0, PI / 2.0);
    fill_grid(grid, ' ', dark, dark);
    selection.type = SELECTION_TRIGGER;
    selection.value.trigger.id = 7U;
    editor_highlight_render_trigger_regions(
        grid, map, &camera, &trigger, 1U, selection, (EditorHit){0}, NULL, 0.0,
        false);
    assert_true(count_glyph(grid, EDITOR_HIGHLIGHT_SELECTED_GLYPH) > 0);
    assert_memory_equal(&trigger, &before, sizeof(trigger));
    map_destroy(map);
    grid_destroy(grid);
}

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_selected_outline_all_cardinal_faces),
        cmocka_unit_test(test_hover_is_dashed_and_selection_wins_same_target),
        cmocka_unit_test(test_selection_set_marks_members_and_primary_distinctly),
        cmocka_unit_test(test_nearer_wall_occludes_target),
        cmocka_unit_test(test_wrong_face_and_invalid_target_draw_nothing),
        cmocka_unit_test(test_selected_outline_shifts_its_characters),
        cmocka_unit_test(test_contrast_adapts_to_dark_and_bright_cells),
        cmocka_unit_test(test_render_does_not_mutate_map_or_interior),
        cmocka_unit_test(test_crosshair_is_centered_and_adaptive),
        cmocka_unit_test(test_wide_grid_has_no_fixed_width_cutoff),
        cmocka_unit_test(test_extreme_horizon_offsets_clip_safely),
        cmocka_unit_test(test_light_marker_resolves_stable_id_and_projects),
        cmocka_unit_test(test_light_hover_and_selection_precedence),
        cmocka_unit_test(test_light_marker_obeys_wall_occlusion),
        cmocka_unit_test(test_light_marker_rejects_invalid_or_invisible_targets),
        cmocka_unit_test(test_horizontal_selected_and_hover_are_distinct),
        cmocka_unit_test(test_horizontal_highlight_occlusion_invalid_and_borrowed_inputs),
        cmocka_unit_test(test_horizontal_highlight_composes_over_authored_material),
        cmocka_unit_test(test_height_aware_wall_outline_matches_raised_span),
        cmocka_unit_test(test_null_inputs_are_safe),
        cmocka_unit_test(test_trigger_region_highlight_is_visible_and_borrowed),
    };

    return cmocka_run_group_tests(tests, group_setup, NULL);
}
