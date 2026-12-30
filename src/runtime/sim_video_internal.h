/* sim_video_internal.h: Internal video interfaces for tests */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: X11

#ifndef SIM_VIDEO_INTERNAL_H_
#define SIM_VIDEO_INTERNAL_H_ 1

#include "sim_video.h"

/* Clear test-installed gamepad callbacks between unit tests. */
void sim_video_reset_test_gamepad_callbacks(void);

#if defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL)
#include <SDL.h>

typedef struct {
    void (*get_version)(SDL_version *ver);
    int (*init_subsystem)(Uint32 flags);
    void (*quit_subsystem)(Uint32 flags);
    int (*joystick_event_state)(int state);
    int (*game_controller_event_state)(int state);
    int (*num_joysticks)(void);
    SDL_bool (*is_game_controller)(int joystick_index);
    SDL_GameController *(*game_controller_open)(int joystick_index);
    void (*game_controller_close)(SDL_GameController *gamecontroller);
    const char *(*game_controller_name_for_index)(int joystick_index);
    SDL_Joystick *(*joystick_open)(int device_index);
    void (*joystick_close)(SDL_Joystick *joystick);
    const char *(*joystick_name_for_index)(int device_index);
    int (*joystick_num_axes)(SDL_Joystick *joystick);
    int (*joystick_num_buttons)(SDL_Joystick *joystick);
    SDL_GameController *(*game_controller_from_instance_id)(
        SDL_JoystickID joystick_id);
    SDL_GameControllerButtonBind (*game_controller_get_bind_for_button)(
        SDL_GameController *gamecontroller, SDL_GameControllerButton button);
    SDL_Surface *(*create_rgb_surface)(Uint32 flags, int width, int height,
                                       int depth, Uint32 rmask, Uint32 gmask,
                                       Uint32 bmask, Uint32 amask);
    /* Start a thread; stack_size 0 means the default stack. */
    SDL_Thread *(*create_thread)(SDL_ThreadFunction fn, const char *name,
                                 size_t stack_size, void *data);
} sim_video_sdl_hooks;

/* Install SDL hooks for deterministic video gamepad unit tests. */
void sim_video_set_test_sdl_hooks(const sim_video_sdl_hooks *hooks);

/* Restore default SDL hooks and clear any test-owned controller state. */
void sim_video_reset_test_hooks(void);

/* Exercise video string-formatting helpers without opening an SDL window. */
void sim_video_test_format_window_title(char *title_buf, size_t title_size,
                                        DEVICE *dptr, const char *title);
void sim_video_test_format_screenshot_name(char *name, size_t name_size,
                                           const char *filename, int index,
                                           bool multiple);
/* Exercise screenshot logic directly without posting an SDL event. */
t_stat sim_video_test_screenshot_displays(const char *filename);
/* Exercise the screenshot event handler without the SDL event queue. */
t_stat sim_video_test_screenshot_event(const char *filename);

/* What sim_video_test_probe_window() measured. */
typedef struct {
    int window_w, window_h; /* client size after fitting to the display */
    int percent;            /* client width as a percentage of native */
    int center_x, center_y; /* frame pixel under the window's center */
    bool frame_read;        /* the frame buffer holds the pattern */
    bool texture_read;      /* so does the texture, read back from the GPU */
} sim_video_fit_probe;

/* Open a width x height window on the SDL thread (or the calling thread
   when no event loop runs), set its alpha mode (SIM_ALPHA_*), draw a test
   pattern in two halves, present it, measure it and close it again.
   Exercises window fitting, mouse mapping, drawing and uploads without
   the window list. Returns SCPE_OK, SCPE_OPENERR if no window could be
   made, or SCPE_ARG for a bad alpha mode. */
t_stat sim_video_test_probe_window(uint32_t width, uint32_t height,
                                   int flags, int alpha_mode,
                                   sim_video_fit_probe *probe);

/* Set the open-window count that vid_is_active() reports. */
void sim_video_test_set_active(int count);

/* Start fn(data) on a thread the way vid_main() starts the simulator
   thread (8 MB stack, falling back to the default stack), wait for it
   and store its result in *result.  Returns false if no thread could
   be started. */
bool sim_video_test_run_thread(int (*fn)(void *), void *data, int *result);

/* Run fn(arg) on the SDL event loop thread and wait for it to finish.
   Returns SCPE_OPENERR if no event loop is running. */
t_stat sim_video_test_call(void (*fn)(void *), void *arg);

/* The dispatch table's name for user event code, or NULL if it has no
   entry; and the number of codes (valid codes are 1 to count - 1). */
const char *sim_video_test_event_name(int code);
int sim_video_test_event_count(void);

/* Copy vptr's frame buffer (vid_width x vid_height ARGB8888 pixels) to
   pixels.  Returns false if the window has no frame buffer. */
bool sim_video_test_read_frame(VID_DISPLAY *vptr, uint32_t *pixels);

/* Copy what vptr shows (vid_width x vid_height ARGB8888 pixels) to
   pixels: its frame buffer, or for a GPU frame window its render target,
   read on the SDL thread. Returns false if there is nothing to read. */
bool sim_video_test_read_screen(VID_DISPLAY *vptr, uint32_t *pixels);

/* How many times the SDL thread has presented vptr for a refresh or a
   frame callback since it opened (presents for window exposure and
   resizing are not counted). */
unsigned sim_video_test_presents(VID_DISPLAY *vptr);

/* The beep's state: idle; whether an audio device opened; and the
   length, in samples, of the tone it plays. */
bool sim_video_test_beep_idle(void);
bool sim_video_test_beep_has_audio(void);
size_t sim_video_test_beep_tone_samples(void);

/* Exercise controller setup and cleanup without opening a real video window. */
void sim_video_test_setup_gamepad_controllers(DEVICE *dev);
void sim_video_test_cleanup_gamepad_controllers(void);

void vid_joy_motion(SDL_JoyAxisEvent *event);
void vid_joy_button(SDL_JoyButtonEvent *event);
void vid_controller_motion(SDL_ControllerAxisEvent *event);
void vid_controller_button(SDL_ControllerButtonEvent *event);
#endif

#endif
