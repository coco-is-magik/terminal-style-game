/**
 * unified_editor.c — Unified in-world editor controller
 *
 * Owns SceneDocument + CommandHistory. Material apply/undo/redo/save
 * route exclusively through command_history_* / scene_document_save.
 */

#include "unified_editor.h"
#include "unified_editor_internal.h"
#include "unified_editor_test.h"
#include "ui_nested_inspector.h"
#include "ui_editor_action.h"
#include "platform_clipboard.h"
#include "ui_editor_host.h"
#include "ui_editor_presentation.h"
#include "ui_app_theme_adapter.h"
#include "ui_editor_panel.h"
#include "flow_graph.h"
#include "ui_ele.h"
#include "asset_refresh.h"
#include "editor_domain.h"
#include "editor_highlight.h"
#include "sprite_animation_player.h"

#include "camera.h"
#include "config.h"
#include "raycast.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define EDITOR_PICKER_VISIBLE 4
#define EDITOR_LIGHT_PICK_RADIUS 0.50
#define EDITOR_SPRITE_PICK_RADIUS 0.5
#define EDITOR_LIGHT_REPEAT_DELAY_SECONDS 0.35
#define EDITOR_LIGHT_REPEAT_INTERVAL_SECONDS 0.08
#define EDITOR_LIGHT_REPEAT_MAX_STEPS_PER_FRAME 8

static bool g_fail_runtime_build_for_test = false;

#define EDITOR_UI_PREVIEW_MAX_WIDTH 80
#define EDITOR_UI_PREVIEW_MAX_HEIGHT 25

static UiRenderTheme editor_ui_preview_theme_for(const UiAppWorkbenchPalette *palette) {
    UiRenderTheme theme;
    if (!palette) {
        theme = (UiRenderTheme){{242, 247, 248, 255}, {5, 8, 10, 255},
                                {5, 8, 10, 255}, {242, 247, 248, 255},
                                {110, 120, 124, 255}, {5, 8, 10, 255}};
        return theme;
    }
    theme.focused_foreground = (UiDocumentColor){palette->primary_text.r,
        palette->primary_text.g, palette->primary_text.b, palette->primary_text.a};
    theme.focused_background = (UiDocumentColor){palette->canvas.r,
        palette->canvas.g, palette->canvas.b, palette->canvas.a};
    theme.pressed_foreground = (UiDocumentColor){palette->canvas.r,
        palette->canvas.g, palette->canvas.b, palette->canvas.a};
    theme.pressed_background = (UiDocumentColor){palette->primary_text.r,
        palette->primary_text.g, palette->primary_text.b, palette->primary_text.a};
    theme.disabled_foreground = (UiDocumentColor){palette->disabled_text.r,
        palette->disabled_text.g, palette->disabled_text.b, palette->disabled_text.a};
    theme.disabled_background = (UiDocumentColor){palette->canvas.r,
        palette->canvas.g, palette->canvas.b, palette->canvas.a};
    return theme;
}

void unified_editor_set_runtime_build_failure_for_test(bool fail) {
    g_fail_runtime_build_for_test = fail;
}

static void editor_cancel_light_value_edit(UnifiedEditorState *editor);
static bool editor_rebuild_material_shortlist(UnifiedEditorState *editor);
static bool editor_rebuild_decal_shortlist(UnifiedEditorState *editor);
static void editor_rebuild_sprite_shortlist(UnifiedEditorState *editor);

static void editor_close_sprite_menu(UnifiedEditorState *editor) {
    if (!editor) return;
    editor->sprite_menu_open = false;
    editor->sprite_menu_stage = EDITOR_SPRITE_MENU_ACTIONS;
    editor->sprite_menu_index = 0U;
    sprite_document_destroy(&editor->sprite_document);
}

static void editor_clear_selection(UnifiedEditorState *editor) {
    editor->selection.type = SELECTION_NONE;
    memset(&editor->selection.value, 0, sizeof(editor->selection.value));
    editor->hover.valid = false;
    editor->hover.distance = 0.0;
    editor->hover.target.type = SELECTION_NONE;
    memset(&editor->hover.target.value, 0, sizeof(editor->hover.target.value));
    editor_selection_set_clear(&editor->selection_set);
}

static void editor_reset_selection_set(UnifiedEditorState *editor) {
    if (!editor) return;
    if (editor->selection.type == SELECTION_WALL_FACE ||
        editor->selection.type == SELECTION_FLOOR ||
        editor->selection.type == SELECTION_CEILING)
        (void)editor_selection_set_reset(&editor->selection_set, editor->selection);
    else editor_selection_set_clear(&editor->selection_set);
}

static void editor_reset_session_ui(UnifiedEditorState *editor) {
    editor->mode = EDITOR_MODE_WALK;
    editor->modal = EDITOR_MODAL_NONE;
    editor->status = EDITOR_STATUS_NONE;
    editor->inspector_open = false;
    editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    editor->material_picker_index = 0;
    editor->highlighted_material = 0;
    editor->surface_field = EDITOR_SURFACE_FIELD_MATERIAL;
    editor->material_picker_open = false;
    editor->object_picker_open = false;
    editor->object_picker_index = 0U;
    editor->object_search_result_count = 0U;
    editor->object_search_text[0] = '\0';
    editor->object_search_text_length = 0U;
    editor->decal_menu_open = false;
    editor->decal_menu_open = false;
    editor->movement_menu_open = false;
    editor->movement_field = EDITOR_MOVEMENT_FIELD_GRAVITY_MAGNITUDE;
    editor->optical_menu_open = false;
    editor->transparency_menu_open = false;
    editor->optical_scope = EDITOR_OPTICAL_SCOPE_CELL;
    editor->optical_field = EDITOR_OPTICAL_FIELD_PLAYER_BLOCKS;
    editor->optical_menu_index = 0U;
    editor->transparency_field = EDITOR_TRANSPARENCY_FIELD_MASTER;
    editor->decal_menu_stage = EDITOR_DECAL_MENU_LIST;
    editor->decal_menu_index = 0U;
    editor->decal_pattern_index = 0U;
    editor->decal_create_cols = 1U;
    editor->decal_create_rows = 1U;
    editor->decal_create_edit_rows = false;
    editor->material_search_text[0] = '\0';
    editor->material_search_text_length = 0U;
    editor->material_collision_id = 0U;
    editor->light_field = EDITOR_LIGHT_FIELD_X;
    editor->decal_field = EDITOR_DECAL_FIELD_POSITION_U;
    editor->sprite_field = EDITOR_SPRITE_FIELD_X;
    editor->trigger_field = EDITOR_TRIGGER_FIELD_MIN_X;
    entity_trigger_session_reset(&editor->trigger_session);
    editor->last_flow_result = FLOW_WORKSPACE_OK;
    editor->flow_hover_valid = false;
    editor->flow_hover_index = 0U;
    editor->flow_pan_grabbed = false;
    editor->flow_pan_x = 0;
    editor->flow_pan_y = 0;
    editor->flow_pan_start_x = 0;
    editor->flow_pan_start_y = 0;
    editor->ui_menu_hover_valid = false;
    editor->ui_menu_hover_element_id = 0U;
    editor->last_ui_menu_result = UI_MENU_WORKSPACE_OK;
    ui_menu_runtime_init(&editor->ui_menu_test_runtime);
    flow_document_init(&editor->ui_menu_test_flow);
    flow_project_catalog_init(&editor->ui_menu_test_catalog);
    editor->ui_menu_test_session.current_node_id = 0U;
    editor->ui_menu_test_reference_result = FLOW_REFERENCE_INVALID_ARGUMENT;
    editor->last_ui_menu_test_result = UI_MENU_RUNTIME_INACTIVE;
    editor->ui_menu_test_target_id = 0U;
    editor->ui_menu_test_target_type = FLOW_NODE_START;
    editor->ui_menu_test_target_name[0] = '\0';
    editor->ui_menu_test_mode = false;
    editor->ui_menu_test_target_valid = false;
    editor->trigger_field = EDITOR_TRIGGER_FIELD_MIN_X;
    editor->sprite_menu_open = false;
    editor->sprite_menu_stage = EDITOR_SPRITE_MENU_ACTIONS;
    editor->sprite_menu_index = 0U;
    editor->sprite_shortlist_count = 0U;
    editor->sprite_paint_x = 0U;
    editor->sprite_paint_y = 0U;
    editor->sprite_paint_material = 1U;
    editor->sprite_paint_focus = EDITOR_SPRITE_PAINT_FOCUS_CANVAS;
    editor->sprite_paint_menu_index = 0U;
    editor->light_value_text[0] = '\0';
    editor->light_value_text_length = 0U;
    editor->light_value_editing = false;
    editor->light_repeat_direction = 0;
    editor->light_repeat_elapsed = 0.0;
    editor->last_command_result = CMD_RESULT_OK;
    editor->last_save_result = SCENE_SAVE_OK;
    scene_diagnostic_reset(&editor->last_scene_diagnostic);
    editor->last_catalog_result = MAP_CATALOG_OK;
    editor->request_exit_to_main_menu = false;
    editor->request_window_close = false;
    editor->exit_choice = EDITOR_EXIT_RESUME;
    editor->dirty_open_choice = EDITOR_DIRTY_OPEN_CANCEL;
    editor->map_chooser_index = 0;
    editor->pending_map_index = 0;
    editor->chooser_kind = EDITOR_CHOOSER_LEGACY_CURRENT;
    editor->pending_action = EDITOR_PENDING_NONE;
    editor->save_as_name[0] = '\0';
    editor->save_as_name_length = 0;
    editor->save_as_path[0] = '\0';
    editor->save_menu_stage = EDITOR_SAVE_MENU_EDIT_NAME;
    editor->save_choice = EDITOR_SAVE_OVERWRITE;
    editor->save_return_menu = EDITOR_MODAL_NONE;
    editor->save_force_new_path = false;
    editor_clear_selection(editor);
}

static bool editor_has_text_entry(const UnifiedEditorState *editor) {
    if (!editor) return false;
    return editor->material_picker_open ||
           editor->sprite_menu_open ||
           editor->object_picker_open ||
           editor->light_value_editing;
}

static char *editor_duplicate_string(const char *text) {
    size_t len;
    char *copy;

    if (!text) return NULL;
    len = strlen(text);
    copy = malloc(len + 1);
    if (!copy) return NULL;
    memcpy(copy, text, len + 1);
    return copy;
}

static const char *editor_exit_choice_label(EditorExitChoice choice) {
    switch (choice) {
        case EDITOR_EXIT_RESUME:           return "Resume";
        case EDITOR_EXIT_SAVE_AND_EXIT:    return "Save and Exit";
        case EDITOR_EXIT_DISCARD_AND_EXIT: return "Discard and Exit";
        case EDITOR_EXIT_CANCEL:           return "Cancel";
        default:                           return "?";
    }
}

static const char *editor_dirty_open_choice_label(EditorDirtyOpenChoice choice) {
    switch (choice) {
        case EDITOR_DIRTY_OPEN_CANCEL:  return "Cancel";
        case EDITOR_DIRTY_OPEN_SAVE:    return "Save current map";
        case EDITOR_DIRTY_OPEN_DISCARD: return "Discard changes";
        default:                        return "?";
    }
}

static const char *editor_save_choice_label(EditorSaveChoice choice) {
    switch (choice) {
        case EDITOR_SAVE_OVERWRITE: return "Overwrite";
        case EDITOR_SAVE_EDIT_NAME: return "Edit name";
        case EDITOR_SAVE_CANCEL:    return "Cancel";
        default:                    return "?";
    }
}


static void editor_mark_keyboard(EditorInputConsumption *c) {
    c->keyboard_consumed = true;
}

static size_t editor_flow_inspector_count(const FlowWorkspace *workspace) {
    const FlowNode *node = flow_workspace_selected_node(workspace);
    size_t count;
    if (!node) return 0U;
    count = flow_workspace_connection_count(workspace) + 1U; /* ports + Add node */
    if (node->type != FLOW_NODE_START) count++;              /* + Remove node */
    return count;
}

static void editor_flow_step_index(size_t *index, size_t count, bool previous) {
    if (!index || count == 0U) {
        if (index) *index = 0U;
        return;
    }
    if (previous) *index = *index == 0U ? count - 1U : *index - 1U;
    else *index = (*index + 1U) % count;
}

static void editor_flow_sync_inspector_port(UnifiedEditorState *editor) {
    const size_t ports = flow_workspace_connection_count(&editor->flow_workspace);
    if (editor->flow_inspector_index < ports)
        editor->flow_workspace.edge_index = editor->flow_inspector_index;
}

/* Leave the destination dialog and land back in the inspector, never in the old
   CONNECTIONS screen. TARGETS -> EDGES -> NODES is two controller escapes. */
static void editor_flow_close_dialog_to_inspector(UnifiedEditorState *editor) {
    FlowWorkspace *workspace = &editor->flow_workspace;
    int guard = 3;
    while ((workspace->mode == FLOW_WORKSPACE_TARGETS ||
            workspace->mode == FLOW_WORKSPACE_EDGES) && guard-- > 0)
        (void)flow_workspace_handle_input(workspace, FLOW_WORKSPACE_INPUT_ESCAPE);
    editor->flow_inspector = true;
    if (editor->flow_inspector_index >= editor_flow_inspector_count(workspace))
        editor->flow_inspector_index = 0U;
    editor_flow_sync_inspector_port(editor);
    editor->last_flow_result = FLOW_WORKSPACE_OK;
}

/* Activate one inspector row: a port opens the destination picker, Add node
   opens it through a free port with the catalog selected, Remove deletes the
   node. Rows are ordered ports, Add, Remove. */
static void editor_flow_activate_inspector(UnifiedEditorState *editor) {
    FlowWorkspace *workspace = &editor->flow_workspace;
    const FlowNode *node = flow_workspace_selected_node(workspace);
    const size_t ports = flow_workspace_connection_count(workspace);
    const size_t index = editor->flow_inspector_index;
    FlowWorkspaceResult result;
    if (!node) return;
    if (index < ports) {
        result = flow_workspace_begin_connection(workspace, workspace->node_index, index);
        editor->last_flow_result = result;
        if (result == FLOW_WORKSPACE_OK &&
            workspace->mode == FLOW_WORKSPACE_TARGETS) return;
        /* No destinations: the controller stopped in EDGES. Return it to NODES
           so the inspector is the only surface and the header note explains
           why no dialog appeared. */
        if (workspace->mode == FLOW_WORKSPACE_EDGES)
            (void)flow_workspace_handle_input(workspace, FLOW_WORKSPACE_INPUT_ESCAPE);
        editor->flow_inspector = true;
        return;
    }
    if (index == ports) {
        result = flow_workspace_begin_add_node(workspace);
        editor->last_flow_result = result;
        if (result == FLOW_WORKSPACE_OK &&
            workspace->mode == FLOW_WORKSPACE_TARGETS) return;
        if (workspace->mode == FLOW_WORKSPACE_EDGES)
            (void)flow_workspace_handle_input(workspace, FLOW_WORKSPACE_INPUT_ESCAPE);
        editor->flow_inspector = true;
        return;
    }
    result = flow_workspace_handle_input(workspace, FLOW_WORKSPACE_INPUT_REMOVE);
    editor->last_flow_result = result;
    if (result == FLOW_WORKSPACE_OK) {
        editor->flow_inspector = false;
        editor->flow_inspector_index = 0U;
    }
}

static bool editor_flow_update_close_prompt(UnifiedEditorState *editor,
                                            const InputState *input) {
    FlowWorkspace *workspace = &editor->flow_workspace;
    FlowWorkspaceInput flow_input;
    if (input->editor_previous_pressed) flow_input = FLOW_WORKSPACE_INPUT_PREVIOUS;
    else if (input->editor_next_pressed) flow_input = FLOW_WORKSPACE_INPUT_NEXT;
    else if (input->editor_confirm_pressed) flow_input = FLOW_WORKSPACE_INPUT_CONFIRM;
    else if (input->editor_cancel_pressed || input->editor_flow_workspace_pressed)
        flow_input = FLOW_WORKSPACE_INPUT_ESCAPE;
    else return false;
    editor->last_flow_result = flow_workspace_handle_input(workspace, flow_input);
    return true;
}

static bool editor_flow_update_target_dialog(UnifiedEditorState *editor,
                                             const InputState *input) {
    FlowWorkspace *workspace = &editor->flow_workspace;
    if (input->editor_previous_pressed || input->editor_next_pressed) {
        editor->last_flow_result = flow_workspace_handle_input(
            workspace, input->editor_previous_pressed
                ? FLOW_WORKSPACE_INPUT_PREVIOUS : FLOW_WORKSPACE_INPUT_NEXT);
        return true;
    }
    if (input->editor_confirm_pressed) {
        FlowWorkspaceResult result = flow_workspace_handle_input(
            workspace, FLOW_WORKSPACE_INPUT_CONFIRM);
        editor->last_flow_result = result;
        if (result == FLOW_WORKSPACE_OK && workspace->mode == FLOW_WORKSPACE_EDGES) {
            (void)flow_workspace_handle_input(workspace, FLOW_WORKSPACE_INPUT_ESCAPE);
            editor->flow_inspector = true;
            if (editor->flow_inspector_index >=
                editor_flow_inspector_count(workspace))
                editor->flow_inspector_index = 0U;
        }
        return true;
    }
    if (input->editor_cancel_pressed || input->editor_flow_workspace_pressed) {
        editor_flow_close_dialog_to_inspector(editor);
        return true;
    }
    return false;
}


static bool editor_flow_update_inspector(UnifiedEditorState *editor,
                                         const InputState *input) {
    FlowWorkspace *workspace = &editor->flow_workspace;
    const size_t count = editor_flow_inspector_count(workspace);
    const size_t ports = flow_workspace_connection_count(workspace);
    const size_t index = editor->flow_inspector_index;
    if (input->editor_previous_pressed || input->editor_next_pressed) {
        editor_flow_step_index(&editor->flow_inspector_index, count,
                               input->editor_previous_pressed);
        editor_flow_sync_inspector_port(editor);
        editor->last_flow_result = FLOW_WORKSPACE_OK;
        return true;
    }
    if (input->editor_confirm_pressed) {
        editor_flow_activate_inspector(editor);
        return true;
    }
    if (input->editor_cancel_pressed || input->editor_flow_workspace_pressed) {
        editor->flow_inspector = false;
        editor->last_flow_result = FLOW_WORKSPACE_OK;
        return true;
    }
    if (input->editor_text_backspace_pressed) {
        if (index < ports) {
            editor->last_flow_result = flow_workspace_disconnect_port(
                workspace, workspace->node_index, index);
        } else if (index == ports + 1U) {
            FlowWorkspaceResult result = flow_workspace_handle_input(
                workspace, FLOW_WORKSPACE_INPUT_REMOVE);
            editor->last_flow_result = result;
            if (result == FLOW_WORKSPACE_OK) {
                editor->flow_inspector = false;
                editor->flow_inspector_index = 0U;
            }
        }
        if (editor->flow_inspector_index >= editor_flow_inspector_count(workspace))
            editor->flow_inspector_index = 0U;
        return true;
    }
    if (input->editor_flow_connect_pressed) {
        editor->last_flow_result = flow_workspace_begin_add_node(workspace);
        if (workspace->mode == FLOW_WORKSPACE_EDGES)
            (void)flow_workspace_handle_input(workspace, FLOW_WORKSPACE_INPUT_ESCAPE);
        editor->flow_inspector_index = ports;
        return true;
    }
    return false;
}

static bool editor_flow_update_nodes(UnifiedEditorState *editor,
                                     const InputState *input) {
    FlowWorkspace *workspace = &editor->flow_workspace;
    if (input->editor_previous_pressed || input->editor_next_pressed) {
        editor->last_flow_result = flow_workspace_handle_input(
            workspace, input->editor_previous_pressed
                ? FLOW_WORKSPACE_INPUT_PREVIOUS : FLOW_WORKSPACE_INPUT_NEXT);
        return true;
    }
    if (input->editor_confirm_pressed) {
        editor->flow_inspector = true;
        editor->flow_inspector_index = 0U;
        workspace->edge_index = 0U;
        editor->last_flow_result = FLOW_WORKSPACE_OK;
        return true;
    }
    if (input->editor_cancel_pressed || input->editor_flow_workspace_pressed) {
        editor->last_flow_result = flow_workspace_handle_input(
            workspace, FLOW_WORKSPACE_INPUT_ESCAPE);
        return true;
    }
    if (input->editor_text_backspace_pressed) {
        editor->last_flow_result = flow_workspace_handle_input(
            workspace, FLOW_WORKSPACE_INPUT_REMOVE);
        return true;
    }
    if (input->editor_flow_connect_pressed) {
        FlowWorkspaceResult result = flow_workspace_begin_add_node(workspace);
        editor->last_flow_result = result;
        if (workspace->mode == FLOW_WORKSPACE_EDGES)
            (void)flow_workspace_handle_input(workspace, FLOW_WORKSPACE_INPUT_ESCAPE);
        editor->flow_inspector_index = flow_workspace_connection_count(workspace);
        if (result != FLOW_WORKSPACE_OK ||
            workspace->mode != FLOW_WORKSPACE_TARGETS)
            editor->flow_inspector = true;
        return true;
    }
    return false;
}

/* Shared by the flow workspace's painter and its pointer host: the heading note is a row
   of the header panel, so its presence moves the graph down, and a click on a node box
   selects that node. Both are declared here because the update seam runs before the
   renderer in this file. */
static const char *editor_flow_note(const UnifiedEditorState *editor);
static bool editor_flow_graph_hit(const UnifiedEditorState *editor, int columns, int rows,
                                  int x, int y, size_t *out_index);

/* How far one Right/Left press moves the graph view. The view is panned, never a node:
   node positions stay derived. */
#define EDITOR_FLOW_PAN_STEP 4
#define EDITOR_FLOW_PAN_LIMIT 512

static void editor_flow_pan_clamp(UnifiedEditorState *editor) {
    if (editor->flow_pan_x > EDITOR_FLOW_PAN_LIMIT)
        editor->flow_pan_x = EDITOR_FLOW_PAN_LIMIT;
    if (editor->flow_pan_x < -EDITOR_FLOW_PAN_LIMIT)
        editor->flow_pan_x = -EDITOR_FLOW_PAN_LIMIT;
    if (editor->flow_pan_y > EDITOR_FLOW_PAN_LIMIT)
        editor->flow_pan_y = EDITOR_FLOW_PAN_LIMIT;
    if (editor->flow_pan_y < -EDITOR_FLOW_PAN_LIMIT)
        editor->flow_pan_y = -EDITOR_FLOW_PAN_LIMIT;
}

static void editor_update_flow_workspace(UnifiedEditorState *editor,
                                         const InputState *input,
                                         int columns, int rows,
                                         EditorInputConsumption *consumed) {
    FlowWorkspace *workspace = &editor->flow_workspace;
    bool handled = false;
    /* A grab owns the pointer until it ends: motion pans the view, release keeps the
       offset, Escape restores it. Nothing else in the workspace reads the pointer or
       Escape while the grip holds. */
    if (editor->flow_pan_grabbed) {
        const bool cancelled = input->editor_cancel_pressed;
        if (cancelled) {
            editor->flow_pan_x = editor->flow_pan_start_x;
            editor->flow_pan_y = editor->flow_pan_start_y;
        } else if (!input->mouse_left_released && input->mouse_grid_valid) {
            editor->flow_pan_x = editor->flow_pan_start_x +
                                 (input->mouse_grid_x - editor->flow_grab_x);
            editor->flow_pan_y = editor->flow_pan_start_y +
                                 (input->mouse_grid_y - editor->flow_grab_y);
        }
        if (cancelled || input->mouse_left_released || !workspace->active)
            editor->flow_pan_grabbed = false;
        if (cancelled) editor_mark_keyboard(consumed);
        consumed->pointer_consumed = true;
        return;
    }
    /* Right/Left pan the view. They never change mode: a key that changes mode cannot
       also be a cursor, which is why Right used to read as Enter here. Enter and Escape
       remain the only mode keys, and the pointer pans by dragging. */
    if (input->editor_increase_pressed || input->editor_decrease_pressed) {
        editor->flow_pan_x += input->editor_increase_pressed
            ? EDITOR_FLOW_PAN_STEP : -EDITOR_FLOW_PAN_STEP;
        editor_flow_pan_clamp(editor);
        editor_mark_keyboard(consumed);
    }
    /* A node box is a control: pressing one selects it, exactly like Up/Down, and grips
       the graph so a drag can pan the view. Selection and panning are workspace state,
       so neither marks the flow dirty. */
    if (input->mouse_left_pressed && input->mouse_grid_valid) {
        size_t index;
        if (editor_flow_graph_hit(editor, columns, rows, input->mouse_grid_x,
                                  input->mouse_grid_y, &index)) {
            workspace->node_index = index;
            editor->flow_pan_grabbed = true;
            editor->flow_grab_x = input->mouse_grid_x;
            editor->flow_grab_y = input->mouse_grid_y;
            editor->flow_pan_start_x = editor->flow_pan_x;
            editor->flow_pan_start_y = editor->flow_pan_y;
        }
    }
    /* Hover is recomputed every frame from the same hit test the click uses, and is
       cleared whenever the graph leaves the screen. It is presentation only. */
    editor->flow_hover_valid = false;
    if (input->mouse_grid_valid) {
        size_t hover_index;
        if (editor_flow_graph_hit(editor, columns, rows, input->mouse_grid_x,
                                  input->mouse_grid_y, &hover_index)) {
            editor->flow_hover_valid = true;
            editor->flow_hover_index = hover_index;
        }
    }
    if (input->editor_save_pressed) {
        editor->last_flow_result = flow_workspace_handle_input(
            workspace, FLOW_WORKSPACE_INPUT_SAVE);
        handled = true;
    } else if (input->editor_undo_pressed) {
        editor->last_flow_result = flow_workspace_handle_input(
            workspace, FLOW_WORKSPACE_INPUT_UNDO);
        handled = true;
    } else if (input->editor_redo_pressed) {
        editor->last_flow_result = flow_workspace_handle_input(
            workspace, FLOW_WORKSPACE_INPUT_REDO);
        handled = true;
    }
    if (!handled && workspace->mode == FLOW_WORKSPACE_CLOSE_PROMPT)
        handled = editor_flow_update_close_prompt(editor, input);
    else if (!handled && workspace->mode == FLOW_WORKSPACE_TARGETS)
        handled = editor_flow_update_target_dialog(editor, input);
    else if (!handled && editor->flow_inspector)
        handled = editor_flow_update_inspector(editor, input);
    else if (!handled)
        handled = editor_flow_update_nodes(editor, input);
    if (!workspace->active) {
        editor->flow_inspector = false;
        editor->flow_inspector_index = 0U;
        editor->flow_hover_valid = false;
        editor->flow_pan_grabbed = false;
        editor->flow_pan_x = 0;
        editor->flow_pan_y = 0;
    } else {
        if (workspace->node_index >= workspace->document.node_count)
            workspace->node_index = workspace->document.node_count > 0U
                ? workspace->document.node_count - 1U : 0U;
        if (editor->flow_inspector &&
            editor->flow_inspector_index >= editor_flow_inspector_count(workspace))
            editor->flow_inspector_index = 0U;
    }
    if (handled) editor_mark_keyboard(consumed);
    consumed->pointer_consumed = true;
}


/* The preview's hovered element, taken from the same hit test a press uses. A pointer
   outside the painted preview, or a mode where a press would not select, has no hover. */
static void editor_update_ui_menu_hover(UnifiedEditorState *editor, const InputState *input,
                                        int columns, int rows) {
    UiEditorSurfaceRegion region;
    UiElementId hover_id = 0U;
    int x;
    int y;
    if (!editor) return;
    editor->ui_menu_hover_valid = false;
    editor->ui_menu_hover_element_id = 0U;
    if (!input || !input->mouse_grid_valid) return;
    ui_editor_presentation_preview_region(&editor->ui_menu_workspace, columns, rows,
                                          &region);
    if (!ui_editor_surface_region_translate(&region, input->mouse_grid_x,
                                            input->mouse_grid_y, &x, &y))
        return;
    if (ui_menu_workspace_element_at(&editor->ui_menu_workspace, x, y, region.columns,
                                     region.rows, &hover_id) != UI_MENU_WORKSPACE_OK ||
        hover_id == 0U)
        return;
    editor->ui_menu_hover_valid = true;
    editor->ui_menu_hover_element_id = hover_id;
}

static UiMenuWorkspaceResult editor_update_ui_menu_workspace(
    UnifiedEditorState *editor,
    const InputState *input,
    int viewport_columns,
    int viewport_rows,
    bool *handled
) {
    UiEditorHostViewport viewport = {
        viewport_columns, viewport_rows
    };
    char clipboard_text[UI_DOCUMENT_CONTENT_CAPACITY];
    size_t clipboard_size = 0U;
    const char *clipboard = NULL;
    UiMenuWorkspaceResult result;

    /* Read the clipboard only when a paste was asked for and a field is open: no per-frame allocation,
       and no clipboard traffic from a mode that cannot use it. */
    if (input->editor_paste_pressed) {
        UiMenuWorkspaceMode mode = editor->ui_menu_workspace.mode;
        if ((mode == UI_MENU_WORKSPACE_CREATE_NAME ||
             mode == UI_MENU_WORKSPACE_EDIT_CONTENT ||
             mode == UI_MENU_WORKSPACE_EDIT_PORT ||
             mode == UI_MENU_WORKSPACE_EDIT_NAME) &&
            platform_clipboard_read_text(clipboard_text, sizeof(clipboard_text),
                                         &clipboard_size) == PLATFORM_CLIPBOARD_OK)
            clipboard = clipboard_text;
    }
    result = ui_editor_host_apply_input(
        &editor->ui_menu_workspace, input, &viewport, clipboard, handled);
    editor_update_ui_menu_hover(editor, input, viewport_columns, viewport_rows);
    return result;
}

static const FlowNode *editor_find_menu_flow_node(const FlowDocument *flow,
                                                  const char *menu_name) {
    size_t i;
    if (!flow || !menu_name) return NULL;
    for (i = 0U; i < flow->node_count; i++)
        if (flow->nodes[i].type == FLOW_NODE_MENU &&
            strcmp(flow->nodes[i].asset_name, menu_name) == 0)
            return &flow->nodes[i];
    return NULL;
}

static bool editor_begin_ui_menu_test(UnifiedEditorState *editor,
                                      int viewport_columns, int viewport_rows) {
    UiFlowReferenceView staged_view;
    const FlowNode *menu_node;
    char path[FLOW_PATH_CAPACITY];
    int width;
    int height;
    int written;
    editor->ui_menu_test_mode = false;
    editor->ui_menu_test_target_valid = false;
    ui_menu_runtime_init(&editor->ui_menu_test_runtime);
    editor->ui_menu_test_reference_result = FLOW_REFERENCE_INVALID_ARGUMENT;
    editor->last_ui_menu_test_result = UI_MENU_RUNTIME_INACTIVE;
    if (!editor->asset_root || !editor->ui_menu_workspace.has_document)
        return false;
    if (flow_project_catalog_refresh(&editor->ui_menu_test_catalog,
            editor->asset_root, editor->assets) != FLOW_PROJECT_CATALOG_OK)
        return false;
    if (ui_document_build_flow_reference(&editor->ui_menu_workspace.document,
            &staged_view) != UI_DOCUMENT_OK ||
        flow_project_catalog_overlay_entry(&editor->ui_menu_test_catalog,
            &staged_view.entry) != FLOW_PROJECT_CATALOG_OK)
        return false;
    written = snprintf(path, sizeof(path), "%s/game.flow", editor->asset_root);
    if (written < 0 || (size_t)written >= sizeof(path) ||
        flow_document_load(&editor->ui_menu_test_flow, path) != FLOW_DOCUMENT_OK)
        return false;
    editor->ui_menu_test_reference_result = flow_reference_validate_document(
        &editor->ui_menu_test_flow,
        flow_project_catalog_reference(&editor->ui_menu_test_catalog));
    if (editor->ui_menu_test_reference_result != FLOW_REFERENCE_OK) return false;
    menu_node = editor_find_menu_flow_node(&editor->ui_menu_test_flow,
                                           editor->ui_menu_workspace.document.name);
    if (!menu_node) {
        editor->ui_menu_test_reference_result = FLOW_REFERENCE_MISSING_ASSET;
        return false;
    }
    editor->ui_menu_test_session.current_node_id = menu_node->id;
    ui_menu_workspace_preview_dimensions(&editor->ui_menu_workspace, &width, &height);
    if (width > viewport_columns - 41) width = viewport_columns - 41;
    if (height > viewport_rows - 5) height = viewport_rows - 5;
    if (width <= 0 || height <= 0) return false;
    {
        UiAppWorkbenchPalette palette;
        if (!ui_app_theme_workbench_palette(&palette)) return false;
        editor->ui_menu_test_theme = editor_ui_preview_theme_for(&palette);
        editor->last_ui_menu_test_result = ui_menu_runtime_activate(
            &editor->ui_menu_test_runtime, &editor->ui_menu_workspace.document,
            editor->assets, &editor->ui_menu_test_theme, &editor->ui_menu_test_flow,
            &editor->ui_menu_test_session, width, height);
    }
    if (editor->last_ui_menu_test_result != UI_MENU_RUNTIME_OK) return false;
    editor->ui_menu_test_mode = true;
    return true;
}

static void editor_end_ui_menu_test(UnifiedEditorState *editor) {
    editor->ui_menu_test_mode = false;
    ui_menu_runtime_init(&editor->ui_menu_test_runtime);
}

static void editor_store_ui_menu_target(UnifiedEditorState *editor,
                                        const FlowBindingTargetRequest *request) {
    size_t length;
    if (!editor || !request || !request->asset_name) return;
    length = strlen(request->asset_name);
    if (length >= sizeof(editor->ui_menu_test_target_name)) return;
    editor->ui_menu_test_target_id = request->node_id;
    editor->ui_menu_test_target_type = request->type;
    memcpy(editor->ui_menu_test_target_name, request->asset_name, length + 1U);
    editor->ui_menu_test_target_valid = true;
}

/* The authored-Menu test surface *is* the preview, so its pointer cells come from the
   preview's own rectangle. The old code subtracted a literal origin, which only matched
   the painted surface for one preview width. */
static bool editor_ui_menu_test_pointer(const UnifiedEditorState *editor, int columns,
                                        int rows, const InputState *input,
                                        UiMenuRuntimeInput *out) {
    UiEditorSurfaceRegion region;
    int x;
    int y;
    if (!editor || !input || !out) return false;
    ui_editor_presentation_preview_region(&editor->ui_menu_workspace, columns, rows,
                                          &region);
    if (!ui_editor_surface_region_translate(&region, input->mouse_grid_x,
                                            input->mouse_grid_y, &x, &y))
        return false;
    out->pointer_x = x;
    out->pointer_y = y;
    return true;
}

static UiMenuRuntimeResult editor_update_ui_menu_test(
    UnifiedEditorState *editor, const InputState *input, int columns, int rows,
    bool *handled
) {
    UiMenuRuntimeInput runtime_input;
    FlowBindingTargetRequest request = {0U, FLOW_NODE_START, NULL};
    UiMenuRuntimeResult result;
    *handled = true;
    if (input->editor_cancel_pressed || input->editor_toggle_mode_pressed ||
        input->editor_ui_workspace_pressed) {
        editor_end_ui_menu_test(editor);
        return UI_MENU_RUNTIME_OK;
    }
    if (input->editor_previous_pressed) runtime_input.type = UI_MENU_INPUT_FOCUS_UP;
    else if (input->editor_next_pressed) runtime_input.type = UI_MENU_INPUT_FOCUS_DOWN;
    else if (input->editor_decrease_pressed) runtime_input.type = UI_MENU_INPUT_FOCUS_LEFT;
    else if (input->editor_increase_pressed) runtime_input.type = UI_MENU_INPUT_FOCUS_RIGHT;
    else if (input->mouse_left_pressed && input->mouse_grid_valid) {
        /* A press off the surface hits nothing: the click is consumed and nothing else
           in the editor sees it. */
        if (!editor_ui_menu_test_pointer(editor, columns, rows, input, &runtime_input))
            return UI_MENU_RUNTIME_OK;
        runtime_input.type = UI_MENU_INPUT_POINTER_DOWN;
    } else if (input->mouse_left_released && input->mouse_grid_valid) {
        if (!editor_ui_menu_test_pointer(editor, columns, rows, input, &runtime_input))
            return UI_MENU_RUNTIME_OK;
        runtime_input.type = UI_MENU_INPUT_POINTER_UP;
    } else if (input->editor_confirm_pressed) {
        runtime_input = (UiMenuRuntimeInput){UI_MENU_INPUT_CONFIRM_DOWN, 0, 0};
        result = ui_menu_runtime_handle_input(
            &editor->ui_menu_test_runtime, &runtime_input, &request);
        if (result != UI_MENU_RUNTIME_OK) return result;
        runtime_input.type = UI_MENU_INPUT_CONFIRM_UP;
    } else {
        *handled = false;
        return UI_MENU_RUNTIME_NO_ACTION;
    }
    if (runtime_input.type != UI_MENU_INPUT_POINTER_DOWN &&
        runtime_input.type != UI_MENU_INPUT_POINTER_UP)
        runtime_input.pointer_x = runtime_input.pointer_y = 0;
    result = ui_menu_runtime_handle_input(
        &editor->ui_menu_test_runtime, &runtime_input, &request);
    if (result == UI_MENU_RUNTIME_OK && request.asset_name) {
        editor_store_ui_menu_target(editor, &request);
        editor_end_ui_menu_test(editor);
    }
    return result;
}

static const char *editor_mode_label(EditorMode mode) {
    return mode == EDITOR_MODE_EDIT ? "EDIT" : "WALK";
}

static const char *editor_face_label(WallFace face) {
    switch (face) {
        case WALL_FACE_NORTH: return "N";
        case WALL_FACE_SOUTH: return "S";
        case WALL_FACE_EAST:  return "E";
        case WALL_FACE_WEST:  return "W";
        default:              return "?";
    }
}

static const char *editor_status_label(EditorStatus status) {
    switch (status) {
        case EDITOR_STATUS_SAVED:                 return "Saved";
        case EDITOR_STATUS_SAVE_FAILED:           return "Save failed";
        case EDITOR_STATUS_INVALID_SELECTION:     return "Invalid selection";
        case EDITOR_STATUS_INVALID_MATERIAL:      return "Invalid material";
        case EDITOR_STATUS_UNSAVABLE_MATERIAL_ID: return "Unsaveable material ID";
        case EDITOR_STATUS_OUT_OF_MEMORY:         return "Out of memory";
        case EDITOR_STATUS_STATE_ID_EXHAUSTED:    return "State ID exhausted";
        case EDITOR_STATUS_LOAD_FAILED:           return "Load failed";
        case EDITOR_STATUS_CATALOG_FAILED:        return "Map list failed";
        case EDITOR_STATUS_REPAIR_REQUIRED:       return "Repair required before Save";
        case EDITOR_STATUS_DURABILITY_WARNING:    return "Saved; durability warning";
        case EDITOR_STATUS_INVALID_SCENE_NAME:    return "Invalid scene name";
        case EDITOR_STATUS_INVALID_NUMERIC_VALUE: return "Invalid or out-of-range number";
        case EDITOR_STATUS_INVALID_DECAL:         return "Invalid decal operation";
        case EDITOR_STATUS_INVALID_SPRITE:        return "Invalid sprite operation";
        case EDITOR_STATUS_SPRITE_PATTERN_SAVED: return "Sprite pattern saved";
        case EDITOR_STATUS_SPRITE_PATTERN_LOADED: return "Sprite pattern loaded";
        case EDITOR_STATUS_WALL_ATTACHMENT_BLOCKED: return "Remove attached wall decal first";
        case EDITOR_STATUS_SPAWN_BLOCKED:          return "Cannot place wall at spawn";
        case EDITOR_STATUS_PLAYER_BLOCKED:         return "Leave cell before placing wall";
        case EDITOR_STATUS_MAP_LIMIT:              return "Map dimension limit reached";
        case EDITOR_STATUS_RESIZE_BLOCKED:         return "Map resize blocked by outer content";
        case EDITOR_STATUS_SELECTION_LIMIT:        return "Selection limit reached (8 faces)";
        case EDITOR_STATUS_HISTORY_LIMIT:          return "Command history memory limit reached";
        case EDITOR_STATUS_INVALID_TRIGGER:        return "Invalid trigger operation";
        case EDITOR_STATUS_TRIGGER_REFERENCE_BLOCKED: return "Light is referenced by a trigger";
        case EDITOR_STATUS_INVALID_OBJECT: return "Invalid object operation";
        case EDITOR_STATUS_NONE:
        default:                                   return "";
    }
}

/* ---- Material picker helpers ----------------------------------------- */

static bool editor_reserve_material_ids(MaterialId **ids, size_t *capacity,
                                        size_t needed) {
    MaterialId *grown;
    size_t next;
    if (needed <= *capacity) return true;
    next = *capacity == 0U ? 8U : *capacity;
    while (next < needed) {
        if (next > SIZE_MAX / 2U) return false;
        next *= 2U;
    }
    grown = realloc(*ids, next * sizeof(*grown));
    if (!grown) return false;
    *ids = grown;
    *capacity = next;
    return true;
}

static bool editor_shortlist_add(UnifiedEditorState *editor, MaterialId id) {
    size_t i;
    if (id == 0U || !material_id_is_loaded(editor->assets, id)) return true;
    for (i = 0U; i < editor->material_shortlist_count; i++) {
        if (editor->material_shortlist[i] == id) return true;
    }
    if (!editor_reserve_material_ids(&editor->material_shortlist,
                                     &editor->material_shortlist_capacity,
                                     editor->material_shortlist_count + 1U)) return false;
    editor->material_shortlist[editor->material_shortlist_count++] = id;
    return true;
}

static bool editor_material_name_has_prefix(const char *name,
                                            const char *prefix) {
    while (*prefix) {
        unsigned char a = (unsigned char)*name++;
        unsigned char b = (unsigned char)*prefix++;
        if (a == '\0' || tolower(a) != tolower(b)) return false;
    }
    return true;
}

static void editor_sort_shortlist(UnifiedEditorState *editor) {
    size_t i;
    for (i = 1U; i < editor->material_shortlist_count; i++) {
        MaterialId value = editor->material_shortlist[i];
        size_t j = i;
        while (j > 0U) {
            MaterialId previous = editor->material_shortlist[j - 1U];
            int order = strcmp(material_name_by_id(editor->assets, previous),
                               material_name_by_id(editor->assets, value));
            if (order < 0 || (order == 0 && previous < value)) break;
            editor->material_shortlist[j] = previous;
            j--;
        }
        editor->material_shortlist[j] = value;
    }
}

static bool editor_rebuild_search_results(UnifiedEditorState *editor) {
    size_t i;
    editor->material_search_result_count = 0U;
    if (!editor_reserve_material_ids(&editor->material_search_results,
                                     &editor->material_search_result_capacity,
                                     editor->material_shortlist_count)) return false;
    for (i = 0U; i < editor->material_shortlist_count; i++) {
        MaterialId id = editor->material_shortlist[i];
        if (editor_material_name_has_prefix(material_name_by_id(editor->assets, id),
                                            editor->material_search_text)) {
            editor->material_search_results[editor->material_search_result_count++] = id;
        }
    }
    editor->material_picker_index = 0U;
    editor->highlighted_material = editor->material_search_result_count > 0U
        ? editor->material_search_results[0] : (MaterialId)0;
    return true;
}

static bool editor_rebuild_material_shortlist(UnifiedEditorState *editor) {
    const SceneAuthoredCell *cells;
    const SceneDecalInstance *decals;
    size_t count;
    size_t i;
    if (!editor || !editor->assets) return false;
    editor->material_shortlist_count = 0U;
    cells = scene_document_get_authored_cells(&editor->document, &count);
    for (i = 0U; i < count; i++) {
        if (!editor_shortlist_add(editor, cells[i].wall_material) ||
            !editor_shortlist_add(editor, cells[i].floor_material) ||
            !editor_shortlist_add(editor, cells[i].ceiling_material)) return false;
    }
    decals = scene_document_get_decals(&editor->document, &count);
    for (i = 0U; i < count; i++) {
        const DecalPatternAsset *pattern = asset_registry_get_decal_pattern(
            editor->assets, decals[i].asset.id);
        size_t cell_count;
        size_t j;
        if (!pattern || pattern->cols <= 0 || pattern->rows <= 0) continue;
        cell_count = (size_t)pattern->cols * (size_t)pattern->rows;
        for (j = 0U; j < cell_count; j++) {
            if (!editor_shortlist_add(editor, pattern->pattern[j].material_id)) return false;
        }
    }
    editor_sort_shortlist(editor);
    editor->material_search_text[0] = '\0';
    editor->material_search_text_length = 0U;
    return editor_rebuild_search_results(editor);
}

static bool editor_rebuild_decal_shortlist(UnifiedEditorState *editor) {
    const SceneDecalInstance *decals;
    size_t count;
    size_t i;
    if (!editor) return false;
    editor->decal_shortlist_count = 0U;
    decals = scene_document_get_decals(&editor->document, &count);
    for (i = 0U; i < count; i++) {
        uint16_t id = decals[i].asset.id;
        size_t insert = 0U;
        uint16_t *grown;
        size_t capacity;
        if (id == 0U) continue;
        while (insert < editor->decal_shortlist_count &&
               editor->decal_shortlist[insert] < id) insert++;
        if (insert < editor->decal_shortlist_count &&
            editor->decal_shortlist[insert] == id) continue;
        if (editor->decal_shortlist_count == editor->decal_shortlist_capacity) {
            capacity = editor->decal_shortlist_capacity == 0U ? 8U :
                       editor->decal_shortlist_capacity * 2U;
            grown = realloc(editor->decal_shortlist,
                            capacity * sizeof(*grown));
            if (!grown) return false;
            editor->decal_shortlist = grown;
            editor->decal_shortlist_capacity = capacity;
        }
        memmove(editor->decal_shortlist + insert + 1U,
                editor->decal_shortlist + insert,
                (editor->decal_shortlist_count - insert) *
                    sizeof(*editor->decal_shortlist));
        editor->decal_shortlist[insert] = id;
        editor->decal_shortlist_count++;
    }
    return true;
}

static bool editor_rebuild_asset_shortlists(UnifiedEditorState *editor) {
    return editor_rebuild_material_shortlist(editor) &&
           editor_rebuild_decal_shortlist(editor);
}

static bool editor_sprite_id_name_has_prefix(uint16_t id, const char *prefix) {
    char id_text[8];
    if (!prefix) return false;
    snprintf(id_text, sizeof(id_text), "%u", (unsigned)id);
    return object_asset_name_has_prefix(id_text, prefix);
}

static void editor_rebuild_object_search(UnifiedEditorState *editor) {
    if (!editor || !editor->assets) return;
    editor->object_search_result_count = 0U;
    for (uint16_t id = 1U; id < SPRITE_ID_CAPACITY; id++) {
        if (sprite_id_is_loaded(editor->assets, (int)id) &&
            editor_sprite_id_name_has_prefix(id, editor->object_search_text))
            editor->object_search_results[editor->object_search_result_count++] = id;
    }
    for (size_t i = 1U; i < editor->object_search_result_count; i++) {
        uint16_t value = editor->object_search_results[i];
        size_t j = i;
        while (j > 0U) {
            uint16_t previous = editor->object_search_results[j - 1U];
            if (previous < value) break;
            editor->object_search_results[j] = previous;
            j--;
        }
        editor->object_search_results[j] = value;
    }
    editor->object_picker_index = 0U;
}

static bool editor_find_search_index(const UnifiedEditorState *editor,
                                     MaterialId material, size_t *out_index) {
    size_t i;
    if (!editor || !out_index) return false;
    for (i = 0U; i < editor->material_search_result_count; i++) {
        if (editor->material_search_results[i] == material) {
            *out_index = i;
            return true;
        }
    }
    return false;
}

static void editor_sync_highlighted_from_picker(UnifiedEditorState *editor) {
    if (!editor || editor->material_search_result_count == 0U) {
        if (editor) {
            editor->material_picker_index = 0U;
            editor->highlighted_material = 0U;
        }
        return;
    }
    if (editor->material_picker_index >= editor->material_search_result_count) {
        editor->material_picker_index = editor->material_search_result_count - 1U;
    }
    editor->highlighted_material =
        editor->material_search_results[editor->material_picker_index];
}

static void editor_rebuild_picker_for_selection(UnifiedEditorState *editor) {
    MaterialId current = 0U;
    size_t index = 0U;
    if (!editor) return;
    editor->material_picker_index = 0U;
    editor->highlighted_material = 0U;
    if (editor->selection.type == SELECTION_WALL_FACE) {
        WallMaterialRef ref = editor_wall_face_to_material_ref(
            editor->selection.value.wall_face);
        if (scene_document_get_wall_material(&editor->document, ref, &current) &&
            editor_find_search_index(editor, current, &index)) {
            editor->material_picker_index = index;
        }
    } else if (editor->selection.type == SELECTION_FLOOR ||
               editor->selection.type == SELECTION_CEILING) {
        SceneSurfaceKind surface = editor->selection.type == SELECTION_FLOOR
            ? SCENE_SURFACE_FLOOR : SCENE_SURFACE_CEILING;
        if (scene_document_get_surface_material(
                &editor->document, editor->selection.value.horizontal.map_x,
                editor->selection.value.horizontal.map_y, surface, &current) &&
            editor_find_search_index(editor, current, &index)) {
            editor->material_picker_index = index;
        }
    }
    editor_sync_highlighted_from_picker(editor);
}

static bool editor_document_has_unsaveable_material(
    const SceneDocument *document
) {
    size_t length;
    if (!document || !document->path) return false;
    length = strlen(document->path);
    if (length > 7U &&
        strcmp(document->path + length - 7U, ".tscene") == 0) {
        return false;
    }
    return scene_document_validate_for_save(document) ==
           SCENE_SAVE_UNREPRESENTABLE_MATERIAL;
}

static void editor_refresh_unsaveable_status(UnifiedEditorState *editor) {
    if (!editor) {
        return;
    }
    if (editor_document_has_unsaveable_material(&editor->document)) {
        if (editor->status == EDITOR_STATUS_NONE ||
            editor->status == EDITOR_STATUS_SAVED ||
            editor->status == EDITOR_STATUS_UNSAVABLE_MATERIAL_ID) {
            editor->status = EDITOR_STATUS_UNSAVABLE_MATERIAL_ID;
        }
    } else if (editor->status == EDITOR_STATUS_UNSAVABLE_MATERIAL_ID) {
        editor->status = EDITOR_STATUS_NONE;
    }
}

static void editor_map_command_result(
    UnifiedEditorState *editor,
    CommandResult result
) {
    editor->last_command_result = result;
    switch (result) {
        case CMD_RESULT_OK:
        case CMD_RESULT_NO_CHANGE:
        case CMD_RESULT_NOTHING_TO_UNDO:
        case CMD_RESULT_NOTHING_TO_REDO:
            editor->status = EDITOR_STATUS_NONE;
            break;
        case CMD_RESULT_INVALID_TARGET:
            editor->status = EDITOR_STATUS_INVALID_SELECTION;
            break;
        case CMD_RESULT_MATERIAL_NOT_LOADED:
            editor->status = EDITOR_STATUS_INVALID_MATERIAL;
            break;
        case CMD_RESULT_WALL_ATTACHMENT_BLOCKED:
            editor->status = EDITOR_STATUS_WALL_ATTACHMENT_BLOCKED;
            break;
        case CMD_RESULT_SPAWN_BLOCKED:
            editor->status = EDITOR_STATUS_SPAWN_BLOCKED;
            break;
        case CMD_RESULT_PLAYER_BLOCKED:
            editor->status = EDITOR_STATUS_PLAYER_BLOCKED;
            break;
        case CMD_RESULT_MAP_LIMIT:
            editor->status = EDITOR_STATUS_MAP_LIMIT;
            break;
        case CMD_RESULT_RESIZE_BLOCKED:
            editor->status = EDITOR_STATUS_RESIZE_BLOCKED;
            break;
        case CMD_RESULT_HISTORY_LIMIT:
            editor->status = EDITOR_STATUS_HISTORY_LIMIT;
            break;
        case CMD_RESULT_TRIGGER_REFERENCE_BLOCKED:
            editor->status = EDITOR_STATUS_TRIGGER_REFERENCE_BLOCKED;
            break;
        case CMD_RESULT_OUT_OF_MEMORY:
            editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
            break;
        case CMD_RESULT_STATE_ID_EXHAUSTED:
            editor->status = EDITOR_STATUS_STATE_ID_EXHAUSTED;
            break;
        default:
            editor->status = EDITOR_STATUS_NONE;
            break;
    }
    editor_refresh_unsaveable_status(editor);
}

static bool editor_selection_is_valid(
    const UnifiedEditorState *editor,
    SelectionTarget selection
) {
    if (!editor || selection.type == SELECTION_NONE) return false;
    if (selection.type == SELECTION_WALL_FACE) {
        return editor_selection_is_valid_for_map(
            selection, scene_document_get_map(&editor->document));
    }
    if (selection.type == SELECTION_LIGHT) {
        return scene_document_find_light(
            &editor->document, selection.value.light.id) != NULL;
    }
    if (selection.type == SELECTION_DECAL) {
        return scene_document_find_decal(
            &editor->document, selection.value.decal.id) != NULL;
    }
    if (selection.type == SELECTION_SPRITE)
        return scene_document_find_sprite(
            &editor->document, selection.value.sprite.id) != NULL;
    if (selection.type == SELECTION_TRIGGER)
        return scene_document_find_trigger(
            &editor->document, selection.value.trigger.id) != NULL;
    if (selection.type == SELECTION_OBJECT)
        return scene_document_find_object(
            &editor->document, selection.value.object.id) != NULL;
    if (selection.type == SELECTION_FLOOR ||
        selection.type == SELECTION_CEILING) {
        return editor_selection_is_valid_for_map(
            selection, scene_document_get_map(&editor->document));
    }
    return false;
}

static void editor_revalidate_selection(UnifiedEditorState *editor) {
    const SelectionTarget *primary;
    if (!editor || editor->selection.type == SELECTION_NONE) return;
    if (editor->selection.type == SELECTION_WALL_FACE ||
        editor->selection.type == SELECTION_FLOOR ||
        editor->selection.type == SELECTION_CEILING)
        editor_selection_set_revalidate(
            &editor->selection_set, scene_document_get_map(&editor->document));
    primary = editor_selection_set_primary(&editor->selection_set);
    if (primary) editor->selection = *primary;
    if (!editor_selection_is_valid(editor, editor->selection)) {
        editor_clear_selection(editor);
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
        editor->status = EDITOR_STATUS_INVALID_SELECTION;
    }
}

static bool editor_command_requires_runtime_refresh(const EditorCommand *command) {
    size_t i;
    if (!command) return false;
    for (i = 0U; i < command->mutation_count; i++) {
        EditorMutationType type = command->mutations[i].type;
        if (type == EDITOR_MUTATION_SET_LIGHT ||
            type == EDITOR_MUTATION_INSERT_LIGHT ||
            type == EDITOR_MUTATION_REMOVE_LIGHT ||
            type == EDITOR_MUTATION_SET_DECAL ||
            type == EDITOR_MUTATION_INSERT_DECAL ||
            type == EDITOR_MUTATION_REMOVE_DECAL ||
            type == EDITOR_MUTATION_SET_SPRITE ||
            type == EDITOR_MUTATION_INSERT_SPRITE ||
            type == EDITOR_MUTATION_REMOVE_SPRITE ||
            type == EDITOR_MUTATION_SET_TRIGGER ||
            type == EDITOR_MUTATION_INSERT_TRIGGER ||
            type == EDITOR_MUTATION_REMOVE_TRIGGER ||
            type == EDITOR_MUTATION_SET_AMBIENT_INTENSITY ||
            type == EDITOR_MUTATION_PLACE_WALL ||
            type == EDITOR_MUTATION_REMOVE_WALL ||
            type == EDITOR_MUTATION_GROW_EAST ||
            type == EDITOR_MUTATION_GROW_SOUTH ||
            type == EDITOR_MUTATION_SHRINK_EAST ||
            type == EDITOR_MUTATION_SHRINK_SOUTH) return true;
    }
    return false;
}

static CommandExecutionContext editor_command_context(
    const UnifiedEditorState *editor
) {
    CommandExecutionContext context = {0};
    if (!editor) return context;
    context.assets = editor->assets;
    context.has_player_cell = editor->has_player_cell;
    context.player_map_x = editor->player_map_x;
    context.player_map_y = editor->player_map_y;
    return context;
}

static bool editor_refresh_runtime(UnifiedEditorState *editor) {
    WorldState candidate;
    if (!editor) return false;
    world_init(&candidate);
    if (g_fail_runtime_build_for_test || scene_document_build_runtime_world(
            &editor->document, editor->assets, &candidate) !=
        SCENE_RUNTIME_BUILD_OK) {
        world_clear(&candidate);
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
        return false;
    }
    world_clear(&editor->runtime_world);
    editor->runtime_world = candidate;
    entity_trigger_session_reset(&editor->trigger_session);
    return true;
}

static void editor_tick_triggers(UnifiedEditorState *editor, Camera *camera,
                                 double delta_seconds) {
    EntityTriggerTickResult result;
    size_t i;
    if (!editor || !camera || editor->mode != EDITOR_MODE_WALK ||
        entity_trigger_session_tick(&editor->trigger_session,
            editor->document.triggers, editor->document.trigger_count,
            editor->document.lights, editor->document.light_count,
            editor->document.spawn_x, editor->document.spawn_y,
            editor->document.spawn_angle, camera->transform.pos.x,
            camera->transform.pos.y, delta_seconds, &result) != ENTITY_TRIGGER_OK)
        return;
    if (result.teleported) {
        SceneHeightView heights;
        camera->transform.pos.x = result.player_x;
        camera->transform.pos.y = result.player_y;
        camera->transform.angle = result.player_angle;
        if (scene_document_get_height_view(&editor->document, &heights))
            (void)vertical_physics_reset(&editor->vertical_physics, camera,
                                         &editor->document.map, &heights);
    }
    for (i = 0U; i < editor->document.light_count &&
         i < (size_t)editor->runtime_world.num_lights; i++)
        editor->runtime_world.lights[i].intensity =
            entity_trigger_session_light_enabled(
                &editor->trigger_session, editor->document.lights[i].id)
            ? editor->document.lights[i].intensity : 0.0;
}

static bool editor_command_commit_runtime(
    UnifiedEditorState *editor,
    CommandResult result,
    size_t old_count,
    size_t old_cursor,
    DocumentStateId old_next_state
) {
    CommandExecutionContext context;
    if (result != CMD_RESULT_OK) return result == CMD_RESULT_NO_CHANGE;
    if (editor_refresh_runtime(editor)) return true;
    context = editor_command_context(editor);
    context.has_player_cell = false;
    (void)command_history_undo_checked(&editor->history, &editor->document, &context);
    editor->history.count = old_count;
    editor->history.cursor = old_cursor;
    editor->history.next_state_id = old_next_state;
    editor->last_command_result = CMD_RESULT_OUT_OF_MEMORY;
    editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    return false;
}

/* ---- Public lifecycle ------------------------------------------------ */

bool unified_editor_init(
    UnifiedEditorState *editor,
    AssetRegistry *assets
) {
    if (!editor || !assets) {
        return false;
    }

    memset(editor, 0, sizeof(*editor));
    scene_document_init(&editor->document);
    world_init(&editor->runtime_world);
    command_history_init(&editor->history, 1);
    map_catalog_init(&editor->map_catalog);
    vertical_physics_init(&editor->vertical_physics);
    flow_workspace_init(&editor->flow_workspace);
    flow_project_catalog_init(&editor->flow_project_catalog);
    ui_menu_workspace_init(&editor->ui_menu_workspace);
    editor->assets = assets;
    editor_reset_session_ui(editor);
    editor->active = true;
    return true;
}

void unified_editor_destroy(UnifiedEditorState *editor) {
    if (!editor) {
        return;
    }

    command_history_destroy(&editor->history);
    scene_document_destroy(&editor->document);
    world_clear(&editor->runtime_world);
    map_catalog_clear(&editor->map_catalog);
    free(editor->map_root);
    editor->map_root = NULL;
    free(editor->scene_root);
    editor->scene_root = NULL;
    free(editor->material_root);
    editor->material_root = NULL;
    free(editor->asset_root);
    editor->asset_root = NULL;
    free(editor->material_shortlist);
    editor->material_shortlist = NULL;
    editor->material_shortlist_count = 0U;
    editor->material_shortlist_capacity = 0U;
    free(editor->material_search_results);
    editor->material_search_results = NULL;
    editor->material_search_result_count = 0U;
    editor->material_search_result_capacity = 0U;
    free(editor->decal_shortlist);
    editor->decal_shortlist = NULL;
    editor->decal_shortlist_count = 0U;
    editor->decal_shortlist_capacity = 0U;
    sprite_document_destroy(&editor->sprite_document);
    editor->assets = NULL;
    flow_workspace_init(&editor->flow_workspace);
    ui_menu_workspace_clear(&editor->ui_menu_workspace);
    editor->active = false;
    editor_reset_session_ui(editor);
}

FlowWorkspaceResult unified_editor_open_flow_workspace(UnifiedEditorState *editor) {
    FlowDocument retained;
    char path[FLOW_PATH_CAPACITY];
    int written;
    if (!editor || !editor->active) return FLOW_WORKSPACE_INVALID_ARGUMENT;
    if (editor->flow_workspace.active) return FLOW_WORKSPACE_OK;
    editor->flow_inspector = true;
    editor->flow_inspector_index = 0U;
    if (editor->asset_root && flow_project_catalog_refresh(
            &editor->flow_project_catalog, editor->asset_root, editor->assets) !=
            FLOW_PROJECT_CATALOG_OK) {
        retained = editor->flow_workspace.document;
        editor->last_flow_result = FLOW_WORKSPACE_CATALOG_FAILED;
        (void)flow_workspace_open_document(&editor->flow_workspace, &retained);
        return editor->last_flow_result;
    }
    if (editor->flow_workspace.document.path[0] == '\0' && editor->asset_root) {
        written = snprintf(path, sizeof(path), "%s/game.flow", editor->asset_root);
        if (written < 0 || (size_t)written >= sizeof(path)) {
            editor->last_flow_result = FLOW_WORKSPACE_INVALID_ARGUMENT;
            return editor->last_flow_result;
        }
        if (access(path, F_OK) == 0) {
            editor->last_flow_result = flow_workspace_load(
                &editor->flow_workspace, path);
            if (editor->last_flow_result == FLOW_WORKSPACE_OK) {
                (void)flow_workspace_set_catalog(&editor->flow_workspace,
                    flow_project_catalog_reference(&editor->flow_project_catalog));
                return editor->last_flow_result;
            }
            retained = editor->flow_workspace.document;
            if (flow_workspace_open_document(&editor->flow_workspace, &retained) !=
                FLOW_WORKSPACE_OK) return editor->last_flow_result;
            (void)flow_workspace_set_catalog(&editor->flow_workspace,
                flow_project_catalog_reference(&editor->flow_project_catalog));
            return editor->last_flow_result;
        }
    }
    retained = editor->flow_workspace.document;
    editor->last_flow_result = flow_workspace_open_document(
        &editor->flow_workspace, &retained);
    if (editor->last_flow_result == FLOW_WORKSPACE_OK)
        (void)flow_workspace_set_catalog(&editor->flow_workspace,
            flow_project_catalog_reference(&editor->flow_project_catalog));
    return editor->last_flow_result;
}

FlowWorkspaceResult unified_editor_load_flow_workspace(UnifiedEditorState *editor,
                                                       const char *path) {
    if (!editor || !editor->active) return FLOW_WORKSPACE_INVALID_ARGUMENT;
    editor->last_flow_result = flow_workspace_load(&editor->flow_workspace, path);
    if (editor->last_flow_result == FLOW_WORKSPACE_OK) {
        editor->flow_inspector = true;
        editor->flow_inspector_index = 0U;
    }
    return editor->last_flow_result;
}

FlowWorkspaceResult unified_editor_save_flow_workspace_as(UnifiedEditorState *editor,
                                                          const char *path) {
    if (!editor || !editor->active) return FLOW_WORKSPACE_INVALID_ARGUMENT;
    editor->last_flow_result = flow_workspace_save_as(&editor->flow_workspace, path);
    return editor->last_flow_result;
}

UiMenuWorkspaceResult unified_editor_open_ui_menu_workspace(
    UnifiedEditorState *editor
) {
    if (!editor || !editor->active || !editor->asset_root)
        return UI_MENU_WORKSPACE_INVALID_ARGUMENT;
    if (editor->ui_menu_workspace.active) return UI_MENU_WORKSPACE_OK;
    editor->last_ui_menu_result = ui_menu_workspace_open(
        &editor->ui_menu_workspace, editor->asset_root);
    return editor->last_ui_menu_result;
}

bool unified_editor_set_material_root(UnifiedEditorState *editor,
                                      const char *material_root) {
    char *copy;
    if (!editor || !editor->active || !material_root || material_root[0] == '\0') {
        return false;
    }
    copy = editor_duplicate_string(material_root);
    if (!copy) return false;
    free(editor->material_root);
    editor->material_root = copy;
    return true;
}

bool unified_editor_set_asset_root(UnifiedEditorState *editor,
                                   const char *asset_root) {
    char *copy;
    if (!editor || !editor->active || !asset_root || asset_root[0] == '\0') {
        return false;
    }
    copy = editor_duplicate_string(asset_root);
    if (!copy) return false;
    free(editor->asset_root);
    editor->asset_root = copy;
    return true;
}

size_t unified_editor_material_shortlist_count(const UnifiedEditorState *editor) {
    return editor ? editor->material_shortlist_count : 0U;
}

MaterialId unified_editor_material_shortlist_at(const UnifiedEditorState *editor,
                                                size_t index) {
    if (!editor || index >= editor->material_shortlist_count) return 0;
    return editor->material_shortlist[index];
}

size_t unified_editor_decal_shortlist_count(const UnifiedEditorState *editor) {
    return editor ? editor->decal_shortlist_count : 0U;
}

uint16_t unified_editor_decal_shortlist_at(const UnifiedEditorState *editor,
                                           size_t index) {
    if (!editor || index >= editor->decal_shortlist_count) return 0U;
    return editor->decal_shortlist[index];
}

bool unified_editor_has_document(const UnifiedEditorState *editor) {
    const Map *map;
    if (!editor || !editor->active) return false;
    map = scene_document_get_map(&editor->document);
    return map && map->cells && map->width > 0 && map->height > 0;
}

void unified_editor_set_interface_viewport(UnifiedEditorState *editor,
                                           int columns, int rows) {
    if (!editor) return;
    /* A non-positive dimension means "unknown, assume the whole frame": the same thing the
       zeroed state means, so a caller that has no scale cannot accidentally hide the
       interface by reporting a region of no width. */
    editor->interface_columns = columns > 0 ? columns : 0;
    editor->interface_rows = rows > 0 ? rows : 0;
}

/* The columns of the frame the screen shows: what the application reported, or the whole
   frame when it reported nothing. Layout that must not be cropped is placed inside this. */
static int editor_interface_columns(const UnifiedEditorState *editor, const Grid *grid) {
    if (editor->interface_columns > 0 && editor->interface_columns < grid->width)
        return editor->interface_columns;
    return grid->width;
}

static int editor_interface_rows(const UnifiedEditorState *editor, const Grid *grid) {
    if (editor->interface_rows > 0 && editor->interface_rows < grid->height)
        return editor->interface_rows;
    return grid->height;
}

MapCatalogResult unified_editor_begin_map_open(
    UnifiedEditorState *editor,
    const char *map_root
) {
    const char *root;
    char *new_root = NULL;
    MapCatalogResult result;

    if (!editor || !editor->active) return MAP_CATALOG_INVALID_ARGUMENT;

    if (map_root) {
        if (map_root[0] == '\0') return MAP_CATALOG_INVALID_ARGUMENT;
        new_root = editor_duplicate_string(map_root);
        if (!new_root) {
            editor->last_catalog_result = MAP_CATALOG_OUT_OF_MEMORY;
            editor->status = EDITOR_STATUS_CATALOG_FAILED;
            editor->modal = EDITOR_MODAL_MAP_CHOOSER;
            return MAP_CATALOG_OUT_OF_MEMORY;
        }
        root = new_root;
    } else {
        root = editor->map_root;
    }

    editor->modal = EDITOR_MODAL_MAP_CHOOSER;
    editor->chooser_kind = EDITOR_CHOOSER_LEGACY_CURRENT;
    editor->dirty_open_choice = EDITOR_DIRTY_OPEN_CANCEL;
    if (!root) {
        editor->last_catalog_result = MAP_CATALOG_INVALID_ARGUMENT;
        editor->status = EDITOR_STATUS_CATALOG_FAILED;
        return MAP_CATALOG_INVALID_ARGUMENT;
    }

    result = map_catalog_refresh(&editor->map_catalog, root);
    editor->last_catalog_result = result;
    if (result != MAP_CATALOG_OK) {
        free(new_root);
        editor->status = EDITOR_STATUS_CATALOG_FAILED;
        return result;
    }

    if (new_root) {
        free(editor->map_root);
        editor->map_root = new_root;
        new_root = NULL;
    }

    if (editor->map_catalog.count == 0) {
        editor->map_chooser_index = 0;
    } else if (editor->map_chooser_index >= editor->map_catalog.count) {
        editor->map_chooser_index = editor->map_catalog.count - 1;
    }
    editor->status = EDITOR_STATUS_NONE;
    return MAP_CATALOG_OK;
}

static MapCatalogResult editor_begin_filtered_chooser(
    UnifiedEditorState *editor,
    const char *requested_root,
    char **stored_root,
    EditorChooserKind kind,
    bool native
) {
    const char *root;
    char *new_root = NULL;
    MapCatalogResult result;

    if (!editor || !editor->active || !stored_root) {
        return MAP_CATALOG_INVALID_ARGUMENT;
    }
    if (requested_root) {
        if (requested_root[0] == '\0') return MAP_CATALOG_INVALID_ARGUMENT;
        new_root = editor_duplicate_string(requested_root);
        if (!new_root) {
            editor->status = EDITOR_STATUS_CATALOG_FAILED;
            return MAP_CATALOG_OUT_OF_MEMORY;
        }
        root = new_root;
    } else {
        root = *stored_root;
    }
    if (!root) {
        free(new_root);
        editor->status = EDITOR_STATUS_CATALOG_FAILED;
        return MAP_CATALOG_INVALID_ARGUMENT;
    }
    result = native ? map_catalog_refresh_native(&editor->map_catalog, root)
                    : map_catalog_refresh(&editor->map_catalog, root);
    editor->last_catalog_result = result;
    if (result != MAP_CATALOG_OK) {
        free(new_root);
        editor->status = EDITOR_STATUS_CATALOG_FAILED;
        return result;
    }
    if (new_root) {
        free(*stored_root);
        *stored_root = new_root;
    }
    editor->chooser_kind = kind;
    editor->map_chooser_index = 0;
    editor->modal = EDITOR_MODAL_MAP_CHOOSER;
    editor->status = EDITOR_STATUS_NONE;
    return MAP_CATALOG_OK;
}

MapCatalogResult unified_editor_begin_native_open(UnifiedEditorState *editor,
                                                  const char *scene_root) {
    return editor_begin_filtered_chooser(editor, scene_root, &editor->scene_root,
                                         EDITOR_CHOOSER_NATIVE_OPEN, true);
}

MapCatalogResult unified_editor_begin_legacy_import(UnifiedEditorState *editor,
                                                    const char *map_root) {
    return editor_begin_filtered_chooser(editor, map_root, &editor->map_root,
                                         EDITOR_CHOOSER_LEGACY_IMPORT, false);
}

/* DEPRECATED — retained for the second removal pass after regression tests are
   added. The legacy-current open path now routes through
   unified_editor_import_legacy(), and F5 reload now uses editor_reload_document().
   This function is no longer reachable. */
SceneLoadResult unified_editor_load_scene(
    UnifiedEditorState *editor,
    const char *path
) {
    SceneDocument candidate_document;
    WorldState candidate_runtime;
    if (!editor || !path) {
        return SCENE_LOAD_FILE_NOT_FOUND;
    }

    /* Snapshot UI that must survive a failed load. */
    SelectionTarget prev_selection = editor->selection;
    EditorSelectionSet prev_selection_set = editor->selection_set;
    EditorHit prev_hover = editor->hover;
    EditorMode prev_mode = editor->mode;
    bool prev_inspector = editor->inspector_open;
    EditorInspectorKind prev_inspector_kind = editor->inspector_kind;
    EditorLightField prev_light_field = editor->light_field;
    EditorModal prev_modal = editor->modal;

    scene_document_init(&candidate_document);
    world_init(&candidate_runtime);
    SceneLoadResult result = scene_document_load(&candidate_document, path);
    editor->last_load_result = result;

    if (result != SCENE_LOAD_OK) {
        scene_document_destroy(&candidate_document);
        world_clear(&candidate_runtime);
        editor->status = EDITOR_STATUS_LOAD_FAILED;
        editor->selection = prev_selection;
        editor->selection_set = prev_selection_set;
        editor->hover = prev_hover;
        editor->mode = prev_mode;
        editor->inspector_open = prev_inspector;
        editor->inspector_kind = prev_inspector_kind;
        editor->light_field = prev_light_field;
        editor->modal = prev_modal;
        return result;
    }

    if (scene_document_build_runtime_world(&candidate_document, editor->assets,
                                           &candidate_runtime) !=
        SCENE_RUNTIME_BUILD_OK) {
        scene_document_destroy(&candidate_document);
        world_clear(&candidate_runtime);
        editor->status = EDITOR_STATUS_LOAD_FAILED;
        return SCENE_LOAD_VALIDATION_FAILED;
    }

    scene_document_destroy(&editor->document);
    world_clear(&editor->runtime_world);
    editor->document = candidate_document;
    editor->runtime_world = candidate_runtime;
    vertical_physics_init(&editor->vertical_physics);

    command_history_destroy(&editor->history);
    command_history_init(&editor->history, editor->document.current_state);
    editor_clear_selection(editor);
    editor->inspector_open = false;
    editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    editor->modal = EDITOR_MODAL_NONE;
    editor->status = EDITOR_STATUS_NONE;
    editor->request_exit_to_main_menu = false;
    editor->exit_choice = EDITOR_EXIT_RESUME;
    editor->material_picker_index = 0;
    editor->highlighted_material = 0;
    if (!editor_rebuild_asset_shortlists(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    }
    return SCENE_LOAD_OK;
}

typedef SceneLoadResult (*EditorDocumentLoadFn)(SceneDocument *, const char *,
                                                SceneDiagnostic *);

static SceneLoadResult editor_replace_document(UnifiedEditorState *editor,
                                               const char *path,
                                               EditorDocumentLoadFn load) {
    SceneDocument candidate_document;
    WorldState candidate_runtime;
    SceneDiagnostic diagnostic;
    SceneLoadResult result;
    if (!editor || !editor->active || !path || !load) {
        return SCENE_LOAD_VALIDATION_FAILED;
    }
    scene_document_init(&candidate_document);
    world_init(&candidate_runtime);
    result = load(&candidate_document, path, &diagnostic);
    editor->last_load_result = result;
    if (result != SCENE_LOAD_OK ||
        scene_document_build_runtime_world(&candidate_document, editor->assets,
                                           &candidate_runtime) !=
            SCENE_RUNTIME_BUILD_OK) {
        scene_document_destroy(&candidate_document);
        world_clear(&candidate_runtime);
        editor->status = EDITOR_STATUS_LOAD_FAILED;
        return result == SCENE_LOAD_OK ? SCENE_LOAD_VALIDATION_FAILED : result;
    }
    scene_document_destroy(&editor->document);
    world_clear(&editor->runtime_world);
    editor->document = candidate_document;
    editor->runtime_world = candidate_runtime;
    vertical_physics_init(&editor->vertical_physics);
    command_history_destroy(&editor->history);
    command_history_init(&editor->history, editor->document.current_state);
    editor_clear_selection(editor);
    editor->inspector_open = false;
    editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    editor->modal = EDITOR_MODAL_NONE;
    editor->status = scene_document_is_repair_required(&editor->document)
                         ? EDITOR_STATUS_REPAIR_REQUIRED : EDITOR_STATUS_NONE;
    if (!editor_rebuild_asset_shortlists(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    }
    return SCENE_LOAD_OK;
}

SceneLoadResult unified_editor_open_native(UnifiedEditorState *editor,
                                           const char *path) {
    SceneDocument candidate_document;
    WorldState candidate_runtime;
    SceneDiagnostic diagnostic;
    SceneLoadResult result;
    if (!editor || !editor->active || !path) return SCENE_LOAD_VALIDATION_FAILED;
    scene_document_init(&candidate_document);
    world_init(&candidate_runtime);
    result = scene_document_load_native_with_assets(&candidate_document, path,
                                                    editor->assets, &diagnostic);
    if (result != SCENE_LOAD_OK ||
        scene_document_build_runtime_world(&candidate_document, editor->assets,
                                           &candidate_runtime) !=
            SCENE_RUNTIME_BUILD_OK) {
        scene_document_destroy(&candidate_document);
        world_clear(&candidate_runtime);
        editor->last_load_result = result;
        editor->status = EDITOR_STATUS_LOAD_FAILED;
        return result == SCENE_LOAD_OK ? SCENE_LOAD_VALIDATION_FAILED : result;
    }
    scene_document_destroy(&editor->document);
    world_clear(&editor->runtime_world);
    editor->document = candidate_document;
    editor->runtime_world = candidate_runtime;
    vertical_physics_init(&editor->vertical_physics);
    command_history_destroy(&editor->history);
    command_history_init(&editor->history, editor->document.current_state);
    editor_clear_selection(editor);
    editor->inspector_open = false;
    editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    editor->modal = EDITOR_MODAL_NONE;
    editor->last_load_result = SCENE_LOAD_OK;
    editor->status = scene_document_is_repair_required(&editor->document)
                         ? EDITOR_STATUS_REPAIR_REQUIRED : EDITOR_STATUS_NONE;
    if (!editor_rebuild_asset_shortlists(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    }
    return SCENE_LOAD_OK;
}

SceneLoadResult unified_editor_import_legacy(UnifiedEditorState *editor,
                                             const char *path) {
    return editor_replace_document(editor, path, scene_document_import_legacy);
}

/* Shared tail of every "replace the document with a brand new one" operation. The candidates
   are already built, migrated and validated; this swaps them in and resets all per-document
   editor state. It consumes both candidates: on return they are reinitialised to empty, so the
   caller owns them again and may destroy them (which is then a no-op). Keeping this in one place
   is what stops New and New-generated drifting apart in their post-commit state. */
static void editor_adopt_new_document(UnifiedEditorState *editor,
                                      SceneDocument *new_document,
                                      WorldState *new_runtime) {
    scene_document_destroy(&editor->document);
    world_clear(&editor->runtime_world);
    editor->document = *new_document;
    editor->runtime_world = *new_runtime;
    scene_document_init(new_document);
    world_init(new_runtime);
    vertical_physics_init(&editor->vertical_physics);
    command_history_destroy(&editor->history);
    command_history_init(&editor->history, editor->document.current_state);
    editor_clear_selection(editor);
    editor->inspector_open = false;
    editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    editor->modal = EDITOR_MODAL_NONE;
    editor->status = EDITOR_STATUS_NONE;
    if (!editor_rebuild_asset_shortlists(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    }
}

SceneLoadResult unified_editor_new_scene(UnifiedEditorState *editor) {
    SceneDocument candidate_document;
    WorldState candidate_runtime;
    SceneLoadResult result;
    if (!editor || !editor->active) return SCENE_LOAD_VALIDATION_FAILED;
    scene_document_init(&candidate_document);
    world_init(&candidate_runtime);
    result = scene_document_create_new(&candidate_document);
    if (result != SCENE_LOAD_OK ||
        scene_document_build_runtime_world(&candidate_document, editor->assets,
                                           &candidate_runtime) !=
            SCENE_RUNTIME_BUILD_OK) {
        scene_document_destroy(&candidate_document);
        world_clear(&candidate_runtime);
        editor->status = EDITOR_STATUS_LOAD_FAILED;
        return result == SCENE_LOAD_OK ? SCENE_LOAD_VALIDATION_FAILED : result;
    }
    editor_adopt_new_document(editor, &candidate_document, &candidate_runtime);
    scene_document_destroy(&candidate_document);
    world_clear(&candidate_runtime);
    return SCENE_LOAD_OK;
}

SceneLoadResult unified_editor_new_generated_scene(
    UnifiedEditorState *editor, const MapgenParameters *parameters) {
    SceneDocument candidate_document;
    WorldState candidate_runtime;
    SceneLoadResult result;
    Map *map;
    if (!editor || !editor->active || !parameters)
        return SCENE_LOAD_VALIDATION_FAILED;
    /* Validate before allocating: a bad request must not cost an allocation. */
    if (!mapgen_parameters_valid(parameters)) return SCENE_LOAD_VALIDATION_FAILED;
    scene_document_init(&candidate_document);
    world_init(&candidate_runtime);
    map = map_create(parameters->width, parameters->height);
    if (!map) {
        scene_document_destroy(&candidate_document);
        world_clear(&candidate_runtime);
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
        return SCENE_LOAD_OUT_OF_MEMORY;
    }
    if (!mapgen_generate(parameters, map, NULL)) {
        map_destroy(map);
        scene_document_destroy(&candidate_document);
        world_clear(&candidate_runtime);
        editor->status = EDITOR_STATUS_LOAD_FAILED;
        return SCENE_LOAD_VALIDATION_FAILED;
    }
    /* adopt takes ownership of the map whatever it returns. */
    result = scene_document_adopt_map(&candidate_document, map, NULL);
    if (result != SCENE_LOAD_OK ||
        scene_document_build_runtime_world(&candidate_document, editor->assets,
                                           &candidate_runtime) !=
            SCENE_RUNTIME_BUILD_OK) {
        scene_document_destroy(&candidate_document);
        world_clear(&candidate_runtime);
        editor->status = EDITOR_STATUS_LOAD_FAILED;
        return result == SCENE_LOAD_OK ? SCENE_LOAD_VALIDATION_FAILED : result;
    }
    editor_adopt_new_document(editor, &candidate_document, &candidate_runtime);
    scene_document_destroy(&candidate_document);
    world_clear(&candidate_runtime);
    return SCENE_LOAD_OK;
}


/* ---- Mutation wrappers (Phase 5) ------------------------------------- */

CommandResult unified_editor_set_wall_material(
    UnifiedEditorState *editor,
    MaterialId material
) {
    EditorMutationRequest request;
    CommandResult result;

    if (!editor || !editor->active || !editor->assets) {
        return CMD_RESULT_INVALID_TARGET;
    }

    if (editor->selection.type != SELECTION_WALL_FACE) {
        editor->status = EDITOR_STATUS_INVALID_SELECTION;
        editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        return CMD_RESULT_INVALID_TARGET;
    }

    if (!material_id_is_loaded(editor->assets, (int)material)) {
        editor->status = EDITOR_STATUS_INVALID_MATERIAL;
        editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        return CMD_RESULT_INVALID_TARGET;
    }

    {
        const Map *map = scene_document_get_map(&editor->document);
        if (!editor_selection_is_valid_for_map(editor->selection, map)) {
            editor->status = EDITOR_STATUS_INVALID_SELECTION;
            editor->last_command_result = CMD_RESULT_INVALID_TARGET;
            return CMD_RESULT_INVALID_TARGET;
        }
    }

    if (!editor_domain_make_wall_material_request(
            editor->selection, material, &request)) {
        editor->status = EDITOR_STATUS_INVALID_SELECTION;
        editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        return CMD_RESULT_INVALID_TARGET;
    }
    {
        CommandExecutionContext context = editor_command_context(editor);
        result = command_history_execute_group_checked(
            &editor->history, &editor->document, &request, 1U, &context);
    }

    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if ((result == CMD_RESULT_OK || result == CMD_RESULT_NO_CHANGE) &&
        (!editor_shortlist_add(editor, material))) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    } else if (result == CMD_RESULT_OK || result == CMD_RESULT_NO_CHANGE) {
        editor_sort_shortlist(editor);
        if (!editor_rebuild_search_results(editor)) {
            editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
        }
    }

    /* Only the deprecated legacy writer is limited to one decimal digit. */
    if ((result == CMD_RESULT_OK || result == CMD_RESULT_NO_CHANGE) &&
        material > 9 &&
        editor_document_has_unsaveable_material(&editor->document)) {
        editor->status = EDITOR_STATUS_UNSAVABLE_MATERIAL_ID;
    }

    return result;
}

CommandResult unified_editor_set_surface_material(
    UnifiedEditorState *editor,
    int map_x,
    int map_y,
    SceneSurfaceKind surface,
    MaterialId material
) {
    CommandExecutionContext context;
    CommandResult result;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    context = editor_command_context(editor);
    result = command_history_set_surface_material(
        &editor->history, &editor->document, map_x, map_y,
        surface, material, &context);
    editor_map_command_result(editor, result);
    if ((result == CMD_RESULT_OK || result == CMD_RESULT_NO_CHANGE) &&
        !editor_shortlist_add(editor, material)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    } else if (result == CMD_RESULT_OK || result == CMD_RESULT_NO_CHANGE) {
        editor_sort_shortlist(editor);
        if (!editor_rebuild_search_results(editor)) {
            editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
        }
    }
    return result;
}

static CommandResult editor_execute_vertical_request(
    UnifiedEditorState *editor, const EditorMutationRequest *request
) {
    CommandExecutionContext context;
    CommandResult result;
    if (!editor || !request) return CMD_RESULT_INVALID_TARGET;
    context = editor_command_context(editor);
    result = command_history_execute_group_checked(
        &editor->history, &editor->document, request, 1U, &context);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK) vertical_physics_init(&editor->vertical_physics);
    return result;
}

static CommandResult editor_execute_selection_group(
    UnifiedEditorState *editor, const EditorMutationRequest *requests,
    size_t request_count, bool refresh_runtime, bool clear_after
);

CommandResult unified_editor_step_selected_height(
    UnifiedEditorState *editor, int direction
) {
    EditorMutationRequest requests[EDITOR_SELECTION_SET_CAPACITY];
    size_t count;
    size_t i;
    CommandResult result;
    if (!editor) return CMD_RESULT_INVALID_TARGET;
    count = editor->selection_set.count > 0U ? editor->selection_set.count : 1U;
    if (count > EDITOR_SELECTION_SET_CAPACITY) return CMD_RESULT_INVALID_TARGET;
    for (i = 0U; i < count; i++) {
        SelectionTarget target = editor->selection_set.count > 0U
            ? editor->selection_set.members[i] : editor->selection;
        if (!editor_domain_make_height_step_request(
                &editor->document, target, direction, &requests[i]))
            return CMD_RESULT_INVALID_TARGET;
    }
    result = editor_execute_selection_group(editor, requests, count, false, false);
    if (result == CMD_RESULT_OK) vertical_physics_init(&editor->vertical_physics);
    return result;
}

CommandResult unified_editor_toggle_selected_surface_presence(UnifiedEditorState *editor) {
    EditorMutationRequest requests[EDITOR_SELECTION_SET_CAPACITY];
    size_t count;
    size_t i;
    CommandResult result;
    if (!editor) return CMD_RESULT_INVALID_TARGET;
    count = editor->selection_set.count > 0U ? editor->selection_set.count : 1U;
    if (count > EDITOR_SELECTION_SET_CAPACITY) return CMD_RESULT_INVALID_TARGET;
    for (i = 0U; i < count; i++) {
        SelectionTarget target = editor->selection_set.count > 0U
            ? editor->selection_set.members[i] : editor->selection;
        if (!editor_domain_make_surface_presence_request(
                &editor->document, target, &requests[i]))
            return CMD_RESULT_INVALID_TARGET;
    }
    result = editor_execute_selection_group(editor, requests, count, false, false);
    if (result == CMD_RESULT_OK) vertical_physics_init(&editor->vertical_physics);
    return result;
}

CommandResult unified_editor_step_selected_gravity_direction(
    UnifiedEditorState *editor, int direction
) {
    EditorMutationRequest request;
    if (!editor || !editor_domain_make_gravity_direction_step_request(
            &editor->document, editor->selection, direction, &request))
        return CMD_RESULT_INVALID_TARGET;
    return editor_execute_vertical_request(editor, &request);
}

CommandResult unified_editor_step_selected_gravity_scale(
    UnifiedEditorState *editor, int direction
) {
    EditorMutationRequest request;
    if (!editor || !editor_domain_make_gravity_scale_step_request(
            &editor->document, editor->selection, direction, &request))
        return CMD_RESULT_INVALID_TARGET;
    return editor_execute_vertical_request(editor, &request);
}

CommandResult unified_editor_step_movement_parameter(
    UnifiedEditorState *editor, EditorMovementField field, int direction
) {
    EditorMutationRequest request;
    if (!editor || !editor_domain_make_movement_step_request(
            &editor->document, field, direction, &request))
        return CMD_RESULT_INVALID_TARGET;
    return editor_execute_vertical_request(editor, &request);
}

static CommandResult editor_execute_optical_request(
    UnifiedEditorState *editor, const EditorMutationRequest *request
) {
    CommandResult result;
    if (!editor || !editor->active || !request) return CMD_RESULT_INVALID_TARGET;
    result = command_history_execute_group(
        &editor->history, &editor->document, request, 1U);
    editor_map_command_result(editor, result);
    return result;
}

CommandResult unified_editor_step_selected_optical(
    UnifiedEditorState *editor, int direction
) {
    EditorMutationRequest request;
    if (!editor || !editor_domain_make_optical_step_request(
            &editor->document, editor->selection, editor->optical_scope,
            editor->optical_field, direction, &request))
        return CMD_RESULT_INVALID_TARGET;
    return editor_execute_optical_request(editor, &request);
}

CommandResult unified_editor_toggle_selected_optical_inherit(
    UnifiedEditorState *editor
) {
    EditorMutationRequest request;
    if (!editor || !editor_domain_make_optical_inherit_toggle_request(
            &editor->document, editor->selection, editor->optical_scope,
            editor->optical_field, &request)) return CMD_RESULT_INVALID_TARGET;
    return editor_execute_optical_request(editor, &request);
}

CommandResult unified_editor_step_selected_transparency(
    UnifiedEditorState *editor, int direction
) {
    EditorMutationRequest request;
    if (!editor || !editor_domain_make_transparency_step_request(
            &editor->document, editor->selection, editor->optical_scope,
            direction, &request)) return CMD_RESULT_INVALID_TARGET;
    return editor_execute_optical_request(editor, &request);
}

CommandResult unified_editor_clear_selected_transparency_override(
    UnifiedEditorState *editor
) {
    EditorMutationRequest request;
    if (!editor || !editor_domain_make_transparency_inherit_request(
            &editor->document, editor->selection, editor->optical_scope,
            &request)) return CMD_RESULT_INVALID_TARGET;
    return editor_execute_optical_request(editor, &request);
}

void unified_editor_toggle_optical_scope(UnifiedEditorState *editor) {
    if (!editor) return;
    editor->optical_scope = editor->optical_scope == EDITOR_OPTICAL_SCOPE_CELL
        ? EDITOR_OPTICAL_SCOPE_MATERIAL : EDITOR_OPTICAL_SCOPE_CELL;
}

static CommandResult editor_execute_selection_group(
    UnifiedEditorState *editor, const EditorMutationRequest *requests,
    size_t request_count, bool refresh_runtime, bool clear_after
) {
    CommandExecutionContext context;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || request_count == 0U) return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    context = editor_command_context(editor);
    result = command_history_execute_group_checked(
        &editor->history, &editor->document, requests, request_count, &context);
    editor_map_command_result(editor, result);
    if (refresh_runtime && result == CMD_RESULT_OK &&
        !editor_command_commit_runtime(editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    if (result == CMD_RESULT_OK && clear_after) {
        editor_clear_selection(editor);
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    }
    return result;
}

CommandResult unified_editor_apply_material_to_selection(
    UnifiedEditorState *editor, MaterialId material
) {
    EditorMutationRequest requests[EDITOR_SELECTION_SET_CAPACITY];
    size_t i;
    if (!editor || !editor->active || editor->selection_set.count == 0U ||
        !material_id_is_loaded(editor->assets, material))
        return CMD_RESULT_INVALID_TARGET;
    for (i = 0U; i < editor->selection_set.count; i++)
        if (!editor_domain_make_surface_material_request(
                editor->selection_set.members[i], material, &requests[i]))
            return CMD_RESULT_INVALID_TARGET;
    return editor_execute_selection_group(
        editor, requests, editor->selection_set.count, false, false);
}

CommandResult unified_editor_apply_construction_to_selection(
    UnifiedEditorState *editor
) {
    EditorMutationRequest requests[EDITOR_SELECTION_SET_CAPACITY];
    size_t i;
    if (!editor || !editor->active || editor->selection_set.count == 0U)
        return CMD_RESULT_INVALID_TARGET;
    for (i = 0U; i < editor->selection_set.count; i++) {
        SelectionTarget target = editor->selection_set.members[i];
        if (!editor_domain_make_construction_request(target, &requests[i]))
            return CMD_RESULT_INVALID_TARGET;
        if (target.type == SELECTION_WALL_FACE &&
            (target.value.wall_face.map_x == editor->document.map.width - 1 ||
             target.value.wall_face.map_y == editor->document.map.height - 1)) {
            editor_map_command_result(editor, CMD_RESULT_RESIZE_BLOCKED);
            return CMD_RESULT_RESIZE_BLOCKED;
        }
    }
    return editor_execute_selection_group(
        editor, requests, editor->selection_set.count, true, true);
}

CommandResult unified_editor_set_ambient_intensity(
    UnifiedEditorState *editor,
    double intensity
) {
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_set_ambient_intensity(
        &editor->history, &editor->document, intensity);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next)) {
        return CMD_RESULT_OUT_OF_MEMORY;
    }
    return result;
}

static CommandResult editor_set_wall_occupancy(
    UnifiedEditorState *editor,
    int map_x,
    int map_y,
    bool occupied
) {
    CommandExecutionContext context;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    context = editor_command_context(editor);
    result = occupied
        ? command_history_place_wall(
            &editor->history, &editor->document, map_x, map_y, &context)
        : command_history_remove_wall(
            &editor->history, &editor->document, map_x, map_y, &context);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next)) {
        return CMD_RESULT_OUT_OF_MEMORY;
    }
    if (result == CMD_RESULT_OK) {
        editor_clear_selection(editor);
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    }
    return result;
}

CommandResult unified_editor_place_wall(
    UnifiedEditorState *editor, int map_x, int map_y
) {
    return editor_set_wall_occupancy(editor, map_x, map_y, true);
}

CommandResult unified_editor_remove_wall(
    UnifiedEditorState *editor, int map_x, int map_y
) {
    return editor_set_wall_occupancy(editor, map_x, map_y, false);
}

static bool editor_compute_light_placement_cell(
    const UnifiedEditorState *editor,
    int *out_map_x,
    int *out_map_y
) {
    const EditorHit *hover;
    const Map *map;
    if (!editor || !out_map_x || !out_map_y) return false;
    hover = &editor->hover;
    if (!hover->valid) return false;
    map = scene_document_get_map(&editor->document);
    if (!map) return false;
    if (hover->target.type == SELECTION_FLOOR ||
        hover->target.type == SELECTION_CEILING) {
        *out_map_x = hover->target.value.horizontal.map_x;
        *out_map_y = hover->target.value.horizontal.map_y;
        return map_in_bounds(map, *out_map_x, *out_map_y);
    }
    if (hover->target.type == SELECTION_WALL_FACE) {
        const WallFaceRef *wf = &hover->target.value.wall_face;
        int x = wf->map_x;
        int y = wf->map_y;
        switch (wf->face) {
            case WALL_FACE_NORTH: y--; break;
            case WALL_FACE_SOUTH: y++; break;
            case WALL_FACE_EAST:  x++; break;
            case WALL_FACE_WEST:  x--; break;
        }
        if (map_in_bounds(map, x, y)) {
            *out_map_x = x;
            *out_map_y = y;
            return true;
        }
        return false;
    }
    return false;
}

CommandResult unified_editor_place_light(UnifiedEditorState *editor) {
    int map_x;
    int map_y;
    SceneLight prototype;
    SceneInstanceId new_id = SCENE_INSTANCE_ID_INVALID;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    SceneInstanceId old_next_instance;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    if (!editor_compute_light_placement_cell(editor, &map_x, &map_y)) {
        editor->status = EDITOR_STATUS_INVALID_SELECTION;
        editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        return CMD_RESULT_INVALID_TARGET;
    }
    memset(&prototype, 0, sizeof(prototype));
    prototype.x = (double)map_x + 0.5;
    prototype.y = (double)map_y + 0.5;
    prototype.red = 255;
    prototype.green = 255;
    prototype.blue = 255;
    prototype.alpha = 255;
    prototype.intensity = 1.0;
    prototype.radius = 5.0;
    scene_light_set_point_defaults(&prototype);
    prototype.falloff = config_get()->light_falloff_default;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    old_next_instance = editor->document.next_instance_id;
    result = command_history_insert_light(
        &editor->history, &editor->document, &prototype, &new_id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next)) {
        editor->document.next_instance_id = old_next_instance;
        return CMD_RESULT_OUT_OF_MEMORY;
    }
    if (result == CMD_RESULT_OK) {
        editor->selection.type = SELECTION_LIGHT;
        editor->selection.value.light.id = new_id;
        editor_reset_selection_set(editor);
        editor->inspector_open = true;
        editor->inspector_kind = EDITOR_INSPECTOR_LIGHT;
        editor->light_field = EDITOR_LIGHT_FIELD_X;
        editor_cancel_light_value_edit(editor);
    }
    return result;
}

CommandResult unified_editor_remove_light(
    UnifiedEditorState *editor,
    SceneInstanceId id
) {
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_remove_light(
        &editor->history, &editor->document, id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    if (result == CMD_RESULT_OK) {
        editor_clear_selection(editor);
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    }
    return result;
}

static bool editor_target_decal_surface(
    const UnifiedEditorState *editor, SelectionTarget selection,
    SceneDecalSurface *out_surface,
    int *out_map_x,
    int *out_map_y,
    int *out_side,
    double *out_rotation
) {
    if (!editor || !out_surface || !out_map_x || !out_map_y || !out_side ||
        !out_rotation) return false;
    if (selection.type == SELECTION_FLOOR ||
        selection.type == SELECTION_CEILING) {
        *out_surface = selection.type == SELECTION_FLOOR
            ? SCENE_DECAL_SURFACE_FLOOR : SCENE_DECAL_SURFACE_CEILING;
        *out_map_x = selection.value.horizontal.map_x;
        *out_map_y = selection.value.horizontal.map_y;
        *out_side = 0;
        *out_rotation = 0.0;
        return map_in_bounds(&editor->document.map, *out_map_x, *out_map_y);
    }
    if (selection.type == SELECTION_WALL_FACE) {
        const WallFaceRef *face = &selection.value.wall_face;
        *out_surface = SCENE_DECAL_SURFACE_WALL;
        *out_map_x = face->map_x;
        *out_map_y = face->map_y;
        if (face->face == WALL_FACE_EAST) {
            *out_side = 0; *out_rotation = 0.0;
        } else if (face->face == WALL_FACE_WEST) {
            *out_map_x -= 1; *out_side = 0; *out_rotation = PI;
        } else if (face->face == WALL_FACE_SOUTH) {
            *out_side = 1; *out_rotation = PI * 0.5;
        } else {
            *out_map_y -= 1; *out_side = 1; *out_rotation = -PI * 0.5;
        }
        return map_in_bounds(&editor->document.map, *out_map_x, *out_map_y);
    }
    return false;
}

static bool editor_selected_decal_surface(
    const UnifiedEditorState *editor, SceneDecalSurface *out_surface,
    int *out_map_x, int *out_map_y, int *out_side, double *out_rotation
) {
    if (!editor) return false;
    return editor_target_decal_surface(
        editor, editor->selection, out_surface, out_map_x, out_map_y,
        out_side, out_rotation);
}

static bool editor_decal_matches_surface_selection(
    const UnifiedEditorState *editor, const SceneDecalInstance *decal
) {
    SceneDecalSurface surface;
    int map_x;
    int map_y;
    int side;
    double rotation;
    if (!decal || !editor_selected_decal_surface(
            editor, &surface, &map_x, &map_y, &side, &rotation)) return false;
    (void)rotation;
    if (decal->surface != surface) return false;
    if (surface == SCENE_DECAL_SURFACE_WALL)
        return decal->map_x == map_x && decal->map_y == map_y &&
            decal->side == side && fabs(decal->rotation - rotation) < 0.000001;
    return (int)floor(decal->x) == map_x && (int)floor(decal->y) == map_y;
}

static size_t editor_surface_decal_count(const UnifiedEditorState *editor) {
    size_t count = 0U;
    if (!editor) return 0U;
    for (size_t i = 0U; i < editor->document.decal_count; i++)
        if (editor_decal_matches_surface_selection(editor, &editor->document.decals[i]))
            count++;
    return count;
}

static const SceneDecalInstance *editor_surface_decal_at(
    const UnifiedEditorState *editor, size_t match_index
) {
    if (!editor) return NULL;
    for (size_t i = 0U; i < editor->document.decal_count; i++) {
        if (!editor_decal_matches_surface_selection(editor, &editor->document.decals[i]))
            continue;
        if (match_index == 0U) return &editor->document.decals[i];
        match_index--;
    }
    return NULL;
}

static bool editor_create_empty_decal_pattern(UnifiedEditorState *editor) {
    DecalDocument document;
    AssetRefreshResult refresh;
    char directory[1024];
    uint16_t id;
    if (!editor || !editor->asset_root ||
        snprintf(directory, sizeof(directory), "%s/decals", editor->asset_root) >=
            (int)sizeof(directory)) return false;
    decal_document_init(&document);
    if (decal_document_create(
            &document, editor->assets, editor->decal_create_cols,
            editor->decal_create_rows) != DECAL_DOCUMENT_OK) {
        decal_document_destroy(&document);
        editor->status = EDITOR_STATUS_INVALID_DECAL;
        return false;
    }
    id = document.value.id;
    refresh = asset_refresh_save_decal_as(
        &document, editor->assets, &editor->document, directory,
        editor->asset_root, &editor->last_scene_diagnostic);
    decal_document_destroy(&document);
    if (refresh != ASSET_REFRESH_OK) {
        editor->status = refresh == ASSET_REFRESH_OUT_OF_MEMORY
            ? EDITOR_STATUS_OUT_OF_MEMORY : EDITOR_STATUS_SAVE_FAILED;
        return false;
    }
    if (!editor_rebuild_asset_shortlists(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
        return false;
    }
    return (editor->selection_set.count > 1U
        ? unified_editor_place_decal_on_selection(editor, id, 1.0, 1.0)
        : unified_editor_place_decal(editor, id, 1.0, 1.0)) == CMD_RESULT_OK;
}

CommandResult unified_editor_place_decal(
    UnifiedEditorState *editor, uint16_t asset_id, double width, double height
) {
    SceneDecalInstance prototype;
    SceneDecalSurface surface;
    SceneInstanceId new_id = SCENE_INSTANCE_ID_INVALID;
    SceneInstanceId old_next_instance;
    int map_x;
    int map_y;
    int side;
    double rotation;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active ||
        !asset_registry_get_decal_pattern(editor->assets, asset_id) ||
        !isfinite(width) || !isfinite(height) || width <= 0.0 || height <= 0.0 ||
        !editor_selected_decal_surface(
            editor, &surface, &map_x, &map_y, &side, &rotation)) {
        if (editor) editor_map_command_result(editor, CMD_RESULT_INVALID_TARGET);
        return CMD_RESULT_INVALID_TARGET;
    }
    memset(&prototype, 0, sizeof(prototype));
    prototype.asset.kind = SCENE_ASSET_KIND_DECAL_PATTERN;
    prototype.asset.id = asset_id;
    prototype.surface = surface;
    prototype.width = width;
    prototype.height = height;
    prototype.depth = 0.1;
    prototype.rotation = rotation;
    if (surface == SCENE_DECAL_SURFACE_WALL) {
        prototype.map_x = map_x;
        prototype.map_y = map_y;
        prototype.side = side;
        prototype.u = width < 1.0 ? (1.0 - width) * 0.5 : 0.0;
        prototype.v = height < 1.0 ? (1.0 - height) * 0.5 : 0.0;
    } else {
        prototype.x = (double)map_x + 0.5;
        prototype.y = (double)map_y + 0.5;
        prototype.z = surface == SCENE_DECAL_SURFACE_CEILING ? 1.0 : 0.0;
    }
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    old_next_instance = editor->document.next_instance_id;
    result = command_history_insert_decal(
        &editor->history, &editor->document, &prototype, &new_id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next)) {
        editor->document.next_instance_id = old_next_instance;
        return CMD_RESULT_OUT_OF_MEMORY;
    }
    if (result == CMD_RESULT_OK) {
        editor->selection.type = SELECTION_DECAL;
        editor->selection.value.decal.id = new_id;
        editor_reset_selection_set(editor);
        editor->inspector_open = true;
        editor->inspector_kind = EDITOR_INSPECTOR_DECAL;
        editor->decal_field = EDITOR_DECAL_FIELD_POSITION_U;
        editor->decal_menu_open = false;
        editor_cancel_light_value_edit(editor);
        (void)editor_rebuild_decal_shortlist(editor);
    }
    return result;
}

CommandResult unified_editor_place_decal_on_selection(
    UnifiedEditorState *editor, uint16_t asset_id, double width, double height
) {
    SceneDecalInstance prototypes[EDITOR_SELECTION_SET_CAPACITY];
    SceneInstanceId old_next_instance;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    CommandResult result;
    size_t i;
    if (!editor || !editor->active || editor->selection_set.count == 0U ||
        !asset_registry_get_decal_pattern(editor->assets, asset_id) ||
        !isfinite(width) || !isfinite(height) || width <= 0.0 || height <= 0.0)
        return CMD_RESULT_INVALID_TARGET;
    for (i = 0U; i < editor->selection_set.count; i++) {
        SceneDecalSurface surface;
        int map_x, map_y, side;
        double rotation;
        SceneDecalInstance *prototype = &prototypes[i];
        if (!editor_target_decal_surface(
                editor, editor->selection_set.members[i], &surface,
                &map_x, &map_y, &side, &rotation)) return CMD_RESULT_INVALID_TARGET;
        memset(prototype, 0, sizeof(*prototype));
        prototype->asset.kind = SCENE_ASSET_KIND_DECAL_PATTERN;
        prototype->asset.id = asset_id;
        prototype->surface = surface;
        prototype->width = width;
        prototype->height = height;
        prototype->depth = 0.1;
        prototype->rotation = rotation;
        if (surface == SCENE_DECAL_SURFACE_WALL) {
            prototype->map_x = map_x;
            prototype->map_y = map_y;
            prototype->side = side;
            prototype->u = width < 1.0 ? (1.0 - width) * 0.5 : 0.0;
            prototype->v = height < 1.0 ? (1.0 - height) * 0.5 : 0.0;
        } else {
            prototype->x = (double)map_x + 0.5;
            prototype->y = (double)map_y + 0.5;
            prototype->z = surface == SCENE_DECAL_SURFACE_CEILING ? 1.0 : 0.0;
        }
    }
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    old_next_instance = editor->document.next_instance_id;
    result = command_history_insert_decals(
        &editor->history, &editor->document, prototypes, editor->selection_set.count);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next)) {
        editor->document.next_instance_id = old_next_instance;
        return CMD_RESULT_OUT_OF_MEMORY;
    }
    if (result == CMD_RESULT_OK) {
        editor->decal_menu_open = false;
        (void)editor_rebuild_decal_shortlist(editor);
    }
    return result;
}

CommandResult unified_editor_remove_decal(
    UnifiedEditorState *editor, SceneInstanceId id
) {
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_remove_decal(&editor->history, &editor->document, id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    if (result == CMD_RESULT_OK) {
        editor_clear_selection(editor);
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
        (void)editor_rebuild_decal_shortlist(editor);
    }
    return result;
}

CommandResult unified_editor_step_decal_field(
    UnifiedEditorState *editor, EditorDecalField field, int direction
) {
    EditorMutationRequest request;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active ||
        !editor_domain_make_decal_step_request(
            &editor->document, editor->selection, field, direction, &request)) {
        if (editor) editor_map_command_result(editor, CMD_RESULT_INVALID_TARGET);
        return CMD_RESULT_INVALID_TARGET;
    }
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_execute_group(
        &editor->history, &editor->document, &request, 1U);
    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    return result;
}

CommandResult unified_editor_set_decal_field_value(
    UnifiedEditorState *editor, EditorDecalField field, double value
) {
    EditorMutationRequest request;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active ||
        !editor_domain_make_decal_value_request(
            &editor->document, editor->selection, field, value, &request)) {
        if (editor) {
            editor->status = EDITOR_STATUS_INVALID_NUMERIC_VALUE;
            editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        }
        return CMD_RESULT_INVALID_TARGET;
    }
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_execute_group(
        &editor->history, &editor->document, &request, 1U);
    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    return result;
}

static void editor_rebuild_sprite_shortlist(UnifiedEditorState *editor) {
    uint16_t id;
    if (!editor || !editor->assets) return;
    editor->sprite_shortlist_count = 0U;
    for (id = 1U; id < SPRITE_ID_CAPACITY; id++) {
        if (sprite_id_is_loaded(editor->assets, (int)id)) {
            editor->sprite_shortlist[editor->sprite_shortlist_count++] = id;
        }
    }
}

static bool editor_sprite_directory(const UnifiedEditorState *editor,
                                    char *out, size_t out_size) {
    int written;
    if (!editor || !editor->asset_root || !out || out_size == 0U) return false;
    written = snprintf(out, out_size, "%s/sprites", editor->asset_root);
    return written >= 0 && (size_t)written < out_size;
}

bool unified_editor_internal_ensure_sprite_directory(
    const UnifiedEditorState *editor, char *out, size_t out_size,
    PlatformFsFault fault
) {
    PlatformNativeError platform_error;
    if (!editor_sprite_directory(editor, out, out_size)) return false;
    return platform_fs_internal_ensure_directory(
               out, 0755U, &platform_error, fault) == PLATFORM_FS_OK;
}

static bool editor_open_sprite_document(UnifiedEditorState *editor,
                                        uint16_t asset_id) {
    char directory[1024];
    SpriteDocumentResult result;
    if (!editor_sprite_directory(editor, directory, sizeof(directory))) return false;
    result = sprite_document_open_loaded(
        &editor->sprite_document, editor->assets, asset_id, directory);
    if (result != SPRITE_DOCUMENT_OK) {
        editor->status = result == SPRITE_DOCUMENT_OUT_OF_MEMORY
            ? EDITOR_STATUS_OUT_OF_MEMORY : EDITOR_STATUS_INVALID_SPRITE;
        return false;
    }
    editor->sprite_paint_x = 0U;
    editor->sprite_paint_y = 0U;
    editor->sprite_paint_focus = EDITOR_SPRITE_PAINT_FOCUS_CANVAS;
    editor->sprite_paint_menu_index = 0U;
    editor->sprite_paint_material = 1U;
    while (editor->sprite_paint_material <= ASSET_ID_MAX &&
           !material_id_is_loaded(editor->assets,
                                  (int)editor->sprite_paint_material)) {
        editor->sprite_paint_material++;
    }
    if (editor->sprite_paint_material > ASSET_ID_MAX)
        editor->sprite_paint_material = 0U;
    return true;
}

bool unified_editor_internal_save_sprite_document(
    UnifiedEditorState *editor, SpriteDocumentSaveFault fault
) {
    char directory[1024];
    SpriteDocumentResult result;
    bool durability_warning;
    if (!unified_editor_internal_ensure_sprite_directory(
            editor, directory, sizeof(directory), PLATFORM_FS_FAULT_NONE)) {
        editor->status = EDITOR_STATUS_SAVE_FAILED;
        return false;
    }
    result = sprite_document_internal_save(
        &editor->sprite_document, editor->assets, directory, fault);
    durability_warning = result == SPRITE_DOCUMENT_OK_DURABILITY_WARNING;
    if (sprite_document_result_is_committed(result))
        result = sprite_document_commit_to_registry(
            &editor->sprite_document, editor->assets);
    if (result != SPRITE_DOCUMENT_OK || !editor_refresh_runtime(editor)) {
        editor->status = result == SPRITE_DOCUMENT_OUT_OF_MEMORY
            ? EDITOR_STATUS_OUT_OF_MEMORY : EDITOR_STATUS_SAVE_FAILED;
        return false;
    }
    editor_rebuild_sprite_shortlist(editor);
    editor->status = durability_warning ? EDITOR_STATUS_DURABILITY_WARNING
                                        : EDITOR_STATUS_SPRITE_PATTERN_SAVED;
    return true;
}

static bool editor_save_sprite_document(UnifiedEditorState *editor) {
    return unified_editor_internal_save_sprite_document(
        editor, SPRITE_DOCUMENT_SAVE_FAULT_NONE);
}

static bool editor_set_selected_sprite_asset(UnifiedEditorState *editor,
                                             uint16_t asset_id) {
    const SceneSpriteInstance *current;
    SceneSpriteInstance changed;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    CommandResult result;
    if (!editor || editor->selection.type != SELECTION_SPRITE ||
        !sprite_id_is_loaded(editor->assets, (int)asset_id)) return false;
    current = scene_document_find_sprite(
        &editor->document, editor->selection.value.sprite.id);
    if (!current) return false;
    changed = *current;
    changed.asset.id = asset_id;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_set_sprite(
        &editor->history, &editor->document, changed.id, &changed);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_NO_CHANGE) return true;
    if (result != CMD_RESULT_OK) return false;
    return editor_command_commit_runtime(
        editor, result, old_count, old_cursor, old_next);
}

static bool editor_create_and_place_sprite_canvas(UnifiedEditorState *editor) {
    char directory[1024];
    int map_x;
    int map_y;
    uint16_t asset_id;
    SpriteDocumentResult result;
    bool durability_warning;
    if (!editor || !editor_compute_light_placement_cell(editor, &map_x, &map_y)) {
        if (editor) editor->status = EDITOR_STATUS_INVALID_SELECTION;
        return false;
    }
    (void)map_x;
    (void)map_y;
    if (!unified_editor_internal_ensure_sprite_directory(
            editor, directory, sizeof(directory), PLATFORM_FS_FAULT_NONE)) {
        editor->status = EDITOR_STATUS_SAVE_FAILED;
        return false;
    }
    result = sprite_document_create(
        &editor->sprite_document, editor->assets, 8U, 8U);
    if (result == SPRITE_DOCUMENT_OK)
        result = sprite_document_save(
            &editor->sprite_document, editor->assets, directory);
    durability_warning = result == SPRITE_DOCUMENT_OK_DURABILITY_WARNING;
    if (sprite_document_result_is_committed(result))
        result = sprite_document_commit_to_registry(
            &editor->sprite_document, editor->assets);
    if (result != SPRITE_DOCUMENT_OK) {
        if (editor->sprite_document.path)
            (void)sprite_document_delete_saved(&editor->sprite_document);
        sprite_document_destroy(&editor->sprite_document);
        editor->status = result == SPRITE_DOCUMENT_OUT_OF_MEMORY
            ? EDITOR_STATUS_OUT_OF_MEMORY : EDITOR_STATUS_SAVE_FAILED;
        return false;
    }
    asset_id = editor->sprite_document.id;
    editor_rebuild_sprite_shortlist(editor);
    if (unified_editor_place_sprite(editor, asset_id) != CMD_RESULT_OK) {
        free(editor->assets->sprites[asset_id].pattern);
        memset(&editor->assets->sprites[asset_id], 0,
               sizeof(editor->assets->sprites[asset_id]));
        if (editor->sprite_document.path)
            (void)sprite_document_delete_saved(&editor->sprite_document);
        sprite_document_destroy(&editor->sprite_document);
        editor_rebuild_sprite_shortlist(editor);
        return false;
    }
    editor->sprite_field = EDITOR_SPRITE_FIELD_PATTERN;
    editor->sprite_menu_open = true;
    editor->sprite_menu_stage = EDITOR_SPRITE_MENU_ACTIONS;
    editor->sprite_menu_index = 2U;
    editor->status = durability_warning ? EDITOR_STATUS_DURABILITY_WARNING
                                        : EDITOR_STATUS_NONE;
    return true;
}

static void editor_cycle_sprite_paint_material(UnifiedEditorState *editor,
                                               int direction) {
    int candidate;
    int attempts;
    if (!editor || (direction != -1 && direction != 1)) return;
    candidate = editor->sprite_paint_material > 0
        ? editor->sprite_paint_material : 1;
    for (attempts = 0; attempts < ASSET_ID_MAX; attempts++) {
        candidate += direction;
        if (candidate < 1) candidate = ASSET_ID_MAX;
        if (candidate > ASSET_ID_MAX) candidate = 1;
        if (material_id_is_loaded(editor->assets, candidate)) {
            editor->sprite_paint_material = candidate;
            return;
        }
    }
}

static bool editor_begin_selected_sprite_pattern(UnifiedEditorState *editor) {
    const SceneSpriteInstance *sprite;
    if (!editor || editor->selection.type != SELECTION_SPRITE) return false;
    sprite = scene_document_find_sprite(
        &editor->document, editor->selection.value.sprite.id);
    if (!sprite || !editor_open_sprite_document(editor, sprite->asset.id)) return false;
    editor_rebuild_sprite_shortlist(editor);
    editor->sprite_menu_open = true;
    editor->sprite_menu_stage = EDITOR_SPRITE_MENU_ACTIONS;
    editor->sprite_menu_index = 0U;
    return true;
}

static bool editor_handle_sprite_menu_input(UnifiedEditorState *editor,
                                            const InputState *input) {
    enum { SPRITE_PAINT_MENU_COUNT = 7 };
    if (!editor || !input || !editor->sprite_menu_open) return false;
    if (editor->sprite_menu_stage == EDITOR_SPRITE_MENU_PAINT) {
        if (input->editor_save_pressed) {
            (void)editor_save_sprite_document(editor);
        } else if (editor->sprite_paint_focus == EDITOR_SPRITE_PAINT_FOCUS_MENU) {
            if (input->editor_previous_pressed) {
                editor->sprite_paint_menu_index = editor->sprite_paint_menu_index == 0U
                    ? SPRITE_PAINT_MENU_COUNT - 1U : editor->sprite_paint_menu_index - 1U;
            } else if (input->editor_next_pressed) {
                editor->sprite_paint_menu_index =
                    (editor->sprite_paint_menu_index + 1U) % SPRITE_PAINT_MENU_COUNT;
            } else if (input->editor_decrease_pressed || input->editor_increase_pressed) {
                /* The menu sits to the left of the canvas, so either horizontal key moves
                   back to the canvas: the painter is arranged the way it is navigated. */
                editor->sprite_paint_focus = EDITOR_SPRITE_PAINT_FOCUS_CANVAS;
            } else if (input->editor_confirm_pressed) {
                SpriteDocumentResult result = SPRITE_DOCUMENT_NO_CHANGE;
                switch (editor->sprite_paint_menu_index) {
                    case 0U: result = sprite_document_select_previous_frame(
                        &editor->sprite_document); break;
                    case 1U: result = sprite_document_select_next_frame(
                        &editor->sprite_document); break;
                    case 2U: result = sprite_document_add_frame_after_selected(
                        &editor->sprite_document); break;
                    case 3U: result = sprite_document_remove_selected_frame(
                        &editor->sprite_document); break;
                    case 4U: result = sprite_document_set_frames_per_second(
                        &editor->sprite_document,
                        editor->sprite_document.frames_per_second > 1.0
                            ? editor->sprite_document.frames_per_second - 1.0 : 0.1); break;
                    case 5U: result = sprite_document_set_frames_per_second(
                        &editor->sprite_document,
                        editor->sprite_document.frames_per_second < 119.0
                            ? editor->sprite_document.frames_per_second + 1.0 : 120.0); break;
                    case 6U: result = sprite_document_set_loop(
                        &editor->sprite_document, !editor->sprite_document.loop); break;
                    default: break;
                }
                if (result == SPRITE_DOCUMENT_OUT_OF_MEMORY)
                    editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
                else if (result != SPRITE_DOCUMENT_OK &&
                         result != SPRITE_DOCUMENT_NO_CHANGE)
                    editor->status = EDITOR_STATUS_INVALID_SPRITE;
                if (editor->sprite_paint_x >= editor->sprite_document.cols)
                    editor->sprite_paint_x = editor->sprite_document.cols - 1U;
                if (editor->sprite_paint_y >= editor->sprite_document.rows)
                    editor->sprite_paint_y = editor->sprite_document.rows - 1U;
            }
        } else if (input->editor_previous_pressed && editor->sprite_paint_y > 0U) {
            editor->sprite_paint_y--;
        } else if (input->editor_next_pressed &&
                   editor->sprite_paint_y + 1U < editor->sprite_document.rows) {
            editor->sprite_paint_y++;
        } else if (input->editor_decrease_pressed && editor->sprite_paint_x > 0U) {
            editor->sprite_paint_x--;
        } else if (input->editor_increase_pressed) {
            if (editor->sprite_paint_x + 1U < editor->sprite_document.cols)
                editor->sprite_paint_x++;
            else editor->sprite_paint_focus = EDITOR_SPRITE_PAINT_FOCUS_MENU;
        } else if (input->editor_decrease_pressed && editor->sprite_paint_x == 0U) {
            /* Left off the canvas reaches the menu that sits to its left. */
            editor->sprite_paint_focus = EDITOR_SPRITE_PAINT_FOCUS_MENU;
        } else if (input->prev_glyph) {
            editor_cycle_sprite_paint_material(editor, -1);
        } else if (input->next_glyph) {
            editor_cycle_sprite_paint_material(editor, 1);
        } else if (input->editor_text_backspace_pressed) {
            (void)sprite_document_erase_cell(
                &editor->sprite_document, editor->sprite_paint_x,
                editor->sprite_paint_y);
        } else if (input->text_input_len > 0 &&
                   editor->sprite_paint_material > 0) {
            unsigned char glyph = (unsigned char)input->text_input[0];
            if (glyph >= 32U && glyph <= 126U) {
                PatternCell cell = {
                    (uint8_t)glyph, (uint16_t)editor->sprite_paint_material};
                (void)sprite_document_paint_cell(
                    &editor->sprite_document, editor->assets,
                    editor->sprite_paint_x, editor->sprite_paint_y, cell);
            }
        }
        return true;
    }
    if (input->editor_previous_pressed) {
        size_t count = editor->sprite_menu_stage == EDITOR_SPRITE_MENU_ACTIONS
            ? 3U : editor->sprite_shortlist_count;
        if (count > 0U) editor->sprite_menu_index = editor->sprite_menu_index == 0U
            ? count - 1U : editor->sprite_menu_index - 1U;
        return true;
    }
    if (input->editor_next_pressed) {
        size_t count = editor->sprite_menu_stage == EDITOR_SPRITE_MENU_ACTIONS
            ? 3U : editor->sprite_shortlist_count;
        if (count > 0U) editor->sprite_menu_index =
            (editor->sprite_menu_index + 1U) % count;
        return true;
    }
    if (!input->editor_confirm_pressed) return false;
    if (editor->sprite_menu_stage == EDITOR_SPRITE_MENU_LOAD) {
        if (editor->sprite_menu_index < editor->sprite_shortlist_count) {
            uint16_t id = editor->sprite_shortlist[editor->sprite_menu_index];
            if (editor_set_selected_sprite_asset(editor, id)) {
                editor->status = EDITOR_STATUS_SPRITE_PATTERN_LOADED;
                if (editor_open_sprite_document(editor, id)) {
                    editor->sprite_menu_stage = EDITOR_SPRITE_MENU_ACTIONS;
                    editor->sprite_menu_index = 0U;
                }
            }
        }
        return true;
    }
    if (editor->sprite_menu_index == 0U) {
        editor_rebuild_sprite_shortlist(editor);
        editor->sprite_menu_stage = EDITOR_SPRITE_MENU_LOAD;
        editor->sprite_menu_index = 0U;
    } else if (editor->sprite_menu_index == 1U) {
        (void)editor_save_sprite_document(editor);
    } else {
        editor->sprite_menu_stage = EDITOR_SPRITE_MENU_PAINT;
        editor->sprite_paint_focus = EDITOR_SPRITE_PAINT_FOCUS_CANVAS;
        editor->sprite_paint_menu_index = 0U;
    }
    return true;
}

CommandResult unified_editor_place_sprite(
    UnifiedEditorState *editor, uint16_t asset_id
) {
    int map_x;
    int map_y;
    SceneSpriteInstance prototype;
    SceneInstanceId new_id = SCENE_INSTANCE_ID_INVALID;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    SceneInstanceId old_next_instance;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    if (asset_id == 0U || !sprite_id_is_loaded(editor->assets, (int)asset_id)) {
        editor->status = EDITOR_STATUS_INVALID_SELECTION;
        editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        return CMD_RESULT_INVALID_TARGET;
    }
    if (!editor_compute_light_placement_cell(editor, &map_x, &map_y)) {
        editor->status = EDITOR_STATUS_INVALID_SELECTION;
        editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        return CMD_RESULT_INVALID_TARGET;
    }
    memset(&prototype, 0, sizeof(prototype));
    prototype.asset.kind = SCENE_ASSET_KIND_SPRITE_PATTERN;
    prototype.asset.id = asset_id;
    prototype.x = (double)map_x + 0.5;
    prototype.y = (double)map_y + 0.5;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    old_next_instance = editor->document.next_instance_id;
    result = command_history_insert_sprite(
        &editor->history, &editor->document, &prototype, &new_id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next)) {
        editor->document.next_instance_id = old_next_instance;
        return CMD_RESULT_OUT_OF_MEMORY;
    }
    if (result == CMD_RESULT_OK) {
        editor->selection.type = SELECTION_SPRITE;
        editor->selection.value.sprite.id = new_id;
        editor_reset_selection_set(editor);
        editor->inspector_open = true;
        editor->inspector_kind = EDITOR_INSPECTOR_SPRITE;
        editor->sprite_field = EDITOR_SPRITE_FIELD_X;
        editor_cancel_light_value_edit(editor);
    }
    return result;
}

CommandResult unified_editor_remove_sprite(
    UnifiedEditorState *editor, SceneInstanceId id
) {
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_remove_sprite(&editor->history, &editor->document, id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    if (result == CMD_RESULT_OK) {
        editor_clear_selection(editor);
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    }
    return result;
}

CommandResult unified_editor_place_object(UnifiedEditorState *editor, uint16_t asset_id) {
    SceneObjectInstance prototype = {0};
    SceneInstanceId new_id = 0U;
    CommandResult result;
    size_t old_count, old_cursor;
    DocumentStateId old_next;
    int map_x, map_y;
    if (!editor || !editor->active || asset_id == 0U ||
        asset_id >= OBJECT_ID_CAPACITY || !editor->assets->objects[asset_id].loaded ||
        !editor_compute_light_placement_cell(editor, &map_x, &map_y)) {
        if (editor) editor->status = EDITOR_STATUS_INVALID_OBJECT;
        return CMD_RESULT_INVALID_TARGET;
    }
    prototype.asset = (SceneAssetRef){SCENE_ASSET_KIND_OBJECT, asset_id};
    prototype.x = map_x + 0.5; prototype.y = map_y + 0.5;
    prototype.front_direction = editor->assets->objects[asset_id].front_direction;
    prototype.sprite_asset = editor->assets->objects[asset_id].sprite_id;
    old_count = editor->history.count; old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_insert_object(&editor->history, &editor->document,
                                           &prototype, &new_id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    if (result == CMD_RESULT_OK) {
        editor->selection.type = SELECTION_OBJECT;
        editor->selection.value.object.id = new_id;
        editor_reset_selection_set(editor);
        editor->inspector_open = true;
        editor->inspector_kind = EDITOR_INSPECTOR_OBJECT;
        editor->object_field = EDITOR_OBJECT_FIELD_X;
    }
    return result;
}

CommandResult unified_editor_remove_object(UnifiedEditorState *editor,
                                           SceneInstanceId id) {
    CommandResult result;
    size_t old_count, old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count; old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_remove_object(&editor->history, &editor->document, id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    if (result == CMD_RESULT_OK) {
        editor_clear_selection(editor);
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    }
    return result;
}

static CommandResult editor_step_object_field(UnifiedEditorState *editor, int direction) {
    const SceneObjectInstance *current;
    SceneObjectInstance changed;
    CommandResult result;
    size_t old_count, old_cursor;
    DocumentStateId old_next;
    if (!editor || direction == 0 || editor->selection.type != SELECTION_OBJECT)
        return CMD_RESULT_INVALID_TARGET;
    current = scene_document_find_object(&editor->document,
                                         editor->selection.value.object.id);
    if (!current) return CMD_RESULT_INVALID_TARGET;
    changed = *current;
    if (editor->object_field == EDITOR_OBJECT_FIELD_X)
        changed.x = fmin(editor->document.map.width - 0.01,
                         fmax(0.0, changed.x + direction * 0.25));
    else if (editor->object_field == EDITOR_OBJECT_FIELD_Y)
        changed.y = fmin(editor->document.map.height - 0.01,
                         fmax(0.0, changed.y + direction * 0.25));
    else if (editor->object_field == EDITOR_OBJECT_FIELD_DIRECTION) {
        changed.front_direction = normalize_angle(changed.front_direction + direction * 0.25);
    } else return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count; old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_set_object(&editor->history, &editor->document,
                                        changed.id, &changed);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    return result;
}

static bool editor_set_selected_object_sprite(UnifiedEditorState *editor, uint16_t sprite_id) {
    const SceneObjectInstance *current;
    SceneObjectInstance changed;
    CommandResult result;
    size_t old_count, old_cursor;
    DocumentStateId old_next;
    if (!editor || editor->selection.type != SELECTION_OBJECT || sprite_id == 0U ||
        sprite_id >= SPRITE_ID_CAPACITY || !sprite_id_is_loaded(editor->assets, (int)sprite_id))
        return false;
    current = scene_document_find_object(&editor->document,
                                         editor->selection.value.object.id);
    if (!current) return false;
    changed = *current;
    changed.sprite_asset = sprite_id;
    old_count = editor->history.count; old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_set_object(&editor->history, &editor->document,
                                        changed.id, &changed);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next)) return false;
    if (result != CMD_RESULT_OK && result != CMD_RESULT_NO_CHANGE) return false;
    editor->object_picker_open = false;
    editor->object_search_text[0] = '\0';
    editor->object_search_text_length = 0U;
    return true;
}

static void editor_append_object_search(UnifiedEditorState *editor,
                                        const char *text) {
    if (!editor || !text) return;
    for (const char *cursor = text; *cursor; cursor++) {
        unsigned char ch = (unsigned char)*cursor;
        if (!(isalnum(ch) || ch == '_' || ch == '-') ||
            editor->object_search_text_length + 1U >=
                sizeof(editor->object_search_text)) continue;
        editor->object_search_text[editor->object_search_text_length++] = (char)ch;
        editor->object_search_text[editor->object_search_text_length] = '\0';
    }
    editor_rebuild_object_search(editor);
}

static void editor_backspace_object_search(UnifiedEditorState *editor) {
    if (!editor || editor->object_search_text_length == 0U) return;
    editor->object_search_text[--editor->object_search_text_length] = '\0';
    editor_rebuild_object_search(editor);
}

static void editor_confirm_object_picker(UnifiedEditorState *editor) {
    if (!editor) return;
    if (editor->object_picker_index < editor->object_search_result_count) {
        (void)editor_set_selected_object_sprite(
            editor, editor->object_search_results[editor->object_picker_index]);
    }
}

CommandResult unified_editor_step_sprite_field(
    UnifiedEditorState *editor, EditorSpriteField field, int direction
) {
    EditorMutationRequest request;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active ||
        !editor_domain_make_sprite_step_request(
            &editor->document, editor->selection, field, direction, &request)) {
        if (editor) {
            editor->status = EDITOR_STATUS_INVALID_SELECTION;
            editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        }
        return CMD_RESULT_INVALID_TARGET;
    }
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_execute_group(
        &editor->history, &editor->document, &request, 1U);
    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    return result;
}

CommandResult unified_editor_set_sprite_field_value(
    UnifiedEditorState *editor, EditorSpriteField field, double value
) {
    EditorMutationRequest request;
    CommandResult result;
    size_t old_count;
    size_t old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active ||
        !editor_domain_make_sprite_value_request(
            &editor->document, editor->selection, field, value, &request)) {
        if (editor) {
            editor->status = EDITOR_STATUS_INVALID_NUMERIC_VALUE;
            editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        }
        return CMD_RESULT_INVALID_TARGET;
    }
    old_count = editor->history.count;
    old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_execute_group(
        &editor->history, &editor->document, &request, 1U);
    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    return result;
}

CommandResult unified_editor_place_trigger(UnifiedEditorState *editor) {
    int map_x, map_y;
    SceneTrigger prototype = {0};
    SceneInstanceId id = 0U, old_next_instance;
    size_t old_count, old_cursor;
    DocumentStateId old_next;
    CommandResult result;
    if (!editor || !editor->active ||
        !editor_compute_light_placement_cell(editor, &map_x, &map_y)) {
        if (editor) editor->status = EDITOR_STATUS_INVALID_SELECTION;
        return CMD_RESULT_INVALID_TARGET;
    }
    prototype.min_x = map_x; prototype.min_y = map_y;
    prototype.max_x = map_x + 1.0; prototype.max_y = map_y + 1.0;
    prototype.condition = SCENE_TRIGGER_CONDITION_ENTER_REGION;
    prototype.action = SCENE_TRIGGER_ACTION_SET_FLAG;
    prototype.flag_id = 1U; prototype.flag_value = true;
    old_count = editor->history.count; old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    old_next_instance = editor->document.next_instance_id;
    result = command_history_insert_trigger(
        &editor->history, &editor->document, &prototype, &id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next)) {
        editor->document.next_instance_id = old_next_instance;
        return CMD_RESULT_OUT_OF_MEMORY;
    }
    if (result == CMD_RESULT_OK) {
        editor->selection.type = SELECTION_TRIGGER;
        editor->selection.value.trigger.id = id;
        editor_reset_selection_set(editor);
        editor->inspector_open = true;
        editor->inspector_kind = EDITOR_INSPECTOR_TRIGGER;
        editor->trigger_field = EDITOR_TRIGGER_FIELD_MIN_X;
    }
    return result;
}

CommandResult unified_editor_remove_trigger(
    UnifiedEditorState *editor, SceneInstanceId id
) {
    CommandResult result;
    size_t old_count, old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active) return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count; old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_remove_trigger(&editor->history, &editor->document, id);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    if (result == CMD_RESULT_OK) {
        editor_clear_selection(editor);
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
    }
    return result;
}

CommandResult unified_editor_step_trigger_field(
    UnifiedEditorState *editor, EditorTriggerField field, int direction
) {
    EditorMutationRequest request;
    CommandResult result;
    size_t old_count, old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor->active || !editor_domain_make_trigger_step_request(
            &editor->document, editor->selection, field, direction, &request)) {
        if (editor) editor->status = EDITOR_STATUS_INVALID_TRIGGER;
        return CMD_RESULT_INVALID_TARGET;
    }
    old_count = editor->history.count; old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_execute_group(
        &editor->history, &editor->document, &request, 1U);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    return result;
}

static CommandResult editor_confirm_trigger_payload(UnifiedEditorState *editor) {
    EditorMutationRequest request;
    CommandResult result;
    size_t old_count, old_cursor;
    DocumentStateId old_next;
    if (!editor || !editor_domain_make_trigger_confirm_request(
            &editor->document, editor->selection, editor->trigger_field, &request))
        return CMD_RESULT_INVALID_TARGET;
    old_count = editor->history.count; old_cursor = editor->history.cursor;
    old_next = editor->history.next_state_id;
    result = command_history_execute_group(
        &editor->history, &editor->document, &request, 1U);
    editor_map_command_result(editor, result);
    if (result == CMD_RESULT_OK && !editor_command_commit_runtime(
            editor, result, old_count, old_cursor, old_next))
        return CMD_RESULT_OUT_OF_MEMORY;
    return result;
}


CommandResult unified_editor_step_light_field(
    UnifiedEditorState *editor,
    EditorLightField field,
    int direction
) {
    EditorMutationRequest request;
    CommandResult result;
    if (!editor || !editor->active ||
        !editor_domain_make_light_step_request(
            &editor->document, editor->selection, field, direction, &request)) {
        if (editor) {
            editor->status = EDITOR_STATUS_INVALID_SELECTION;
            editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        }
        return CMD_RESULT_INVALID_TARGET;
    }
    result = command_history_execute_group(
        &editor->history, &editor->document, &request, 1U);
    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if (result == CMD_RESULT_OK) (void)editor_refresh_runtime(editor);
    return result;
}

CommandResult unified_editor_set_light_field_value(
    UnifiedEditorState *editor,
    EditorLightField field,
    double value
) {
    EditorMutationRequest request;
    CommandResult result;
    if (!editor || !editor->active ||
        !editor_domain_make_light_value_request(
            &editor->document, editor->selection, field, value, &request)) {
        if (editor) {
            editor->status = EDITOR_STATUS_INVALID_NUMERIC_VALUE;
            editor->last_command_result = CMD_RESULT_INVALID_TARGET;
        }
        return CMD_RESULT_INVALID_TARGET;
    }
    result = command_history_execute_group(
        &editor->history, &editor->document, &request, 1U);
    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if (result == CMD_RESULT_OK) (void)editor_refresh_runtime(editor);
    return result;
}

CommandResult unified_editor_undo(UnifiedEditorState *editor) {
    CommandResult result;
    bool refresh_runtime = false;

    if (!editor || !editor->active) {
        return CMD_RESULT_NOTHING_TO_UNDO;
    }

    if (editor->history.cursor > 0U) {
        refresh_runtime = editor_command_requires_runtime_refresh(
            &editor->history.commands[editor->history.cursor - 1U]);
    }
    {
        CommandExecutionContext context = editor_command_context(editor);
        result = command_history_undo_checked(
            &editor->history, &editor->document, &context);
    }
    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if (result == CMD_RESULT_OK && refresh_runtime)
        (void)editor_refresh_runtime(editor);
    if (result == CMD_RESULT_OK) vertical_physics_init(&editor->vertical_physics);
    return result;
}

CommandResult unified_editor_redo(UnifiedEditorState *editor) {
    CommandResult result;
    bool refresh_runtime = false;

    if (!editor || !editor->active) {
        return CMD_RESULT_NOTHING_TO_REDO;
    }

    if (editor->history.cursor < editor->history.count) {
        refresh_runtime = editor_command_requires_runtime_refresh(
            &editor->history.commands[editor->history.cursor]);
    }
    {
        CommandExecutionContext context = editor_command_context(editor);
        result = command_history_redo_checked(
            &editor->history, &editor->document, &context);
    }
    editor_map_command_result(editor, result);
    editor_revalidate_selection(editor);
    if (result == CMD_RESULT_OK && refresh_runtime)
        (void)editor_refresh_runtime(editor);
    if (result == CMD_RESULT_OK) vertical_physics_init(&editor->vertical_physics);
    return result;
}

SceneSaveResult unified_editor_save(UnifiedEditorState *editor) {
    SceneSaveResult result;

    if (!editor || !editor->active) {
        return SCENE_SAVE_NO_PATH;
    }

    if (editor->document.path) {
        size_t length = strlen(editor->document.path);
        result = length > 7U &&
                         strcmp(editor->document.path + length - 7U,
                                ".tscene") == 0
                     ? scene_document_save_native(&editor->document, NULL)
                     : scene_document_save(&editor->document);
    } else {
        result = SCENE_SAVE_NO_PATH;
    }
    editor->last_save_result = result;

    if (result == SCENE_SAVE_OK) {
        editor->status = EDITOR_STATUS_SAVED;
    } else if (result == SCENE_SAVE_OK_DURABILITY_WARNING) {
        editor->status = EDITOR_STATUS_DURABILITY_WARNING;
    } else if (result == SCENE_SAVE_REPAIR_BLOCKED) {
        editor->status = EDITOR_STATUS_REPAIR_REQUIRED;
    } else if (result == SCENE_SAVE_UNREPRESENTABLE_MATERIAL) {
        editor->status = EDITOR_STATUS_UNSAVABLE_MATERIAL_ID;
    } else {
        editor->status = EDITOR_STATUS_SAVE_FAILED;
    }

    /* Save failure must not discard history or edits. */
    return result;
}

SceneSaveResult unified_editor_save_as(UnifiedEditorState *editor,
                                       const char *path, const char *name) {
    SceneDiagnostic diagnostic;
    SceneSaveResult result;
    if (!editor || !editor->active) return SCENE_SAVE_INVALID_DOCUMENT;
    result = scene_document_save_as_native(&editor->document, path, name,
                                           &diagnostic);
    editor->last_scene_diagnostic = diagnostic;
    editor->last_save_result = result;
    if (result == SCENE_SAVE_OK) editor->status = EDITOR_STATUS_SAVED;
    else if (result == SCENE_SAVE_OK_DURABILITY_WARNING)
        editor->status = EDITOR_STATUS_DURABILITY_WARNING;
    else if (result == SCENE_SAVE_REPAIR_BLOCKED)
        editor->status = EDITOR_STATUS_REPAIR_REQUIRED;
    else editor->status = EDITOR_STATUS_SAVE_FAILED;
    return result;
}

/* ---- Input handlers -------------------------------------------------- */

static void editor_handle_escape(
    UnifiedEditorState *editor,
    EditorInputConsumption *consumed
) {
    if (editor->modal != EDITOR_MODAL_NONE) {
        editor->modal = EDITOR_MODAL_NONE;
        editor_mark_keyboard(consumed);
        return;
    }

    if (editor->material_picker_open) {
        editor->material_picker_open = false;
        editor->material_collision_id = 0U;
        editor_mark_keyboard(consumed);
        return;
    }
    if (editor->object_picker_open) {
        editor->object_picker_open = false;
        editor->object_search_text[0] = '\0';
        editor->object_search_text_length = 0U;
        editor_mark_keyboard(consumed);
        return;
    }

    if (editor->movement_menu_open) {
        editor->movement_menu_open = false;
        editor_mark_keyboard(consumed);
        return;
    }

    if (editor->optical_menu_open) {
        if (editor->transparency_menu_open) {
            editor->transparency_menu_open = false;
            editor_mark_keyboard(consumed);
            return;
        }
        editor->optical_menu_open = false;
        editor_mark_keyboard(consumed);
        return;
    }

    if (editor->decal_menu_open) {
        if (editor->decal_menu_stage != EDITOR_DECAL_MENU_LIST) {
            editor->decal_menu_stage = EDITOR_DECAL_MENU_LIST;
            editor->decal_menu_index = 0U;
        } else {
            editor->decal_menu_open = false;
        }
        editor_mark_keyboard(consumed);
        return;
    }

    if (editor->inspector_open) {
        editor->inspector_open = false;
        editor->inspector_kind = EDITOR_INSPECTOR_NONE;
        editor_clear_selection(editor);
        editor_mark_keyboard(consumed);
        return;
    }

    if (editor->selection.type != SELECTION_NONE) {
        editor_clear_selection(editor);
        editor_mark_keyboard(consumed);
        return;
    }

    /* Default to Resume so Enter never silently discards dirty work. */
    editor->exit_choice = EDITOR_EXIT_RESUME;
    editor->modal = EDITOR_MODAL_EXIT_PROMPT;
    editor_mark_keyboard(consumed);
}


static void editor_handle_select(
    UnifiedEditorState *editor,
    EditorInputConsumption *consumed
) {
    editor_mark_keyboard(consumed);
    editor_close_sprite_menu(editor);

    if (!editor->hover.valid ||
        !editor_selection_is_valid(editor, editor->hover.target)) {
        editor->status = EDITOR_STATUS_INVALID_SELECTION;
        return;
    }

    editor->selection = editor->hover.target;
    editor_reset_selection_set(editor);
    editor->inspector_kind = editor_domain_inspector_kind(editor->selection);
    editor->inspector_open = editor->inspector_kind != EDITOR_INSPECTOR_NONE;
    editor->light_field = EDITOR_LIGHT_FIELD_X;
    editor->surface_field = EDITOR_SURFACE_FIELD_MATERIAL;
    editor->sprite_field = EDITOR_SPRITE_FIELD_X;
    editor->object_field = EDITOR_OBJECT_FIELD_X;
    editor->material_picker_open = false;
    editor_cancel_light_value_edit(editor);
    editor->light_repeat_direction = 0;
    editor->light_repeat_elapsed = 0.0;
    editor->status = EDITOR_STATUS_NONE;
    if (editor->inspector_kind == EDITOR_INSPECTOR_WALL_MATERIAL ||
        editor->inspector_kind == EDITOR_INSPECTOR_FLOOR_SURFACE ||
        editor->inspector_kind == EDITOR_INSPECTOR_CEILING_SURFACE) {
        editor_rebuild_picker_for_selection(editor);
        editor_refresh_unsaveable_status(editor);
    }
}

static bool editor_extension_target_visible(
    const UnifiedEditorState *editor, const Camera *camera, SelectionTarget target
) {
    double target_x;
    double target_y;
    double dx;
    double dy;
    double distance;
    double angle;
    RayResult wall;
    if (!editor || !camera) return false;
    if (target.type == SELECTION_WALL_FACE) {
        target_x = target.value.wall_face.map_x + 0.5;
        target_y = target.value.wall_face.map_y + 0.5;
    } else if (target.type == SELECTION_FLOOR || target.type == SELECTION_CEILING) {
        target_x = target.value.horizontal.map_x + 0.5;
        target_y = target.value.horizontal.map_y + 0.5;
    } else return false;
    dx = target_x - camera->transform.pos.x;
    dy = target_y - camera->transform.pos.y;
    distance = sqrt(dx * dx + dy * dy);
    if (!isfinite(distance) || distance <= 0.001) return true;
    angle = atan2(dy, dx);
    wall = raycast_fire((Map *)&editor->document.map, (Camera *)camera,
                        angle, distance + 1.0);
    if (target.type == SELECTION_WALL_FACE) {
        double ray_x = cos(angle);
        double ray_y = sin(angle);
        return wall.hit && wall.map_x == target.value.wall_face.map_x &&
            wall.map_y == target.value.wall_face.map_y &&
            editor_calculate_wall_face(wall.side, ray_x, ray_y) ==
                target.value.wall_face.face;
    }
    return !wall.hit || wall.distance >= distance - 0.001;
}

bool unified_editor_extend_selection(
    UnifiedEditorState *editor, const Camera *camera, int delta_x, int delta_y
) {
    const SelectionTarget *primary;
    SelectionTarget target;
    if (!editor || !camera || (delta_x == 0 && delta_y == 0) ||
        (delta_x != 0 && delta_y != 0)) return false;
    primary = editor_selection_set_primary(&editor->selection_set);
    if (!primary) {
        editor_reset_selection_set(editor);
        primary = editor_selection_set_primary(&editor->selection_set);
    }
    if (!primary) return false;
    target = *primary;
    if (target.type == SELECTION_WALL_FACE) {
        WallFace face = target.value.wall_face.face;
        if ((face == WALL_FACE_NORTH || face == WALL_FACE_SOUTH) && delta_y != 0)
            return false;
        if ((face == WALL_FACE_EAST || face == WALL_FACE_WEST) && delta_x != 0)
            return false;
        target.value.wall_face.map_x += delta_x;
        target.value.wall_face.map_y += delta_y;
    } else if (target.type == SELECTION_FLOOR || target.type == SELECTION_CEILING) {
        target.value.horizontal.map_x += delta_x;
        target.value.horizontal.map_y += delta_y;
    } else return false;
    if (!editor_selection_is_valid_for_map(target, &editor->document.map) ||
        !editor_extension_target_visible(editor, camera, target)) {
        editor->status = EDITOR_STATUS_INVALID_SELECTION;
        return false;
    }
    if (!editor_selection_set_add(&editor->selection_set, target)) {
        editor->status = EDITOR_STATUS_SELECTION_LIMIT;
        return false;
    }
    editor->selection = target;
    editor->inspector_kind = editor_domain_inspector_kind(target);
    editor->inspector_open = true;
    if (editor->surface_field == EDITOR_SURFACE_FIELD_AMBIENT)
        editor->surface_field = EDITOR_SURFACE_FIELD_MATERIAL;
    editor->material_picker_open = false;
    editor->decal_menu_open = false;
    editor->movement_menu_open = false;
    editor->status = EDITOR_STATUS_NONE;
    editor_rebuild_picker_for_selection(editor);
    return true;
}

static void editor_handle_picker_prev(UnifiedEditorState *editor) {
    size_t count = editor->material_search_result_count;
    if (count == 0) {
        return;
    }
    if (editor->material_picker_index == 0) {
        editor->material_picker_index = count - 1;
    } else {
        editor->material_picker_index--;
    }
    editor_sync_highlighted_from_picker(editor);
}

static void editor_handle_picker_next(UnifiedEditorState *editor) {
    size_t count = editor->material_search_result_count;
    if (count == 0) {
        return;
    }
    editor->material_picker_index++;
    if (editor->material_picker_index >= count) {
        editor->material_picker_index = 0;
    }
    editor_sync_highlighted_from_picker(editor);
}

static void editor_append_material_search(UnifiedEditorState *editor,
                                          const char *text) {
    const char *cursor;
    if (!editor || !text) return;
    for (cursor = text; *cursor; cursor++) {
        unsigned char ch = (unsigned char)*cursor;
        if (!(isalnum(ch) || ch == '_' || ch == '-') ||
            editor->material_search_text_length + 1U >=
                sizeof(editor->material_search_text)) continue;
        editor->material_search_text[editor->material_search_text_length++] =
            (char)ch;
        editor->material_search_text[editor->material_search_text_length] = '\0';
    }
    if (!editor_rebuild_search_results(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    }
}

static void editor_backspace_material_search(UnifiedEditorState *editor) {
    if (!editor || editor->material_search_text_length == 0U) return;
    editor->material_search_text[--editor->material_search_text_length] = '\0';
    if (!editor_rebuild_search_results(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
    }
}

static bool editor_create_searched_material(UnifiedEditorState *editor) {
    MaterialDocument document;
    MaterialDocumentResult result;
    const uint16_t glyphs[4] = {'#', '#', '#', '#'};
    MaterialId id;
    if (!editor || !editor->material_root || !editor->asset_root ||
        editor->material_search_text_length == 0U) {
        editor->status = EDITOR_STATUS_INVALID_MATERIAL;
        return false;
    }
    material_document_init(&document);
    result = material_document_create(
        &document, editor->assets, editor->material_search_text,
        (uint16_t)config_get()->default_palette_id, glyphs);
    if (result == MATERIAL_DOCUMENT_DUPLICATE_NAME) {
        int existing = material_find_by_name(
            editor->assets, editor->material_search_text);
        material_document_destroy(&document);
        if (existing <= 0) {
            editor->status = EDITOR_STATUS_INVALID_MATERIAL;
            return false;
        }
        editor->material_collision_id = (MaterialId)existing;
        editor->modal = EDITOR_MODAL_MATERIAL_COLLISION;
        editor->status = EDITOR_STATUS_NONE;
        return false;
    }
    if (result == MATERIAL_DOCUMENT_OK &&
        asset_refresh_save_material_as(
            &document, editor->assets, &editor->document,
            editor->material_root, editor->asset_root,
            &editor->last_scene_diagnostic) != ASSET_REFRESH_OK) {
        result = MATERIAL_DOCUMENT_IO_ERROR;
    }
    id = document.value.id;
    material_document_destroy(&document);
    if (result != MATERIAL_DOCUMENT_OK || !editor_shortlist_add(editor, id)) {
        editor->status = result == MATERIAL_DOCUMENT_OUT_OF_MEMORY
            ? EDITOR_STATUS_OUT_OF_MEMORY : EDITOR_STATUS_SAVE_FAILED;
        return false;
    }
    editor_sort_shortlist(editor);
    if (!editor_rebuild_asset_shortlists(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
        return false;
    }
    editor->highlighted_material = id;
    return true;
}

static bool editor_apply_material_selection(UnifiedEditorState *editor,
                                            MaterialId id) {
    CommandResult result;
    if (!editor || id == 0U || !material_id_is_loaded(editor->assets, id)) {
        return false;
    }
    if (editor->selection_set.count > 1U) {
        result = unified_editor_apply_material_to_selection(editor, id);
    } else if (editor->selection.type == SELECTION_WALL_FACE) {
        result = unified_editor_set_wall_material(editor, id);
    } else {
        result = unified_editor_set_surface_material(
            editor, editor->selection.value.horizontal.map_x,
            editor->selection.value.horizontal.map_y,
            editor->selection.type == SELECTION_FLOOR
                ? SCENE_SURFACE_FLOOR : SCENE_SURFACE_CEILING,
            id);
    }
    if (result != CMD_RESULT_OK && result != CMD_RESULT_NO_CHANGE) return false;
    editor->highlighted_material = id;
    editor->material_picker_open = false;
    editor->material_collision_id = 0U;
    editor->modal = EDITOR_MODAL_NONE;
    return true;
}

static bool editor_overwrite_colliding_material(UnifiedEditorState *editor) {
    MaterialDocument document;
    MaterialDocumentResult result;
    AssetRefreshResult refresh_result = ASSET_REFRESH_INVALID_ARGUMENT;
    const uint16_t glyphs[4] = {'#', '#', '#', '#'};
    MaterialId id;
    if (!editor || !editor->material_root || !editor->asset_root ||
        editor->material_collision_id == 0U) return false;
    id = editor->material_collision_id;
    material_document_init(&document);
    result = material_document_create_replacement(
        &document, editor->assets, id, editor->material_search_text,
        (uint16_t)config_get()->default_palette_id, glyphs);
    if (result == MATERIAL_DOCUMENT_OK) {
        refresh_result = asset_refresh_save_material_as(
            &document, editor->assets, &editor->document,
            editor->material_root, editor->asset_root,
            &editor->last_scene_diagnostic);
    }
    material_document_destroy(&document);
    if (result != MATERIAL_DOCUMENT_OK || refresh_result != ASSET_REFRESH_OK) {
        editor->status = result == MATERIAL_DOCUMENT_OUT_OF_MEMORY ||
                         refresh_result == ASSET_REFRESH_OUT_OF_MEMORY
            ? EDITOR_STATUS_OUT_OF_MEMORY : EDITOR_STATUS_SAVE_FAILED;
        return false;
    }
    if (!editor_rebuild_asset_shortlists(editor)) {
        editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
        return false;
    }
    return editor_apply_material_selection(editor, id);
}

static void editor_handle_confirm_apply(UnifiedEditorState *editor) {
    if (!editor->inspector_open) return;
    if (editor->surface_field == EDITOR_SURFACE_FIELD_CONSTRUCTION) {
        if (editor->selection_set.count > 1U)
            (void)unified_editor_apply_construction_to_selection(editor);
        else if (editor->selection.type == SELECTION_WALL_FACE)
            (void)unified_editor_remove_wall(
                editor, editor->selection.value.wall_face.map_x,
                editor->selection.value.wall_face.map_y);
        else if (editor->selection.type == SELECTION_FLOOR ||
                 editor->selection.type == SELECTION_CEILING)
            (void)unified_editor_place_wall(
                editor, editor->selection.value.horizontal.map_x,
                editor->selection.value.horizontal.map_y);
        return;
    }
    if (editor->surface_field != EDITOR_SURFACE_FIELD_MATERIAL) return;
    if (editor->highlighted_material == 0 &&
        !editor_create_searched_material(editor)) {
        if (editor->modal != EDITOR_MODAL_MATERIAL_COLLISION) {
            editor->status = EDITOR_STATUS_INVALID_MATERIAL;
        }
        return;
    }
    if (editor->selection.type == SELECTION_WALL_FACE)
        (void)(editor->selection_set.count > 1U
            ? unified_editor_apply_material_to_selection(
                editor, editor->highlighted_material)
            : unified_editor_set_wall_material(editor, editor->highlighted_material));
    else if (editor->selection_set.count > 1U)
        (void)unified_editor_apply_material_to_selection(
            editor, editor->highlighted_material);
    else
        (void)unified_editor_set_surface_material(
            editor, editor->selection.value.horizontal.map_x,
            editor->selection.value.horizontal.map_y,
            editor->selection.type == SELECTION_FLOOR
                ? SCENE_SURFACE_FLOOR : SCENE_SURFACE_CEILING,
            editor->highlighted_material);
}

static bool editor_construction_is_disabled(const UnifiedEditorState *editor) {
    return editor && editor->selection.type == SELECTION_WALL_FACE &&
        (editor->selection.value.wall_face.map_x == 0 ||
         editor->selection.value.wall_face.map_y == 0);
}

static void editor_step_surface_field(UnifiedEditorState *editor, int direction) {
    do {
        if (direction < 0) {
            editor->surface_field = editor->surface_field == EDITOR_SURFACE_FIELD_MATERIAL
                ? (EditorSurfaceField)(EDITOR_SURFACE_FIELD_COUNT - 1)
                : (EditorSurfaceField)(editor->surface_field - 1);
        } else {
            editor->surface_field = (EditorSurfaceField)(
                (editor->surface_field + 1) % EDITOR_SURFACE_FIELD_COUNT);
        }
    } while ((editor->surface_field == EDITOR_SURFACE_FIELD_CONSTRUCTION &&
              editor_construction_is_disabled(editor)) ||
             (editor->selection_set.count > 1U &&
               (editor->surface_field == EDITOR_SURFACE_FIELD_AMBIENT ||
                editor->surface_field > EDITOR_SURFACE_FIELD_HEIGHT)) ||
             (editor->selection_set.count > 1U &&
              editor->surface_field == EDITOR_SURFACE_FIELD_OPTICS) ||
             /* A wall face has no height, removal or movement fields; optics now sits
                before them in the enum, so everything from HEIGHT on is skipped. */
             (editor->selection.type == SELECTION_WALL_FACE &&
              editor->surface_field >= EDITOR_SURFACE_FIELD_HEIGHT));
}

static void editor_handle_surface_confirm(UnifiedEditorState *editor) {
    if (editor->surface_field == EDITOR_SURFACE_FIELD_MATERIAL) {
        if (editor->material_picker_open) {
            editor_handle_confirm_apply(editor);
            if (editor->modal != EDITOR_MODAL_MATERIAL_COLLISION) {
                editor->material_picker_open = false;
            }
        } else {
            editor->material_search_text[0] = '\0';
            editor->material_search_text_length = 0U;
            if (!editor_rebuild_search_results(editor)) {
                editor->status = EDITOR_STATUS_OUT_OF_MEMORY;
            }
            editor->material_picker_open = true;
        }
    } else if (editor->surface_field == EDITOR_SURFACE_FIELD_DECALS) {
        editor->decal_menu_open = true;
        editor->decal_menu_stage = EDITOR_DECAL_MENU_LIST;
        editor->decal_menu_index = 0U;
    } else if (editor->surface_field == EDITOR_SURFACE_FIELD_AMBIENT) {
        editor->light_value_editing = true;
        editor->light_value_text_length = 0U;
        editor->light_value_text[0] = '\0';
    } else if (editor->surface_field == EDITOR_SURFACE_FIELD_REMOVE) {
        (void)unified_editor_toggle_selected_surface_presence(editor);
    } else if (editor->surface_field == EDITOR_SURFACE_FIELD_MOVEMENT) {
        editor->movement_menu_open = true;
        editor->movement_field = EDITOR_MOVEMENT_FIELD_GRAVITY_MAGNITUDE;
    } else if (editor->surface_field == EDITOR_SURFACE_FIELD_OPTICS) {
        editor->optical_menu_open = true;
        editor->transparency_menu_open = false;
        editor->optical_scope = EDITOR_OPTICAL_SCOPE_CELL;
        editor->optical_field = EDITOR_OPTICAL_FIELD_PLAYER_BLOCKS;
        editor->optical_menu_index = 0U;
        editor->transparency_field = EDITOR_TRANSPARENCY_FIELD_MASTER;
    } else if (!editor_construction_is_disabled(editor)) {
        editor_handle_confirm_apply(editor);
    }
}

static void editor_step_movement_field(UnifiedEditorState *editor, int direction) {
    if (direction < 0) {
        editor->movement_field = editor->movement_field ==
            EDITOR_MOVEMENT_FIELD_GRAVITY_MAGNITUDE
            ? (EditorMovementField)(EDITOR_MOVEMENT_FIELD_COUNT - 1)
            : (EditorMovementField)(editor->movement_field - 1);
    } else {
        editor->movement_field = (EditorMovementField)(
            (editor->movement_field + 1) % EDITOR_MOVEMENT_FIELD_COUNT);
    }
}

static EditorOpticalField transparency_optical_field(
    EditorTransparencyField field
) {
    switch (field) {
        case EDITOR_TRANSPARENCY_FIELD_OPACITY:
            return EDITOR_OPTICAL_FIELD_OPACITY;
        case EDITOR_TRANSPARENCY_FIELD_RAY_BLOCKS:
            return EDITOR_OPTICAL_FIELD_RAY_BLOCKS;
        case EDITOR_TRANSPARENCY_FIELD_TRANSMISSION:
            return EDITOR_OPTICAL_FIELD_TRANSMISSION;
        case EDITOR_TRANSPARENCY_FIELD_LIGHT_BLOCKS:
            return EDITOR_OPTICAL_FIELD_LIGHT_BLOCKS;
        default:
            return EDITOR_OPTICAL_FIELD_OPACITY;
    }
}

static void editor_step_transparency_field(
    UnifiedEditorState *editor, int direction
) {
    int next;
    if (!editor || (direction != -1 && direction != 1)) return;
    next = (int)editor->transparency_field + direction;
    if (next < 0) next = EDITOR_TRANSPARENCY_FIELD_COUNT - 1;
    if (next >= EDITOR_TRANSPARENCY_FIELD_COUNT) next = 0;
    editor->transparency_field = (EditorTransparencyField)next;
}

static void editor_step_decal_menu(UnifiedEditorState *editor, int direction) {
    size_t count;
    if (editor->decal_menu_stage == EDITOR_DECAL_MENU_CREATE_DIMENSIONS) {
        editor->decal_create_edit_rows = !editor->decal_create_edit_rows;
        return;
    }
    count = editor->decal_menu_stage == EDITOR_DECAL_MENU_LIST
        ? editor_surface_decal_count(editor) + 1U
        : editor->decal_shortlist_count + 1U;
    if (count == 0U) return;
    if (direction < 0)
        editor->decal_menu_index = editor->decal_menu_index == 0U
            ? count - 1U : editor->decal_menu_index - 1U;
    else editor->decal_menu_index = (editor->decal_menu_index + 1U) % count;
}

static void editor_confirm_decal_menu(UnifiedEditorState *editor) {
    if (editor->decal_menu_stage == EDITOR_DECAL_MENU_LIST) {
        size_t count = editor_surface_decal_count(editor);
        if (editor->selection_set.count > 1U) count = 0U;
        if (editor->decal_menu_index < count) {
            const SceneDecalInstance *decal = editor_surface_decal_at(
                editor, editor->decal_menu_index);
            if (!decal) return;
            editor->selection.type = SELECTION_DECAL;
            editor->selection.value.decal.id = decal->id;
            editor_reset_selection_set(editor);
            editor->inspector_kind = EDITOR_INSPECTOR_DECAL;
            editor->decal_field = EDITOR_DECAL_FIELD_POSITION_U;
            editor->decal_menu_open = false;
        } else {
            editor->decal_menu_stage = EDITOR_DECAL_MENU_PATTERNS;
            editor->decal_menu_index = 0U;
        }
        return;
    }
    if (editor->decal_menu_stage == EDITOR_DECAL_MENU_PATTERNS) {
        if (editor->decal_menu_index < editor->decal_shortlist_count) {
            if (editor->selection_set.count > 1U)
                (void)unified_editor_place_decal_on_selection(
                    editor, editor->decal_shortlist[editor->decal_menu_index], 1.0, 1.0);
            else
                (void)unified_editor_place_decal(
                    editor, editor->decal_shortlist[editor->decal_menu_index], 1.0, 1.0);
        } else {
            editor->decal_menu_stage = EDITOR_DECAL_MENU_CREATE_DIMENSIONS;
            editor->decal_create_cols = 1U;
            editor->decal_create_rows = 1U;
            editor->decal_create_edit_rows = false;
        }
        return;
    }
    (void)editor_create_empty_decal_pattern(editor);
}

static void editor_adjust_decal_create_dimension(
    UnifiedEditorState *editor, int direction
) {
    size_t *value = editor->decal_create_edit_rows
        ? &editor->decal_create_rows : &editor->decal_create_cols;
    size_t maximum = editor->decal_create_edit_rows
        ? DECAL_PATTERN_ASSET_MAX_ROWS : DECAL_PATTERN_ASSET_MAX_COLS;
    if (direction < 0) {
        if (*value > 1U) (*value)--;
    } else if (*value < maximum) (*value)++;
}

static void editor_handle_light_field_prev(UnifiedEditorState *editor) {
    editor->light_value_editing = false;
    editor->light_value_text_length = 0U;
    editor->light_value_text[0] = '\0';
    if (editor->light_field == EDITOR_LIGHT_FIELD_X)
        editor->light_field = EDITOR_LIGHT_FIELD_FALLOFF;
    else editor->light_field = (EditorLightField)(editor->light_field - 1);
}

static void editor_handle_light_field_next(UnifiedEditorState *editor) {
    editor->light_value_editing = false;
    editor->light_value_text_length = 0U;
    editor->light_value_text[0] = '\0';
    editor->light_field = (EditorLightField)(editor->light_field + 1);
    if (editor->light_field >= EDITOR_LIGHT_FIELD_COUNT)
        editor->light_field = EDITOR_LIGHT_FIELD_X;
}

static void editor_handle_sprite_field_prev(UnifiedEditorState *editor) {
    editor_cancel_light_value_edit(editor);
    if (editor->sprite_field == EDITOR_SPRITE_FIELD_X)
        editor->sprite_field = EDITOR_SPRITE_FIELD_REMOVE;
    else
        editor->sprite_field = (EditorSpriteField)(editor->sprite_field - 1);
}

static void editor_handle_sprite_field_next(UnifiedEditorState *editor) {
    editor_cancel_light_value_edit(editor);
    editor->sprite_field = (EditorSpriteField)(editor->sprite_field + 1);
    if (editor->sprite_field >= EDITOR_SPRITE_FIELD_COUNT)
        editor->sprite_field = EDITOR_SPRITE_FIELD_X;
}

static bool editor_commit_sprite_value(UnifiedEditorState *editor) {
    char *end = NULL;
    double value;
    if (!editor || !editor->light_value_editing ||
        editor->light_value_text_length == 0U) return false;
    value = strtod(editor->light_value_text, &end);
    if (!end || *end != '\0' ||
        unified_editor_set_sprite_field_value(
            editor, editor->sprite_field, value) == CMD_RESULT_INVALID_TARGET) {
        editor->status = EDITOR_STATUS_INVALID_NUMERIC_VALUE;
        return true;
    }
    editor_cancel_light_value_edit(editor);
    return true;
}

static void editor_cancel_light_value_edit(UnifiedEditorState *editor) {
    if (!editor) return;
    editor->light_value_editing = false;
    editor->light_value_text_length = 0U;
    editor->light_value_text[0] = '\0';
}

static void editor_append_light_value_text(UnifiedEditorState *editor,
                                           const char *text) {
    const char *cursor;
    if (!editor || !text) return;
    for (cursor = text; *cursor; cursor++) {
        char ch = *cursor;
        bool allowed = ch >= '0' && ch <= '9';
        if (ch == '.' && strchr(editor->light_value_text, '.') == NULL) allowed = true;
        if (ch == '-' && editor->light_value_text_length == 0U) allowed = true;
        if (!allowed ||
            editor->light_value_text_length + 1U >= sizeof(editor->light_value_text)) {
            continue;
        }
        editor->light_value_text[editor->light_value_text_length++] = ch;
        editor->light_value_text[editor->light_value_text_length] = '\0';
        editor->light_value_editing = true;
    }
}

static void editor_backspace_light_value(UnifiedEditorState *editor) {
    if (!editor || !editor->light_value_editing ||
        editor->light_value_text_length == 0U) return;
    editor->light_value_text[--editor->light_value_text_length] = '\0';
}

static bool editor_commit_light_value(UnifiedEditorState *editor) {
    char *end = NULL;
    double value;
    if (!editor || !editor->light_value_editing ||
        editor->light_value_text_length == 0U) return false;
    value = strtod(editor->light_value_text, &end);
    if (!end || *end != '\0' ||
        unified_editor_set_light_field_value(editor, editor->light_field, value) ==
            CMD_RESULT_INVALID_TARGET) {
        editor->status = EDITOR_STATUS_INVALID_NUMERIC_VALUE;
        return true;
    }
    editor_cancel_light_value_edit(editor);
    return true;
}

static bool editor_commit_decal_value(UnifiedEditorState *editor) {
    char *end = NULL;
    double value;
    if (!editor || !editor->light_value_editing ||
        editor->light_value_text_length == 0U) return false;
    value = strtod(editor->light_value_text, &end);
    if (!end || *end != '\0' ||
        unified_editor_set_decal_field_value(editor, editor->decal_field, value) ==
            CMD_RESULT_INVALID_TARGET) {
        editor->status = EDITOR_STATUS_INVALID_NUMERIC_VALUE;
        return true;
    }
    editor_cancel_light_value_edit(editor);
    return true;
}

static bool editor_commit_ambient_value(UnifiedEditorState *editor) {
    char *end = NULL;
    double value;
    if (!editor || !editor->light_value_editing ||
        editor->light_value_text_length == 0U) return false;
    value = strtod(editor->light_value_text, &end);
    if (!end || *end != '\0' || !isfinite(value) || value < 0.0 || value > 1.0 ||
        unified_editor_set_ambient_intensity(editor, value) != CMD_RESULT_OK) {
        editor->status = EDITOR_STATUS_INVALID_NUMERIC_VALUE;
        return true;
    }
    editor_cancel_light_value_edit(editor);
    return true;
}

static bool editor_is_surface_inspector(const UnifiedEditorState *editor) {
    return editor && (editor->inspector_kind == EDITOR_INSPECTOR_WALL_MATERIAL ||
        editor->inspector_kind == EDITOR_INSPECTOR_FLOOR_SURFACE ||
        editor->inspector_kind == EDITOR_INSPECTOR_CEILING_SURFACE);
}

static int editor_light_repeat_steps(UnifiedEditorState *editor,
                                     const InputState *input,
                                     double delta_seconds) {
    int direction = input->held_arrow_left ? -1 :
                    input->held_arrow_right ? 1 : 0;
    int steps = 0;
    if (direction == 0 || input->editor_decrease_pressed ||
        input->editor_increase_pressed) {
        editor->light_repeat_direction = direction;
        editor->light_repeat_elapsed = direction == 0 ? 0.0 :
            EDITOR_LIGHT_REPEAT_DELAY_SECONDS;
        return 0;
    }
    if (direction != editor->light_repeat_direction) {
        editor->light_repeat_direction = direction;
        editor->light_repeat_elapsed = EDITOR_LIGHT_REPEAT_DELAY_SECONDS;
        return 0;
    }
    if (!isfinite(delta_seconds) || delta_seconds <= 0.0) return 0;
    editor->light_repeat_elapsed -= delta_seconds;
    while (editor->light_repeat_elapsed <= 0.0 &&
           steps < EDITOR_LIGHT_REPEAT_MAX_STEPS_PER_FRAME) {
        editor->light_repeat_elapsed += EDITOR_LIGHT_REPEAT_INTERVAL_SECONDS;
        steps++;
    }
    if (editor->light_repeat_elapsed <= 0.0) {
        editor->light_repeat_elapsed = EDITOR_LIGHT_REPEAT_INTERVAL_SECONDS;
    }
    return steps * direction;
}

/* Reload the current document through the correct boundary: native scenes reload
   natively; anything else (legacy source) re-imports. */
static void editor_reload_document(UnifiedEditorState *editor, const char *path) {
    size_t length;
    if (!editor || !path || path[0] == '\0') return;
    length = strlen(path);
    if (length > 7U && strcmp(path + length - 7U, ".tscene") == 0) {
        (void)unified_editor_open_native(editor, path);
    } else {
        (void)unified_editor_import_legacy(editor, path);
    }
}

static void editor_handle_reload_request(UnifiedEditorState *editor) {
    if (scene_document_is_dirty(&editor->document)) {
        editor->modal = EDITOR_MODAL_RELOAD_PROMPT;
        return;
    }
    editor_reload_document(editor, editor->document.path);
}

static void editor_handle_map_chooser_prev(UnifiedEditorState *editor) {
    if (editor->map_catalog.count == 0) return;
    if (editor->map_chooser_index == 0) {
        editor->map_chooser_index = editor->map_catalog.count - 1;
    } else {
        editor->map_chooser_index--;
    }
}

static void editor_handle_map_chooser_next(UnifiedEditorState *editor) {
    if (editor->map_catalog.count == 0) return;
    editor->map_chooser_index =
        (editor->map_chooser_index + 1) % editor->map_catalog.count;
}

static void editor_return_to_map_chooser(UnifiedEditorState *editor) {
    editor->modal = EDITOR_MODAL_MAP_CHOOSER;
    editor->dirty_open_choice = EDITOR_DIRTY_OPEN_CANCEL;
}

static bool editor_save_succeeded(SceneSaveResult result) {
    return result == SCENE_SAVE_OK ||
           result == SCENE_SAVE_OK_DURABILITY_WARNING;
}

static void editor_attempt_pending_map_load(UnifiedEditorState *editor) {
    const MapCatalogEntry *entry =
        map_catalog_get(&editor->map_catalog, editor->pending_map_index);
    SceneLoadResult result;

    if (!entry) {
        editor->status = EDITOR_STATUS_LOAD_FAILED;
        editor_return_to_map_chooser(editor);
        return;
    }
    editor->modal = EDITOR_MODAL_MAP_CHOOSER;
    if (editor->chooser_kind == EDITOR_CHOOSER_NATIVE_OPEN) {
        result = unified_editor_open_native(editor, entry->path);
    } else {
        /* EDITOR_CHOOSER_LEGACY_CURRENT and EDITOR_CHOOSER_LEGACY_IMPORT both
           import through the SceneDocument boundary. Legacy-current open no
           longer keeps a separate mutable digit-grid document model. */
        result = unified_editor_import_legacy(editor, entry->path);
    }
    if (result != SCENE_LOAD_OK) {
        editor->modal = EDITOR_MODAL_MAP_CHOOSER;
    }
}

static void editor_execute_pending_action(UnifiedEditorState *editor) {
    EditorPendingAction action = editor->pending_action;
    editor->pending_action = EDITOR_PENDING_NONE;
    switch (action) {
        case EDITOR_PENDING_CHOOSER_LOAD:
            editor_attempt_pending_map_load(editor);
            break;
        case EDITOR_PENDING_NEW:
            (void)unified_editor_new_scene(editor);
            break;
        case EDITOR_PENDING_NEW_GENERATED:
            (void)unified_editor_new_generated_scene(editor, &editor->pending_generate);
            break;
        case EDITOR_PENDING_EXIT_TO_MENU:
            editor->request_exit_to_main_menu = true;
            editor->modal = EDITOR_MODAL_NONE;
            break;
        case EDITOR_PENDING_WINDOW_CLOSE:
            editor->request_window_close = true;
            editor->modal = EDITOR_MODAL_NONE;
            break;
        case EDITOR_PENDING_OPEN_CHOOSER:
            (void)unified_editor_begin_native_open(editor, NULL);
            break;
        case EDITOR_PENDING_NONE:
        default:
            editor->modal = EDITOR_MODAL_NONE;
            break;
    }
}

static void editor_request_destructive_action(UnifiedEditorState *editor,
                                              EditorPendingAction action) {
    if (!editor || !editor->active) return;
    editor->pending_action = action;
    if (unified_editor_has_document(editor) &&
        scene_document_is_dirty(&editor->document)) {
        editor->dirty_open_choice = EDITOR_DIRTY_OPEN_CANCEL;
        editor->modal = EDITOR_MODAL_DIRTY_OPEN_PROMPT;
        return;
    }
    editor_execute_pending_action(editor);
}

void unified_editor_request_new(UnifiedEditorState *editor) {
    editor_request_destructive_action(editor, EDITOR_PENDING_NEW);
}

void unified_editor_request_new_generated(UnifiedEditorState *editor,
                                          const MapgenParameters *parameters) {
    if (!editor || !editor->active || !parameters) return;
    /* Capture first: whatever the unsaved-changes prompt answers, the request it applies to is
       the one that was made. */
    editor->pending_generate = *parameters;
    editor_request_destructive_action(editor, EDITOR_PENDING_NEW_GENERATED);
}

void unified_editor_request_window_close(UnifiedEditorState *editor) {
    editor_request_destructive_action(editor, EDITOR_PENDING_WINDOW_CLOSE);
}

static void editor_begin_save_menu(UnifiedEditorState *editor,
                                   bool force_new_path,
                                   EditorModal return_menu) {
    const char *name = scene_document_get_name(&editor->document);
    size_t path_length = editor->document.path
        ? strlen(editor->document.path) : 0U;
    bool has_native_path = path_length > 7U &&
        strcmp(editor->document.path + path_length - 7U, ".tscene") == 0;
    size_t length = has_native_path && name ? strlen(name) : 0U;

    if (length > 64U) length = 64U;
    if (length > 0U) memcpy(editor->save_as_name, name, length);
    editor->save_as_name[length] = '\0';
    editor->save_as_name_length = length;
    editor->save_as_path[0] = '\0';
    editor->status = EDITOR_STATUS_NONE;
    editor->save_menu_stage = EDITOR_SAVE_MENU_EDIT_NAME;
    editor->save_choice = EDITOR_SAVE_OVERWRITE;
    editor->save_return_menu = return_menu;
    editor->save_force_new_path = force_new_path || !has_native_path;
    editor->modal = EDITOR_MENU_SAVE;
}

static bool editor_scene_name_character_valid(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static void editor_append_save_as_text(UnifiedEditorState *editor,
                                       const char *text) {
    bool invalid = false;
    if (!editor || !text) return;
    while (*text != '\0') {
        if (!editor_scene_name_character_valid(*text)) {
            invalid = true;
        } else if (editor->save_as_name_length < 64U) {
            editor->save_as_name[editor->save_as_name_length++] = *text;
            editor->save_as_name[editor->save_as_name_length] = '\0';
            editor->save_force_new_path = true;
        } else {
            invalid = true;
        }
        text++;
    }
    editor->status = invalid ? EDITOR_STATUS_INVALID_SCENE_NAME
                             : EDITOR_STATUS_NONE;
}

static void editor_backspace_save_name(UnifiedEditorState *editor) {
    if (!editor || editor->save_as_name_length == 0U) return;
    editor->save_as_name_length--;
    editor->save_as_name[editor->save_as_name_length] = '\0';
    editor->save_force_new_path = true;
    editor->status = EDITOR_STATUS_NONE;
}

static bool editor_prepare_save_as_path(UnifiedEditorState *editor) {
    const char *root = editor->scene_root ? editor->scene_root : "assets/scenes";
    int written;
    if (editor->save_as_name_length == 0U) {
        editor->status = EDITOR_STATUS_INVALID_SCENE_NAME;
        return false;
    }
    if (!editor->save_force_new_path && editor->document.path) {
        written = snprintf(editor->save_as_path, sizeof(editor->save_as_path),
                           "%s", editor->document.path);
    } else {
        written = snprintf(editor->save_as_path, sizeof(editor->save_as_path),
                           "%s/%s.tscene", root, editor->save_as_name);
    }
    if (written < 0 || (size_t)written >= sizeof(editor->save_as_path)) {
        editor->save_as_path[0] = '\0';
        editor->status = EDITOR_STATUS_SAVE_FAILED;
        return false;
    }
    return true;
}

static void editor_finish_save_menu(UnifiedEditorState *editor) {
    SceneSaveResult result = unified_editor_save_as(
        editor, editor->save_as_path, editor->save_as_name);
    if (editor_save_succeeded(result)) {
        if (editor->pending_action != EDITOR_PENDING_NONE) {
            editor_execute_pending_action(editor);
        } else {
            editor->modal = EDITOR_MODAL_NONE;
        }
    } else {
        editor->save_menu_stage = EDITOR_SAVE_MENU_EDIT_NAME;
        editor->modal = EDITOR_MENU_SAVE;
    }
}

static void editor_confirm_save_menu_name(UnifiedEditorState *editor) {
    struct stat metadata;
    if (!editor_prepare_save_as_path(editor)) return;
    if (stat(editor->save_as_path, &metadata) == 0 &&
        (!editor->document.path ||
         strcmp(editor->save_as_path, editor->document.path) != 0)) {
        editor->save_menu_stage = EDITOR_SAVE_MENU_CONFIRM_OVERWRITE;
        editor->save_choice = EDITOR_SAVE_OVERWRITE;
        return;
    }
    editor_finish_save_menu(editor);
}

static void editor_cancel_save_menu(UnifiedEditorState *editor) {
    if (editor->save_menu_stage == EDITOR_SAVE_MENU_CONFIRM_OVERWRITE) {
        editor->save_menu_stage = EDITOR_SAVE_MENU_EDIT_NAME;
        editor->status = EDITOR_STATUS_NONE;
        return;
    }
    if (editor->save_return_menu != EDITOR_MODAL_NONE) {
        editor->modal = editor->save_return_menu;
        if (editor->save_return_menu == EDITOR_MODAL_EXIT_PROMPT) {
            editor->pending_action = EDITOR_PENDING_NONE;
        }
    } else {
        editor->modal = EDITOR_MODAL_NONE;
        editor->pending_action = EDITOR_PENDING_NONE;
    }
}

static void editor_handle_save_choice_prev(UnifiedEditorState *editor) {
    if (editor->save_choice == EDITOR_SAVE_OVERWRITE) {
        editor->save_choice = (EditorSaveChoice)(EDITOR_SAVE_CHOICE_COUNT - 1);
    } else {
        editor->save_choice = (EditorSaveChoice)(editor->save_choice - 1);
    }
}

static void editor_handle_save_choice_next(UnifiedEditorState *editor) {
    editor->save_choice = (EditorSaveChoice)(
        (editor->save_choice + 1) % EDITOR_SAVE_CHOICE_COUNT);
}

static void editor_confirm_save_overwrite(UnifiedEditorState *editor) {
    switch (editor->save_choice) {
        case EDITOR_SAVE_OVERWRITE:
            editor_finish_save_menu(editor);
            break;
        case EDITOR_SAVE_EDIT_NAME:
            editor->save_menu_stage = EDITOR_SAVE_MENU_EDIT_NAME;
            editor->status = EDITOR_STATUS_NONE;
            break;
        case EDITOR_SAVE_CANCEL:
        default:
            editor_cancel_save_menu(editor);
            break;
    }
}

static void editor_handle_map_chooser_confirm(UnifiedEditorState *editor) {
    if (editor->map_catalog.count == 0 ||
        editor->map_chooser_index >= editor->map_catalog.count) {
        return;
    }
    editor->pending_map_index = editor->map_chooser_index;
    editor_request_destructive_action(editor, EDITOR_PENDING_CHOOSER_LOAD);
}

static void editor_handle_dirty_open_prev(UnifiedEditorState *editor) {
    if (editor->dirty_open_choice == EDITOR_DIRTY_OPEN_CANCEL) {
        editor->dirty_open_choice =
            (EditorDirtyOpenChoice)(EDITOR_DIRTY_OPEN_CHOICE_COUNT - 1);
    } else {
        editor->dirty_open_choice =
            (EditorDirtyOpenChoice)(editor->dirty_open_choice - 1);
    }
}

static void editor_handle_dirty_open_next(UnifiedEditorState *editor) {
    editor->dirty_open_choice = (EditorDirtyOpenChoice)(
        (editor->dirty_open_choice + 1) % EDITOR_DIRTY_OPEN_CHOICE_COUNT);
}

static void editor_handle_dirty_open_confirm(UnifiedEditorState *editor) {
    switch (editor->dirty_open_choice) {
        case EDITOR_DIRTY_OPEN_CANCEL:
            if (editor->pending_action == EDITOR_PENDING_CHOOSER_LOAD) {
                editor_return_to_map_chooser(editor);
            } else {
                editor->modal = EDITOR_MODAL_NONE;
            }
            editor->pending_action = EDITOR_PENDING_NONE;
            break;
        case EDITOR_DIRTY_OPEN_SAVE:
            editor_begin_save_menu(editor, false,
                                   EDITOR_MODAL_DIRTY_OPEN_PROMPT);
            break;
        case EDITOR_DIRTY_OPEN_DISCARD:
            editor_execute_pending_action(editor);
            break;
        default:
            editor_return_to_map_chooser(editor);
            break;
    }
}

static void editor_handle_exit_choice_prev(UnifiedEditorState *editor) {
    if (editor->exit_choice == EDITOR_EXIT_RESUME) {
        editor->exit_choice = (EditorExitChoice)(EDITOR_EXIT_CHOICE_COUNT - 1);
    } else {
        editor->exit_choice = (EditorExitChoice)(editor->exit_choice - 1);
    }
}

static void editor_handle_exit_choice_next(UnifiedEditorState *editor) {
    editor->exit_choice =
        (EditorExitChoice)((editor->exit_choice + 1) % EDITOR_EXIT_CHOICE_COUNT);
}

static void editor_handle_exit_confirm(UnifiedEditorState *editor) {
    switch (editor->exit_choice) {
        case EDITOR_EXIT_RESUME:
        case EDITOR_EXIT_CANCEL:
            editor->modal = EDITOR_MODAL_NONE;
            break;

        case EDITOR_EXIT_SAVE_AND_EXIT:
            editor->pending_action = EDITOR_PENDING_EXIT_TO_MENU;
            editor_begin_save_menu(editor, false, EDITOR_MODAL_EXIT_PROMPT);
            break;

        case EDITOR_EXIT_DISCARD_AND_EXIT:
            editor->request_exit_to_main_menu = true;
            editor->modal = EDITOR_MODAL_NONE;
            break;

        default:
            editor->modal = EDITOR_MODAL_NONE;
            break;
    }
}

static void editor_handle_modal_confirm(UnifiedEditorState *editor) {
    if (editor->modal == EDITOR_MODAL_MATERIAL_COLLISION) {
        if (!editor_apply_material_selection(
                editor, editor->material_collision_id)) {
            editor->status = EDITOR_STATUS_INVALID_MATERIAL;
        }
        return;
    }

    if (editor->modal == EDITOR_MODAL_MATERIAL_OVERWRITE_PROMPT) {
        if (!editor_overwrite_colliding_material(editor)) {
            editor->modal = EDITOR_MODAL_MATERIAL_COLLISION;
        }
        return;
    }

    if (editor->modal == EDITOR_MODAL_MAP_CHOOSER) {
        editor_handle_map_chooser_confirm(editor);
        return;
    }

    if (editor->modal == EDITOR_MODAL_DIRTY_OPEN_PROMPT) {
        editor_handle_dirty_open_confirm(editor);
        return;
    }

    if (editor->modal == EDITOR_MODAL_EXIT_PROMPT) {
        editor_handle_exit_confirm(editor);
        return;
    }

    if (editor->modal == EDITOR_MODAL_LIGHT_REMOVE_PROMPT) {
        editor->modal = EDITOR_MODAL_NONE;
        if (editor->selection.type == SELECTION_LIGHT) {
            (void)unified_editor_remove_light(
                editor, editor->selection.value.light.id);
        }
        return;
    }

    if (editor->modal == EDITOR_MODAL_DECAL_REMOVE_PROMPT) {
        editor->modal = EDITOR_MODAL_NONE;
        if (editor->selection.type == SELECTION_DECAL)
            (void)unified_editor_remove_decal(
                editor, editor->selection.value.decal.id);
        return;
    }

    if (editor->modal == EDITOR_MODAL_SPRITE_REMOVE_PROMPT) {
        editor->modal = EDITOR_MODAL_NONE;
        if (editor->selection.type == SELECTION_SPRITE)
            (void)unified_editor_remove_sprite(
                editor, editor->selection.value.sprite.id);
        return;
    }
    if (editor->modal == EDITOR_MODAL_TRIGGER_REMOVE_PROMPT) {
        editor->modal = EDITOR_MODAL_NONE;
        if (editor->selection.type == SELECTION_TRIGGER)
            (void)unified_editor_remove_trigger(
                editor, editor->selection.value.trigger.id);
        return;
    }
    if (editor->modal == EDITOR_MODAL_OBJECT_REMOVE_PROMPT) {
        editor->modal = EDITOR_MODAL_NONE;
        if (editor->selection.type == SELECTION_OBJECT)
            (void)unified_editor_remove_object(
                editor, editor->selection.value.object.id);
        return;
    }

    if (editor->modal == EDITOR_MODAL_RELOAD_PROMPT) {
        char path_copy[1024];
        path_copy[0] = '\0';
        if (editor->document.path) {
            snprintf(path_copy, sizeof(path_copy), "%s", editor->document.path);
        }
        editor->modal = EDITOR_MODAL_NONE;
        if (path_copy[0] != '\0') {
            editor_reload_document(editor, path_copy);
        }
        return;
    }

    if (editor->modal == EDITOR_MENU_SAVE) {
        if (editor->save_menu_stage == EDITOR_SAVE_MENU_CONFIRM_OVERWRITE) {
            editor_confirm_save_overwrite(editor);
        } else {
            editor_confirm_save_menu_name(editor);
        }
        return;
    }

    editor->modal = EDITOR_MODAL_NONE;
}


EditorInputConsumption unified_editor_update(
    UnifiedEditorState *editor,
    InputState *input,
    Camera *camera,
    double delta_seconds,
    int viewport_columns,
    int viewport_rows
) {
    EditorInputConsumption consumed = {false, false};

    if (!editor || !editor->active || !input) return consumed;
    /* The renderer and the pointer host must agree about the visible region. The
       application reports the scaled region before render; tests report the grid
       through the update seam, so seed the interface region on first use. */
    if (editor->interface_columns == 0 && viewport_columns > 0)
        editor->interface_columns = viewport_columns;
    if (editor->interface_rows == 0 && viewport_rows > 0)
        editor->interface_rows = viewport_rows;
    const int ui_viewport_columns = editor->interface_columns > 0
        ? editor->interface_columns : viewport_columns;
    const int ui_viewport_rows = editor->interface_rows > 0
        ? editor->interface_rows : viewport_rows;
    sprite_animation_player_tick(&editor->runtime_world, editor->assets,
                                 delta_seconds);
    if (camera && isfinite(camera->transform.pos.x) &&
        isfinite(camera->transform.pos.y)) {
        editor->has_player_cell = true;
        editor->player_map_x = (int)floor(camera->transform.pos.x);
        editor->player_map_y = (int)floor(camera->transform.pos.y);
    } else {
        editor->has_player_cell = false;
    }

    /* 1. Invalidate hover every frame before raycast. */
    editor->hover.valid = false;
    editor->hover.distance = 0.0;
    editor->hover.target.type = SELECTION_NONE;
    memset(&editor->hover.target.value, 0, sizeof(editor->hover.target.value));

    {
        const Map *cmap = scene_document_get_map(&editor->document);
        Map *rmap = scene_document_get_map_for_runtime(&editor->document);

        /* 2. Modal input first. */
        if (editor->modal != EDITOR_MODAL_NONE) {
            if (input->editor_cancel_pressed) {
                if (editor->modal == EDITOR_MODAL_MATERIAL_OVERWRITE_PROMPT) {
                    editor->modal = EDITOR_MODAL_MATERIAL_COLLISION;
                } else if (editor->modal == EDITOR_MODAL_MATERIAL_COLLISION) {
                    editor->material_collision_id = 0U;
                    editor->material_picker_open = false;
                    editor->modal = EDITOR_MODAL_NONE;
                } else if (editor->modal == EDITOR_MENU_SAVE) {
                    editor_cancel_save_menu(editor);
                } else if (editor->modal == EDITOR_MODAL_DIRTY_OPEN_PROMPT) {
                    if (editor->pending_action == EDITOR_PENDING_CHOOSER_LOAD) {
                        editor_return_to_map_chooser(editor);
                    } else {
                        editor->pending_action = EDITOR_PENDING_NONE;
                        editor->modal = EDITOR_MODAL_NONE;
                    }
                } else if (editor->modal == EDITOR_MODAL_MAP_CHOOSER &&
                           !unified_editor_has_document(editor)) {
                    editor->modal = EDITOR_MODAL_NONE;
                    editor->request_exit_to_main_menu = true;
                } else {
                    editor->modal = EDITOR_MODAL_NONE;
                }
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_MATERIAL_COLLISION &&
                       input->editor_overwrite_pressed) {
                editor->modal = EDITOR_MODAL_MATERIAL_OVERWRITE_PROMPT;
                editor_mark_keyboard(&consumed);
            } else if (input->editor_confirm_pressed) {
                editor_handle_modal_confirm(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MENU_SAVE &&
                       editor->save_menu_stage == EDITOR_SAVE_MENU_EDIT_NAME &&
                       input->editor_text_backspace_pressed) {
                editor_backspace_save_name(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MENU_SAVE &&
                       editor->save_menu_stage == EDITOR_SAVE_MENU_EDIT_NAME &&
                       input->text_input_len > 0) {
                editor_append_save_as_text(editor, input->text_input);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MENU_SAVE &&
                       editor->save_menu_stage == EDITOR_SAVE_MENU_CONFIRM_OVERWRITE &&
                       input->editor_previous_pressed) {
                editor_handle_save_choice_prev(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MENU_SAVE &&
                       editor->save_menu_stage == EDITOR_SAVE_MENU_CONFIRM_OVERWRITE &&
                       input->editor_next_pressed) {
                editor_handle_save_choice_next(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_MAP_CHOOSER &&
                       input->editor_open_pressed) {
                (void)unified_editor_begin_native_open(editor, NULL);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_MAP_CHOOSER &&
                       input->editor_import_pressed) {
                (void)unified_editor_begin_legacy_import(editor, NULL);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_MAP_CHOOSER &&
                       input->editor_previous_pressed) {
                editor_handle_map_chooser_prev(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_MAP_CHOOSER &&
                       input->editor_next_pressed) {
                editor_handle_map_chooser_next(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_DIRTY_OPEN_PROMPT &&
                       input->editor_previous_pressed) {
                editor_handle_dirty_open_prev(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_DIRTY_OPEN_PROMPT &&
                       input->editor_next_pressed) {
                editor_handle_dirty_open_next(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_EXIT_PROMPT &&
                       input->editor_previous_pressed) {
                editor_handle_exit_choice_prev(editor);
                editor_mark_keyboard(&consumed);
            } else if (editor->modal == EDITOR_MODAL_EXIT_PROMPT &&
                       input->editor_next_pressed) {
                editor_handle_exit_choice_next(editor);
                editor_mark_keyboard(&consumed);
            } else if (input->editor_toggle_mode_pressed ||
                       input->editor_select_pressed ||
                       input->editor_undo_pressed ||
                       input->editor_redo_pressed ||
                       input->editor_save_pressed ||
                       input->editor_save_as_pressed ||
                       input->editor_open_pressed ||
                       input->editor_import_pressed ||
                       input->editor_new_pressed ||
                       input->editor_new_generated_pressed ||
                       input->editor_reload_pressed ||
                       input->editor_text_backspace_pressed ||
                       input->editor_previous_pressed ||
                       input->editor_next_pressed ||
                       input->editor_decrease_pressed ||
                       input->editor_increase_pressed ||
                       input->editor_overwrite_pressed ||
                       input->editor_flow_workspace_pressed ||
                       input->editor_flow_connect_pressed ||
                       input->editor_ui_workspace_pressed) {
                editor_mark_keyboard(&consumed);
            }
            return consumed;
        }

        if (editor->flow_workspace.active) {
            editor_update_flow_workspace(editor, input, ui_viewport_columns,
                                         ui_viewport_rows, &consumed);
            return consumed;
        }

        if (editor->ui_menu_workspace.active) {
            bool handled;
            if (editor->ui_menu_test_mode) {
                editor->last_ui_menu_test_result = editor_update_ui_menu_test(
                    editor, input, ui_viewport_columns, ui_viewport_rows, &handled);
            } else if (input->editor_toggle_mode_pressed &&
                       editor->ui_menu_workspace.has_document) {
                (void)editor_begin_ui_menu_test(
                    editor, ui_viewport_columns, ui_viewport_rows);
                handled = true;
            } else {
                editor->last_ui_menu_result = editor_update_ui_menu_workspace(
                    editor, input, ui_viewport_columns, ui_viewport_rows, &handled);
            }
            if (handled) editor_mark_keyboard(&consumed);
            input->forward = false;
            input->backward = false;
            input->left = false;
            input->right = false;
            consumed.pointer_consumed = true;
            return consumed;
        }

        if (input->editor_flow_workspace_pressed) {
            (void)unified_editor_open_flow_workspace(editor);
            editor_mark_keyboard(&consumed);
            consumed.pointer_consumed = true;
            return consumed;
        }


        if (input->editor_ui_workspace_pressed) {
            (void)unified_editor_open_ui_menu_workspace(editor);
            editor_mark_keyboard(&consumed);
            consumed.pointer_consumed = true;
            return consumed;
        }


        /* 3. Inline numeric entry precedes the normal escape hierarchy. */
        if (input->editor_cancel_pressed) {
            if (editor->object_picker_open) {
                editor->object_picker_open = false;
                editor->object_search_text[0] = '\0';
                editor->object_search_text_length = 0U;
                editor_mark_keyboard(&consumed);
                return consumed;
            } else if (editor->sprite_menu_open) {
                if (editor->sprite_menu_stage == EDITOR_SPRITE_MENU_PAINT) {
                    uint16_t id = editor->sprite_document.id;
                    if (!editor_open_sprite_document(editor, id)) {
                        editor_close_sprite_menu(editor);
                        editor_mark_keyboard(&consumed);
                        return consumed;
                    }
                    editor->sprite_menu_stage = EDITOR_SPRITE_MENU_ACTIONS;
                    editor->sprite_menu_index = 0U;
                } else if (editor->sprite_menu_stage == EDITOR_SPRITE_MENU_LOAD) {
                    editor->sprite_menu_stage = EDITOR_SPRITE_MENU_ACTIONS;
                    editor->sprite_menu_index = 0U;
                } else {
                    editor_close_sprite_menu(editor);
                }
                editor_mark_keyboard(&consumed);
                return consumed;
            } else if (editor->light_value_editing) {
                editor_cancel_light_value_edit(editor);
                editor_mark_keyboard(&consumed);
                return consumed;
            }
            editor_handle_escape(editor, &consumed);
            return consumed;
        }

        /* 4. Mode toggle (no camera mutation). */
        if (input->editor_toggle_mode_pressed) {
            editor->mode = (editor->mode == EDITOR_MODE_WALK)
                ? EDITOR_MODE_EDIT
                : EDITOR_MODE_WALK;
            editor_mark_keyboard(&consumed);
        }

        /* 5. Walk mode: camera moves; edit mode: freeze movement/look. */
        if (unified_editor_has_document(editor) && rmap && camera &&
            !editor->vertical_physics.initialized) {
            SceneHeightView initial_height_view;
            OpticalRuntimeView optical_view;
            uint32_t optical_generation = 0U;
            bool has_optical = scene_document_get_optical_view(
                &editor->document, &optical_view, &optical_generation);
            if (scene_document_get_height_view(
                    &editor->document, &initial_height_view)) {
                (void)vertical_physics_reset_optical(
                    &editor->vertical_physics, camera, rmap, &initial_height_view,
                    has_optical ? &optical_view : NULL, optical_generation);
            }
        }
        if (editor->mode == EDITOR_MODE_WALK &&
            unified_editor_has_document(editor) && rmap) {
            SceneHeightView height_view;
            OpticalRuntimeView optical_view;
            uint32_t optical_generation = 0U;
            bool has_optical = scene_document_get_optical_view(
                &editor->document, &optical_view, &optical_generation);
            double previous_x = camera->transform.pos.x;
            double previous_y = camera->transform.pos.y;
            bool forward = input->forward;
            bool backward = input->backward;
            bool left = input->left;
            bool right = input->right;
            bool jump = input->editor_jump_pressed;
            bool suppress_movement = editor_has_text_entry(editor);
            if (suppress_movement) {
                input->forward = false;
                input->backward = false;
                input->left = false;
                input->right = false;
                input->editor_jump_pressed = false;
            }
            if (scene_document_get_height_view(&editor->document, &height_view)) {
                VerticalPhysicsResult physics_result;
                if (input->editor_jump_pressed)
                    (void)vertical_physics_jump_optical(
                        &editor->vertical_physics, camera, rmap, &height_view,
                        has_optical ? &optical_view : NULL, optical_generation);
                camera_update_with_objects(
                    camera, rmap, input, delta_seconds, viewport_rows,
                    has_optical ? &optical_view : NULL, optical_generation,
                    editor->runtime_world.objects,
                    (size_t)editor->runtime_world.num_objects);
                if (!editor->vertical_physics.grounded) {
                    double scale = height_view.movement.air_control_scale;
                    camera->transform.pos.x = previous_x +
                        (camera->transform.pos.x - previous_x) * scale;
                    camera->transform.pos.y = previous_y +
                        (camera->transform.pos.y - previous_y) * scale;
                }
                physics_result = vertical_physics_step_optical(
                    &editor->vertical_physics, camera, rmap, &height_view,
                    previous_x, previous_y, delta_seconds,
                    has_optical ? &optical_view : NULL, optical_generation);
                if (physics_result == VERTICAL_PHYSICS_BLOCKED_STEP ||
                    physics_result == VERTICAL_PHYSICS_BLOCKED_CLEARANCE) {
                    editor->status = EDITOR_STATUS_PLAYER_BLOCKED;
                } else if (physics_result == VERTICAL_PHYSICS_OK &&
                           editor->status == EDITOR_STATUS_PLAYER_BLOCKED) {
                    editor->status = EDITOR_STATUS_NONE;
                }
            }
            input->forward = forward; input->backward = backward;
            input->left = left; input->right = right;
            input->editor_jump_pressed = jump;
            editor_tick_triggers(editor, camera, delta_seconds);
        } else {
            consumed.pointer_consumed = true;
        }

        /* 6. Hover ray every frame (both modes; aim freezes in edit). */
        if (unified_editor_has_document(editor) && cmap) {
            EditorHit hit = editor_raycast_selection(camera, cmap);
            SceneHeightView height_view;
            const SceneHeightView *heights = scene_document_get_height_view(
                &editor->document, &height_view) ? &height_view : NULL;
            size_t light_count = 0U;
            const SceneLight *lights = scene_document_get_lights(
                &editor->document, &light_count);
            double max_distance = config_get()->raycast_max_distance;
            if (max_distance <= 0.0) max_distance = 20.0;
            editor->hover = editor_pick_light_selection(
                camera, lights, light_count, hit, max_distance,
                EDITOR_LIGHT_PICK_RADIUS);
            editor->hover = editor_pick_object_selection(
                camera, editor->document.objects, editor->document.object_count,
                editor->hover, max_distance, EDITOR_LIGHT_PICK_RADIUS);
            {
                size_t sprite_count = 0U;
                const SceneSpriteInstance *sprites = scene_document_get_sprites(
                    &editor->document, &sprite_count);
                editor->hover = editor_pick_sprite_selection(
                    camera, sprites, sprite_count, editor->hover, max_distance,
                    EDITOR_SPRITE_PICK_RADIUS);
            }
            {
                size_t trigger_count = 0U;
                const SceneTrigger *triggers = scene_document_get_triggers(
                    &editor->document, &trigger_count);
                editor->hover = editor_pick_trigger_selection(
                    camera, triggers, trigger_count, editor->hover, max_distance);
            }
            editor->hover = editor_pick_horizontal_surface_selection_height(
                camera, cmap, heights, editor->hover, viewport_rows, max_distance);
        }
    }

    /* 7. Select hovered wall. */
    if (input->editor_select_pressed && !consumed.keyboard_consumed &&
        !editor_has_text_entry(editor)) {
        editor_handle_select(editor, &consumed);
    }

    if (!consumed.keyboard_consumed && editor->inspector_open &&
        (input->ctrl_left || input->ctrl_right || input->ctrl_up || input->ctrl_down)) {
        int dx = input->ctrl_left ? -1 : (input->ctrl_right ? 1 : 0);
        int dy = input->ctrl_up ? -1 : (input->ctrl_down ? 1 : 0);
        (void)unified_editor_extend_selection(editor, camera, dx, dy);
        editor_mark_keyboard(&consumed);
    }

    /* 8. Inspector navigation (only while open). */
    if (!consumed.keyboard_consumed && editor->inspector_open) {
        if (editor->object_picker_open && input->editor_text_backspace_pressed) {
            editor_backspace_object_search(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor->object_picker_open && input->text_input_len > 0) {
            editor_append_object_search(editor, input->text_input);
            editor_mark_keyboard(&consumed);
        } else if (editor->object_picker_open && input->editor_previous_pressed) {
            size_t count = editor->object_search_result_count;
            if (count > 0U) editor->object_picker_index =
                editor->object_picker_index == 0U ? count - 1U
                                                  : editor->object_picker_index - 1U;
            editor_mark_keyboard(&consumed);
        } else if (editor->object_picker_open && input->editor_next_pressed) {
            size_t count = editor->object_search_result_count;
            if (count > 0U) editor->object_picker_index =
                (editor->object_picker_index + 1U) % count;
            editor_mark_keyboard(&consumed);
        } else if (editor->object_picker_open && input->editor_confirm_pressed) {
            editor_confirm_object_picker(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor_handle_sprite_menu_input(editor, input)) {
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->optical_menu_open &&
            editor->transparency_menu_open && input->editor_previous_pressed) {
            editor_step_transparency_field(editor, -1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->optical_menu_open &&
                   editor->transparency_menu_open && input->editor_next_pressed) {
            editor_step_transparency_field(editor, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->optical_menu_open &&
                   editor->transparency_menu_open &&
                   (input->editor_decrease_pressed || input->editor_increase_pressed)) {
            int direction = input->editor_decrease_pressed ? -1 : 1;
            if (editor->transparency_field == EDITOR_TRANSPARENCY_FIELD_MASTER) {
                (void)unified_editor_step_selected_transparency(editor, direction);
            } else {
                editor->optical_field = transparency_optical_field(
                    editor->transparency_field);
                (void)unified_editor_step_selected_optical(editor, direction);
            }
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->optical_menu_open &&
                   editor->transparency_menu_open && input->editor_confirm_pressed) {
            if (editor->transparency_field == EDITOR_TRANSPARENCY_FIELD_MASTER) {
                (void)unified_editor_clear_selected_transparency_override(editor);
            } else {
                editor->optical_field = transparency_optical_field(
                    editor->transparency_field);
                (void)unified_editor_toggle_selected_optical_inherit(editor);
            }
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->optical_menu_open &&
            input->editor_previous_pressed) {
            editor->optical_menu_index = editor->optical_menu_index == 0U
                ? 3U : editor->optical_menu_index - 1U;
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->optical_menu_open &&
                   input->editor_next_pressed) {
            editor->optical_menu_index = (editor->optical_menu_index + 1U) %
                4U;
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->optical_menu_open &&
                   (input->editor_decrease_pressed || input->editor_increase_pressed)) {
            int direction = input->editor_decrease_pressed ? -1 : 1;
            if (editor->optical_menu_index == 0U) {
                unified_editor_toggle_optical_scope(editor);
            } else if (editor->optical_menu_index == 1U) {
                editor->optical_field = EDITOR_OPTICAL_FIELD_PLAYER_BLOCKS;
                (void)unified_editor_step_selected_optical(editor, direction);
            } else if (editor->optical_menu_index == 3U) {
                editor->optical_field = EDITOR_OPTICAL_FIELD_REFLECTIVITY;
                (void)unified_editor_step_selected_optical(editor, direction);
            }
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->optical_menu_open &&
                   input->editor_confirm_pressed) {
            if (editor->optical_menu_index == 0U) {
                unified_editor_toggle_optical_scope(editor);
            } else if (editor->optical_menu_index == 2U) {
                editor->transparency_menu_open = true;
                editor->transparency_field = EDITOR_TRANSPARENCY_FIELD_MASTER;
            } else {
                editor->optical_field = editor->optical_menu_index == 1U
                    ? EDITOR_OPTICAL_FIELD_PLAYER_BLOCKS
                    : EDITOR_OPTICAL_FIELD_REFLECTIVITY;
                (void)unified_editor_toggle_selected_optical_inherit(editor);
            }
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->movement_menu_open &&
            input->editor_previous_pressed) {
            editor_step_movement_field(editor, -1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->movement_menu_open &&
                   input->editor_next_pressed) {
            editor_step_movement_field(editor, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->movement_menu_open &&
                   input->editor_decrease_pressed) {
            (void)unified_editor_step_movement_parameter(
                editor, editor->movement_field, -1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->movement_menu_open &&
                   input->editor_increase_pressed) {
            (void)unified_editor_step_movement_parameter(
                editor, editor->movement_field, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->decal_menu_open &&
            input->editor_previous_pressed) {
            editor_step_decal_menu(editor, -1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->decal_menu_open &&
                   input->editor_next_pressed) {
            editor_step_decal_menu(editor, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->decal_menu_open &&
                   input->editor_confirm_pressed) {
            editor_confirm_decal_menu(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->decal_menu_open &&
                   input->editor_decrease_pressed) {
            if (editor->decal_menu_stage == EDITOR_DECAL_MENU_CREATE_DIMENSIONS)
                editor_adjust_decal_create_dimension(editor, -1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && editor->decal_menu_open &&
                   input->editor_increase_pressed) {
            if (editor->decal_menu_stage == EDITOR_DECAL_MENU_CREATE_DIMENSIONS)
                editor_adjust_decal_create_dimension(editor, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
            editor->surface_field == EDITOR_SURFACE_FIELD_AMBIENT &&
            editor->light_value_editing && input->editor_confirm_pressed) {
            (void)editor_commit_ambient_value(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
            editor->surface_field == EDITOR_SURFACE_FIELD_AMBIENT &&
            input->text_input_len > 0) {
            editor_append_light_value_text(editor, input->text_input);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   editor->material_picker_open &&
                   input->editor_text_backspace_pressed) {
            editor_backspace_material_search(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   editor->material_picker_open && input->text_input_len > 0) {
            editor_append_material_search(editor, input->text_input);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   editor->material_picker_open && input->editor_previous_pressed) {
            editor_handle_picker_prev(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   editor->material_picker_open && input->editor_next_pressed) {
            editor_handle_picker_next(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   input->editor_decrease_pressed &&
                   editor->surface_field == EDITOR_SURFACE_FIELD_HEIGHT) {
            (void)unified_editor_step_selected_height(editor, -1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   input->editor_increase_pressed &&
                   editor->surface_field == EDITOR_SURFACE_FIELD_HEIGHT) {
            (void)unified_editor_step_selected_height(editor, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   input->editor_decrease_pressed &&
                   editor->surface_field == EDITOR_SURFACE_FIELD_GRAVITY_DIRECTION) {
            (void)unified_editor_step_selected_gravity_direction(editor, -1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   input->editor_increase_pressed &&
                   editor->surface_field == EDITOR_SURFACE_FIELD_GRAVITY_DIRECTION) {
            (void)unified_editor_step_selected_gravity_direction(editor, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   input->editor_decrease_pressed &&
                   editor->surface_field == EDITOR_SURFACE_FIELD_GRAVITY_SCALE) {
            (void)unified_editor_step_selected_gravity_scale(editor, -1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) &&
                   input->editor_increase_pressed &&
                   editor->surface_field == EDITOR_SURFACE_FIELD_GRAVITY_SCALE) {
            (void)unified_editor_step_selected_gravity_scale(editor, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && input->editor_previous_pressed) {
            editor_step_surface_field(editor, -1);
            editor_cancel_light_value_edit(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && input->editor_next_pressed) {
            editor_step_surface_field(editor, 1);
            editor_cancel_light_value_edit(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor_is_surface_inspector(editor) && input->editor_confirm_pressed) {
            editor_handle_surface_confirm(editor); editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_LIGHT &&
                   !editor->light_value_editing &&
                   input->editor_confirm_pressed &&
                   editor->light_field == EDITOR_LIGHT_FIELD_REMOVE) {
            editor->modal = EDITOR_MODAL_LIGHT_REMOVE_PROMPT;
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_LIGHT &&
            editor->light_value_editing && input->editor_confirm_pressed) {
            (void)editor_commit_light_value(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_LIGHT &&
                   editor->light_value_editing &&
                   input->editor_text_backspace_pressed) {
            editor_backspace_light_value(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_LIGHT &&
                   editor->light_field != EDITOR_LIGHT_FIELD_REMOVE &&
                   input->text_input_len > 0) {
            editor_append_light_value_text(editor, input->text_input);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_DECAL &&
                   !editor->light_value_editing && input->editor_confirm_pressed &&
                   editor->decal_field == EDITOR_DECAL_FIELD_REMOVE) {
            editor->modal = EDITOR_MODAL_DECAL_REMOVE_PROMPT;
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_DECAL &&
                   editor->light_value_editing && input->editor_confirm_pressed) {
            (void)editor_commit_decal_value(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_DECAL &&
                   editor->light_value_editing &&
                   input->editor_text_backspace_pressed) {
            editor_backspace_light_value(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_DECAL &&
                   editor->decal_field != EDITOR_DECAL_FIELD_REMOVE &&
                   input->text_input_len > 0) {
            editor_append_light_value_text(editor, input->text_input);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_previous_pressed &&
            editor->inspector_kind == EDITOR_INSPECTOR_WALL_MATERIAL) {
            editor_handle_picker_prev(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_next_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_WALL_MATERIAL) {
            editor_handle_picker_next(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_confirm_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_WALL_MATERIAL) {
            editor_handle_confirm_apply(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_previous_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_LIGHT) {
            editor_handle_light_field_prev(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_next_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_LIGHT) {
            editor_handle_light_field_next(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_previous_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_DECAL) {
            editor_cancel_light_value_edit(editor);
            editor->decal_field = editor->decal_field == EDITOR_DECAL_FIELD_POSITION_U
                ? (EditorDecalField)(EDITOR_DECAL_FIELD_COUNT - 1)
                : (EditorDecalField)(editor->decal_field - 1);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_previous_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_TRIGGER) {
            editor->trigger_field = editor->trigger_field == EDITOR_TRIGGER_FIELD_MIN_X
                ? EDITOR_TRIGGER_FIELD_REMOVE
                : (EditorTriggerField)(editor->trigger_field - 1);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_previous_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_OBJECT) {
            editor->object_field = editor->object_field == EDITOR_OBJECT_FIELD_X
                ? EDITOR_OBJECT_FIELD_REMOVE
                : (EditorObjectField)(editor->object_field - 1);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_next_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_OBJECT) {
            editor->object_field = (EditorObjectField)(
                (editor->object_field + 1) % EDITOR_OBJECT_FIELD_COUNT);
            editor_mark_keyboard(&consumed);
        } else if ((input->editor_decrease_pressed || input->editor_increase_pressed) &&
                   editor->inspector_kind == EDITOR_INSPECTOR_OBJECT &&
                   (editor->object_field == EDITOR_OBJECT_FIELD_X ||
                    editor->object_field == EDITOR_OBJECT_FIELD_Y ||
                    editor->object_field == EDITOR_OBJECT_FIELD_DIRECTION)) {
            (void)editor_step_object_field(
                editor, input->editor_decrease_pressed ? -1 : 1);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_confirm_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_OBJECT &&
                   editor->object_field == EDITOR_OBJECT_FIELD_ASSET) {
            editor->object_picker_open = true;
            editor->object_search_text[0] = '\0';
            editor->object_search_text_length = 0U;
            editor_rebuild_object_search(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_confirm_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_OBJECT &&
                   editor->object_field == EDITOR_OBJECT_FIELD_REMOVE) {
            editor->modal = EDITOR_MODAL_OBJECT_REMOVE_PROMPT;
            editor_mark_keyboard(&consumed);
        } else if (input->editor_next_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_TRIGGER) {
            editor->trigger_field = (EditorTriggerField)(
                (editor->trigger_field + 1) % EDITOR_TRIGGER_FIELD_COUNT);
            editor_mark_keyboard(&consumed);
        } else if ((input->editor_decrease_pressed || input->editor_increase_pressed) &&
                   editor->inspector_kind == EDITOR_INSPECTOR_TRIGGER &&
                   editor->trigger_field != EDITOR_TRIGGER_FIELD_REMOVE &&
                   editor->trigger_field != EDITOR_TRIGGER_FIELD_CONDITION) {
            (void)unified_editor_step_trigger_field(
                editor, editor->trigger_field,
                input->editor_decrease_pressed ? -1 : 1);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_confirm_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_TRIGGER) {
            if (editor->trigger_field == EDITOR_TRIGGER_FIELD_REMOVE)
                editor->modal = EDITOR_MODAL_TRIGGER_REMOVE_PROMPT;
            else if (editor->trigger_field == EDITOR_TRIGGER_FIELD_ACTION)
                (void)unified_editor_step_trigger_field(
                    editor, editor->trigger_field, 1);
            else if (editor->trigger_field == EDITOR_TRIGGER_FIELD_PAYLOAD) {
                (void)editor_confirm_trigger_payload(editor);
            }
            editor_mark_keyboard(&consumed);
        } else if (input->editor_next_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_DECAL) {
            editor_cancel_light_value_edit(editor);
            editor->decal_field = (EditorDecalField)(
                (editor->decal_field + 1) % EDITOR_DECAL_FIELD_COUNT);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_decrease_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_DECAL) {
            if (editor->decal_field != EDITOR_DECAL_FIELD_REMOVE)
                (void)unified_editor_step_decal_field(
                    editor, editor->decal_field, -1);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_increase_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_DECAL) {
            if (editor->decal_field != EDITOR_DECAL_FIELD_REMOVE)
                (void)unified_editor_step_decal_field(
                    editor, editor->decal_field, 1);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_SPRITE &&
                   !editor->light_value_editing &&
                   input->editor_confirm_pressed &&
                   editor->sprite_field == EDITOR_SPRITE_FIELD_PATTERN) {
            (void)editor_begin_selected_sprite_pattern(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_SPRITE &&
                   !editor->light_value_editing &&
                   input->editor_confirm_pressed &&
                   editor->sprite_field == EDITOR_SPRITE_FIELD_REMOVE) {
            editor->modal = EDITOR_MODAL_SPRITE_REMOVE_PROMPT;
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_SPRITE &&
                   editor->light_value_editing &&
                   input->editor_confirm_pressed) {
            (void)editor_commit_sprite_value(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_SPRITE &&
                   editor->light_value_editing &&
                   input->editor_text_backspace_pressed) {
            editor_backspace_light_value(editor);
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_SPRITE &&
                   editor->sprite_field != EDITOR_SPRITE_FIELD_REMOVE &&
                   input->text_input_len > 0) {
            editor_append_light_value_text(editor, input->text_input);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_previous_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_SPRITE) {
            editor_handle_sprite_field_prev(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_next_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_SPRITE) {
            editor_handle_sprite_field_next(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_decrease_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_SPRITE) {
            if (editor->sprite_field == EDITOR_SPRITE_FIELD_X ||
                editor->sprite_field == EDITOR_SPRITE_FIELD_Y)
                (void)unified_editor_step_sprite_field(
                    editor, editor->sprite_field, -1);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_increase_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_SPRITE) {
            if (editor->sprite_field == EDITOR_SPRITE_FIELD_X ||
                editor->sprite_field == EDITOR_SPRITE_FIELD_Y)
                (void)unified_editor_step_sprite_field(
                    editor, editor->sprite_field, 1);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_decrease_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_LIGHT) {
            if (editor->light_field != EDITOR_LIGHT_FIELD_REMOVE) {
                (void)unified_editor_step_light_field(
                    editor, editor->light_field, -1);
                editor->light_repeat_direction = input->held_arrow_left ? -1 : 0;
                editor->light_repeat_elapsed = input->held_arrow_left
                    ? EDITOR_LIGHT_REPEAT_DELAY_SECONDS : 0.0;
            } else {
                editor->light_repeat_direction = 0;
                editor->light_repeat_elapsed = 0.0;
            }
            editor_mark_keyboard(&consumed);
        } else if (input->editor_increase_pressed &&
                   editor->inspector_kind == EDITOR_INSPECTOR_LIGHT) {
            if (editor->light_field != EDITOR_LIGHT_FIELD_REMOVE) {
                (void)unified_editor_step_light_field(
                    editor, editor->light_field, 1);
                editor->light_repeat_direction = input->held_arrow_right ? 1 : 0;
                editor->light_repeat_elapsed = input->held_arrow_right
                    ? EDITOR_LIGHT_REPEAT_DELAY_SECONDS : 0.0;
            } else {
                editor->light_repeat_direction = 0;
                editor->light_repeat_elapsed = 0.0;
            }
            editor_mark_keyboard(&consumed);
        } else if (editor->inspector_kind == EDITOR_INSPECTOR_LIGHT &&
                   !editor->light_value_editing &&
                   editor->light_field != EDITOR_LIGHT_FIELD_REMOVE) {
            int repeat = editor_light_repeat_steps(editor, input, delta_seconds);
            int direction = repeat < 0 ? -1 : 1;
            int count = repeat < 0 ? -repeat : repeat;
            while (count-- > 0) {
                (void)unified_editor_step_light_field(
                    editor, editor->light_field, direction);
            }
            if (repeat != 0) editor_mark_keyboard(&consumed);
        }
    }
    /* 9. Global edit actions. */
    if (!consumed.keyboard_consumed) {
        if (input->editor_undo_pressed) {
            (void)unified_editor_undo(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_redo_pressed) {
            (void)unified_editor_redo(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_save_pressed) {
            editor_begin_save_menu(editor, false, EDITOR_MODAL_NONE);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_save_as_pressed) {
            editor_begin_save_menu(editor, true, EDITOR_MODAL_NONE);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_open_pressed) {
            /* Ask about unsaved changes before the chooser opens, not after a target is
               chosen: the choice belongs to leaving this document. */
            editor_request_destructive_action(editor, EDITOR_PENDING_OPEN_CHOOSER);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_import_pressed) {
            (void)unified_editor_begin_legacy_import(editor, NULL);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_new_pressed) {
            unified_editor_request_new(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_new_generated_pressed) {
            /* Default parameters for now: the seed and size screen is a presentation
               follow-up, and defaulting keeps every generated map reproducible (seed 1)
               rather than inventing a new seed the user never sees and cannot re-enter. */
            MapgenParameters parameters = mapgen_parameters_default();
            unified_editor_request_new_generated(editor, &parameters);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_reload_pressed) {
            editor_handle_reload_request(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_place_light_pressed &&
                   !editor_has_text_entry(editor)) {
            (void)unified_editor_place_light(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_place_sprite_pressed &&
                   !editor_has_text_entry(editor)) {
            (void)editor_create_and_place_sprite_canvas(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_place_trigger_pressed &&
                   !editor_has_text_entry(editor)) {
            (void)unified_editor_place_trigger(editor);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_place_object_pressed &&
                   !editor_has_text_entry(editor)) {
            uint16_t object_id = 0U;
            for (uint16_t id = 1U; id < OBJECT_ID_CAPACITY; id++)
                if (editor->assets->objects[id].loaded) { object_id = id; break; }
            (void)unified_editor_place_object(editor, object_id);
            editor_mark_keyboard(&consumed);
        } else if (input->editor_previous_pressed ||
                   input->editor_next_pressed ||
                   input->editor_confirm_pressed ||
                   input->editor_decrease_pressed ||
                   input->editor_increase_pressed) {
            /* Recognized but no-op outside inspector; still consume. */
            editor_mark_keyboard(&consumed);
        }
    }

    return consumed;
}

/* ---- Editor menu panel ----
 *
 * The submenus that come up while editing a wall, ceiling or floor are panels, not
 * pause menus: they sit in the corner of the frame so the world stays visible while
 * you work, and they carry the styling the menu work established -- a bordered bed of
 * the panel/border roles, a title row, the hint, and entries two rows apart so the
 * focused entry takes the shared focus perimeter and its chase, exactly as an
 * authored focused button draws it. The scene browser was rebuilt on this form first
 * (commit "rebuild the editor scene browser as a palette-driven panel"); the surface
 * inspector follows it. Placement is unchanged: the panel replaces the ragged
 * column-1 list in the same corner.
 */
#define EDITOR_MENU_ROW_STEP UI_EDITOR_PANEL_ROW_STEP
#define EDITOR_MENU_MAX_ROWS UI_EDITOR_PANEL_MAX_ROWS
#define EDITOR_MENU_PAD UI_EDITOR_PANEL_PAD
#define EDITOR_MENU_COLUMN_GAP UI_EDITOR_PANEL_COLUMN_GAP
#define EDITOR_MENU_MARGIN UI_EDITOR_PANEL_MARGIN

typedef UiEditorPanelRow EditorMenuRow;

#define editor_menu_panel_render ui_editor_panel_render
#define editor_menu_panel_measure ui_editor_panel_measure
#define editor_menu_collect ui_editor_panel_collect
#define editor_menu_panel_bed ui_editor_panel_bed
#define editor_menu_put ui_editor_panel_put

/* Row collection, measurement and rendering are shared with the authored-menu
   workspace; see ui_editor_panel.c. The local names are aliases so the editor's
   many callers keep their original vocabulary. */

/* The sprite menu's two list stages, collected as menu rows: the actions list and the
   saved-sprite load list. The paint stage is not here -- it is a canvas screen of its own
   (see editor_render_sprite_paint_screen), because it draws the sprite canvas together
   with its own menu column rather than a list of entries. */
static void editor_collect_sprite_menu_rows(
    const UnifiedEditorState *editor, EditorMenuRow *rows, size_t *count,
    const UiAppWorkbenchPalette *palette, SDL_Color dim, SDL_Color hi
) {
    static const char *actions[3] = {
        "Load existing...", "Save pattern", "Edit/Paint"
    };
    char line[160];
    if (!editor || !rows || !count || !palette || !editor->sprite_menu_open) return;
    if (editor->sprite_menu_stage == EDITOR_SPRITE_MENU_ACTIONS) {
        size_t action;
        for (action = 0U; action < 3U; action++) {
            snprintf(line, sizeof(line), "   %s %s",
                     editor->sprite_menu_index == action ? ">" : " ",
                     actions[action]);
            editor_menu_collect(rows, count, line,
                                editor->sprite_menu_index == action ? hi : dim, palette);
        }
    } else if (editor->sprite_menu_stage == EDITOR_SPRITE_MENU_LOAD) {
        size_t index;
        size_t visible = UI_EDITOR_PANEL_MAX_ROWS - 2U;
        size_t start;
        editor_menu_collect(rows, count,
                            "LOAD SPRITE  Up/Down  Enter=load  Esc=back",
                            palette->primary_text, palette);
        if (editor->sprite_shortlist_count == 0U)
            editor_menu_collect(rows, count, "(no saved sprite files)",
                                palette->secondary_text, palette);
        start = ui_editor_panel_window_start(editor->sprite_shortlist_count,
                                             editor->sprite_menu_index, visible);
        for (index = start; index < editor->sprite_shortlist_count &&
                     *count < UI_EDITOR_PANEL_MAX_ROWS; index++) {
            snprintf(line, sizeof(line), "%s sprite pattern:%u",
                     editor->sprite_menu_index == index ? ">" : " ",
                     (unsigned)editor->sprite_shortlist[index]);
            editor_menu_collect(rows, count, line,
                                editor->sprite_menu_index == index ? hi : dim, palette);
        }
    }
}

/* The painter's arrangement: the controls are the shared panel at the frame's top left, and
   the three canvases are right-aligned at the top of the region the screen shows, a padding
   margin in from its right edge and a fixed gap apart (owner direction, 2026-10-13: "the
   menu top left aligned, canvas/previews top right aligned. Dont press right up on the edge
   of the screen, have some padding and arrange it neatly with good alignment"). The menu is
   the canvas's only neighbour on the screen, so either horizontal key that would leave the
   canvas enters it and either horizontal key returns. Right-aligned means right-aligned to
   the *screen*: the compositor scales the editor's surface by the UI scale into the
   display's own buffer and crops it, so the frame's far edge is not drawn at a raised scale
   (at the owner's 200% the 260-column frame shows 130 columns). That is what
   `editor_interface_columns` is for, and it is why the block is never pinned to the frame's
   own edge. */
#define SPRITE_PAINT_TOP 4
#define SPRITE_PAINT_PANEL_GAP 3
#define SPRITE_PAINT_MARGIN 2
#define SPRITE_PAINT_GAP 2

/* One sprite canvas: the drawable area walled off cell by cell by a character lattice --
   '+' where the lines cross, '-' along a row, '|' along a column -- with every drawable
   cell one character inside its own box. The lattice's outer ring *is* the frame: the
   active canvas is walled in bright white with bright content, a preview in the quieter
   role, so which of the three is being painted is never in question. The background is
   blank black and nothing else is drawn on it: the canvas is the work (owner direction,
   2026-10-13: "The canvas should have a frame around the drawable area in bright white.
   The previews on either side of it should have a dimmer frame ... give the canvas a blank
   black background, and use characters to impose a visible cell grid").
   A mark in every cell -- one '.' per empty cell -- was *not* that grid: it read as dirt
   on the canvas, and a field of marks is not a lattice (owner, 2026-10-14: "The canvas also
   is filled with dots, not a grid, which is wrong"). The grid is therefore drawn as lines
   between the cells, so the background stays blank and the cells are visible both before
   anything is painted in them and under everything painted in them. */
#define SPRITE_CANVAS_CELL 2   /* one character of content, one of line, per cell */

static int editor_sprite_canvas_span(int cells) {
    return cells * SPRITE_CANVAS_CELL + 1;
}

static void editor_draw_sprite_canvas(
    Grid *grid, int box_x, int box_y, int columns, int rows,
    const PatternCell *cells, size_t cell_columns, bool active,
    SDL_Color bg, const UiAppWorkbenchPalette *palette
) {
    const SDL_Color frame = active ? palette->primary_text : palette->secondary_text;
    const SDL_Color content = active ? palette->primary_text : palette->secondary_text;
    /* The grid is a divider, so it takes the divider role and is the same grid on all
       three canvases: which of them is being painted is told by the frame and the content,
       exactly as the owner described it. */
    const SDL_Color lattice = palette->border;
    const int span_columns = editor_sprite_canvas_span(columns);
    const int span_rows = editor_sprite_canvas_span(rows);
    int row;
    int column;
    if (!grid || !palette || columns <= 0 || rows <= 0) return;
    for (row = 0; row < span_rows; row++) {
        for (column = 0; column < span_columns; column++) {
            const bool on_row_line = row % SPRITE_CANVAS_CELL == 0;
            const bool on_column_line = column % SPRITE_CANVAS_CELL == 0;
            const bool on_frame = row == 0 || column == 0 ||
                                  row == span_rows - 1 || column == span_columns - 1;
            if (!on_row_line && !on_column_line) continue;   /* a cell: drawn below */
            (void)grid_set(grid, box_x + column, box_y + row,
                           (on_row_line && on_column_line) ? (uint8_t)'+'
                               : on_row_line ? (uint8_t)'-' : (uint8_t)'|',
                           on_frame ? frame : lattice, bg);
        }
    }
    for (row = 0; row < rows; row++) {
        for (column = 0; column < columns; column++) {
            const PatternCell cell = (cells && cell_columns &&
                                      (size_t)column < cell_columns)
                ? cells[(size_t)row * cell_columns + (size_t)column]
                : (PatternCell){0};
            const bool empty = cell.glyph == 0U || cell.glyph == (uint8_t)' ';
            /* An empty cell is a *space*, not a zero glyph and not a mark: the editor layer
               is copied cell by cell and a zero glyph is skipped as "nothing here", so a
               space is what keeps the canvas's own black background over the world. */
            (void)grid_set(grid, box_x + column * SPRITE_CANVAS_CELL + 1,
                           box_y + row * SPRITE_CANVAS_CELL + 1,
                           empty ? (uint8_t)' ' : cell.glyph, content, bg);
        }
    }
}

/* The sprite paint stage: the painter's own screen.
 *
 * The controls are the shared panel, top left, with every line about as long as the others so
 * the panel is not a bowtie with two long rows and a narrow middle. The three canvases are top
 * right, right-aligned inside the region the screen shows with a padding margin, each in its
 * own frame: previous, the active canvas, next. They are three *fixed slots* and the canvas
 * being painted always takes the middle one, so it does not move when a frame is added or
 * removed. The canvases carry nothing but their frame, their blank black background and their
 * cell grid -- the canvas is the work, so nothing is ever drawn over it.
 */
static void editor_render_sprite_paint_screen(
    const UnifiedEditorState *editor, Grid *grid, int *row,
    const UiAppWorkbenchPalette *palette, double now_ms, bool reduced_motion,
    SDL_Color bg
) {
    static const char *frame_actions[7] = {
        "Previous frame", "Next frame", "Add frame", "Remove frame",
        "FPS -1", "FPS +1", "Toggle loop"
    };
    static const char *const hint = "Left/Right=menu  Esc=discard";
    EditorMenuRow rows[EDITOR_MENU_MAX_ROWS];
    size_t count = 0U;
    char line[160];
    const SpriteDocumentFrame *previous;
    const SpriteDocumentFrame *next;
    int span;
    int total;
    int x;
    int active_x;
    int screen_columns;
    int block_left;
    int panel_width = 0;
    int below_panel;
    size_t action;
    if (!editor || !grid || !row || !palette || !editor->sprite_menu_open) return;
    if (editor->sprite_menu_stage != EDITOR_SPRITE_MENU_PAINT) return;

    (void)snprintf(line, sizeof(line), "Frame %zu/%zu",
                   editor->sprite_document.selected_frame + 1U,
                   editor->sprite_document.frame_count);
    editor_menu_collect(rows, &count, line, palette->primary_text, palette);
    (void)snprintf(line, sizeof(line), "fps %.3g",
                   editor->sprite_document.frames_per_second);
    editor_menu_collect(rows, &count, line, palette->secondary_text, palette);
    (void)snprintf(line, sizeof(line), "loop %s",
                   editor->sprite_document.loop ? "true" : "false");
    editor_menu_collect(rows, &count, line, palette->secondary_text, palette);
    for (action = 0U; action < 7U; action++) {
        const bool selected =
            editor->sprite_paint_focus == EDITOR_SPRITE_PAINT_FOCUS_MENU &&
            editor->sprite_paint_menu_index == action;
        (void)snprintf(line, sizeof(line), "%s %s", selected ? ">" : " ",
                       frame_actions[action]);
        editor_menu_collect(rows, &count, line,
                            selected ? palette->primary_text : palette->secondary_text,
                            palette);
    }
    editor_menu_collect(rows, &count, "Type=paint  Backspace=erase",
                        palette->secondary_text, palette);
    (void)snprintf(line, sizeof(line), "[ / ]=material:%d  Ctrl+S=save",
                   editor->sprite_paint_material);
    editor_menu_collect(rows, &count, line, palette->secondary_text, palette);
    if (editor->sprite_document.dirty)
        editor_menu_collect(rows, &count, "UNSAVED", palette->primary_text, palette);
    /* The panel goes down first and returns the first row clear below it: the status line
       and any prompt the editor draws after this screen belong there, never on the panel.
       The panel's own width is measured with the same helper the panel draws itself with, so
       the two can never disagree about where the block would have to start if the screen left
       it no room at the far edge. */
    below_panel = editor_menu_panel_render(grid, 1, SPRITE_PAINT_TOP, "SPRITE PAINT", "",
                                           rows, count, hint, NULL, now_ms,
                                           reduced_motion, palette);
    editor_menu_panel_measure(rows, count, "SPRITE PAINT", "", hint, NULL,
                              grid->width - 2, NULL, &panel_width);

    previous = sprite_document_previous_frame(&editor->sprite_document);
    next = sprite_document_next_frame(&editor->sprite_document);
    /* The owner's arrangement (2026-10-13): "the menu top left aligned, canvas/previews top
       right aligned. Dont press right up on the edge of the screen, have some padding and
       arrange it neatly with good alignment." So the block is right-aligned inside the
       columns the *screen* shows -- `editor_interface_columns`, the region a raised UI scale
       leaves visible -- with a padding margin, never beside the menu and never against the
       frame's far edge (which a raised scale crops: at the owner's 200% the frame is 260
       columns wide and the screen shows 130 of them). The menu keeps its corner; the block
       takes the room the menu has left, a gap past the menu's own edge, and the padding margin
       is measured from the screen's edge rather than the frame's.
       The block is **three fixed slots** -- previous, the canvas being painted, next -- and
       the canvas being painted always takes the middle one, whether or not the neighbours are
       there, so it sits in the same columns alone and flanked (owner, 2026-10-14: "The canvas
       shouldnt move when adding more frames. It should be in the same location no matter
       what. The location its in when there are frames added ... should be the location it
       always sits"). A canvas is as wide as its lattice -- one character of line for every
       character of cell -- so a slot is measured from `editor_sprite_canvas_span`, never from
       the pattern's own column count. */
    screen_columns = editor_interface_columns(editor, grid);
    block_left = 1 + panel_width + SPRITE_PAINT_PANEL_GAP;
    span = editor_sprite_canvas_span((int)editor->sprite_document.cols);
    total = span * 3 + SPRITE_PAINT_GAP * 2;
    x = screen_columns - SPRITE_PAINT_MARGIN - total;
    /* When the screen cannot hold the panel and the three slots, the slots keep their order and
       slide right rather than the canvas being painted moving on its own. */
    if (x < block_left) x = block_left;
    active_x = x + span + SPRITE_PAINT_GAP;
    if (active_x + span > screen_columns) {
        /* Last resort, when even the middle slot cannot fit beside the menu on the screen the
           user has: the canvas being painted is the work, so it keeps the room the menu left
           and the reserved neighbour slots are given up. */
        previous = NULL;
        next = NULL;
        active_x = screen_columns - SPRITE_PAINT_MARGIN - span;
        if (active_x < block_left) active_x = block_left;
    }
    if (active_x < 1) active_x = 1;
    /* A frame of a sprite shares the document's dimensions -- every frame the editor creates
       does, so a slot is exactly a canvas wide -- and a frame that is wider than the canvas
       being painted (only a hand-edited file can make one) is left out rather than allowed to
       cover the work. */
    if (previous && editor_sprite_canvas_span((int)previous->cols) > span) previous = NULL;
    if (next && editor_sprite_canvas_span((int)next->cols) > span) next = NULL;
    if (previous)
        editor_draw_sprite_canvas(grid, active_x - span - SPRITE_PAINT_GAP, SPRITE_PAINT_TOP,
                                  (int)previous->cols, (int)previous->rows, previous->cells,
                                  previous->cols, false, bg, palette);
    editor_draw_sprite_canvas(grid, active_x, SPRITE_PAINT_TOP,
                              (int)editor->sprite_document.cols,
                              (int)editor->sprite_document.rows,
                              editor->sprite_document.cells,
                              editor->sprite_document.cols, true, bg, palette);
    if (editor->sprite_paint_focus == EDITOR_SPRITE_PAINT_FOCUS_CANVAS &&
        editor->sprite_document.cols > 0U && editor->sprite_document.rows > 0U) {
        const size_t cursor_x = editor->sprite_paint_x < editor->sprite_document.cols
            ? editor->sprite_paint_x : editor->sprite_document.cols - 1U;
        const size_t cursor_y = editor->sprite_paint_y < editor->sprite_document.rows
            ? editor->sprite_paint_y : editor->sprite_document.rows - 1U;
        const PatternCell cell = editor->sprite_document.cells[
            cursor_y * editor->sprite_document.cols + cursor_x];
        const bool empty = cell.glyph == 0U || cell.glyph == (uint8_t)' ';
        /* The cursor cell is the inverse -- the bright role behind the bed's own colour, the
           identity's way of marking a state -- so it reads on an empty cell and on a painted
           one alike, and needs no hue of its own. It sits on the cell's own character, the
           one the lattice walls off, so the grid never shifts under the cursor. */
        (void)grid_set(grid, active_x + (int)cursor_x * SPRITE_CANVAS_CELL + 1,
                       SPRITE_PAINT_TOP + (int)cursor_y * SPRITE_CANVAS_CELL + 1,
                       empty ? (uint8_t)'_' : cell.glyph, bg, palette->primary_text);
    }
    if (next)
        editor_draw_sprite_canvas(grid, active_x + span + SPRITE_PAINT_GAP, SPRITE_PAINT_TOP,
                                  (int)next->cols, (int)next->rows, next->cells,
                                  next->cols, false, bg, palette);
    /* Everything drawn after this screen starts below both the panel and the canvas block:
       the status line and a prompt (unsaved changes, a save, the exit choices) are the
       editor's own, and none of them may land on the menu or on the work. */
    *row = SPRITE_PAINT_TOP + editor_sprite_canvas_span((int)editor->sprite_document.rows) + 1;
    if (below_panel > *row) *row = below_panel;
}


static const char *editor_flow_reference_result(FlowReferenceResult result) {
    switch (result) {
        case FLOW_REFERENCE_OK: return "OK";
        case FLOW_REFERENCE_INVALID_GRAPH: return "invalid graph";
        case FLOW_REFERENCE_MISSING_ASSET: return "missing asset";
        case FLOW_REFERENCE_TYPE_MISMATCH: return "type mismatch";
        case FLOW_REFERENCE_MISSING_PORT: return "missing/stale port";
        case FLOW_REFERENCE_INVALID_ARGUMENT: return "flow unavailable";
        default: return "invalid catalog/reference";
    }
}

static const char *editor_flow_document_result(FlowDocumentResult result) {
    switch (result) {
        case FLOW_DOCUMENT_UNREACHABLE_NODE: return "would leave a node unreachable";
        case FLOW_DOCUMENT_DUPLICATE_SOURCE_PORT: return "source port is already connected";
        case FLOW_DOCUMENT_MISSING_NODE: return "node is missing";
        case FLOW_DOCUMENT_INVALID_PORT: return "port is invalid";
        case FLOW_DOCUMENT_FULL: return "graph capacity reached";
        case FLOW_DOCUMENT_ID_EXHAUSTED: return "graph identity/history exhausted";
        default: return "graph must remain valid";
    }
}

static const char *editor_flow_node_type(FlowNodeType type) {
    if (type == FLOW_NODE_SCENE) return "Scene";
    if (type == FLOW_NODE_MENU) return "Menu";
    return "Start";
}


static void editor_render_ui_menu_workspace(const UnifiedEditorState *editor,
                                            Grid *grid) {
    UiEditorPresentationDiagnostics diagnostics = {0};
    UiAppWorkbenchPalette palette;
    const char *flow_status = NULL;
    Cell runtime_cells[EDITOR_UI_PREVIEW_MAX_WIDTH * EDITOR_UI_PREVIEW_MAX_HEIGHT];
    uint8_t runtime_touched[EDITOR_UI_PREVIEW_MAX_WIDTH * EDITOR_UI_PREVIEW_MAX_HEIGHT];
    UiCanvas runtime_canvas;
    int runtime_width = editor->ui_menu_test_runtime.viewport_width;
    int runtime_height = editor->ui_menu_test_runtime.viewport_height;
    if (!ui_app_theme_workbench_palette(&palette)) return;
    if (editor->ui_menu_test_reference_result != FLOW_REFERENCE_INVALID_ARGUMENT)
        flow_status = editor_flow_reference_result(editor->ui_menu_test_reference_result);
    if (editor->ui_menu_test_mode && runtime_width > 0 && runtime_height > 0 &&
        runtime_width <= EDITOR_UI_PREVIEW_MAX_WIDTH &&
        runtime_height <= EDITOR_UI_PREVIEW_MAX_HEIGHT) {
        runtime_canvas = (UiCanvas){
            runtime_width, runtime_height, runtime_cells, runtime_touched};
        if (ui_menu_runtime_render(&editor->ui_menu_test_runtime, &runtime_canvas) ==
            UI_MENU_RUNTIME_OK)
            diagnostics.runtime_canvas = &runtime_canvas;
    }
    diagnostics.flow_status = flow_status;
    diagnostics.target_type = editor_flow_node_type(editor->ui_menu_test_target_type);
    diagnostics.target_name = editor->ui_menu_test_target_name;
    diagnostics.target_id = editor->ui_menu_test_target_id;
    diagnostics.test_mode = editor->ui_menu_test_mode;
    if (editor->ui_menu_hover_valid)
        diagnostics.hover_element_id = editor->ui_menu_hover_element_id;
    diagnostics.target_valid = editor->ui_menu_test_target_valid;
    {
        UiRenderTheme preview_theme = editor_ui_preview_theme_for(&palette);
        (void)ui_editor_presentation_render_viewport(
            &editor->ui_menu_workspace, editor->last_ui_menu_result,
            editor->assets, &preview_theme, &diagnostics, 0.0, grid,
            editor_interface_columns(editor, grid), editor_interface_rows(editor, grid));
    }
    return;
}

/* ---- Scene browser surface (the editor's OPEN SCENE / IMPORT LEGACY MAP list) ----
 *
 * A display surface over the editor, in the family of the authored menus: the
 * surface-extent living-field material fills the frame and a centred block of
 * title, count, rows and hint sits on it, replacing the ragged column-1 list.
 * Every colour is a ui_app_theme_workbench_palette() role -- replacing the editor
 * interface's literals with tokens is the sanctioned work of
 * UI_LOOK_AND_FEEL_REFERENCE_OF_RECORD.md §5.1 (§2, §3.1, §4.2, and its
 * 2026-10-07 scope note, under which a mode-selection display surface is governed
 * by §1 while the editor's editing panes stay white-dominant) -- and the selected
 * row takes the shared focus perimeter with its chase, exactly as an authored
 * focused button does. This extends the existing overlay renderer rather than
 * adding a pane renderer (§5.2 rejection 9). See
 * docs/reviews/2026-10-09-editor-scene-browser-display-surface.md.
 */
#define EDITOR_BROWSER_VISIBLE 9
/* The authored menu's rhythm: one row per entry, entries three rows apart, so the
   shared focus perimeter lands on the blank rows either side. */
#define EDITOR_BROWSER_ROW_STEP 3

static void editor_browser_put(Grid *grid, int x, int y, int columns,
                               const char *text, SDL_Color fg,
                               const UiAppWorkbenchPalette *palette) {
    int column;
    if (!text || columns <= 0) return;
    for (column = 0; text[column] != '\0' && column < columns; column++)
        (void)grid_set(grid, x + column, y, (uint8_t)text[column], fg,
                       palette->canvas);
}

static void editor_browser_put_centred(Grid *grid, int center_x, int row,
                                       int max_columns, const char *text,
                                       SDL_Color fg,
                                       const UiAppWorkbenchPalette *palette) {
    int columns = (int)strlen(text);
    if (columns > max_columns) columns = max_columns;
    editor_browser_put(grid, center_x - columns / 2, row, columns, text, fg, palette);
}

/* The surface material for an editor menu surface: the same surface-extent
   living_field the authored menus use, one shared evaluator, the field covering the
   whole display, no editor-only material and no asset carrying a size. `name` names
   the synthesised container, field and layout so each surface is its own specimen. */
static bool editor_menu_field(Grid *grid, const char *name, double now_ms,
                              bool reduced_motion) {
    UiElement container = {0};
    UiElement field = {0};
    UiLayout layout = {0};

    (void)snprintf(container.name, sizeof(container.name), "%s", name);
    container.type = UI_ELE_CONTAINER;
    container.layout = (UiElementLayout){0, 0, UI_COORD_ABSOLUTE,
                                         grid->width, grid->height};
    container.visible = 1;
    container.align = UI_ALIGN_LEFT;
    (void)snprintf(container.style, sizeof(container.style), "%s", "plain");
    (void)snprintf(container.transition, sizeof(container.transition), "%s", "none");
    (void)snprintf(container.focus_effect, sizeof(container.focus_effect), "%s", "none");

    (void)snprintf(field.name, sizeof(field.name), "%s_field", name);
    field.type = UI_ELE_ANIMATION;
    /* extent=surface: the surface is the display, exactly as for a menu. */
    field.layout = (UiElementLayout){0, 0, UI_COORD_ABSOLUTE, 0, 0};
    field.extent = UI_EXTENT_SURFACE;
    field.visible = 1;
    field.z_index = -1;
    field.align = UI_ALIGN_LEFT;
    (void)snprintf(field.preset, sizeof(field.preset), "%s", "living_field");
    (void)snprintf(field.target, sizeof(field.target), "%s", name);
    (void)snprintf(field.trigger, sizeof(field.trigger), "%s", "while_visible");
    (void)snprintf(field.orientation, sizeof(field.orientation), "%s", "horizontal");
    (void)snprintf(field.style, sizeof(field.style), "%s", "plain");
    (void)snprintf(field.transition, sizeof(field.transition), "%s", "none");
    (void)snprintf(field.focus_effect, sizeof(field.focus_effect), "%s", "none");

    (void)snprintf(layout.name, sizeof(layout.name), "%s", name);
    (void)snprintf(layout.transition, sizeof(layout.transition), "%s", "none");
    layout.elements[0] = &container;
    layout.elements[1] = &field;
    layout.element_count = 2;
    return ui_animation_render_layout(&layout, grid, now_ms, reduced_motion, false,
                                      UI_ANIMATION_EVENT_WHILE_VISIBLE);
}

/* Panel bed, material, row measurement and rendering live in ui_editor_panel.c. */

/* ---- Modal prompts ----
 *
 * A prompt (unsaved changes, material collision, overwrite, remove, the exit choices, the
 * save menu) is a dialog drawn *over* the menu while it is up -- it is not a menu of its
 * own -- but it is still the editor's own text, so it must never read through the menu's:
 * printed straight through the panel, "Document is DIRTY" landed in the middle of
 * "Inspector: sprite instance" and the two lines were illegible. The block is therefore
 * collected first and drawn on the shared editor panel (ui_editor_panel.c): the same bed,
 * the same living-shore material and the same focus perimeter every menu uses, so the
 * selected choice is *framed* instead of marked with a literal '>' that prints through
 * the panel. The dialog is never cropped: text is wrapped to the panel's own column
 * first, and if the menu has left the dialog no room it slides up until it clears the
 * footer, because a dialog owns its rows wherever it is placed.
 */
#define EDITOR_PROMPT_MAX_LINES 16
typedef struct {
    int row;             /* the row the line was printed on */
    char text[160];
    SDL_Color colour;
} EditorPromptLine;

static void editor_prompt_collect(EditorPromptLine *lines, size_t *count, int row,
                                  const char *text, SDL_Color colour) {
    if (!lines || !count || *count >= EDITOR_PROMPT_MAX_LINES) return;
    lines[*count].row = row;
    (void)snprintf(lines[*count].text, sizeof(lines[*count].text), "%s",
                   text ? text : "");
    lines[*count].colour = colour;
    (*count)++;
}

/* The panel clips one line per entry, so prompt text is wrapped to the panel's own text
   column before it is collected: a save path or a scene diagnostic is never cropped. */
#define EDITOR_PROMPT_CHUNK 160
/* ui_editor_panel_collect copies an entry's label into an 80-cell buffer, so a chunk
   wider than that would be clipped there instead of wrapping here. */
#define EDITOR_PROMPT_TEXT_MAX 79

static int editor_prompt_text_columns(int columns) {
    /* The panel's own measure adds pad on both sides plus a two-cell frame, and the panel
       starts at column 1: the text column keeps the whole dialog inside the region. */
    int text_columns = columns - 3 - 2 * UI_EDITOR_PANEL_PAD;
    if (text_columns > EDITOR_PROMPT_TEXT_MAX) text_columns = EDITOR_PROMPT_TEXT_MAX;
    if (text_columns < 8) text_columns = 8;
    return text_columns;
}

/* The number of characters of `text` that fit in one entry, broken at a space. */
static size_t editor_prompt_break(const char *text, int text_columns) {
    const size_t length = text ? strlen(text) : 0U;
    size_t split;
    if (length <= (size_t)text_columns) return length;
    split = (size_t)text_columns;
    while (split > 0U && text[split - 1U] != ' ') split--;
    return split > 0U ? split - 1U : (size_t)text_columns;
}

/* Hand one collected line to the panel block, continuing it on the next entry when it
   is wider than the panel. ui_editor_panel_collect classifies the row by the colour it
   was drawn with and drops a leading '>' marker, which is what frames the selection. */
static void editor_prompt_push(UiEditorPanelRow *rows, size_t *count, const char *text,
                               SDL_Color colour, int text_columns,
                               const UiAppWorkbenchPalette *palette) {
    char chunk[EDITOR_PROMPT_CHUNK];
    const char *rest = text ? text : "";
    while (*count < UI_EDITOR_PANEL_MAX_ROWS) {
        size_t take;
        /* Leading spaces are the source's own indentation; the panel sets its own. */
        while (*rest == ' ') rest++;
        if (*rest == '\0') break;
        take = editor_prompt_break(rest, text_columns);
        (void)snprintf(chunk, sizeof(chunk), "%.*s", (int)take, rest);
        ui_editor_panel_collect(rows, count, chunk, colour, palette);
        rest += take;
    }
}

/* Draw the prompt as a dialog on the shared panel, inside the editor's visible region:
   the first line is the heading, the rest is the block. The dialog keeps clear of the
   footer's two rows by sliding up, so it is never cropped and never covers the keys. */
static void editor_prompt_render(Grid *grid, const EditorPromptLine *lines, size_t count,
                                 int columns, const UiAppWorkbenchPalette *palette,
                                 double now_ms, bool reduced_motion) {
    UiEditorPanelRow rows[UI_EDITOR_PANEL_MAX_ROWS];
    char title[EDITOR_PROMPT_CHUNK];
    size_t row_count = 0U;
    size_t title_columns;
    int text_columns;
    int height;
    int y;
    size_t i;
    if (!grid || !palette || !lines || count == 0U) return;
    if (columns <= 0 || columns > grid->width) columns = grid->width;
    text_columns = editor_prompt_text_columns(columns);
    title_columns = editor_prompt_break(lines[0].text, text_columns);
    (void)snprintf(title, sizeof(title), "%.*s", (int)title_columns, lines[0].text);
    if (title_columns < strlen(lines[0].text))
        editor_prompt_push(rows, &row_count, lines[0].text + title_columns,
                           lines[0].colour, text_columns, palette);
    for (i = 1U; i < count; i++)
        editor_prompt_push(rows, &row_count, lines[i].text, lines[i].colour,
                           text_columns, palette);
    y = lines[0].row;
    if (y < 0) y = 0;
    height = ui_editor_panel_planned_height(row_count, false, false, y, grid->height);
    if (y + height > grid->height - 2) {
        /* The editor's footer owns the last two rows; a dialog the menu has left no room
           for slides up until it clears them. Moving up only relaxes the fit, so the
           re-measure cannot fail to converge. */
        y = grid->height - 2 - height;
        if (y < 0) y = 0;
        height = ui_editor_panel_planned_height(row_count, false, false, y, grid->height);
        if (y + height > grid->height - 2) y = grid->height - 2 - height;
        if (y < 0) y = 0;
    }
    (void)ui_editor_panel_render(grid, 1, y, title, "", rows, row_count, NULL, NULL,
                                 now_ms, reduced_motion, palette);
}


/* The scene browser laid out the way an authored menu screen is: the field fills
   the display, and title, count, entries and hint form one centred block -- the
   title above the middle, the entries at the menu's three-row rhythm with the
   shared focus perimeter hugging the focused row, the hint below them. The block
   stays near the middle because a display surface cannot always be shown whole:
   the compositor centres a surface larger than the screen (a 260x160 surface at
   a raised UI scale) and crops its edges, so a line authored at the surface's
   foot, like a footer row, would be cut off. Behaviour (keys, catalog, selection)
   is untouched. */
static void editor_render_scene_browser(Grid *grid, const UnifiedEditorState *editor,
                                        const UiAppWorkbenchPalette *palette,
                                        double now_ms, bool reduced_motion) {
    const bool native = editor->chooser_kind == EDITOR_CHOOSER_NATIVE_OPEN;
    const size_t total = editor->map_catalog.count;
    const int center_x = grid->width / 2;
    const int listed = total == 0U ? 1
                      : total < (size_t)EDITOR_BROWSER_VISIBLE ? (int)total
                                                               : EDITOR_BROWSER_VISIBLE;
    const int block = listed * EDITOR_BROWSER_ROW_STEP;
    /* The block is the two header rows, the entry rows and the hint row. */
    const int title_row = grid->height / 2 - (block + 4) / 2;
    const int first_row = title_row + EDITOR_BROWSER_ROW_STEP;
    const int hint_row = title_row + block + 2;
    char count_text[32];
    size_t start = 0U;
    size_t i;

    /* The material goes down first and the labels over it: the field fills only
       blank cells, so the text keeps its interior spaces and stays crisp while
       the material fills behind it. */
    (void)editor_menu_field(grid, "editor_scene_browser", now_ms, reduced_motion);

    editor_browser_put_centred(grid, center_x, title_row, grid->width - 8,
                               native ? "OPEN SCENE" : "IMPORT LEGACY MAP",
                               palette->primary_text, palette);
    (void)snprintf(count_text, sizeof(count_text), "%lu / %lu",
                   (unsigned long)(total == 0U ? 0U : editor->map_chooser_index + 1U),
                   (unsigned long)total);
    editor_browser_put_centred(grid, center_x, title_row + 1, grid->width - 8,
                               count_text, palette->secondary_text, palette);
    editor_browser_put_centred(grid, center_x, hint_row, grid->width - 8,
                               native ? "Up/Down  Enter=open  Ctrl+I=import  Esc=cancel"
                                      : "Up/Down  Enter=import  Ctrl+O=open  Esc=cancel",
                               palette->secondary_text, palette);

    if (total == 0U) {
        editor_browser_put_centred(grid, center_x, first_row, grid->width - 8,
                                   native ? "(no .tscene files found)"
                                          : "(no legacy .txt files found)",
                                   palette->secondary_text, palette);
        return;
    }
    if (editor->map_chooser_index >= EDITOR_BROWSER_VISIBLE)
        start = editor->map_chooser_index - (EDITOR_BROWSER_VISIBLE - 1);
    if (start + EDITOR_BROWSER_VISIBLE > total && total >= EDITOR_BROWSER_VISIBLE)
        start = total - EDITOR_BROWSER_VISIBLE;

    for (i = 0U; i < EDITOR_BROWSER_VISIBLE && start + i < total; i++) {
        const size_t index = start + i;
        const int row = first_row + (int)i * EDITOR_BROWSER_ROW_STEP;
        const MapCatalogEntry *entry = map_catalog_get(&editor->map_catalog, index);
        const char *label = entry ? entry->name : "?";
        const bool selected = index == editor->map_chooser_index;
        /* The perimeter hugs the label the way it hugs an authored button. */
        const int columns = (int)strlen(label) + 2;

        /* The focused entry brightens the way an authored focused button does;
           the perimeter marks it as well. */
        editor_browser_put_centred(grid, center_x, row, grid->width - 8, label,
                                   selected ? palette->primary_text
                                            : palette->secondary_text,
                                   palette);
        if (selected)
            ui_ele_focus_perimeter_draw(grid, center_x - columns / 2, row, columns, 1,
                                        now_ms, reduced_motion, palette->focus,
                                        palette->canvas);
    }
}


/* ---- Game-flow node graph ----
 *
 * The flow workspace is an editing instrument, not a menu: the canvas stays black,
 * the shared panel carries the status and selection, and the graph itself is the
 * document. Nodes are laid out deterministically from Start; edges are orthogonal
 * and drawn behind the node boxes. Exactly one indicator moves: the selected node's
 * perimeter. The detail list beside the graph never carries a second chase.
 */
#define FLOW_GRAPH_PANEL_WIDTH 46
#define FLOW_GRAPH_MIN_AREA 24

static void flow_graph_put(Grid *grid, int x, int y, int columns, const char *text,
                           SDL_Color fg, SDL_Color bg, int left, int top,
                           int right, int bottom) {
    int column;
    if (!grid || !text) return;
    for (column = 0; text[column] != '\0' && column < columns; column++) {
        const int at_x = x + column;
        if (at_x < left || at_x >= right || y < top || y >= bottom) continue;
        (void)grid_set(grid, at_x, y, (uint8_t)text[column], fg, bg);
    }
}

static void flow_graph_hline(Grid *grid, int x1, int x2, int y, SDL_Color fg,
                             SDL_Color bg, int left, int top, int right, int bottom) {
    int x;
    if (y < top || y >= bottom) return;
    if (x1 > x2) { int swap = x1; x1 = x2; x2 = swap; }
    for (x = x1; x <= x2; x++) {
        if (x < left || x >= right) continue;
        (void)grid_set(grid, x, y, '-', fg, bg);
    }
}

static void flow_graph_vline(Grid *grid, int y1, int y2, int x, SDL_Color fg,
                             SDL_Color bg, int left, int top, int right, int bottom) {
    int y;
    if (x < left || x >= right) return;
    if (y1 > y2) { int swap = y1; y1 = y2; y2 = swap; }
    for (y = y1; y <= y2; y++) {
        if (y < top || y >= bottom) continue;
        (void)grid_set(grid, x, y, '|', fg, bg);
    }
}

static void flow_graph_corner(Grid *grid, int x, int y, SDL_Color fg, SDL_Color bg,
                              int left, int top, int right, int bottom) {
    if (x < left || x >= right || y < top || y >= bottom) return;
    (void)grid_set(grid, x, y, '+', fg, bg);
}

static void flow_row_set(EditorMenuRow *row, const char *text, const char *detail,
                         bool focused, bool strong) {
    if (!row) return;
    (void)snprintf(row->text, sizeof(row->text), "%.44s", text ? text : "");
    (void)snprintf(row->detail, sizeof(row->detail), "%.63s", detail ? detail : "");
    row->focused = focused;
    row->strong = strong;
    row->note = false;
}

/* The inspector helpers below precede the node/port label helpers they use;
   these declarations keep that ordering local and readable. */
static void flow_node_label(const FlowNode *node, char *out, size_t capacity);
static const FlowEdge *flow_edge_for_port(const FlowDocument *document,
                                          const FlowNode *node, const char *port);
static const char *flow_port_at(const FlowWorkspace *workspace,
                                const FlowNode *node, size_t index);
static void flow_target_label(const FlowDocument *document, FlowNodeId id,
                              char *out, size_t capacity);


/* What the highlighted inspector row will do. This replaces the old mode-based
   hint, where Enter meant three different things depending on an invisible
   cursor depth. */
static void flow_inspector_hint(const UnifiedEditorState *editor, char *out,
                                size_t capacity) {
    const FlowWorkspace *workspace = &editor->flow_workspace;
    const FlowNode *node = flow_workspace_selected_node(workspace);
    const size_t ports = flow_workspace_connection_count(workspace);
    const size_t index = editor->flow_inspector_index;
    char label[64];
    char target[64];
    if (!out || capacity == 0U) return;
    if (!node) {
        (void)snprintf(out, capacity, "No node selected.");
        return;
    }
    if (index < ports) {
        const char *port = flow_port_at(workspace, node, index);
        const FlowEdge *edge = port
            ? flow_edge_for_port(&workspace->document, node, port) : NULL;
        if (!port) {
            (void)snprintf(out, capacity, "No port at this row.");
        } else if (edge) {
            flow_target_label(&workspace->document, edge->target_id,
                              target, sizeof(target));
            (void)snprintf(out, capacity,
                           "Enter changes where '%s' leads (now %s). Backspace disconnects it.",
                           port, target);
        } else {
            (void)snprintf(out, capacity,
                           "Enter chooses a destination for the free port '%s'.",
                           port);
        }
        return;
    }
    if (index == ports) {
        const size_t used = flow_workspace_outgoing_for(workspace, node);
        if (ports == 0U && node->type == FLOW_NODE_START) {
            (void)snprintf(out, capacity,
                           "No destinations yet: author a Scene or Menu asset first.");
        } else if (ports == 0U) {
            flow_node_label(node, label, sizeof(label));
            (void)snprintf(out, capacity,
                           "%s has no ports; author one in its asset first.", label);
        } else if (used >= ports) {
            (void)snprintf(out, capacity,
                           "All %zu ports are connected. Disconnect one before adding a node.",
                           ports);
        } else {
            (void)snprintf(out, capacity,
                           "Enter adds a Scene or Menu from the catalog to the first free port.");
        }
        return;
    }
    flow_node_label(node, label, sizeof(label));
    (void)snprintf(out, capacity,
                   "Enter removes %s from the flow. Backspace does the same.", label);
}

/* Build the inspector's actionable rows in order: ports, Add node, Remove node.
   Section labels are strong, non-focusable rows. The window follows the focused
   action so a node with many ports never pushes the actions off screen. */
static void flow_build_inspector_rows(const UnifiedEditorState *editor,
                                      const FlowWorkspace *workspace,
                                      const FlowNode *node,
                                      EditorMenuRow *rows, size_t *count,
                                      size_t visible) {
    const size_t ports = flow_workspace_connection_count(workspace);
    const bool can_remove = node && node->type != FLOW_NODE_START;
    const size_t actions = ports + 1U + (can_remove ? 1U : 0U);
    size_t focus = editor->flow_inspector_index;
    size_t window = visible > 2U ? visible - 2U : 1U;
    size_t start;
    size_t end;
    size_t action;
    char line[160];
    char detail[160];
    if (!rows || !count || !node) return;
    if (focus >= actions) focus = 0U;
    start = ui_editor_panel_window_start(actions, focus, window);
    end = start + window;
    if (end > actions) end = actions;
    if (start == 0U && ports > 0U && *count < UI_EDITOR_PANEL_MAX_ROWS)
        flow_row_set(&rows[(*count)++], "PORTS", "", false, true);
    for (action = start; action < end && *count < UI_EDITOR_PANEL_MAX_ROWS;
         action++) {
        if (action == ports) {
            if (*count < UI_EDITOR_PANEL_MAX_ROWS)
                flow_row_set(&rows[(*count)++], "ACTIONS", "", false, true);
            else break;
        }
        if (action < ports) {
            const char *port = flow_port_at(workspace, node, action);
            const FlowEdge *edge = port
                ? flow_edge_for_port(&workspace->document, node, port) : NULL;
            if (!port) {
                (void)snprintf(line, sizeof(line), "port %zu", action + 1U);
                (void)snprintf(detail, sizeof(detail), "(unavailable)");
            } else if (edge) {
                flow_target_label(&workspace->document, edge->target_id,
                                  detail, sizeof(detail));
                {
                    char connected[96];
                    (void)snprintf(connected, sizeof(connected), "-> %.80s", detail);
                    (void)snprintf(detail, sizeof(detail), "%s", connected);
                }
                (void)snprintf(line, sizeof(line), "%s", port);
            } else {
                (void)snprintf(line, sizeof(line), "%s", port);
                (void)snprintf(detail, sizeof(detail), "(not connected)");
            }
            flow_row_set(&rows[(*count)++], line, detail, action == focus, false);
        } else if (action == ports) {
            const size_t used = flow_workspace_outgoing_for(workspace, node);
            (void)snprintf(detail, sizeof(detail), "%s",
                           ports == 0U
                               ? (node->type == FLOW_NODE_START
                                      ? "no destinations" : "no ports")
                               : used >= ports ? "all ports connected"
                                               : "from catalog");
            flow_row_set(&rows[(*count)++], "+ Add node...", detail,
                         action == focus, false);
        } else {
            flow_row_set(&rows[(*count)++], "- Remove node", "Backspace",
                         action == focus, false);
        }
    }
}


static void flow_node_label(const FlowNode *node, char *out, size_t capacity) {
    if (!out || capacity == 0U) return;
    if (!node) {
        (void)snprintf(out, capacity, "(none)");
        return;
    }
    if (node->type == FLOW_NODE_START)
        (void)snprintf(out, capacity, "[%u] Start", node->id);
    else
        (void)snprintf(out, capacity, "[%u] %s: %.28s", node->id,
                       node->type == FLOW_NODE_SCENE ? "Scene" : "Menu",
                       node->asset_name);
}

/* A node's detail column: how much of its port budget is used. A Start node has
   one port; a Scene or Menu reports the ports its authored asset exposes. */
static void flow_node_summary(const FlowWorkspace *workspace, const FlowNode *node,
                              char *out, size_t capacity) {
    const FlowReferenceEntry *entry = NULL;
    const size_t outgoing = flow_workspace_outgoing_for(workspace, node);
    size_t ports;
    if (!out || capacity == 0U || !node) return;
    if (node->type == FLOW_NODE_START) {
        (void)snprintf(out, capacity, outgoing ? "start connected" : "start free");
        return;
    }
    if (workspace->catalog)
        entry = flow_reference_find(workspace->catalog, node->type, node->asset_name);
    if (!entry) {
        (void)snprintf(out, capacity, "%zu link%s", outgoing,
                       outgoing == 1U ? "" : "s");
        return;
    }
    ports = entry->port_count;
    if (ports == 0U) {
        (void)snprintf(out, capacity, "no ports");
        return;
    }
    (void)snprintf(out, capacity, "%zu/%zu ports", outgoing, ports);
}

static const FlowEdge *flow_edge_for_port(const FlowDocument *document,
                                          const FlowNode *node, const char *port) {
    size_t i;
    if (!document || !node || !port) return NULL;
    for (i = 0U; i < document->edge_count; i++)
        if (document->edges[i].source_id == node->id &&
            strcmp(document->edges[i].source_port, port) == 0)
            return &document->edges[i];
    return NULL;
}

/* The nth outgoing port of a node, in authored order. Mirrors the controller's
   flow_workspace_selected_port() without moving the workspace's cursor, so the
   renderer can list every row in one pass. */
static const char *flow_port_at(const FlowWorkspace *workspace,
                                const FlowNode *node, size_t index) {
    const FlowReferenceEntry *entry;
    size_t seen = 0U;
    size_t i;
    if (!workspace || !node) return NULL;
    if (node->type == FLOW_NODE_START) return index == 0U ? "start" : NULL;
    entry = workspace->catalog
        ? flow_reference_find(workspace->catalog, node->type, node->asset_name)
        : NULL;
    if (entry) return index < entry->port_count ? entry->ports[index] : NULL;
    for (i = 0U; i < workspace->document.edge_count; i++) {
        const FlowEdge *edge = &workspace->document.edges[i];
        if (edge->source_id != node->id) continue;
        if (seen++ == index) return edge->source_port;
    }
    return NULL;
}

static void flow_target_label(const FlowDocument *document, FlowNodeId id,
                              char *out, size_t capacity) {
    const FlowNode *node = flow_document_find_node(document, id);
    if (!out || capacity == 0U) return;
    if (!node) {
        (void)snprintf(out, capacity, "(missing)");
        return;
    }
    if (node->type == FLOW_NODE_START) {
        (void)snprintf(out, capacity, "Start");
        return;
    }
    (void)snprintf(out, capacity, "%s: %.20s",
                   node->type == FLOW_NODE_SCENE ? "Scene" : "Menu",
                   node->asset_name);
}

/* The compact form used inside a node box, where columns are scarce. */
static void flow_target_short(const FlowDocument *document, FlowNodeId id,
                              char *out, size_t capacity) {
    const FlowNode *node = flow_document_find_node(document, id);
    if (!out || capacity == 0U) return;
    if (!node) {
        (void)snprintf(out, capacity, "?");
        return;
    }
    if (node->type == FLOW_NODE_START) {
        (void)snprintf(out, capacity, "Start");
        return;
    }
    (void)snprintf(out, capacity, "%c:%.20s",
                   node->type == FLOW_NODE_SCENE ? 'S' : 'M',
                   node->asset_name);
}

/* The line above the key list: what the highlighted control will do, in the
   mode currently on screen. This is the sentence the old panel never had --
   "Enter" alone does not say whether it opens ports, rewires one, or applies a
   connection. */
static void flow_action_hint(const FlowWorkspace *workspace, char *out,
                             size_t capacity) {
    const FlowNode *node = flow_workspace_selected_node(workspace);
    const char *port = flow_workspace_selected_port(workspace);
    const FlowEdge *edge = flow_workspace_selected_edge(workspace);
    const FlowNode *target = flow_workspace_selected_target(workspace);
    const FlowReferenceEntry *asset = flow_workspace_selected_asset(workspace);
    char node_text[64];
    char target_text[64];
    if (!out || capacity == 0U) return;
    if (workspace->mode == FLOW_WORKSPACE_CLOSE_PROMPT) {
        (void)snprintf(out, capacity,
                       "Enter confirms the highlighted choice. Esc cancels.");
        return;
    }
    if (!node) {
        (void)snprintf(out, capacity, "No node selected.");
        return;
    }
    flow_node_label(node, node_text, sizeof(node_text));
    if (workspace->mode == FLOW_WORKSPACE_NODES) {
        const size_t links = flow_workspace_connection_count(workspace);
        if (links == 0U)
            (void)snprintf(out, capacity,
                           "Enter opens %s's inspector for Add/Remove; it has no ports yet. Esc closes.",
                           node_text);
        else
            (void)snprintf(out, capacity,
                           "Enter opens the inspector for %s: its ports, Add node, and Remove. A adds through a free port.",
                           node_text);
        return;
    }
    if (workspace->mode == FLOW_WORKSPACE_EDGES) {
        if (!port)
            (void)snprintf(out, capacity, "No port selected.");
        else if (edge) {
            flow_target_label(&workspace->document, edge->target_id,
                              target_text, sizeof(target_text));
            (void)snprintf(out, capacity,
                           "Enter changes where '%s' leads (now %s).", port,
                           target_text);
        } else
            (void)snprintf(out, capacity,
                           "Enter chooses a target for the free port '%s'.", port);
        return;
    }
    if (asset) {
        (void)snprintf(out, capacity,
                       "Enter adds %s: %.20s and connects '%s' to it.",
                       asset->type == FLOW_NODE_SCENE ? "Scene" : "Menu",
                       asset->name, port ? port : "the port");
        return;
    }
    if (target) {
        flow_target_label(&workspace->document, target->id, target_text,
                          sizeof(target_text));
        (void)snprintf(out, capacity, "Enter connects this port to %s.",
                       target_text);
        return;
    }
    (void)snprintf(out, capacity, "No target selected.");
}

static const FlowReferenceEntry *flow_absent_asset_at(const FlowWorkspace *workspace,
                                                      size_t index) {
    size_t i;
    size_t seen = 0U;
    if (!workspace || !workspace->catalog) return NULL;
    for (i = 0U; i < workspace->catalog->count; i++) {
        const FlowReferenceEntry *entry = &workspace->catalog->entries[i];
        size_t node_index;
        bool present = false;
        for (node_index = 0U; node_index < workspace->document.node_count;
             node_index++) {
            const FlowNode *node = &workspace->document.nodes[node_index];
            if (node->type == entry->type &&
                strcmp(node->asset_name, entry->name) == 0) {
                present = true;
                break;
            }
        }
        if (present) continue;
        if (seen++ == index) return entry;
    }
    return NULL;
}

/* The destination dialog's rows. It is the same list the old TARGETS screen
   showed, but it now appears as a titled modal over the graph. */
static size_t flow_build_target_rows(const FlowWorkspace *workspace,
                                     EditorMenuRow *rows, size_t visible,
                                     char *title, size_t title_capacity,
                                     char *subtitle, size_t subtitle_capacity) {
    const size_t existing = workspace->document.node_count > 0U
        ? workspace->document.node_count - 1U : 0U;
    const size_t total = flow_workspace_target_count(workspace);
    const size_t start = ui_editor_panel_window_start(
        total, workspace->target_index, visible);
    const FlowNode *source = flow_workspace_selected_node(workspace);
    const char *port = flow_workspace_selected_port(workspace);
    char label[64];
    char line[160];
    char detail[160];
    size_t count = 0U;
    size_t i;
    bool section = false;
    if (title && title_capacity > 0U) {
        if (port)
            (void)snprintf(title, title_capacity, "CONNECT '%s' TO...", port);
        else
            (void)snprintf(title, title_capacity, "CONNECT TO...");
    }
    if (subtitle && subtitle_capacity > 0U) {
        flow_node_label(source, label, sizeof(label));
        (void)snprintf(subtitle, subtitle_capacity, "%s", label);
    }
    if (!rows) return 0U;
    for (i = start; i < total && count < visible; i++) {
        if (i >= existing && !section) {
            if (count < UI_EDITOR_PANEL_MAX_ROWS) {
                flow_row_set(&rows[count++], "NEW FROM CATALOG", "add + connect",
                             false, true);
                section = true;
            }
        }
        if (i < existing) {
            size_t node_index;
            size_t seen = 0U;
            const FlowNode *node = NULL;
            for (node_index = 0U; node_index < workspace->document.node_count;
                 node_index++) {
                const FlowNode *candidate = &workspace->document.nodes[node_index];
                if (candidate->type == FLOW_NODE_START) continue;
                if (seen++ == i) {
                    node = candidate;
                    break;
                }
            }
            if (!node) continue;
            (void)snprintf(line, sizeof(line), "%s: %.24s",
                           node->type == FLOW_NODE_SCENE ? "Scene" : "Menu",
                           node->asset_name);
            flow_row_set(&rows[count++], line, "existing",
                         workspace->target_index == i, false);
        } else {
            const FlowReferenceEntry *entry = flow_absent_asset_at(
                workspace, i - existing);
            if (!entry) continue;
            (void)snprintf(line, sizeof(line), "+ %s: %.24s",
                           entry->type == FLOW_NODE_SCENE ? "Scene" : "Menu",
                           entry->name);
            (void)snprintf(detail, sizeof(detail), "%zu port%s (new)",
                           entry->port_count,
                           entry->port_count == 1U ? "" : "s");
            flow_row_set(&rows[count++], line, detail,
                         workspace->target_index == i, false);
        }
    }
    if (count == 0U)
        flow_row_set(&rows[count++], "(no destinations available)", "", false,
                     false);
    return count;
}

static size_t flow_build_close_rows(const FlowWorkspace *workspace,
                                    EditorMenuRow *rows) {
    static const char *const choices[] = {"Save", "Discard", "Cancel"};
    size_t i;
    for (i = 0U; i < FLOW_WORKSPACE_CLOSE_CHOICE_COUNT; i++)
        flow_row_set(&rows[i], choices[i], "",
                     workspace->close_choice == (FlowWorkspaceCloseChoice)i,
                     false);
    return FLOW_WORKSPACE_CLOSE_CHOICE_COUNT;
}


/* A destination / close choice is a dialog, not a pane. Center it over the
   workspace and let it cover the graph so the choice is unmissable. */
static void flow_render_dialog(Grid *grid, const UiAppWorkbenchPalette *palette,
                               const UnifiedEditorState *editor,
                               const EditorMenuRow *rows, size_t count,
                               const char *title, const char *subtitle,
                               const char *hint, int top, int bottom) {
    const int columns = editor_interface_columns(editor, grid);
    const int lines = editor_interface_rows(editor, grid);
    const int max_width = columns - 4 > 8 ? columns - 4 : 8;
    int width = 0;
    int height;
    int x;
    int y;
    if (!rows || count == 0U) return;
    ui_editor_panel_measure(rows, count, title, subtitle, hint, NULL, max_width,
                            NULL, &width);
    height = ui_editor_panel_planned_height(count, subtitle && subtitle[0], false,
                                            0, lines);
    x = (columns - width) / 2;
    y = top + (bottom - top + 1 - height) / 2;
    if (y < top) y = top;
    if (y + height > bottom + 1) y = bottom + 1 - height;
    if (y < top) y = top;
    if (x < 1) x = 1;
    (void)ui_editor_panel_render_plain(grid, x, y, title, subtitle, rows, count,
                                       hint, NULL, palette);
}


/* The one note the flow workspace shows under its heading, if any. It is a row of the
   header panel, so its presence moves the graph down by one: painting and hit testing
   both read it here rather than deciding separately. */
static const char *editor_flow_note(const UnifiedEditorState *editor) {
    const FlowWorkspace *workspace = &editor->flow_workspace;
    const FlowNode *selected = flow_workspace_selected_node(workspace);
    const char *note = NULL;
    if (editor->last_flow_result == FLOW_WORKSPACE_SAVE_FAILED)
        note = "Flow save failed: use a valid existing path or Save As";
    else if (editor->last_flow_result == FLOW_WORKSPACE_OK_DURABILITY_WARNING)
        note = "Flow saved; durability warning";
    else if (editor->last_flow_result == FLOW_WORKSPACE_INVALID_DOCUMENT)
        note = "Flow load failed: project game.flow is invalid";
    else if (editor->last_flow_result == FLOW_WORKSPACE_MUTATION_FAILED)
        note = workspace->last_document_result != FLOW_DOCUMENT_OK
            ? editor_flow_document_result(workspace->last_document_result)
            : editor_flow_reference_result(workspace->last_reference_result);
    else if (editor->last_flow_result == FLOW_WORKSPACE_CATALOG_FAILED)
        note = "Flow catalog failed: fix invalid project Scene/Menu assets";
    if (!note && selected && selected->type != FLOW_NODE_START && workspace->catalog) {
        const FlowReferenceEntry *selected_entry = flow_reference_find(
            workspace->catalog, selected->type, selected->asset_name);
        if (selected_entry && selected_entry->port_count == 0U)
            note = selected->type == FLOW_NODE_SCENE
                ? "No flow ports: author an exit_flow trigger in the Scene"
                : "No flow ports: author a Button port in the Menu";
    }
    if (!note && workspace->mode == FLOW_WORKSPACE_CLOSE_PROMPT)
        note = "Unsaved flow changes";
    if (!note && editor->flow_inspector && selected &&
        flow_workspace_target_count(workspace) == 0U)
        note = "No destinations yet: author a Scene or Menu asset first";
    if (!note && editor->flow_inspector && selected) {
        const size_t ports = flow_workspace_connection_count(workspace);
        const size_t used = flow_workspace_outgoing_for(workspace, selected);
        if (ports > 0U && used >= ports)
            note = "All ports are connected; disconnect one before adding a node";
    }
    return note;
}

/* The graph's rect: the header panel owns the top-left corner and the graph starts on the
   first row clear of it. The header's height comes from the shared panel planner, so the
   painted graph and the hit test cannot disagree. The planner's two-row rhythm only
   closes up on a display too short to draw a graph at all, which the callers reject. */
static int editor_flow_graph_top(int rows, size_t header_count, bool has_note) {
    return 1 + ui_editor_panel_planned_height(header_count, true, has_note, 1, rows) + 1;
}

/* The graph's rectangle on the visible region: the canvas beside the left pane. */
static bool editor_flow_graph_region(const UnifiedEditorState *editor, int columns,
                                     int rows, UiEditorSurfaceRegion *out_region) {
    const int left = FLOW_GRAPH_PANEL_WIDTH + 2;
    int right;
    int top;
    int bottom;
    if (!editor || !out_region) return false;
    *out_region = (UiEditorSurfaceRegion){0, 0, 0, 0};
    if (columns <= 0 || rows <= 0) return false;
    right = columns - 1;
    bottom = rows - 2;
    top = editor_flow_graph_top(rows, rows >= 30 ? 1U : 0U,
                                editor_flow_note(editor) != NULL);
    if (right - left < FLOW_GRAPH_MIN_AREA || bottom - top < 6) return false;
    *out_region = (UiEditorSurfaceRegion){left, top, right - left, bottom - top};
    return true;
}

/* Shift a built layout by the view's pan. The layout itself stays derived; the offset
   moves what is drawn and what is hit, never a node or the document. */
static void editor_flow_layout_pan(FlowGraphLayout *layout, int pan_x, int pan_y) {
    size_t i;
    if (!layout) return;
    for (i = 0U; i < layout->node_count; i++) {
        layout->nodes[i].x += pan_x;
        layout->nodes[i].y += pan_y;
    }
    for (i = 0U; i < layout->edge_count; i++) {
        layout->edges[i].source_x += pan_x;
        layout->edges[i].source_y += pan_y;
        layout->edges[i].target_x += pan_x;
        layout->edges[i].target_y += pan_y;
        layout->edges[i].lane_x += pan_x;
    }
}

/* The node box under a pointer, as the graph is laid out on the visible region. */
static bool editor_flow_graph_hit(const UnifiedEditorState *editor, int columns, int rows,
                                  int x, int y, size_t *out_index) {
    const FlowWorkspace *workspace;
    const FlowGraphNodeBox *box;
    FlowGraphLayout layout;
    UiEditorSurfaceRegion region;
    if (!editor || !out_index) return false;
    workspace = &editor->flow_workspace;
    /* The graph is a control surface wherever it is drawn, so the inspector does not
       take the pointer away from it: a click selects the node it points at and the
       inspector follows that node. Only the modal target and close dialogs own the
       pointer, because they are drawn over the graph. */
    if (!workspace->active) return false;
    if (workspace->mode == FLOW_WORKSPACE_TARGETS ||
        workspace->mode == FLOW_WORKSPACE_CLOSE_PROMPT)
        return false;
    if (!editor_flow_graph_region(editor, columns, rows, &region)) return false;
    /* The layout's boxes are in frame cells, so the region bounds the pointer and the
       translation result is only the membership test. */
    if (!ui_editor_surface_region_translate(&region, x, y, NULL, NULL)) return false;
    if (!flow_graph_layout_build(&workspace->document,
                                 flow_workspace_selected_node(workspace),
                                 region.origin_x, region.origin_y, region.columns,
                                 region.rows, &layout))
        return false;
    editor_flow_layout_pan(&layout, editor->flow_pan_x, editor->flow_pan_y);
    box = flow_graph_node_at(&layout, x, y);
    if (!box || box->node_index >= workspace->document.node_count) return false;
    *out_index = box->node_index;
    return true;
}

static void editor_render_flow_graph(const UnifiedEditorState *editor, Grid *grid,
                                     const UiAppWorkbenchPalette *palette,
                                     double now_ms, bool reduced_motion) {
    const FlowWorkspace *workspace = &editor->flow_workspace;
    const FlowNode *selected = flow_workspace_selected_node(workspace);
    EditorMenuRow header[1];
    EditorMenuRow list[UI_EDITOR_PANEL_MAX_ROWS];
    size_t header_count = 0U;
    size_t list_count = 0U;
    size_t visible;
    char line[160];
    char detail[160];
    char hint[160];
    char selection[80];
    const char *note = NULL;
    int graph_left = FLOW_GRAPH_PANEL_WIDTH + 2;
    int graph_top;
    int graph_right = editor_interface_columns(editor, grid) - 1;
    int graph_bottom = editor_interface_rows(editor, grid) - 2;
    FlowGraphLayout layout;
    UiEditorSurfaceRegion graph_region;
    EditorMenuRow dialog_rows[UI_EDITOR_PANEL_MAX_ROWS];
    size_t dialog_count = 0U;
    char dialog_title[96] = "";
    char dialog_subtitle[96] = "";
    const char *dialog_hint = NULL;
    bool dialog_open = false;
    size_t i;

    if (!grid || !palette) return;
    /* A workspace is a pane, not a transparent overlay. Without this clear the
       live world shows through the graph and the panels look like they float. */
    grid_clear(grid, palette->canvas);

    note = editor_flow_note(editor);

    flow_node_label(selected, selection, sizeof(selection));
    if (workspace->mode == FLOW_WORKSPACE_TARGETS) {
        const char *port = flow_workspace_selected_port(workspace);
        if (port) {
            char with_port[96];
            (void)snprintf(with_port, sizeof(with_port), "%.60s > %.20s",
                           selection, port);
            (void)snprintf(selection, sizeof(selection), "%.79s", with_port);
        }
    }
    {
        const char *crumb = workspace->mode == FLOW_WORKSPACE_CLOSE_PROMPT
            ? "NODES > CLOSE"
            : workspace->mode == FLOW_WORKSPACE_TARGETS
                ? "NODES > CONNECT"
                : editor->flow_inspector
                    ? "NODES > INSPECTOR" : "NODES";
        (void)snprintf(detail, sizeof(detail), "%s  %s", crumb, selection);
    }
    if (editor_interface_rows(editor, grid) >= 30) {
        char counts[96];
        (void)snprintf(counts, sizeof(counts), "  %zu node%s / %zu connection%s / %s",
                       workspace->document.node_count,
                       workspace->document.node_count == 1U ? "" : "s",
                       workspace->document.edge_count,
                       workspace->document.edge_count == 1U ? "" : "s",
                       flow_workspace_is_dirty(workspace) ? "unsaved" : "saved");
        (void)snprintf(detail + strlen(detail), sizeof(detail) - strlen(detail),
                       "%s", counts);
    }
    if (editor_interface_rows(editor, grid) >= 30) {
        flow_row_set(&header[header_count++], "Keys",
                     workspace->mode == FLOW_WORKSPACE_CLOSE_PROMPT
                         ? "Up/Down=choice  Enter=confirm  Esc=cancel"
                         : workspace->mode == FLOW_WORKSPACE_TARGETS
                             ? "Up/Down=destination  Enter=connect  Esc=cancel"
                             : editor->flow_inspector
                                 ? "Up/Down=row  Enter=act  A=add  Bksp=disconnect  Left/Right=pan  Esc=nodes"
                                 : "Up/Down=node  Enter=inspect  A=add  Bksp=remove  Left/Right=pan  Esc=close",
                     false, false);
    }
    if (editor->flow_inspector)
        flow_inspector_hint(editor, hint, sizeof(hint));
    else
        flow_action_hint(workspace, hint, sizeof(hint));
    (void)editor_menu_panel_render(grid, 1, 1, "GAME FLOW", detail, header,
                                   header_count, hint, note, now_ms, reduced_motion,
                                   palette);
    /* The graph's rectangle comes from the function the pointer host also calls, so a
       click can only land on a box that was painted. */
    graph_top = editor_flow_graph_top(graph_bottom + 2, header_count, note != NULL);
    if (editor_flow_graph_region(editor, graph_right + 1, graph_bottom + 2,
                                 &graph_region)) {
        graph_left = graph_region.origin_x;
        graph_top = graph_region.origin_y;
        graph_right = graph_region.origin_x + graph_region.columns;
        graph_bottom = graph_region.origin_y + graph_region.rows;
    }




    visible = graph_bottom > graph_top + 8
        ? (size_t)((graph_bottom - graph_top - 8) / 2) : 0U;
    if (visible > 12U) visible = 12U;

    if (workspace->mode == FLOW_WORKSPACE_CLOSE_PROMPT) {
        dialog_count = flow_build_close_rows(workspace, dialog_rows);
        (void)snprintf(dialog_title, sizeof(dialog_title), "CLOSE GAME FLOW");
        (void)snprintf(dialog_subtitle, sizeof(dialog_subtitle),
                       "Unsaved changes");
        dialog_hint = "Enter=confirm  Esc=cancel";
        dialog_open = true;
    } else if (workspace->mode == FLOW_WORKSPACE_TARGETS) {
        size_t dialog_visible = visible > 0U ? visible : 6U;
        if (dialog_visible > 12U) dialog_visible = 12U;
        dialog_count = flow_build_target_rows(
            workspace, dialog_rows, dialog_visible,
            dialog_title, sizeof(dialog_title),
            dialog_subtitle, sizeof(dialog_subtitle));
        dialog_hint = "Up/Down=destination  Enter=connect  Esc=cancel";
        dialog_open = true;
    } else if (editor->flow_inspector) {
        size_t inspector_visible = visible > 0U ? visible : 1U;
        flow_build_inspector_rows(editor, workspace, selected, list, &list_count,
                                  inspector_visible);
        if (list_count > 0U)
            (void)ui_editor_panel_render_plain(
                grid, 1, graph_top, "INSPECTOR", selection,
                list, list_count, "Up/Down=row  Enter=act  A=add  Esc=nodes", NULL,
                palette);
    } else {
        const size_t total = workspace->document.node_count;
        const size_t node_visible = visible > 0U ? visible : 1U;
        const size_t start = ui_editor_panel_window_start(
            total, workspace->node_index, node_visible);
        for (i = start; i < total && list_count < node_visible; i++) {
            const FlowNode *node = &workspace->document.nodes[i];
            flow_node_label(node, line, sizeof(line));
            flow_node_summary(workspace, node, detail, sizeof(detail));
            flow_row_set(&list[list_count++], line, detail, false,
                         workspace->node_index == i);
        }
        if (list_count > 0U)
            (void)ui_editor_panel_render_plain(
                grid, 1, graph_top, "NODES", "",
                list, list_count, "Up/Down=node  Enter=inspect", NULL,
                palette);
    }

    /* A destination or close choice is modal: leave the graph out so the
       dialog is the only focus on screen. */
    if (dialog_open) {
        flow_render_dialog(grid, palette, editor, dialog_rows, dialog_count,
                           dialog_title, dialog_subtitle, dialog_hint,
                           graph_top, graph_bottom);
        return;
    }

    if (graph_right - graph_left < FLOW_GRAPH_MIN_AREA ||
        graph_bottom - graph_top < 6) {
        return;
    }
    if (!flow_graph_layout_build(&workspace->document, selected, graph_left, graph_top,
                                 graph_right - graph_left, graph_bottom - graph_top,
                                 &layout)) {
        return;
    }
    editor_flow_layout_pan(&layout, editor->flow_pan_x, editor->flow_pan_y);

    {
        const FlowEdge *active_edge = NULL;
        if (editor->flow_inspector && selected) {
            const char *port = flow_port_at(workspace, selected,
                                            editor->flow_inspector_index);
            if (port)
                active_edge = flow_edge_for_port(&workspace->document, selected, port);
        } else if (workspace->mode == FLOW_WORKSPACE_EDGES ||
                   workspace->mode == FLOW_WORKSPACE_TARGETS) {
            active_edge = flow_workspace_selected_edge(workspace);
        }
        for (i = 0U; i < layout.edge_count; i++) {
            const FlowGraphEdgeRoute *route = &layout.edges[i];
            const FlowEdge *edge = &workspace->document.edges[route->edge_index];
            const bool is_active = active_edge && edge->id == active_edge->id;
            const bool touching = selected &&
                (layout.nodes[route->source_node].selected ||
                 layout.nodes[route->target_node].selected);
            const SDL_Color colour = (is_active || touching)
                ? palette->primary_text : palette->secondary_text;
            if (route->source_y == route->target_y) {
                flow_graph_hline(grid, route->source_x, route->target_x - 1,
                                 route->source_y, colour, palette->canvas,
                                 graph_left, graph_top, graph_right, graph_bottom);
            } else {
                flow_graph_hline(grid, route->source_x, route->lane_x, route->source_y,
                                 colour, palette->canvas, graph_left, graph_top,
                                 graph_right, graph_bottom);
                flow_graph_vline(grid, route->source_y, route->target_y, route->lane_x,
                                 colour, palette->canvas, graph_left, graph_top,
                                 graph_right, graph_bottom);
                flow_graph_hline(grid, route->lane_x + 1, route->target_x - 1,
                                 route->target_y, colour, palette->canvas,
                                 graph_left, graph_top, graph_right, graph_bottom);
                flow_graph_corner(grid, route->lane_x, route->source_y, colour,
                                  palette->canvas, graph_left, graph_top,
                                  graph_right, graph_bottom);
                flow_graph_corner(grid, route->lane_x, route->target_y, colour,
                                  palette->canvas, graph_left, graph_top,
                                  graph_right, graph_bottom);
            }
            if (is_active || layout.nodes[route->source_node].selected) {
                /* The source port rides on the wire in the gap between layers,
                   where there is room for it and nothing else is drawn. */
                const int label_y = route->source_y == route->target_y
                    ? route->source_y : route->target_y;
                const int label_x = route->source_y == route->target_y
                    ? route->source_x + 1 : route->lane_x + 1;
                flow_graph_put(grid, label_x, label_y,
                               route->target_x - label_x, edge->source_port,
                               palette->primary_text, palette->canvas,
                               graph_left, graph_top, graph_right, graph_bottom);
            }
        }
    }

    for (i = 0U; i < layout.node_count; i++) {
        const FlowGraphNodeBox *box = &layout.nodes[i];
        const FlowNode *node = &workspace->document.nodes[box->node_index];
        const FlowReferenceEntry *entry = workspace->catalog
            ? flow_reference_find(workspace->catalog, node->type, node->asset_name)
            : NULL;
        /* The selected box and the box under the pointer both take the bright role. A
           hover is a still frame, never a second chase: the moving perimeter belongs to
           the inspector row or the list cursor alone. */
        const bool hovered = editor->flow_hover_valid &&
                             editor->flow_hover_index == box->node_index;
        const SDL_Color frame = (box->selected || hovered) ? palette->primary_text
                                                          : palette->secondary_text;
        int x;
        int y;
        if (box->x + box->width <= graph_left || box->x >= graph_right ||
            box->y + box->height <= graph_top || box->y >= graph_bottom)
            continue;
        for (x = 0; x < box->width; x++) {
            flow_graph_put(grid, box->x + x, box->y, 1,
                           x == 0 || x == box->width - 1 ? "+" : "-",
                           frame, palette->canvas, graph_left, graph_top,
                           graph_right, graph_bottom);
            flow_graph_put(grid, box->x + x, box->y + box->height - 1, 1,
                           x == 0 || x == box->width - 1 ? "+" : "-",
                           frame, palette->canvas, graph_left, graph_top,
                           graph_right, graph_bottom);
        }
        for (y = 1; y < box->height - 1; y++) {
            flow_graph_put(grid, box->x, box->y + y, 1, "|", frame, palette->canvas,
                           graph_left, graph_top, graph_right, graph_bottom);
            flow_graph_put(grid, box->x + box->width - 1, box->y + y, 1, "|",
                           frame, palette->canvas, graph_left, graph_top,
                           graph_right, graph_bottom);
            for (x = 1; x < box->width - 1; x++)
                flow_graph_put(grid, box->x + x, box->y + y, 1, " ",
                               box->selected ? palette->primary_text
                                             : palette->secondary_text,
                               palette->canvas, graph_left, graph_top,
                               graph_right, graph_bottom);
        }
        (void)snprintf(line, sizeof(line), "[%u] %s", node->id,
                       node->type == FLOW_NODE_START ? "START" :
                       node->type == FLOW_NODE_SCENE ? "SCENE" : "MENU");
        flow_graph_put(grid, box->x + 1, box->y + 1, box->width - 2, line, frame,
                       palette->canvas, graph_left, graph_top, graph_right, graph_bottom);
        flow_graph_put(grid, box->x + 1, box->y + 2, box->width - 2,
                       node->asset_name, frame, palette->canvas, graph_left, graph_top,
                       graph_right, graph_bottom);
        if (node->type == FLOW_NODE_START)
            (void)snprintf(line, sizeof(line), "port: start");
        else if (!entry)
            (void)snprintf(line, sizeof(line), "ports unknown");
        else if (entry->port_count == 0U)
            (void)snprintf(line, sizeof(line), "no ports");
        else {
            size_t used = (size_t)snprintf(line, sizeof(line), "ports: ");
            size_t port;
            for (port = 0U; port < entry->port_count && used < sizeof(line); port++) {
                const int written = snprintf(line + used, sizeof(line) - used,
                                             "%s%s", port == 0U ? "" : ", ",
                                             entry->ports[port]);
                if (written < 0 || (size_t)written >= sizeof(line) - used) break;
                used += (size_t)written;
            }
        }
        flow_graph_put(grid, box->x + 1, box->y + 3, box->width - 2, line, frame,
                       palette->canvas, graph_left, graph_top, graph_right, graph_bottom);
        /* The box already names its first port and where it goes; that is the
           single fact a reader needs to decide whether a node can be wired. */
        {
            const char *first_port = flow_port_at(workspace, node, 0U);
            if (!first_port) {
                (void)snprintf(line, sizeof(line), "no outgoing port");
            } else {
                const FlowEdge *first_edge = flow_edge_for_port(
                    &workspace->document, node, first_port);
                char target[48];
                if (first_edge) {
                    flow_target_short(&workspace->document, first_edge->target_id,
                                      target, sizeof(target));
                    (void)snprintf(line, sizeof(line), "%.12s > %s", first_port,
                                   target);
                } else {
                    (void)snprintf(line, sizeof(line), "%.12s > free", first_port);
                }
            }
            flow_graph_put(grid, box->x + 1, box->y + 4, box->width - 2, line, frame,
                           palette->canvas, graph_left, graph_top, graph_right,
                           graph_bottom);
        }
        /* The moving perimeter belongs to the active cursor: the graph node in
           NODES, the inspector row or dialog row otherwise. The other selection
           is a bright still frame, so only one indicator ever chases. */
        if (box->selected && !editor->flow_inspector &&
            workspace->mode == FLOW_WORKSPACE_NODES)
            ui_ele_focus_perimeter_draw(grid, box->x, box->y, box->width, box->height,
                                        now_ms, reduced_motion, palette->primary_text,
                                        palette->canvas);
    }
}


void unified_editor_render_text_overlay(
    const UnifiedEditorState *editor,
    Grid *grid,
    double now_ms,
    bool reduced_motion
) {
    if (!editor || !editor->active || !grid) {
        return;
    }

    {
        /* Every editor-interface colour is a ui_app_theme_workbench_palette()
           role. Replacing the editor's literals with tokens is the sanctioned
           work of UI_LOOK_AND_FEEL_REFERENCE_OF_RECORD.md §5.1 (§2, §3.1, §4.2);
           a new hardcoded colour in the editor interface is an automatic
           rejection (§5.2). The locals keep their old names because the whole
           overlay below already speaks fg/bg/dim/warn/hi. */
        UiAppWorkbenchPalette palette;
        SDL_Color fg;
        SDL_Color bg;
        SDL_Color dim;
        SDL_Color warn;
        SDL_Color hi;
        char line[160];
        int row;

        if (!ui_app_theme_workbench_palette(&palette)) return;
        fg = palette.primary_text;
        bg = palette.canvas;
        dim = palette.secondary_text;
        warn = palette.warning;
        /* Selection is a state, so a selected row takes the focus role rather
           than a hue of its own (§4.2: accent and focus are state, not
           decoration). No green selection fill, no literal. */
        hi = palette.focus;

        /* The scene browser is a display surface: while it is open it is the
           screen, exactly like a menu, so it takes the frame rather than
           appending to the workspace text. */
        if (editor->modal == EDITOR_MODAL_MAP_CHOOSER) {
            editor_render_scene_browser(grid, editor, &palette, now_ms,
                                        reduced_motion);
            return;
        }

        if (editor->ui_menu_workspace.active) {
            editor_render_ui_menu_workspace(editor, grid);
            return;
        }

        if (editor->flow_workspace.active) {
            editor_render_flow_graph(editor, grid, &palette, now_ms, reduced_motion);
            return;
        }

        snprintf(line, sizeof(line), "EDITOR  mode:%s  dirty:%s",
                 editor_mode_label(editor->mode),
                 scene_document_is_dirty(&editor->document) ? "yes" : "no");
        grid_print(grid, 1, 1, line, fg, bg);

        if (editor->hover.valid &&
            editor->hover.target.type == SELECTION_WALL_FACE) {
            const WallFaceRef *wf = &editor->hover.target.value.wall_face;
            MaterialId mat = 0;
            WallMaterialRef ref = editor_wall_face_to_material_ref(*wf);
            scene_document_get_wall_material(&editor->document, ref, &mat);
            snprintf(line, sizeof(line),
                     "Hover  (%d,%d) face:%s dist:%.2f mat:%d",
                     wf->map_x, wf->map_y, editor_face_label(wf->face),
                     editor->hover.distance, mat);
        } else if (editor->hover.valid &&
                   editor->hover.target.type == SELECTION_LIGHT) {
            const SceneLight *light = scene_document_find_light(
                &editor->document, editor->hover.target.value.light.id);
            snprintf(line, sizeof(line),
                     "Hover  light:%" PRIu64 " pos:(%.2f,%.2f) dist:%.2f",
                     editor->hover.target.value.light.id,
                     light ? light->x : 0.0, light ? light->y : 0.0,
                     editor->hover.distance);
        } else if (editor->hover.valid &&
                   editor->hover.target.type == SELECTION_SPRITE) {
            const SceneSpriteInstance *sprite = scene_document_find_sprite(
                &editor->document, editor->hover.target.value.sprite.id);
            snprintf(line, sizeof(line),
                     "Hover  sprite:%" PRIu64 " asset:%u pos:(%.2f,%.2f) dist:%.2f",
                     editor->hover.target.value.sprite.id,
                     sprite ? (unsigned)sprite->asset.id : 0U,
                     sprite ? sprite->x : 0.0, sprite ? sprite->y : 0.0,
                     editor->hover.distance);
        } else {
            snprintf(line, sizeof(line), "Hover  (none)");
        }
        grid_print(grid, 1, 2, line, dim, bg);

        if (editor->selection.type == SELECTION_WALL_FACE) {
            const WallFaceRef *wf = &editor->selection.value.wall_face;
            MaterialId mat = 0;
            WallMaterialRef ref = editor_wall_face_to_material_ref(*wf);
            scene_document_get_wall_material(&editor->document, ref, &mat);
            snprintf(line, sizeof(line),
                     "Select (%d,%d) face:%s mat:%d%s  selected:%zu primary",
                     wf->map_x, wf->map_y, editor_face_label(wf->face), mat,
                     material_id_is_loaded(editor->assets, (int)mat)
                         ? "" : " (missing)", editor->selection_set.count);
        } else if (editor->selection.type == SELECTION_LIGHT) {
            const SceneLight *light = scene_document_find_light(
                &editor->document, editor->selection.value.light.id);
            snprintf(line, sizeof(line),
                     "Select light:%" PRIu64 " pos:(%.2f,%.2f)",
                     editor->selection.value.light.id,
                     light ? light->x : 0.0, light ? light->y : 0.0);
        } else if (editor->selection.type == SELECTION_DECAL) {
            const SceneDecalInstance *decal = scene_document_find_decal(
                &editor->document, editor->selection.value.decal.id);
            snprintf(line, sizeof(line),
                     "Select decal:%" PRIu64 " asset:%u",
                     editor->selection.value.decal.id,
                     decal ? (unsigned)decal->asset.id : 0U);
        } else if (editor->selection.type == SELECTION_SPRITE) {
            const SceneSpriteInstance *sprite = scene_document_find_sprite(
                &editor->document, editor->selection.value.sprite.id);
            snprintf(line, sizeof(line),
                     "Select sprite:%" PRIu64 " asset:%u pos:(%.2f,%.2f)",
                     editor->selection.value.sprite.id,
                     sprite ? (unsigned)sprite->asset.id : 0U,
                     sprite ? sprite->x : 0.0, sprite ? sprite->y : 0.0);
        } else if (editor->selection.type == SELECTION_TRIGGER) {
            snprintf(line, sizeof(line), "Select trigger:%" PRIu64,
                     editor->selection.value.trigger.id);
        } else if (editor->selection.type == SELECTION_OBJECT) {
            const SceneObjectInstance *object = scene_document_find_object(
                &editor->document, editor->selection.value.object.id);
            snprintf(line, sizeof(line), "Select object:%" PRIu64 " sprite:%u pos:(%.2f,%.2f)",
                     editor->selection.value.object.id,
                     object ? (unsigned)object->sprite_asset : 0U,
                     object ? object->x : 0.0, object ? object->y : 0.0);
        } else if (editor->selection.type == SELECTION_FLOOR ||
                   editor->selection.type == SELECTION_CEILING) {
            snprintf(line, sizeof(line), "Select %s (%d,%d) selected:%zu primary",
                     editor->selection.type == SELECTION_FLOOR ? "floor" : "ceiling",
                     editor->selection.value.horizontal.map_x,
                     editor->selection.value.horizontal.map_y,
                     editor->selection_set.count);
        } else {
            snprintf(line, sizeof(line), "Select (none)");
        }
        grid_print(grid, 1, 3, line, fg, bg);

        row = 5;
        /* Every edit-mode menu is the same panel: the submenus that come up on a selection
           are collected here and rendered as a corner panel at the end of their own branch,
           so the light, decal, sprite, trigger and object inspectors wear exactly what the
           surface inspector wears. Collecting is what lets each branch's per-field
           formatting stay as it is: only the drawn form changes.
           (`grid_print` is redefined to collect for the length of the inspector chain and
           restored straight after it, so the workspace panels above and the modal prompts
           below keep drawing their own lines.)
           The panel is the surface, so each branch hands the row the panel returns back to
           `row`: the status line and every prompt below are the editor's own and start
           *under* the menu, where before they were drawn over it, because `row` still held
           the row the last collected field would have been printed on. */
        EditorMenuRow menu_rows[EDITOR_MENU_MAX_ROWS];
        size_t menu_count = 0U;
        char menu_title[64] = "";
        char menu_hint[96] = "";
        const bool unsavable_document =
            editor_document_has_unsaveable_material(&editor->document) ||
            editor->status == EDITOR_STATUS_UNSAVABLE_MATERIAL_ID;
        const char *const unsavable_note =
            unsavable_document ? "WARNING: document has material ID > 9 (unsavable)" : NULL;
        bool inspector_menu_shown =
            editor->inspector_open && editor_is_surface_inspector(editor);
        if (editor->inspector_open &&
            (editor->inspector_kind == EDITOR_INSPECTOR_LIGHT ||
             editor->inspector_kind == EDITOR_INSPECTOR_DECAL ||
             editor->inspector_kind == EDITOR_INSPECTOR_SPRITE ||
             editor->inspector_kind == EDITOR_INSPECTOR_TRIGGER ||
             editor->inspector_kind == EDITOR_INSPECTOR_OBJECT))
            inspector_menu_shown = true;
#define grid_print(g, x, y, text, colour, bg) \
            editor_menu_collect(menu_rows, &menu_count, (text), (colour), &palette)

        if (editor->inspector_open && editor_is_surface_inspector(editor)) {
            EditorInspectorPresentation presentation = {0};
            size_t count = editor->material_search_result_count;
            size_t start;
            size_t i;
            MaterialId current = 0;
            bool current_loaded;
            if (editor_domain_inspector_presentation(
                    editor->inspector_kind, &presentation)) {
                (void)snprintf(menu_title, sizeof(menu_title), "Inspector: %s",
                               presentation.title);
                (void)snprintf(menu_hint, sizeof(menu_hint), "%s",
                               presentation.controls);
            }
            if (editor->selection.type == SELECTION_WALL_FACE) {
                WallMaterialRef ref = editor_wall_face_to_material_ref(
                    editor->selection.value.wall_face);
                (void)scene_document_get_wall_material(
                    &editor->document, ref, &current);
            } else {
                (void)scene_document_get_surface_material(
                    &editor->document,
                    editor->selection.value.horizontal.map_x,
                    editor->selection.value.horizontal.map_y,
                    editor->selection.type == SELECTION_FLOOR
                        ? SCENE_SURFACE_FLOOR : SCENE_SURFACE_CEILING,
                    &current);
            }
            current_loaded = material_id_is_loaded(editor->assets, current);
            snprintf(line, sizeof(line), " %s Material   %d%s",
                     editor->surface_field == EDITOR_SURFACE_FIELD_MATERIAL &&
                         !editor->material_picker_open ? ">" : " ",
                     current, current_loaded ? "" : " (missing)");
            grid_print(grid, 1, row++, line,
                       editor->surface_field == EDITOR_SURFACE_FIELD_MATERIAL ? hi : dim,
                       bg);
            if (editor->surface_field == EDITOR_SURFACE_FIELD_MATERIAL &&
                       editor->material_picker_open) {
                snprintf(line, sizeof(line), "   Search: %s_",
                         editor->material_search_text);
                grid_print(grid, 1, row++, line, fg, bg);
                if (count == 0U) {
                    grid_print(grid, 1, row++, " > Create new material...", hi, bg);
                }
                if (editor->material_picker_index >= EDITOR_PICKER_VISIBLE) {
                    start = editor->material_picker_index -
                            (EDITOR_PICKER_VISIBLE - 1);
                } else {
                    start = 0;
                }
                if (start + EDITOR_PICKER_VISIBLE > count &&
                    count >= EDITOR_PICKER_VISIBLE) {
                    start = count - EDITOR_PICKER_VISIBLE;
                }

                for (i = 0; i < EDITOR_PICKER_VISIBLE && start + i < count; i++) {
                    MaterialId id = 0;
                    size_t idx = start + i;
                    const char *name;
                    const char *mark;

                    id = editor->material_search_results[idx];
                    name = material_name_by_id(editor->assets, (int)id);
                    mark = (idx == editor->material_picker_index) ? ">" : " ";
                    snprintf(line, sizeof(line), " %s %3d  %s",
                             mark, (int)id, name);
                    grid_print(grid, 1, row++, line,
                               idx == editor->material_picker_index ? hi : dim,
                               bg);
                }
            }
            snprintf(line, sizeof(line), " %s %s  %s",
                     editor->surface_field == EDITOR_SURFACE_FIELD_CONSTRUCTION &&
                         !editor_construction_is_disabled(editor) ? ">" : " ",
                     editor->inspector_kind == EDITOR_INSPECTOR_WALL_MATERIAL
                         ? "Remove Wall" : "Place Wall",
                     editor_construction_is_disabled(editor) ? "(unavailable)" : "Enter=apply");
            grid_print(grid, 1, row++, line,
                       editor->surface_field == EDITOR_SURFACE_FIELD_CONSTRUCTION &&
                           !editor_construction_is_disabled(editor) ? hi : dim,
                       bg);
            if (editor->selection_set.count <= 1U &&
                editor->surface_field == EDITOR_SURFACE_FIELD_AMBIENT &&
                editor->light_value_editing) {
                snprintf(line, sizeof(line), " > Ambient    [%s_]",
                         editor->light_value_text);
            } else {
                char ambient[16] = "?";
                (void)editor_domain_format_ambient(
                    scene_document_get_ambient_intensity(&editor->document),
                    ambient, sizeof(ambient));
                snprintf(line, sizeof(line), " %s Ambient    %s",
                         editor->surface_field == EDITOR_SURFACE_FIELD_AMBIENT ? ">" : " ",
                         ambient);
            }
            if (editor->selection_set.count <= 1U)
                grid_print(grid, 1, row++, line,
                           editor->surface_field == EDITOR_SURFACE_FIELD_AMBIENT ? hi : dim,
                           bg);
            snprintf(line, sizeof(line), " %s Decals      %s  Enter=open",
                     editor->surface_field == EDITOR_SURFACE_FIELD_DECALS &&
                         !editor->decal_menu_open ? ">" : " ",
                      editor->selection_set.count > 1U ? "Add to selection" : "surface list");
            grid_print(grid, 1, row++, line,
                       editor->surface_field == EDITOR_SURFACE_FIELD_DECALS ? hi : dim,
                       bg);
            if (editor->decal_menu_open) {
                if (editor->decal_menu_stage == EDITOR_DECAL_MENU_LIST) {
                    size_t decals = editor_surface_decal_count(editor);
                    size_t visible = UI_EDITOR_PANEL_MAX_ROWS - 3U;
                    size_t start;
                    if (editor->selection_set.count > 1U) decals = 0U;
                    start = ui_editor_panel_window_start(decals, editor->decal_menu_index,
                                                         visible);
                    grid_print(grid, 1, row++,
                               "   DECALS  Up/Down  Enter=select  Esc=back", fg, bg);
                    for (i = start; i < decals && i < start + visible; i++) {
                        const SceneDecalInstance *decal = editor_surface_decal_at(editor, i);
                        snprintf(line, sizeof(line), " %s decal:%" PRIu64 "  asset:%u",
                                 editor->decal_menu_index == i ? ">" : " ",
                                 decal ? decal->id : 0U,
                                 decal ? (unsigned)decal->asset.id : 0U);
                        grid_print(grid, 1, row++, line,
                                   editor->decal_menu_index == i ? hi : dim, bg);
                    }
                    grid_print(grid, 1, row++,
                               editor->decal_menu_index == decals
                                   ? " > Add decal..." : "   Add decal...",
                               editor->decal_menu_index == decals ? hi : dim, bg);
                } else if (editor->decal_menu_stage == EDITOR_DECAL_MENU_PATTERNS) {
                    size_t visible = UI_EDITOR_PANEL_MAX_ROWS - 3U;
                    size_t start = ui_editor_panel_window_start(
                        editor->decal_shortlist_count, editor->decal_menu_index, visible);
                    grid_print(grid, 1, row++,
                               "   PATTERN  Up/Down  Enter=place  Esc=back", fg, bg);
                    for (i = start; i < editor->decal_shortlist_count &&
                                 i < start + visible; i++) {
                        snprintf(line, sizeof(line), " %s pattern:%u",
                                 editor->decal_menu_index == i ? ">" : " ",
                                 (unsigned)editor->decal_shortlist[i]);
                        grid_print(grid, 1, row++, line,
                                   editor->decal_menu_index == i ? hi : dim, bg);
                    }
                    grid_print(grid, 1, row++,
                               editor->decal_menu_index == editor->decal_shortlist_count
                                   ? " > Create empty..." : "   Create empty...",
                               editor->decal_menu_index == editor->decal_shortlist_count
                                   ? hi : dim, bg);
                } else {
                    grid_print(grid, 1, row++,
                               "   CREATE EMPTY  Up/Down=field Left/Right=size",
                               fg, bg);
                    snprintf(line, sizeof(line), " %s Columns:  %zu",
                             !editor->decal_create_edit_rows ? ">" : " ",
                             editor->decal_create_cols);
                    grid_print(grid, 1, row++, line,
                               !editor->decal_create_edit_rows ? hi : dim, bg);
                    snprintf(line, sizeof(line), " %s Rows:  %zu",
                             editor->decal_create_edit_rows ? ">" : " ",
                             editor->decal_create_rows);
                    grid_print(grid, 1, row++, line,
                               editor->decal_create_edit_rows ? hi : dim, bg);
                    grid_print(grid, 1, row++, "   Enter=create and place  Esc=back", dim, bg);
                }
            }
            if (editor->selection_set.count <= 1U) {
                snprintf(line, sizeof(line), " %s Optics...  Enter=open",
                         editor->surface_field == EDITOR_SURFACE_FIELD_OPTICS &&
                             !editor->optical_menu_open ? ">" : " ");
                grid_print(grid, 1, row++, line,
                           editor->surface_field == EDITOR_SURFACE_FIELD_OPTICS
                               ? hi : dim, bg);
            }
            if (editor->optical_menu_open) {
                OpticalExtension extension;
                grid_print(grid, 1, row++, editor->transparency_menu_open
                           ? "   TRANSPARENCY  Up/Down  Left/Right=edit  Esc=back"
                           : "   OPTICS  Up/Down  Left/Right=edit  Enter=open/inherit",
                           fg, bg);
                snprintf(line, sizeof(line), " %s Scope:  %s",
                         !editor->transparency_menu_open &&
                             editor->optical_menu_index == 0U ? ">" : " ",
                         editor->optical_scope == EDITOR_OPTICAL_SCOPE_CELL
                         ? "cell override" : "material default");
                grid_print(grid, 1, row++, line,
                           !editor->transparency_menu_open &&
                               editor->optical_menu_index == 0U ? hi : dim, bg);
                if (editor_domain_get_optical_extension(
                        &editor->document, editor->selection,
                        editor->optical_scope, &extension, NULL, NULL)) {
                    if (editor->transparency_menu_open) {
                        static const EditorOpticalField fields[] = {
                            EDITOR_OPTICAL_FIELD_OPACITY,
                            EDITOR_OPTICAL_FIELD_RAY_BLOCKS,
                            EDITOR_OPTICAL_FIELD_TRANSMISSION,
                            EDITOR_OPTICAL_FIELD_LIGHT_BLOCKS
                        };
                        static const char *const labels[] = {
                            "Opacity", "Ray blocks", "Transmission", "Light blocks"
                        };
                        char value[32];
                        (void)editor_domain_format_transparency(
                            &editor->document, editor->selection,
                            editor->optical_scope, value, sizeof(value));
                        snprintf(line, sizeof(line), " %s %-14s  %s",
                            editor->transparency_field ==
                                EDITOR_TRANSPARENCY_FIELD_MASTER ? ">" : " ",
                            "Transparency", value);
                        grid_print(grid, 1, row++, line,
                            editor->transparency_field ==
                                EDITOR_TRANSPARENCY_FIELD_MASTER ? hi : dim, bg);
                        for (i = 0U; i < 4U; i++) {
                            EditorTransparencyField selected =
                                (EditorTransparencyField)(i + 1U);
                            (void)editor_domain_format_optical_field(
                                &extension, fields[i], value, sizeof(value));
                            snprintf(line, sizeof(line), " %s %-14s  %s",
                                editor->transparency_field == selected ? ">" : " ",
                                labels[i], value);
                            grid_print(grid, 1, row++, line,
                                editor->transparency_field == selected ? hi : dim, bg);
                        }
                    } else {
                        char value[32];
                        (void)editor_domain_format_optical_field(
                            &extension, EDITOR_OPTICAL_FIELD_PLAYER_BLOCKS,
                            value, sizeof(value));
                        snprintf(line, sizeof(line), " %s %-14s  %s",
                            editor->optical_menu_index == 1U ? ">" : " ",
                            "Player blocks", value);
                        grid_print(grid, 1, row++, line,
                            editor->optical_menu_index == 1U ? hi : dim, bg);
                        (void)editor_domain_format_transparency(
                            &editor->document, editor->selection,
                            editor->optical_scope, value, sizeof(value));
                        snprintf(line, sizeof(line), " %s Transparency...  %s",
                            editor->optical_menu_index == 2U ? ">" : " ", value);
                        grid_print(grid, 1, row++, line,
                            editor->optical_menu_index == 2U ? hi : dim, bg);
                        (void)editor_domain_format_optical_field(
                            &extension, EDITOR_OPTICAL_FIELD_REFLECTIVITY,
                            value, sizeof(value));
                        snprintf(line, sizeof(line), " %s %-14s  %s",
                            editor->optical_menu_index == 3U ? ">" : " ",
                            "Reflectivity", value);
                        grid_print(grid, 1, row++, line,
                            editor->optical_menu_index == 3U ? hi : dim, bg);
                    }
                }
            }
            if (editor->selection.type == SELECTION_FLOOR ||
                editor->selection.type == SELECTION_CEILING) {
                int map_x = editor->selection.value.horizontal.map_x;
                int map_y = editor->selection.value.horizontal.map_y;
                size_t cell_index = (size_t)map_y * (size_t)editor->document.map.width +
                                    (size_t)map_x;
                const SceneAuthoredCell *cell = &editor->document.authored_cells[cell_index];
                double height = (editor->selection.type == SELECTION_FLOOR
                    ? cell->floor_height_step : cell->ceiling_height_step) /
                    (double)SCENE_HEIGHT_STEPS_PER_UNIT;
                static const char *const gravity_names[] = {
                    "inherit", "down", "up", "north", "south", "east", "west"
                };
                double gravity_scale = cell->gravity_scale_step == 0U ? 0.0 :
                    cell->gravity_scale_step / (double)SCENE_HEIGHT_STEPS_PER_UNIT;
                snprintf(line, sizeof(line), " %s Height      %.2f  Left/Right",
                         editor->surface_field == EDITOR_SURFACE_FIELD_HEIGHT ? ">" : " ",
                         height);
                grid_print(grid, 1, row++, line,
                           editor->surface_field == EDITOR_SURFACE_FIELD_HEIGHT ? hi : dim,
                           bg);
                snprintf(line, sizeof(line), " %s Surface     %s  Enter=toggle",
                          editor->surface_field == EDITOR_SURFACE_FIELD_REMOVE ? ">" : " ",
                          (editor->selection.type == SELECTION_FLOOR
                               ? cell->floor_present : cell->ceiling_present)
                              ? "present" : "removed");
                grid_print(grid, 1, row++, line,
                            editor->surface_field == EDITOR_SURFACE_FIELD_REMOVE ? hi : dim,
                           bg);
                snprintf(line, sizeof(line), " %s Cell grav dir  %s  Left/Right",
                         editor->surface_field == EDITOR_SURFACE_FIELD_GRAVITY_DIRECTION ? ">" : " ",
                         gravity_names[cell->gravity_orientation]);
                grid_print(grid, 1, row++, line,
                           editor->surface_field == EDITOR_SURFACE_FIELD_GRAVITY_DIRECTION ? hi : dim,
                           bg);
                snprintf(line, sizeof(line), " %s Cell grav x  %s%.2f  Left/Right",
                         editor->surface_field == EDITOR_SURFACE_FIELD_GRAVITY_SCALE ? ">" : " ",
                         cell->gravity_scale_step == 0U ? "inherit " : "", gravity_scale);
                grid_print(grid, 1, row++, line,
                           editor->surface_field == EDITOR_SURFACE_FIELD_GRAVITY_SCALE ? hi : dim,
                           bg);
                snprintf(line, sizeof(line), " %s Map movement...  Enter=open",
                         editor->surface_field == EDITOR_SURFACE_FIELD_MOVEMENT &&
                             !editor->movement_menu_open ? ">" : " ");
                grid_print(grid, 1, row++, line,
                           editor->surface_field == EDITOR_SURFACE_FIELD_MOVEMENT ? hi : dim,
                           bg);
                if (editor->has_player_cell &&
                    map_in_bounds(&editor->document.map, editor->player_map_x,
                                  editor->player_map_y)) {
                    size_t player_index = (size_t)editor->player_map_y *
                        (size_t)editor->document.map.width +
                        (size_t)editor->player_map_x;
                    const SceneAuthoredCell *player_cell =
                        &editor->document.authored_cells[player_index];
                    double delta = ((double)cell->floor_height_step -
                        (double)player_cell->floor_height_step) /
                        SCENE_HEIGHT_STEPS_PER_UNIT;
                    double clearance = (cell->ceiling_height_step -
                        cell->floor_height_step) /
                        (double)SCENE_HEIGHT_STEPS_PER_UNIT;
                    const char *traversal;
                    if (clearance < editor->document.movement.head_clearance)
                        traversal = "blocked (clearance)";
                    else if (delta <= 0.0) traversal = "flat/down";
                    else if (delta <= editor->document.movement.step_height)
                        traversal = "ramp/step";
                    else {
                        double apex = editor->document.movement.jump_impulse *
                            editor->document.movement.jump_impulse /
                            (2.0 * editor->document.movement.gravity_magnitude);
                        traversal = delta <= apex ? "jump" : "blocked (height)";
                    }
                    snprintf(line, sizeof(line), "   Traversal:  %s", traversal);
                    grid_print(grid, 1, row++, line,
                               strstr(traversal, "blocked") ? warn : fg, bg);
                }
                if (editor->movement_menu_open) {
                    const SceneMovementParameters *movement = &editor->document.movement;
                    double values[EDITOR_MOVEMENT_FIELD_COUNT] = {
                        movement->gravity_magnitude,
                        (double)movement->gravity_orientation,
                        movement->step_height, movement->jump_impulse,
                        movement->air_control_scale, movement->eye_height,
                        movement->head_clearance
                    };
                    grid_print(grid, 1, row++,
                               "   MOVEMENT  Up/Down  Left/Right=edit  Esc=back",
                               fg, bg);
                    for (i = 0U; i < EDITOR_MOVEMENT_FIELD_COUNT; i++) {
                        EditorInspectorFieldPresentation metadata;
                        (void)editor_domain_movement_field_presentation(
                            (EditorMovementField)i, &metadata);
                        if (i == EDITOR_MOVEMENT_FIELD_GRAVITY_ORIENTATION) {
                            snprintf(line, sizeof(line), " %s %s:  %s",
                                     editor->movement_field == (EditorMovementField)i ? ">" : " ",
                                     metadata.label,
                                     gravity_names[movement->gravity_orientation]);
                        } else {
                            snprintf(line, sizeof(line), " %s %s:  %.4g",
                                     editor->movement_field == (EditorMovementField)i ? ">" : " ",
                                     metadata.label, values[i]);
                        }
                        grid_print(grid, 1, row++, line,
                                   editor->movement_field == (EditorMovementField)i ? hi : dim,
                                   bg);
                    }
                }
            }
            if (presentation.note) grid_print(grid, 1, row++, presentation.note, warn, bg);
            row = editor_menu_panel_render(grid, 1, 4, menu_title, "", menu_rows, menu_count,
                                         menu_hint, unsavable_note, now_ms, reduced_motion, &palette);
        } else if (editor->inspector_open &&
                   editor->inspector_kind == EDITOR_INSPECTOR_LIGHT) {
            EditorInspectorPresentation presentation;
            const SceneLight *light = scene_document_find_light(
                &editor->document, editor->selection.value.light.id);
            size_t field;
            if (!editor_domain_inspector_presentation(
                    editor->inspector_kind, &presentation)) {
                presentation = (EditorInspectorPresentation){0};
            } else {
                (void)snprintf(menu_title, sizeof(menu_title), "Inspector: %s",
                               presentation.title);
                (void)snprintf(menu_hint, sizeof(menu_hint), "%s",
                               presentation.controls);
            }
            for (field = 0; field < presentation.field_count; field++) {
                EditorInspectorFieldPresentation field_presentation;
                char value[32];
                bool selected = field == (size_t)editor->light_field;
                if (!light || !editor_domain_inspector_field_presentation(
                        editor->inspector_kind, field,
                        scene_document_get_map(&editor->document),
                        &field_presentation) ||
                    !editor_domain_format_light_field(
                        light, (EditorLightField)field, value, sizeof(value))) {
                    continue;
                }
                if (selected && editor->light_value_editing) {
                    snprintf(line, sizeof(line), " > %-10s [%s_]",
                             field_presentation.label, editor->light_value_text);
                } else {
                    snprintf(line, sizeof(line), " %s %-10s  %s",
                             selected ? ">" : " ", field_presentation.label, value);
                }
                grid_print(grid, 1, row++, line, selected ? hi : dim, bg);
            }
            if (presentation.note) {
                grid_print(grid, 1, row++, presentation.note, warn, bg);
            }
            row = editor_menu_panel_render(grid, 1, 4, menu_title, "", menu_rows, menu_count,
                                         menu_hint, unsavable_note, now_ms, reduced_motion, &palette);
        } else if (editor->inspector_open &&
                   editor->inspector_kind == EDITOR_INSPECTOR_DECAL) {
            EditorInspectorPresentation presentation;
            const SceneDecalInstance *decal = scene_document_find_decal(
                &editor->document, editor->selection.value.decal.id);
            if (editor_domain_inspector_presentation(
                    EDITOR_INSPECTOR_DECAL, &presentation)) {
                (void)snprintf(menu_title, sizeof(menu_title), "Inspector: %s",
                               presentation.title);
                (void)snprintf(menu_hint, sizeof(menu_hint), "%s",
                               presentation.controls);
                for (size_t field = 0U; field < presentation.field_count; field++) {
                    EditorInspectorFieldPresentation fp;
                    char value[32];
                    bool selected = field == (size_t)editor->decal_field;
                    if (!decal || !editor_domain_decal_field_presentation(
                            (EditorDecalField)field, &fp) ||
                        !editor_domain_format_decal_field(
                            decal, (EditorDecalField)field, value, sizeof(value))) continue;
                    if (selected && editor->light_value_editing)
                        snprintf(line, sizeof(line), " > %-10s [%s_]",
                                 fp.label, editor->light_value_text);
                    else snprintf(line, sizeof(line), " %s %-10s  %s",
                                  selected ? ">" : " ", fp.label, value);
                    grid_print(grid, 1, row++, line, selected ? hi : dim, bg);
                }
                if (presentation.note) grid_print(grid, 1, row++, presentation.note, warn, bg);
                row = editor_menu_panel_render(grid, 1, 4, menu_title, "", menu_rows, menu_count,
                                             menu_hint, unsavable_note, now_ms, reduced_motion, &palette);
            }
        } else if (editor->inspector_open &&
                   editor->inspector_kind == EDITOR_INSPECTOR_SPRITE) {
            EditorInspectorPresentation presentation;
            const SceneSpriteInstance *sprite = scene_document_find_sprite(
                &editor->document, editor->selection.value.sprite.id);
            if (editor->sprite_menu_open &&
                editor->sprite_menu_stage == EDITOR_SPRITE_MENU_PAINT) {
                /* Painting is its own screen: the canvas and its action column, with no
                   fields panel under it. */
                editor_render_sprite_paint_screen(editor, grid, &row, &palette, now_ms,
                                                  reduced_motion, bg);
            } else if (editor_domain_inspector_presentation(
                    EDITOR_INSPECTOR_SPRITE, &presentation)) {
                (void)snprintf(menu_title, sizeof(menu_title), "Inspector: %s",
                               presentation.title);
                (void)snprintf(menu_hint, sizeof(menu_hint), "%s",
                               presentation.controls);
                for (size_t field = 0U; field < presentation.field_count; field++) {
                    EditorInspectorFieldPresentation fp;
                    char value[32];
                    bool selected = field == (size_t)editor->sprite_field;
                    if (!sprite || !editor_domain_inspector_field_presentation(
                            EDITOR_INSPECTOR_SPRITE, field,
                            scene_document_get_map(&editor->document), &fp) ||
                        !editor_domain_format_sprite_field(
                            sprite, (EditorSpriteField)field, value, sizeof(value))) continue;
                    if (selected && editor->light_value_editing)
                        snprintf(line, sizeof(line), " > %-10s [%s_]",
                                 fp.label, editor->light_value_text);
                    else snprintf(line, sizeof(line), " %s %-10s  %s",
                                   selected && !(editor->sprite_menu_open &&
                                       field == EDITOR_SPRITE_FIELD_PATTERN)
                                       ? ">" : " ", fp.label, value);
                    grid_print(grid, 1, row++, line, selected ? hi : dim, bg);
                    if (field == EDITOR_SPRITE_FIELD_PATTERN &&
                        editor->sprite_menu_open) {
                        editor_collect_sprite_menu_rows(
                            editor, menu_rows, &menu_count, &palette, dim, hi);
                    }
                }
                if (presentation.note) grid_print(grid, 1, row++, presentation.note, warn, bg);
                row = editor_menu_panel_render(grid, 1, 4, menu_title, "", menu_rows, menu_count,
                                             menu_hint, unsavable_note, now_ms, reduced_motion, &palette);
            }
        } else if (editor->inspector_open &&
                   editor->inspector_kind == EDITOR_INSPECTOR_TRIGGER) {
            EditorInspectorPresentation presentation;
            const SceneTrigger *trigger = scene_document_find_trigger(
                &editor->document, editor->selection.value.trigger.id);
            if (editor_domain_inspector_presentation(
                    EDITOR_INSPECTOR_TRIGGER, &presentation)) {
                (void)snprintf(menu_title, sizeof(menu_title), "Inspector: %s",
                               presentation.title);
                (void)snprintf(menu_hint, sizeof(menu_hint), "%s",
                               presentation.controls);
                for (size_t field = 0U; field < presentation.field_count; field++) {
                    EditorInspectorFieldPresentation fp;
                    char value[64];
                    bool selected = field == (size_t)editor->trigger_field;
                    if (!trigger || !editor_domain_trigger_field_presentation(
                            (EditorTriggerField)field, &editor->document.map, &fp) ||
                        !editor_domain_format_trigger_field(
                            trigger, (EditorTriggerField)field, value, sizeof(value))) continue;
                    snprintf(line, sizeof(line), " %s %-10s  %s",
                             selected ? ">" : " ", fp.label, value);
                    grid_print(grid, 1, row++, line, selected ? hi : dim, bg);
                }
                row = editor_menu_panel_render(grid, 1, 4, menu_title, "", menu_rows, menu_count,
                                             menu_hint, unsavable_note, now_ms, reduced_motion, &palette);
            }
        }
        if (editor->inspector_open &&
            editor->inspector_kind == EDITOR_INSPECTOR_OBJECT) {
            EditorInspectorPresentation presentation;
            const SceneObjectInstance *object = scene_document_find_object(
                &editor->document, editor->selection.value.object.id);
            static const char *labels[EDITOR_OBJECT_FIELD_COUNT] = {
                "X", "Y", "Direction", "Sprite", "Remove"
            };
            if (object && editor_domain_inspector_presentation(
                    EDITOR_INSPECTOR_OBJECT, &presentation)) {
                (void)snprintf(menu_title, sizeof(menu_title), "Inspector: %s",
                               presentation.title);
                (void)snprintf(menu_hint, sizeof(menu_hint), "%s",
                               presentation.controls);
                for (size_t field = 0U; field < EDITOR_OBJECT_FIELD_COUNT; field++) {
                    bool selected = field == (size_t)editor->object_field;
                    if (field == EDITOR_OBJECT_FIELD_X)
                        snprintf(line, sizeof(line), " %s %-10s %.2f", selected ? ">" : " ", labels[field], object->x);
                    else if (field == EDITOR_OBJECT_FIELD_Y)
                        snprintf(line, sizeof(line), " %s %-10s %.2f", selected ? ">" : " ", labels[field], object->y);
                    else if (field == EDITOR_OBJECT_FIELD_DIRECTION)
                        snprintf(line, sizeof(line), " %s %-10s %.2f", selected ? ">" : " ", labels[field], object->front_direction);
                    else if (field == EDITOR_OBJECT_FIELD_ASSET) {
                        const char *sprite_label = "missing";
                        if (object->sprite_asset > 0U &&
                            object->sprite_asset < SPRITE_ID_CAPACITY &&
                            sprite_id_is_loaded(editor->assets, (int)object->sprite_asset))
                            sprite_label = "sprite";
                        snprintf(line, sizeof(line), " %s %-10s  %s:%u Enter=open",
                            selected && !editor->object_picker_open ? ">" : " ",
                            labels[field], sprite_label,
                            (unsigned)object->sprite_asset);
                } else snprintf(line, sizeof(line), " %s %-10s  Enter=remove", selected ? ">" : " ", labels[field]);
                    grid_print(grid, 1, row++, line, selected ? hi : dim, bg);
                    if (field == EDITOR_OBJECT_FIELD_ASSET && editor->object_picker_open) {
                        size_t start = editor->object_picker_index >= EDITOR_PICKER_VISIBLE
                            ? editor->object_picker_index - EDITOR_PICKER_VISIBLE + 1U : 0U;
                        snprintf(line, sizeof(line), "   Sprite search:  %s_",
                                 editor->object_search_text);
                        grid_print(grid, 1, row++, line, fg, bg);
                        for (size_t i = start; i < editor->object_search_result_count &&
                             i < start + EDITOR_PICKER_VISIBLE; i++) {
                            uint16_t id = editor->object_search_results[i];
                            snprintf(line, sizeof(line), " %s sprite:%u",
                                i == editor->object_picker_index ? ">" : " ",
                                (unsigned)id);
                            grid_print(grid, 1, row++, line,
                                i == editor->object_picker_index ? hi : dim, bg);
                        }
                    }
                }
                grid_print(grid, 1, row++, presentation.note, warn, bg);
                row = editor_menu_panel_render(grid, 1, 4, menu_title, "", menu_rows, menu_count,
                                             menu_hint, unsavable_note, now_ms, reduced_motion, &palette);
            }
        }
#undef grid_print

        /* A document that cannot be saved says so whether or not a menu is open: as the
           open menu's own note when one is, and on its own line when none is. */
        if (unsavable_note && !inspector_menu_shown)
            grid_print(grid, 1, 4, unsavable_note, warn, bg);

        {
            const char *status = editor_status_label(editor->status);
            if (status[0] != '\0') {
                snprintf(line, sizeof(line), "Status: %s", status);
                grid_print(grid, 1, row++, line, warn, bg);
            }
        }

        /* The prompts are dialogs, not menus, but they are still the editor's own text:
           the block is collected and drawn on its own bed, so a dialog and the menu it
           sits over never read through each other. */
        EditorPromptLine prompt[EDITOR_PROMPT_MAX_LINES];
        size_t prompt_count = 0U;
#define grid_print(g, x, y, text, colour, bg) \
            editor_prompt_collect(prompt, &prompt_count, (y), (text), (colour))
        if (editor->modal == EDITOR_MODAL_EXIT_PROMPT) {
            int c;
            grid_print(grid, 1, row++,
                       "Exit editor  Up/Down  Enter=choose  Esc=cancel",
                       warn, bg);
            if (scene_document_is_dirty(&editor->document)) {
                grid_print(grid, 1, row++,
                           "  Document is DIRTY", warn, bg);
            }
            for (c = 0; c < EDITOR_EXIT_CHOICE_COUNT; c++) {
                snprintf(line, sizeof(line), " %s %s",
                         c == (int)editor->exit_choice ? ">" : " ",
                         editor_exit_choice_label((EditorExitChoice)c));
                grid_print(grid, 1, row++, line,
                           c == (int)editor->exit_choice ? hi : dim, bg);
            }
        } else if (editor->modal == EDITOR_MODAL_TRIGGER_REMOVE_PROMPT) {
            grid_print(grid, 1, row++, "Remove trigger? Enter=yes Esc=cancel", warn, bg);
        } else if (editor->modal == EDITOR_MODAL_OBJECT_REMOVE_PROMPT) {
            grid_print(grid, 1, row++, "Remove object? Enter=yes Esc=cancel", warn, bg);
        } else if (editor->modal == EDITOR_MODAL_RELOAD_PROMPT) {
            grid_print(grid, 1, row + 1,
                       "Reload scene? Enter=yes  Esc=cancel", warn, bg);
        } else if (editor->modal == EDITOR_MODAL_DIRTY_OPEN_PROMPT) {
            int c;
            grid_print(grid, 1, row++,
                       "Unsaved changes  Up/Down  Enter=choose  Esc=back",
                       warn, bg);
            for (c = 0; c < EDITOR_DIRTY_OPEN_CHOICE_COUNT; c++) {
                snprintf(line, sizeof(line), " %s %s",
                         c == (int)editor->dirty_open_choice ? ">" : " ",
                         editor_dirty_open_choice_label((EditorDirtyOpenChoice)c));
                grid_print(grid, 1, row++, line,
                           c == (int)editor->dirty_open_choice ? hi : dim, bg);
            }
        } else if (editor->modal == EDITOR_MODAL_MATERIAL_COLLISION) {
            snprintf(line, sizeof(line),
                     "Material '%s' already exists in assets. Load material?",
                     editor->material_search_text);
            grid_print(grid, 1, row++, line, warn, bg);
            grid_print(grid, 1, row++,
                       "Enter=Yes  Esc=No  O=Overwrite", dim, bg);
        } else if (editor->modal == EDITOR_MODAL_MATERIAL_OVERWRITE_PROMPT) {
            snprintf(line, sizeof(line),
                     "Overwrite '%s'? Existing asset will be lost.",
                     editor->material_search_text);
            grid_print(grid, 1, row++, line, warn, bg);
            grid_print(grid, 1, row++, "Enter=Yes  Esc=No", dim, bg);
        } else if (editor->modal == EDITOR_MODAL_LIGHT_REMOVE_PROMPT) {
            grid_print(grid, 1, row++,
                       "Remove selected light? Enter=yes  Esc=no", warn, bg);
        } else if (editor->modal == EDITOR_MODAL_DECAL_REMOVE_PROMPT) {
            grid_print(grid, 1, row++,
                       "Remove selected decal? Enter=yes  Esc=no", warn, bg);
        } else if (editor->modal == EDITOR_MODAL_SPRITE_REMOVE_PROMPT) {
            grid_print(grid, 1, row++,
                       "Remove selected sprite? Enter=yes  Esc=no", warn, bg);
        } else if (editor->modal == EDITOR_MENU_SAVE) {
            const char *root = editor->scene_root
                ? editor->scene_root : "assets/scenes";

            grid_print(grid, 1, row++, "SAVE SCENE", warn, bg);
            if (editor->save_menu_stage == EDITOR_SAVE_MENU_EDIT_NAME) {
                snprintf(line, sizeof(line), "Name: %s_", editor->save_as_name);
                grid_print(grid, 1, row++, line, hi, bg);
                if (!editor->save_force_new_path && editor->document.path) {
                    snprintf(line, sizeof(line), "Path: %.145s",
                             editor->document.path);
                } else {
                    snprintf(line, sizeof(line), "Path: %.90s/%.55s.tscene",
                             root, editor->save_as_name);
                }
                grid_print(grid, 1, row++, line, dim, bg);
                grid_print(grid, 1, row++,
                           "Type=name  Backspace=delete  Enter=save  Esc=cancel",
                           dim, bg);
                if (editor->status == EDITOR_STATUS_SAVE_FAILED &&
                    editor->last_scene_diagnostic.code != SCENE_DIAGNOSTIC_NONE) {
                    snprintf(line, sizeof(line), "%s: %.110s",
                             scene_diagnostic_id(
                                 editor->last_scene_diagnostic.code),
                             editor->last_scene_diagnostic.detail);
                    grid_print(grid, 1, row++, line, warn, bg);
                }
            } else {
                int c;
                snprintf(line, sizeof(line), "File exists: %.145s",
                         editor->save_as_path);
                grid_print(grid, 1, row++, line, warn, bg);
                for (c = 0; c < EDITOR_SAVE_CHOICE_COUNT; c++) {
                    snprintf(line, sizeof(line), " %s %s",
                             c == (int)editor->save_choice ? ">" : " ",
                             editor_save_choice_label((EditorSaveChoice)c));
                    grid_print(grid, 1, row++, line,
                               c == (int)editor->save_choice ? hi : dim, bg);
                }
                grid_print(grid, 1, row++,
                           "Up/Down=choose  Enter=select  Esc=edit name",
                           dim, bg);
            }
        }
#undef grid_print
        editor_prompt_render(grid, prompt, prompt_count,
                             editor_interface_columns(editor, grid), &palette, now_ms,
                             reduced_motion);
        grid_print(grid, 1, grid->height - 2,
                   "Tab=walk/edit E=select G=game flow Ctrl+U=Menu UI L=place light P=new sprite canvas B=object",
                   dim, bg);
        grid_print(grid, 1, grid->height - 1,
                   "Ctrl+Z/Y=undo/redo  Ctrl+N=new  Ctrl+S=save  Ctrl+O=open",
                   dim, bg);
    }

}

/* True while the scene browser is the surface on screen. The application uses it
   to composite that surface the way it composites a menu (centred), because the
   browser is a display surface rather than the editor's workspace panel. */
bool unified_editor_scene_browser_active(const UnifiedEditorState *editor) {
    return editor && editor->active && editor->modal == EDITOR_MODAL_MAP_CHOOSER;
}

bool unified_editor_crosshair_visible(const UnifiedEditorState *editor) {
    return editor && editor->active && unified_editor_has_document(editor) &&
           !editor->flow_workspace.active &&
           !editor->ui_menu_workspace.active &&
           editor->modal != EDITOR_MODAL_MAP_CHOOSER &&
           editor->modal != EDITOR_MODAL_DIRTY_OPEN_PROMPT &&
           editor->modal != EDITOR_MODAL_MATERIAL_COLLISION &&
           editor->modal != EDITOR_MODAL_MATERIAL_OVERWRITE_PROMPT &&
           editor->modal != EDITOR_MENU_SAVE;
}

void unified_editor_render_overlay(const UnifiedEditorState *editor, Grid *grid,
                                   double now_ms, bool reduced_motion) {
    unified_editor_render_text_overlay(editor, grid, now_ms, reduced_motion);
    if (unified_editor_crosshair_visible(editor)) {
        editor_crosshair_render(grid);
    }
}
