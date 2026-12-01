#pragma once

// Launcher for foreign X11 apps (Stage 1). The child drops to uid/gid 10000
// ("user") before exec: GUI must never run as root. argv is executed directly
// with execvp: it is never interpreted by /bin/sh.
// A session D-Bus daemon and XDG_RUNTIME_DIR are raised once, on the first
// launch, so GTK/NetSurf apps that expect them can actually open a window.
//
// A task hosts one main window plus its transient dialogs (WM_TRANSIENT_FOR or
// _NET_WM_WINDOW_TYPE_DIALOG/UTILITY, at most 8 windows): dialogs are centred
// in the content area and take the input focus; Esc/Back close the focused
// dialog, not the task.
bool apphost_launch_argv(const char *const argv[]);

// Legacy string entry point retained only for the fixed built-in browser and
// terminal commands. Unknown strings are rejected; .desktop and file callers
// must use apphost_launch_argv().
bool apphost_launch(const char *command);
bool apphost_active();
int apphost_task_count();
bool apphost_task_info(int index, char *title, unsigned title_size,
                       char *command, unsigned command_size,
                       bool *foreground, bool *closing);
bool apphost_close_task(int index);
bool apphost_resume_task(int index);
bool apphost_any_task();
bool apphost_launching();                   // pid up, no window yet, < 15 s
bool apphost_has_window();                  // a window was filtered in
bool apphost_window_visible();              // adopted window is currently mapped
const char *apphost_command();              // launch line, for the overlay
bool apphost_is_browser();                  // dillo / netsurf: Back navigates
bool apphost_back();                        // true = consumed (dialog close / Alt+Left)
void apphost_close();                       // focused dialog; with main -> whole task
void apphost_tick(unsigned now);
void apphost_set_content_height(int h);
void apphost_focus_app();
bool apphost_suspend();                     // unmap all task windows; keep process alive
bool apphost_resume();                      // map/raise them in order, restore focus
bool apphost_on_map(unsigned long window);
void apphost_on_destroy(unsigned long window);
void apphost_on_unmap(unsigned long window);
void apphost_note_key(int ksym, bool down);
