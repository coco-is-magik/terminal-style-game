/**
 * text_acceptance.h — a real text field, driven by a real window
 *
 * This exists for one reason: the text path was verified from the SDL event inwards but never *at* the event,
 * because nothing on this host typed into a field. It holds a `UiMenuWorkspace` in the content-editing mode,
 * feeds it the same `InputState` the game gets — through `ui_editor_host_apply_input`, the real adapter — reads
 * the system clipboard on Ctrl+V through the real reader, and reports what the field ended up holding.
 *
 * It is a verification surface, not a product feature: it draws with `grid_print` (no assets, no theme) so a
 * window can show it, and prints one JSON line that the X11 runner asserts on.
 */

#ifndef TEXT_ACCEPTANCE_H
#define TEXT_ACCEPTANCE_H

#include "grid.h"
#include "input.h"
#include "renderer.h"
#include "ui_menu_workspace.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    UiMenuWorkspace workspace;
    UiMenuWorkspaceResult last_result;
    /* Where the system clipboard stood on the last paste: the reader's own answer, so the report can say
       whether nothing was on it (a status) rather than pretending a paste happened. */
    int clipboard_result;
    bool active;
    /* How much input actually arrived. Without these a failure is a mystery; with them it says whether the keys
       never reached the window (focus, window manager, timing) or arrived and were mishandled. */
    unsigned text_events;
    unsigned handled_frames;
} TextAcceptance;

void text_acceptance_init(TextAcceptance *acceptance);
void text_acceptance_destroy(TextAcceptance *acceptance);
/* One frame: feed the field the real input, including a clipboard paste when the key was pressed. */
void text_acceptance_step(TextAcceptance *acceptance, const InputState *input,
                          int viewport_columns, int viewport_rows);
/* Draw the field, its caret, any composition and any refusal, so the window shows the truth. */
void text_acceptance_draw(const TextAcceptance *acceptance, Grid *grid, SDL_Color fg, SDL_Color bg);
/* One JSON line: the field's text, cursor, selection, the last result and the clipboard's answer. */
void text_acceptance_print_result(const TextAcceptance *acceptance);

/**
 * Run the field in its own window until the deadline, printing one result line at the end.
 *
 * It owns its loop for the same reason the theme and editor demos do: the acceptance run must present a real
 * window and read real events, and that is a different job from the game's frame loop. Returns 0 on success.
 */
int text_acceptance_run(Renderer *renderer, Grid *grid, double seconds);

#endif /* TEXT_ACCEPTANCE_H */
