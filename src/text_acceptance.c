/** text_acceptance.c — see text_acceptance.h for why this exists. */

#include "text_acceptance.h"

#include "display_acceptance.h"
#include "platform_clipboard.h"
#include "ui_editor_host.h"

#include <stdio.h>
#include <string.h>

void text_acceptance_init(TextAcceptance *acceptance) {
    if (!acceptance) return;
    memset(acceptance, 0, sizeof(*acceptance));
    ui_menu_workspace_init(&acceptance->workspace);
    /* A field, open, with the caret at the start: an empty content field is exactly what the editor gives a
       user who presses "edit content" on a new text element. */
    acceptance->workspace.active = true;
    acceptance->workspace.mode = UI_MENU_WORKSPACE_EDIT_CONTENT;
    acceptance->workspace.edit_text[0] = '\0';
    acceptance->workspace.edit_text_length = 0U;
    acceptance->workspace.edit_text_cursor = 0U;
    acceptance->workspace.edit_text_anchor = 0U;
    acceptance->last_result = UI_MENU_WORKSPACE_OK;
    acceptance->clipboard_result = -1;
    acceptance->active = true;
}

void text_acceptance_destroy(TextAcceptance *acceptance) {
    if (!acceptance) return;
    ui_menu_workspace_clear(&acceptance->workspace);
    acceptance->active = false;
}

void text_acceptance_step(TextAcceptance *acceptance, const InputState *input,
                          int viewport_columns, int viewport_rows) {
    UiEditorHostViewport viewport;
    char clipboard_text[UI_DOCUMENT_CONTENT_CAPACITY];
    size_t clipboard_size = 0U;
    const char *clipboard = NULL;
    bool handled = false;

    if (!acceptance || !input || !acceptance->active) return;
    viewport.viewport_columns = viewport_columns;
    viewport.viewport_rows = viewport_rows;

    /* The real clipboard read, on the frame the key is pressed — the same call the editor makes, so this
       run exercises the system call rather than a stub. */
    if (input->editor_paste_pressed) {
        PlatformClipboardResult read = platform_clipboard_read_text(
            clipboard_text, sizeof(clipboard_text), &clipboard_size);
        acceptance->clipboard_result = (int)read;
        if (read == PLATFORM_CLIPBOARD_OK) clipboard = clipboard_text;
    }

    {
        UiMenuWorkspaceResult result = ui_editor_host_apply_input(
            &acceptance->workspace, input, &viewport, clipboard, &handled);
        /* Only a frame that actually did something is worth reporting: every other frame returns NO_ACTION, and
           a report that ends with "the last thing that happened was nothing" hides the thing that did. */
        if (handled) {
            acceptance->last_result = result;
            acceptance->handled_frames++;
        }
        if (input->text_input_len > 0) acceptance->text_events++;
    }
}

void text_acceptance_draw(const TextAcceptance *acceptance, Grid *grid, SDL_Color fg, SDL_Color bg) {
    char line[UI_DOCUMENT_CONTENT_CAPACITY + 32U];
    if (!acceptance || !grid) return;
    grid_clear(grid, bg);
    /* The field with its caret, and the composition in braces when one is being offered. */
    if (ui_menu_workspace_has_preedit(&acceptance->workspace)) {
        (void)snprintf(line, sizeof(line), "%.120s{%.60s}_",
                       acceptance->workspace.edit_text, acceptance->workspace.edit_preedit);
    } else {
        (void)snprintf(line, sizeof(line), "%.180s_", acceptance->workspace.edit_text);
    }
    (void)grid_print(grid, 1, 1, line, fg, bg);
    (void)grid_print(grid, 1, 3,
                     ui_menu_workspace_has_selection(&acceptance->workspace) ? "selection" : "",
                     fg, bg);
}

int text_acceptance_run(Renderer *renderer, Grid *grid, double seconds) {
    TextAcceptance acceptance;
    InputState input = {0};
    SDL_Color fg = {255, 255, 255, 255};
    SDL_Color bg = {0, 0, 0, 255};
    bool text_input_active = false;
    uint64_t start;
    int status = 0;

    if (!renderer || !grid) return 1;
    text_acceptance_init(&acceptance);
    /* The composition path needs text input started, exactly as the editor does when a field opens. */
    if (!SDL_StartTextInput(renderer->window)) status = 1;
    else text_input_active = true;

    start = SDL_GetPerformanceCounter();
    while (status == 0) {
        double elapsed = (double)(SDL_GetPerformanceCounter() - start) /
                         (double)SDL_GetPerformanceFrequency();
        if (elapsed >= seconds) break;
        input_process(&input, false);
        if (input.quit) break;
        text_acceptance_step(&acceptance, &input, grid->width, grid->height);
        text_acceptance_draw(&acceptance, grid, fg, bg);
        renderer_draw(renderer, grid);
    }
    if (text_input_active) (void)SDL_StopTextInput(renderer->window);
    text_acceptance_print_result(&acceptance);
    text_acceptance_destroy(&acceptance);
    return status;
}

/* A local name for the result codes this surface reports: the workspace has no `_result_name`, and this is a
   verification tool, so a small map here beats growing the workspace's public API for one caller. */
static const char *acceptance_result_name(UiMenuWorkspaceResult result) {
    switch (result) {
    case UI_MENU_WORKSPACE_OK: return "OK";
    case UI_MENU_WORKSPACE_NO_ACTION: return "NO_ACTION";
    case UI_MENU_WORKSPACE_INACTIVE: return "INACTIVE";
    case UI_MENU_WORKSPACE_REJECTED_TEXT: return "REJECTED_TEXT";
    case UI_MENU_WORKSPACE_FIELD_FULL: return "FIELD_FULL";
    case UI_MENU_WORKSPACE_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
    case UI_MENU_WORKSPACE_MUTATION_FAILED: return "MUTATION_FAILED";
    default: return "OTHER";
    }
}

void text_acceptance_print_result(const TextAcceptance *acceptance) {
    char text[UI_DOCUMENT_CONTENT_CAPACITY * 6U + 8U];
    const UiTextDiagnostic *diagnostic;

    if (!acceptance) return;
    (void)display_acceptance_json_text(text, sizeof(text), acceptance->workspace.edit_text);
    diagnostic = ui_menu_workspace_last_text_diagnostic(&acceptance->workspace);
    printf("{\"text_acceptance\":\"result\",\"text\":\"%s\",\"length\":%u,\"cursor\":%u,"
           "\"selected\":%s,\"result\":\"%s\",\"clipboard\":%d,\"refusal\":\"%s\","
           "\"refusal_offset\":%u,\"text_events\":%u,\"handled\":%u}\n",
           text, (unsigned)acceptance->workspace.edit_text_length,
           (unsigned)acceptance->workspace.edit_text_cursor,
           ui_menu_workspace_has_selection(&acceptance->workspace) ? "true" : "false",
           acceptance_result_name(acceptance->last_result), acceptance->clipboard_result,
           diagnostic ? ui_text_result_name(diagnostic->result) : "",
           diagnostic ? (unsigned)diagnostic->offset : 0U,
           acceptance->text_events, acceptance->handled_frames);
    fflush(stdout);
}
