/* sim_video.c: Bitmap video output */
// SPDX-FileCopyrightText: 2011-2013 Matt Burke
// SPDX-License-Identifier: X11

/*
   08-Nov-2013  MB      Added globals for current mouse status
   11-Jun-2013  MB      First version
*/

#if defined(HAVE_LIBPNG) && defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL)
#include <png.h>
#endif
#include <stdbool.h>
#include <stdint.h>

#include "sim_video.h"
#include "sim_video_internal.h"
#include "scp.h"
#include "string_util.h"
#include "simvideo/video_beep.h"
#include "simvideo/video_frame.h"
#include "simvideo/video_geometry.h"
#include "simvideo/video_pixels.h"

int32_t vid_cursor_x;
int32_t vid_cursor_y;
bool vid_mouse_b1 = false;
bool vid_mouse_b2 = false;
bool vid_mouse_b3 = false;
#if defined(USE_SIM_VIDEO)
static VID_QUIT_CALLBACK vid_quit_callback = NULL;
#endif
static VID_GAMEPAD_CALLBACK motion_callback[10];
static VID_GAMEPAD_CALLBACK button_callback[10];
static int vid_gamepad_inited = 0;

#if defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL)
static void vid_controllers_setup(DEVICE *dptr);
static void vid_controllers_cleanup(void);

/* Return true when a simulator has asked for optional gamepad input. */
static bool vid_gamepad_callbacks_registered(void)
{
    int i;

    for (i = 0; i < (int)(sizeof motion_callback / sizeof motion_callback[0]);
         i++) {
        if (motion_callback[i] != NULL)
            return true;
        }

    for (i = 0; i < (int)(sizeof button_callback / sizeof button_callback[0]);
         i++) {
        if (button_callback[i] != NULL)
            return true;
        }

    return false;
}
#endif

void sim_video_reset_test_gamepad_callbacks(void)
{
    memset (motion_callback, 0, sizeof motion_callback);
    memset (button_callback, 0, sizeof button_callback);
}

t_stat vid_register_quit_callback (VID_QUIT_CALLBACK callback)
{
#if defined(USE_SIM_VIDEO)
vid_quit_callback = callback;
#endif
return SCPE_OK;
}

static t_stat register_callback (VID_GAMEPAD_CALLBACK *array, int n,
                                 VID_GAMEPAD_CALLBACK callback)
{
    int i, j = -1;

#if !(defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL))
    if (!vid_gamepad_inited)
        return SCPE_NOATT;
#endif

    for (i = 0; i < n; i++) {
        if (array[i] == callback)
            return SCPE_ALATT;
        if (array[i] == NULL)
            j = i;
        }

    if (j != -1) {
        array[j] = callback;
#if defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL)
        if (vid_is_active () && !vid_gamepad_inited)
            vid_controllers_setup (NULL);
#endif
        return SCPE_OK;
        }

    return SCPE_NXM;
}

static t_stat unregister_callback (VID_GAMEPAD_CALLBACK *array, int n,
                                   VID_GAMEPAD_CALLBACK callback)
{
    int i;

    for (i = 0; i < n; i++) {
        if (array[i] == callback) {
            array[i] = NULL;
#if defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL)
            if (!vid_gamepad_callbacks_registered ())
                vid_controllers_cleanup ();
#endif
            return SCPE_OK;
            }
        }

    return SCPE_NOATT;
}

t_stat vid_register_gamepad_motion_callback (VID_GAMEPAD_CALLBACK callback)
{
    int n = sizeof (motion_callback) / sizeof (callback);
    return register_callback (motion_callback, n, callback);
}

t_stat vid_register_gamepad_button_callback (VID_GAMEPAD_CALLBACK callback)
{
    int n = sizeof (button_callback) / sizeof (callback);
    return register_callback (button_callback, n, callback);
}

t_stat vid_unregister_gamepad_motion_callback (VID_GAMEPAD_CALLBACK callback)
{
    int n = sizeof (motion_callback) / sizeof (callback);
    return unregister_callback (motion_callback, n, callback);
}

t_stat vid_unregister_gamepad_button_callback (VID_GAMEPAD_CALLBACK callback)
{
    int n = sizeof (button_callback) / sizeof (callback);
    return unregister_callback (button_callback, n, callback);
}

t_stat vid_show (FILE* st, DEVICE *dptr,  UNIT* uptr, int32_t val, const char* desc)
{
/* Generic SHOW command signature.
   This implementation does not use every parameter. */
(void) dptr;

return vid_show_video (st, uptr, val, desc);
}

#if defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL)

static const char *vid_dname (DEVICE *dev)
{
return dev ? sim_dname(dev) : "Video Device";
}

/* Number of open video windows. Changed only on the SDL thread, read by
   simulator threads. */
static SDL_atomic_t vid_active;

bool vid_is_active (void)
{
return SDL_AtomicGet (&vid_active) > 0;
}

void sim_video_test_set_active (int count)
{
SDL_AtomicSet (&vid_active, count);
}

static int vid_gamepad_ok = 0; /* Or else just joysticks. */

char vid_release_key[64] = "Ctrl-Right-Shift";

#include <SDL.h>
#include <SDL_thread.h>

typedef enum {
    vid_gamepad_handle_none,
    vid_gamepad_handle_controller,
    vid_gamepad_handle_joystick
} vid_gamepad_handle_type;

typedef struct {
    vid_gamepad_handle_type type;
    union {
        SDL_GameController *controller;
        SDL_Joystick *joystick;
    } handle;
} vid_gamepad_handle;

/* Start a thread, with an explicit stack size unless stack_size is 0. */
static SDL_Thread *vid_default_create_thread (SDL_ThreadFunction fn, const char *name,
                                              size_t stack_size, void *data)
{
if (stack_size == 0)
    return SDL_CreateThread (fn, name, data);
return SDL_CreateThreadWithStackSize (fn, name, stack_size, data);
}

static const sim_video_sdl_hooks vid_default_sdl_hooks = {
    .get_version = SDL_GetVersion,
    .init_subsystem = SDL_InitSubSystem,
    .quit_subsystem = SDL_QuitSubSystem,
    .joystick_event_state = SDL_JoystickEventState,
    .game_controller_event_state = SDL_GameControllerEventState,
    .num_joysticks = SDL_NumJoysticks,
    .is_game_controller = SDL_IsGameController,
    .game_controller_open = SDL_GameControllerOpen,
    .game_controller_close = SDL_GameControllerClose,
    .game_controller_name_for_index = SDL_GameControllerNameForIndex,
    .joystick_open = SDL_JoystickOpen,
    .joystick_close = SDL_JoystickClose,
    .joystick_name_for_index = SDL_JoystickNameForIndex,
    .joystick_num_axes = SDL_JoystickNumAxes,
    .joystick_num_buttons = SDL_JoystickNumButtons,
#if (SDL_MAJOR_VERSION > 2) || (SDL_MAJOR_VERSION == 2 && \
    (SDL_MINOR_VERSION > 0) || (SDL_PATCHLEVEL >= 4))
    .game_controller_from_instance_id = SDL_GameControllerFromInstanceID,
    .game_controller_get_bind_for_button = SDL_GameControllerGetBindForButton,
#else
    .game_controller_from_instance_id = NULL,
    .game_controller_get_bind_for_button = NULL,
#endif
    .create_rgb_surface = SDL_CreateRGBSurface,
    .create_thread = vid_default_create_thread,
};
static sim_video_sdl_hooks vid_test_sdl_hooks;
static const sim_video_sdl_hooks *vid_sdl = &vid_default_sdl_hooks;
static vid_gamepad_handle *vid_gamepad_handles = NULL;
static int vid_gamepad_handle_count = 0;

void sim_video_set_test_sdl_hooks(const sim_video_sdl_hooks *hooks)
{
    vid_test_sdl_hooks = *hooks;
    vid_sdl = &vid_test_sdl_hooks;
}

void sim_video_reset_test_hooks(void)
{
    vid_controllers_cleanup();
    sim_video_reset_test_gamepad_callbacks();
    vid_sdl = &vid_default_sdl_hooks;
    vid_gamepad_ok = 0;
}

void sim_video_test_setup_gamepad_controllers(DEVICE *dev)
{
    vid_controllers_setup(dev);
}

void sim_video_test_cleanup_gamepad_controllers(void)
{
    vid_controllers_cleanup();
}

static const char *key_names[] =
    {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
     "0",   "1",  "2",  "3",  "4",  "5",  "6",  "7",  "8",  "9",
     "A",   "B",  "C",  "D",  "E",  "F",  "G",  "H",  "I",  "J",
     "K",   "L",  "M",  "N",  "O",  "P",  "Q",  "R",  "S",  "T",
     "U",   "V",  "W",  "X",  "Y",  "Z",
     "BACKQUOTE",   "MINUS",   "EQUALS", "LEFT_BRACKET", "RIGHT_BRACKET",
     "SEMICOLON", "SINGLE_QUOTE", "BACKSLASH", "LEFT_BACKSLASH", "COMMA",
     "PERIOD", "SLASH", "PRINT", "SCRL_LOCK", "PAUSE", "ESC", "BACKSPACE",
     "TAB", "ENTER", "SPACE", "INSERT", "DELETE", "HOME", "END", "PAGE_UP",
     "PAGE_DOWN", "UP", "DOWN", "LEFT", "RIGHT", "CAPS_LOCK", "NUM_LOCK",
     "ALT_L", "ALT_R", "CTRL_L", "CTRL_R", "SHIFT_L", "SHIFT_R",
     "WIN_L", "WIN_R", "MENU", "KP_ADD", "KP_SUBTRACT", "KP_END", "KP_DOWN",
     "KP_PAGE_DOWN", "KP_LEFT", "KP_RIGHT", "KP_HOME", "KP_UP", "KP_PAGE_UP",
     "KP_INSERT", "KP_DELETE", "KP_5", "KP_ENTER", "KP_MULTIPLY", "KP_DIVIDE"
     };

const char *vid_key_name (uint32_t key)
{
static char tmp_key_name[40];

    if (key < sizeof(key_names)/sizeof(key_names[0]))
        snprintf (tmp_key_name, sizeof(tmp_key_name), "SIM_KEY_%s",
                  key_names[key]);
    else
        snprintf (tmp_key_name, sizeof(tmp_key_name), "UNKNOWN KEY: %u",
                  (unsigned int)key);
    return tmp_key_name;
}

#if defined(HAVE_LIBPNG)
/* From: https://github.com/driedfruit/SDL_SavePNG */

/*
 * Save an SDL_Surface as a PNG file.
 *
 * Returns 0 success or -1 on failure, the error message is then retrievable
 * via SDL_GetError().
 */
#define SDL_SavePNG(surface, file) \
        SDL_SavePNG_RW(surface, SDL_RWFromFile(file, "wb"), 1)

/*
 * SDL_SavePNG -- libpng-based SDL_Surface writer.
 *
 * This code is free software, available under zlib/libpng license.
 * http://www.libpng.org/pub/png/src/libpng-LICENSE.txt
 */
#include <SDL.h>
#include <zlib.h>

#define SUCCESS 0
#define ERROR -1

#define USE_ROW_POINTERS

#if SDL_BYTEORDER == SDL_BIG_ENDIAN
#define rmask 0xFF000000
#define gmask 0x00FF0000
#define bmask 0x0000FF00
#define amask 0x000000FF
#else
#define rmask 0x000000FF
#define gmask 0x0000FF00
#define bmask 0x00FF0000
#define amask 0xFF000000
#endif

/* libpng callbacks */
static void png_error_SDL(png_structp ctx, png_const_charp str)
{
    /* Generic libpng error callback signature.
       This implementation does not use every parameter. */
    (void)ctx;

    SDL_SetError("libpng: %s\n", str);
}
static void png_write_SDL(png_structp png_ptr, png_bytep data, png_size_t length)
{
    SDL_RWops *rw = (SDL_RWops*)png_get_io_ptr(png_ptr);
    SDL_RWwrite(rw, data, sizeof(png_byte), length);
}

static int SDL_SavePNG_RW(SDL_Surface *surface, SDL_RWops *dst, int freedst)
{
    png_structp png_ptr;
    png_infop info_ptr;
    png_colorp pal_ptr;
    SDL_Palette *pal;
    int i, colortype;
#ifdef USE_ROW_POINTERS
    png_bytep *row_pointers;
#endif
    /* Initialize and do basic error checking */
    if (!dst)
    {
        SDL_SetError("Argument 2 to SDL_SavePNG_RW can't be NULL, expecting SDL_RWops*\n");
        return (ERROR);
    }
    if (!surface)
    {
        SDL_SetError("Argument 1 to SDL_SavePNG_RW can't be NULL, expecting SDL_Surface*\n");
        if (freedst) SDL_RWclose(dst);
        return (ERROR);
    }
    png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, png_error_SDL, NULL); /* err_ptr, err_fn, warn_fn */
    if (!png_ptr)
    {
        SDL_SetError("Unable to png_create_write_struct on %s\n", PNG_LIBPNG_VER_STRING);
        if (freedst) SDL_RWclose(dst);
        return (ERROR);
    }
    info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr)
    {
        SDL_SetError("Unable to png_create_info_struct\n");
        png_destroy_write_struct(&png_ptr, NULL);
        if (freedst) SDL_RWclose(dst);
        return (ERROR);
    }
    if (setjmp(png_jmpbuf(png_ptr)))    /* All other errors, see also "png_error_SDL" */
    {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        if (freedst) SDL_RWclose(dst);
        return (ERROR);
    }

    /* Setup our RWops writer */
    png_set_write_fn(png_ptr, dst, png_write_SDL, NULL); /* w_ptr, write_fn, flush_fn */

    /* Prepare chunks */
    colortype = PNG_COLOR_MASK_COLOR;
    if (surface->format->BytesPerPixel > 0
    &&  surface->format->BytesPerPixel <= 8
    && (pal = surface->format->palette))
    {
        colortype |= PNG_COLOR_MASK_PALETTE;
        pal_ptr = (png_colorp)malloc(pal->ncolors * sizeof(png_color));
        for (i = 0; i < pal->ncolors; i++) {
            pal_ptr[i].red   = pal->colors[i].r;
            pal_ptr[i].green = pal->colors[i].g;
            pal_ptr[i].blue  = pal->colors[i].b;
        }
        png_set_PLTE(png_ptr, info_ptr, pal_ptr, pal->ncolors);
        free(pal_ptr);
    }
    else if (surface->format->BytesPerPixel > 3 || surface->format->Amask)
        colortype |= PNG_COLOR_MASK_ALPHA;

    png_set_IHDR(png_ptr, info_ptr, surface->w, surface->h, 8, colortype,
        PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);

//    png_set_packing(png_ptr);

    /* Allow BGR surfaces */
    if (surface->format->Rmask == bmask
    && surface->format->Gmask == gmask
    && surface->format->Bmask == rmask)
        png_set_bgr(png_ptr);

    /* Write everything */
    png_write_info(png_ptr, info_ptr);
#ifdef USE_ROW_POINTERS
    row_pointers = (png_bytep*) malloc(sizeof(png_bytep)*surface->h);
    for (i = 0; i < surface->h; i++)
        row_pointers[i] = (png_bytep)(Uint8*)surface->pixels + i * surface->pitch;
    png_write_image(png_ptr, row_pointers);
    free(row_pointers);
#else
    for (i = 0; i < surface->h; i++)
        png_write_row(png_ptr, (png_bytep)(Uint8*)surface->pixels + i * surface->pitch);
#endif
    png_write_end(png_ptr, info_ptr);

    /* Done */
    png_destroy_write_struct(&png_ptr, &info_ptr);
    if (freedst) SDL_RWclose(dst);
    return (SUCCESS);
}
#endif /* defined(HAVE_LIBPNG) */

/*
    Threads.  SDL video and input must be driven from one thread, and on
    macOS that must be the process main thread.  So in every video build
    main() (src/core/main.c) calls vid_main(), which starts SCP on a
    simulator thread and runs the SDL event loop on the main thread.

    Simulator threads never call SDL video functions themselves.  They
    draw into each window's frame buffer (vid_pixels, under
    vid_draw_mutex) and post user events of the registered type
    vid_event_type to the loop:

    - Notifications (refresh, cursor, warp, size, fullscreen, beep) are
      fire-and-forget.
    - Requests (open, close, show, screenshot) carry a vid_request_t and
      block on a condition variable until the loop has handled them.

    The loop dispatches user events through vid_event_table, indexed by
    vid_event_code_t.  Between events it presents refreshed windows,
    uploading what was drawn since the last present, at most once per
    frame period, and runs frame callbacks on their step clocks (see
    vid_service_windows()).
 */

typedef enum {
    EVENT_REDRAW = 1,                                   /* a window was refreshed */
    EVENT_CLOSE,                                        /* close a window (request) */
    EVENT_CURSOR,                                       /* new cursor */
    EVENT_WARP,                                         /* warp mouse position */
    EVENT_SHOW,                                         /* SHOW VIDEO (request) */
    EVENT_OPEN,                                         /* open a window (request) */
    EVENT_EXIT,                                         /* simulator thread done */
    EVENT_SCREENSHOT,                                   /* screenshot (request) */
    EVENT_BEEP,                                         /* audio beep */
    EVENT_FULLSCREEN,                                   /* set fullscreen */
    EVENT_SIZE,                                         /* set window size */
    EVENT_LOGICAL,                                      /* set logical size */
    EVENT_CALL,                                         /* run a function (request) */
    EVENT_COUNT
} vid_event_code_t;

/* A simulator thread's request to the SDL thread; lives on the
   requester's stack until the SDL thread marks it done. */
typedef struct vid_request {
    VID_DISPLAY *vptr;                                  /* window, or NULL */
    const char *filename;                               /* EVENT_SCREENSHOT */
    FILE *st;                                           /* EVENT_SHOW */
    UNIT *uptr;                                         /* EVENT_SHOW */
    int32_t val;                                        /* EVENT_SHOW */
    const void *desc;                                   /* EVENT_SHOW */
    void (*call) (void *arg);                           /* EVENT_CALL */
    void *call_arg;                                     /* EVENT_CALL */
    t_stat stat;                                        /* result */
    bool done;                                          /* set by the SDL thread */
} vid_request_t;

#define MAX_EVENTS       20                              /* max events in queue */

typedef struct {
    SIM_KEY_EVENT events[MAX_EVENTS];
    SDL_sem *sem;
    int32_t head;
    int32_t tail;
    int32_t count;
    } KEY_EVENT_QUEUE;

typedef struct {
    SIM_MOUSE_EVENT events[MAX_EVENTS];
    SDL_sem *sem;
    int32_t head;
    int32_t tail;
    int32_t count;
    } MOUSE_EVENT_QUEUE;

static t_stat vid_screenshot_displays (const char *filename);
static t_stat _vid_show_video (FILE* st, UNIT* uptr, int32_t val, const void* desc);
static void vid_beep_start (void);
static void vid_beep_cleanup (void);
static void vid_controllers_cleanup (void);
static int vid_resize_window (VID_DISPLAY *vptr, int w, int h);

struct VID_DISPLAY {
bool vid_active_window;
bool vid_mouse_captured;
int32_t vid_flags;                                      /* Open Flags */
int32_t vid_width;
int32_t vid_height;
bool vid_ready;
char vid_title[128];
SDL_Texture *vid_texture;                               /* the frame, in the GPU */
SDL_Renderer *vid_renderer;
SDL_Window *vid_window;                                 /* window handle */
uint32_t vid_windowID;
SDL_mutex *vid_draw_mutex;                              /* guards the three below */
uint32_t *vid_pixels;                                   /* the frame, vid_width x vid_height */
vid_rect_t vid_dirty;                                   /* drawn since the last upload */
vid_blend_t vid_blend;                                  /* how draws combine with the frame */
SDL_Cursor *vid_cursor;                                 /* current cursor */
bool vid_cursor_visible;                                /* cursor visibility state */
DEVICE *vid_dev;
bool vid_key_state[SDL_NUM_SCANCODES];
VID_DISPLAY *next;
SDL_atomic_t vid_redraw_pending;                        /* refreshed, not yet presented */
/* Used only on the SDL thread: */
uint32_t vid_present_due;                               /* earliest next present (ticks) */
unsigned vid_presents;                                  /* paced presents, for tests */
VID_FRAME_CALLBACK vid_frame_cb;                        /* step-clock callback, or NULL */
void *vid_frame_arg;
vid_clock_t vid_frame_clock;                            /* vid_frame_cb's step clock */
/* A GPU frame (SIM_VID_GPU_FRAME): vid_texture is a render target, drawn
   with vid_plot_window() and never uploaded to. */
bool vid_gpu_frame;                                     /* set once, as the window opens */
bool vid_gpu_dirty;                                     /* SDL thread: plotted since the last present */
SDL_atomic_t vid_target_lost;                           /* the target's contents were lost */
SDL_Point *vid_points;                                  /* SDL thread: scratch for one run's points */
size_t vid_points_cap;
};

static VID_DISPLAY vid_first;

KEY_EVENT_QUEUE vid_key_events;                         /* keyboard events */
MOUSE_EVENT_QUEUE vid_mouse_events;                     /* mouse events */

/* Format the visible window title, preserving the legacy fallback rule. */
static void vid_format_window_title(char *title_buf, size_t title_size,
                                    DEVICE *dptr, const char *title)
{
    if ((strlen(sim_name) + 7 + (dptr ? strlen(dptr->name) : 0) +
         (title ? strlen(title) : 0)) < title_size)
        snprintf(title_buf, title_size, "%s%s%s%s%s", sim_name,
                 dptr ? " - " : "", dptr ? dptr->name : "",
                 title ? " - " : "", title ? title : "");
    else
        strlcpy(title_buf, sim_name, title_size);
}

/* Test seam for the video title formatter. */
void sim_video_test_format_window_title(char *title_buf, size_t title_size,
                                        DEVICE *dptr, const char *title)
{
    vid_format_window_title(title_buf, title_size, dptr, title);
}

/* The open window with SDL window ID windowID, or NULL. */
static VID_DISPLAY *vid_find_window (Uint32 windowID)
{
VID_DISPLAY *vptr;

for (vptr = &vid_first; vptr != NULL; vptr = vptr->next) {
    if (vptr->vid_ready && (windowID == vptr->vid_windowID))
        return vptr;
    }
return NULL;
}

/* The window an SDL input or window event is for, or NULL.  Events for
   windows we do not know are normal: SDL delivers events still queued
   for a window that was just closed, and BESM6's panel has windows of
   its own. */
static VID_DISPLAY *vid_get_event_window (SDL_Event *ev, Uint32 windowID)
{
VID_DISPLAY *vptr = vid_find_window (windowID);

if (vptr == NULL)
    sim_debug (SIM_VID_DBG_VIDEO, vid_first.vid_dev, "Event type %u for unknown window %u ignored\n", ev->type, windowID);
return vptr;
}

static Uint32 vid_event_type = (Uint32)-1;              /* registered user event type */
static SDL_atomic_t vid_loop_running;                   /* SDL thread serving events */
static SDL_threadID vid_loop_thread;                    /* the SDL thread */
static SDL_mutex *vid_request_lock;                     /* guards vid_request_t.done */
static SDL_cond *vid_request_cond;                      /* signals vid_request_t.done */

static void vid_run_request (vid_event_code_t code, vid_request_t *req);

/* True when called on the thread running the SDL event loop. */
static bool vid_on_loop_thread (void)
{
return SDL_AtomicGet (&vid_loop_running) && (SDL_ThreadID () == vid_loop_thread);
}

/* True when the caller runs beside a running SDL event loop, as the
   simulator thread that vid_main() started does (for SHOW VERSION). */
bool vid_sim_has_own_thread (void)
{
return SDL_AtomicGet (&vid_loop_running) && (SDL_ThreadID () != vid_loop_thread);
}

/* Post a user event to the SDL thread, waiting (up to a few seconds)
   while SDL's event queue is full.  Returns false, without posting, if
   no event loop is running or SDL refuses the event. */
static bool vid_post (VID_DISPLAY *vptr, vid_event_code_t code, void *data1, void *data2)
{
SDL_Event event;
int tries;

if (!SDL_AtomicGet (&vid_loop_running))
    return false;
memset (&event, 0, sizeof (event));
event.type = vid_event_type;
event.user.windowID = (vptr != NULL) ? vptr->vid_windowID : 0;
event.user.code = code;
event.user.data1 = data1;
event.user.data2 = data2;
for (tries = 0; tries < 1000; tries++) {
    int stat = SDL_PushEvent (&event);

    if (stat == 1)
        return true;
    if (stat == 0)                                      /* filtered out */
        return false;
    sim_os_ms_sleep (1);                                /* queue full */
    }
return false;
}

/* Mark req done with result stat and wake its requester.  Called on the
   SDL thread by the request's handler. */
static void vid_complete (vid_request_t *req, t_stat stat)
{
SDL_LockMutex (vid_request_lock);
req->stat = stat;
req->done = true;
SDL_CondBroadcast (vid_request_cond);
SDL_UnlockMutex (vid_request_lock);
}

/* Have the SDL thread handle req as event code and wait for its result.
   On the SDL thread itself (a handler or callback that ends up here),
   handle it directly rather than wait on ourselves.  Returns
   SCPE_OPENERR if no event loop is running. */
static t_stat vid_request (vid_event_code_t code, vid_request_t *req)
{
req->done = false;
req->stat = SCPE_IERR;
if (vid_on_loop_thread ()) {
    vid_run_request (code, req);
    return req->stat;
    }
if (!vid_post (req->vptr, code, req, NULL))
    return SCPE_OPENERR;
SDL_LockMutex (vid_request_lock);
while (!req->done)                                      /* spurious wakeups */
    SDL_CondWait (vid_request_cond, vid_request_lock);
SDL_UnlockMutex (vid_request_lock);
return req->stat;
}

/* Ask the SDL thread to create vptr's window. */
static t_stat vid_create_window (VID_DISPLAY *vptr)
{
vid_request_t req;

if (!SDL_AtomicGet (&vid_loop_running))
    return sim_messagef (SCPE_OPENERR, "Video is unavailable: no SDL event loop is running\n");
memset (&req, 0, sizeof (req));
req.vptr = vptr;
return vid_request (EVENT_OPEN, &req);
}

/* Return the SDL subsystem selected for the current gamepad mode. */
static Uint32 vid_gamepad_subsystem(void)
{
    return vid_gamepad_ok ? SDL_INIT_GAMECONTROLLER : SDL_INIT_JOYSTICK;
}

/* Shut down the SDL subsystem selected for the current gamepad mode. */
static void vid_gamepad_quit_subsystem(void)
{
    vid_sdl->quit_subsystem(vid_gamepad_subsystem());
}

static void vid_controllers_setup (DEVICE *dev)
{
SDL_version ver;
int i, n;

if (!vid_gamepad_callbacks_registered ())
    return;

if (vid_gamepad_inited++)
    return;

/* Check that the SDL_GameControllerFromInstanceID function is
   available at run time. */
vid_sdl->get_version(&ver);
vid_gamepad_ok = (ver.major > 2 ||
                  (ver.major == 2 && (ver.minor > 0 || ver.patch >= 4)));

sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_JOYSTICK, dev, "SDL %d.%d.%d %s support game controllers.\n", ver.major, ver.minor, ver.patch, vid_gamepad_ok ? "DOES" : "DOES NOT");

if (vid_sdl->init_subsystem(vid_gamepad_subsystem()) < 0) {
    vid_gamepad_inited--;
    sim_printf ("%s: vid_controllers_setup(): SDL_InitSubSystem error: %s\n", vid_dname(dev), SDL_GetError());
    return;
    }

if (vid_sdl->joystick_event_state (SDL_ENABLE) < 0) {
    vid_gamepad_quit_subsystem ();
    vid_gamepad_inited--;
    sim_printf ("%s: vid_controllers_setup(): SDL_JoystickEventState error: %s\n", vid_dname(dev), SDL_GetError());
    return;
    }

if (vid_gamepad_ok && vid_sdl->game_controller_event_state (SDL_ENABLE) < 0) {
    vid_gamepad_quit_subsystem ();
    vid_gamepad_inited--;
    sim_printf ("%s: vid_controllers_setup(): SDL_GameControllerEventState error: %s\n", vid_dname(dev), SDL_GetError());
    return;
    }

n = vid_sdl->num_joysticks();

sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_JOYSTICK, dev, "Game controllers found: %d\n", n);

if (n > 0) {
    vid_gamepad_handles = (vid_gamepad_handle *)calloc (
        n, sizeof (*vid_gamepad_handles));
    if (vid_gamepad_handles == NULL) {
        sim_printf (
            "%s: vid_controllers_setup(): memory allocation error\n",
            vid_dname(dev));
        vid_gamepad_quit_subsystem ();
        vid_gamepad_inited--;
        return;
        }
    vid_gamepad_handle_count = n;
    }

for (i = 0; i < n; i++) {
    if (vid_gamepad_ok && vid_sdl->is_game_controller (i)) {
        SDL_GameController *x = vid_sdl->game_controller_open (i);
        if (x != NULL) {
            vid_gamepad_handles[i].type = vid_gamepad_handle_controller;
            vid_gamepad_handles[i].handle.controller = x;
            sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_JOYSTICK, dev,
            "Game controller: %s\n",
            vid_sdl->game_controller_name_for_index(i));
            }
        }
    else {
        SDL_Joystick *y = vid_sdl->joystick_open (i);
        if (y != NULL) {
            vid_gamepad_handles[i].type = vid_gamepad_handle_joystick;
            vid_gamepad_handles[i].handle.joystick = y;
            sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_JOYSTICK, dev,
            "%s\n", vid_sdl->joystick_name_for_index(i));
            sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_JOYSTICK, dev,
            "Number of axes: %d, buttons: %d\n",
            vid_sdl->joystick_num_axes(y),
            vid_sdl->joystick_num_buttons(y));
            }
        }
    }
}

/* Close every SDL controller or joystick handle opened during setup. */
static void vid_gamepad_close_handles(void)
{
    int i;

    for (i = 0; i < vid_gamepad_handle_count; i++) {
        switch (vid_gamepad_handles[i].type) {
            case vid_gamepad_handle_controller:
                vid_sdl->game_controller_close (
                    vid_gamepad_handles[i].handle.controller);
                break;

            case vid_gamepad_handle_joystick:
                vid_sdl->joystick_close (
                    vid_gamepad_handles[i].handle.joystick);
                break;

            case vid_gamepad_handle_none:
                break;
            }
        }
    free (vid_gamepad_handles);
    vid_gamepad_handles = NULL;
    vid_gamepad_handle_count = 0;
}

static void vid_controllers_cleanup (void)
{
if (!vid_gamepad_inited)
    return;

if (0 == (--vid_gamepad_inited)) {
    vid_gamepad_close_handles ();
    memset (motion_callback, 0, sizeof motion_callback);
    memset (button_callback, 0, sizeof button_callback);
    vid_gamepad_quit_subsystem ();
    }
}

/* Free the keyboard and mouse event queues' semaphores once no window is
   open any more. */
static void vid_destroy_event_queues (void)
{
if (vid_is_active ())
    return;
if (vid_mouse_events.sem) {
    SDL_DestroySemaphore (vid_mouse_events.sem);
    vid_mouse_events.sem = NULL;
    }
if (vid_key_events.sem) {
    SDL_DestroySemaphore (vid_key_events.sem);
    vid_key_events.sem = NULL;
    }
}

static t_stat vid_init_window (VID_DISPLAY *vptr, DEVICE *dptr, const char *title, uint32_t width, uint32_t height, int flags)
{
t_stat stat;

vid_format_window_title (vptr->vid_title, sizeof (vptr->vid_title), dptr,
                         title);
vptr->vid_flags = flags;
vptr->vid_active_window = true;
vptr->vid_width = width;
vptr->vid_height = height;
vptr->vid_mouse_captured = false;
vptr->vid_cursor_visible = (vptr->vid_flags & SIM_VID_INPUTCAPTURED) != 0;
vptr->vid_ready = false;
vptr->vid_pixels = NULL;
vptr->vid_blend = VID_BLEND_NONE;
vptr->vid_frame_cb = NULL;
vptr->vid_frame_arg = NULL;
vptr->vid_presents = 0;
vptr->vid_gpu_frame = false;
vptr->vid_gpu_dirty = false;
vptr->vid_points = NULL;
vptr->vid_points_cap = 0;

SDL_AtomicSet (&vptr->vid_redraw_pending, 0);
SDL_AtomicSet (&vptr->vid_target_lost, 0);

if (!vid_is_active ()) {
    vid_key_events.head = 0;
    vid_key_events.tail = 0;
    vid_key_events.count = 0;
    vid_key_events.sem = SDL_CreateSemaphore (1);
    vid_mouse_events.head = 0;
    vid_mouse_events.tail = 0;
    vid_mouse_events.count = 0;
    vid_mouse_events.sem = SDL_CreateSemaphore (1);
}

vptr->vid_dev = dptr;

memset (motion_callback, 0, sizeof motion_callback);
memset (button_callback, 0, sizeof button_callback);

stat = vid_create_window (vptr);
if (stat != SCPE_OK) {
    vptr->vid_active_window = false;
    vid_destroy_event_queues ();
    return stat;
    }

sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_KEY|SIM_VID_DBG_MOUSE, vptr->vid_dev, "vid_open() - Success\n");

return SCPE_OK;
}

t_stat vid_open_window (VID_DISPLAY **vptr, DEVICE *dptr, const char *title, uint32_t width, uint32_t height, int flags)
{
t_stat r;

/* The SDL thread links the window into the window list once it is
   open, and unlinks it when it closes. */
*vptr = (VID_DISPLAY *)calloc (1, sizeof (VID_DISPLAY));
if (*vptr == NULL)
    return SCPE_NXM;
r = vid_init_window (*vptr, dptr, title, width, height, flags);
if (r != SCPE_OK) {
    free (*vptr);
    *vptr = NULL;
    return r;
    }
return SCPE_OK;
}

t_stat vid_open (DEVICE *dptr, const char *title, uint32_t width, uint32_t height, int flags)
{
if (!vid_first.vid_active_window)
    return vid_init_window (&vid_first, dptr, title, width, height, flags);
return SCPE_OK;
}

t_stat vid_close_window (VID_DISPLAY *vptr)
{
if (vptr->vid_ready) {
    vid_request_t req;

    sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_KEY|SIM_VID_DBG_MOUSE, vptr->vid_dev, "vid_close()\n");
    memset (&req, 0, sizeof (req));
    req.vptr = vptr;
    vid_request (EVENT_CLOSE, &req);
    vptr->vid_dev = NULL;
    }
vptr->vid_active_window = false;
vid_destroy_event_queues ();
return SCPE_OK;
}

t_stat vid_close (void)
{
if (vid_first.vid_active_window)
    return vid_close_window (&vid_first);
return SCPE_OK;
}

/* Close every open window.  Walks the window list, so it runs on the SDL
   thread (or with no event loop running). */
static void vid_close_all_now (void *arg)
{
VID_DISPLAY *vptr, *next;

(void)arg;
vid_close ();
for (vptr = vid_first.next; vptr != NULL; vptr = next) {
    next = vptr->next;
    vid_close_window (vptr);
    }
}

t_stat vid_close_all (void)
{
vid_request_t req;

if (!SDL_AtomicGet (&vid_loop_running)) {              /* no SDL thread: run here */
    vid_close_all_now (NULL);
    return SCPE_OK;
    }
memset (&req, 0, sizeof (req));
req.call = vid_close_all_now;
vid_request (EVENT_CALL, &req);
return SCPE_OK;
}

t_stat vid_poll_kb (SIM_KEY_EVENT *ev)
{
if (SDL_SemTryWait (vid_key_events.sem) == 0) {         /* get lock */
    if (vid_key_events.count > 0) {                     /* events in queue? */
        *ev = vid_key_events.events[vid_key_events.head++];
        vid_key_events.count--;
        if (vid_key_events.head == MAX_EVENTS)
            vid_key_events.head = 0;
        SDL_SemPost (vid_key_events.sem);
        return SCPE_OK;
        }
    SDL_SemPost (vid_key_events.sem);
    }
return SCPE_EOF;
}

t_stat vid_poll_mouse (SIM_MOUSE_EVENT *ev)
{
t_stat stat = SCPE_EOF;
SIM_MOUSE_EVENT *nev;

if (SDL_SemTryWait (vid_mouse_events.sem) == 0) {
    if (vid_mouse_events.count > 0) {
        stat = SCPE_OK;
        *ev = vid_mouse_events.events[vid_mouse_events.head++];
        vid_mouse_events.count--;
        if (vid_mouse_events.head == MAX_EVENTS)
            vid_mouse_events.head = 0;
        nev = &vid_mouse_events.events[vid_mouse_events.head];
        if ((vid_mouse_events.count > 0) &&
            (0 == (ev->x_rel + nev->x_rel)) &&
            (0 == (ev->y_rel + nev->y_rel)) &&
            (ev->b1_state == nev->b1_state) &&
            (ev->b2_state == nev->b2_state) &&
            (ev->b3_state == nev->b3_state)) {
            if ((++vid_mouse_events.head) == MAX_EVENTS)
                vid_mouse_events.head = 0;
            vid_mouse_events.count--;
            stat = SCPE_EOF;
            sim_debug (SIM_VID_DBG_MOUSE, ev->dev, "vid_poll_mouse: ignoring bouncing events\n");
            }
        }
    if (SDL_SemPost (vid_mouse_events.sem))
        sim_printf ("vid_poll_mouse(): SDL_SemPost error: %s\n", SDL_GetError());
    }
return stat;
}

/* Frames are ARGB8888 (0xAARRGGBB as a 32-bit value) in every window, so
   colors map the same way whether or not the window is open. */
uint32_t vid_map_rgb_window (VID_DISPLAY *vptr, uint8_t r, uint8_t g, uint8_t b)
{
return vid_map_rgba_window (vptr, r, g, b, 0xff);
}

uint32_t vid_map_rgb (uint8_t r, uint8_t g, uint8_t b)
{
return vid_map_rgb_window (&vid_first, r, g, b);
}

uint32_t vid_map_rgba_window (VID_DISPLAY *vptr, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
(void)vptr;
return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

/* Draw the w x h pixels at buf into vptr's frame at (x, y): clipped to
   the frame, combined by the window's alpha mode, and added to the dirty
   rectangle that the next present uploads.  Any thread may draw; a
   window that is not open (or no longer is) ignores the draw. */
void vid_draw_window (VID_DISPLAY *vptr, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t *buf)
{
vid_rect_t r = {x, y, w, h};
int src_x, src_y;

sim_debug (SIM_VID_DBG_VIDEO, vptr->vid_dev, "vid_draw(%d, %d, %d, %d)\n", x, y, w, h);
if (vptr->vid_draw_mutex == NULL)                       /* never opened, or closed */
    return;
SDL_LockMutex (vptr->vid_draw_mutex);
if ((vptr->vid_pixels != NULL) &&
    vid_clip_draw (vptr->vid_width, vptr->vid_height, &r, &src_x, &src_y)) {
    vid_blit (vptr->vid_pixels, vptr->vid_width, r, buf + (size_t)src_y * w + src_x, w, vptr->vid_blend);
    vid_rect_union (&vptr->vid_dirty, r);
    }
SDL_UnlockMutex (vptr->vid_draw_mutex);
}

void vid_draw (int32_t x, int32_t y, int32_t w, int32_t h, uint32_t *buf)
{
vid_draw_window (&vid_first, x, y, w, h, buf);
}

bool vid_is_gpu_frame_window (VID_DISPLAY *vptr)
{
return (vptr != NULL) && vptr->vid_gpu_frame;
}

bool vid_take_target_lost (VID_DISPLAY *vptr)
{
return (vptr != NULL) && (SDL_AtomicSet (&vptr->vid_target_lost, 0) != 0);
}

/* The vid_plot_window() of a window whose frame is a buffer: build the
   tile's pixels, black with each run's points set, and draw them.  A
   position outside the tile is skipped, but still uses up its place in
   pos. */
static void vid_plot_into_frame (VID_DISPLAY *vptr, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t black,
                                 int pos_shift, int32_t nruns, const VID_PLOT_RUN *runs, const uint16_t *pos)
{
size_t npixels = (size_t)w * (size_t)h;
uint32_t *pixels = (uint32_t *)malloc (npixels * sizeof (*pixels));
uint32_t col_mask = (1u << pos_shift) - 1;
size_t i, at = 0;
int32_t r, k;

if (pixels == NULL)
    return;
for (i = 0; i < npixels; i++)
    pixels[i] = black;
for (r = 0; r < nruns; r++) {
    for (k = 0; k < runs[r].n; k++, at++) {
        int32_t col = (int32_t)(pos[at] & col_mask);
        int32_t row = (int32_t)(pos[at] >> pos_shift);

        if ((col < w) && (row < h))
            pixels[(size_t)row * (size_t)w + (size_t)col] = runs[r].pixel;
        }
    }
vid_draw_window (vptr, x, y, w, h, pixels);
free (pixels);
}

/* The vid_plot_window() of a GPU frame window, on the SDL thread: fill
   the tile in the target with black, then draw each run's points in one
   call.  Inside the frame callback the target is already selected and
   the renderer batches these; elsewhere on the SDL thread it is selected
   for the call. */
static void vid_plot_into_target (VID_DISPLAY *vptr, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t black,
                                  int pos_shift, int32_t nruns, const VID_PLOT_RUN *runs, const uint16_t *pos)
{
SDL_Renderer *r = vptr->vid_renderer;
SDL_Rect tile = {x, y, w, h};
uint32_t col_mask = (1u << pos_shift) - 1;
bool switched = (SDL_GetRenderTarget (r) != vptr->vid_texture);
size_t at = 0;
int32_t i, k;

if (switched)
    SDL_SetRenderTarget (r, vptr->vid_texture);
SDL_SetRenderDrawColor (r, (black >> 16) & 0xff, (black >> 8) & 0xff, black & 0xff, (black >> 24) & 0xff);
SDL_RenderFillRect (r, &tile);
for (i = 0; i < nruns; i++) {
    size_t n = (runs[i].n > 0) ? (size_t)runs[i].n : 0;
    size_t used = 0;
    uint32_t pixel = runs[i].pixel;

    if (n > vptr->vid_points_cap) {
        SDL_Point *grown = (SDL_Point *)realloc (vptr->vid_points, n * sizeof (*grown));

        if (grown == NULL) {                            /* lose this run, not the frame */
            at += n;
            continue;
            }
        vptr->vid_points = grown;
        vptr->vid_points_cap = n;
        }
    for (k = 0; (size_t)k < n; k++, at++) {
        int32_t col = (int32_t)(pos[at] & col_mask);
        int32_t row = (int32_t)(pos[at] >> pos_shift);

        if ((col < w) && (row < h)) {
            vptr->vid_points[used].x = x + col;
            vptr->vid_points[used].y = y + row;
            used++;
            }
        }
    if (used > 0) {
        SDL_SetRenderDrawColor (r, (pixel >> 16) & 0xff, (pixel >> 8) & 0xff, pixel & 0xff, (pixel >> 24) & 0xff);
        SDL_RenderDrawPoints (r, vptr->vid_points, (int)used);
        }
    }
if (switched)
    SDL_SetRenderTarget (r, NULL);
vptr->vid_gpu_dirty = true;
}

void vid_plot_window (VID_DISPLAY *vptr, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t black,
                      int pos_shift, int32_t nruns, const VID_PLOT_RUN *runs, const uint16_t *pos)
{
if ((w <= 0) || (h <= 0) || (pos_shift < 0) || (pos_shift > 15) || (nruns < 0) ||
    ((nruns > 0) && ((runs == NULL) || (pos == NULL))))
    return;
if (vptr->vid_gpu_frame) {
    if ((vptr->vid_renderer != NULL) && (vptr->vid_texture != NULL))   /* not closed */
        vid_plot_into_target (vptr, x, y, w, h, black, pos_shift, nruns, runs, pos);
    return;
    }
vid_plot_into_frame (vptr, x, y, w, h, black, pos_shift, nruns, runs, pos);
}

/* A cursor for the SDL thread to make.  SDL_CreateCursor() is a video
   call, so a simulator thread only describes the cursor. */
typedef struct {
    uint32_t width, height, hot_x, hot_y;
    bool visible;
    size_t bytes;                                       /* in each of data and mask */
    uint8_t bits[];                                     /* data, then mask */
} vid_cursor_spec_t;

t_stat vid_set_cursor_window (VID_DISPLAY *vptr, bool visible, uint32_t width, uint32_t height, uint8_t *data, uint8_t *mask, uint32_t hot_x, uint32_t hot_y)
{
size_t bytes = ((size_t)width * height + 7) / 8;
vid_cursor_spec_t *spec = (vid_cursor_spec_t *)malloc (sizeof (*spec) + 2 * bytes);

if (spec == NULL)
    return SCPE_MEM;
spec->width = width;
spec->height = height;
spec->hot_x = hot_x;
spec->hot_y = hot_y;
spec->visible = visible;
spec->bytes = bytes;
memcpy (spec->bits, data, bytes);
memcpy (spec->bits + bytes, mask, bytes);

sim_debug (SIM_VID_DBG_CURSOR, vptr->vid_dev, "vid_set_cursor(%s, %d, %d) Setting New Cursor\n", visible ? "visible" : "invisible", width, height);
if (sim_deb) {
    uint32_t i, j;

    for (i=0; i<height; i++) {
        sim_debug (SIM_VID_DBG_CURSOR, vptr->vid_dev, "Cursor:  ");
        for (j=0; j<width; j++) {
            int byte = (j + i*width) >> 3;
            int bit = 7 - ((j + i*width) & 0x7);
            static char mode[] = "TWIB";

            sim_debug (SIM_VID_DBG_CURSOR, vptr->vid_dev, "%c", mode[(((data[byte]>>bit)&1)<<1)|((mask[byte]>>bit)&1)]);
            }
        sim_debug (SIM_VID_DBG_CURSOR, vptr->vid_dev, "\n");
        }
    }

if (!vid_post (vptr, EVENT_CURSOR, spec, NULL)) {
    sim_printf ("%s: vid_set_cursor() SDL_PushEvent error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    free (spec);
    }

return SCPE_OK;
}

t_stat vid_set_cursor (bool visible, uint32_t width, uint32_t height, uint8_t *data, uint8_t *mask, uint32_t hot_x, uint32_t hot_y)
{
return vid_set_cursor_window (&vid_first, visible, width, height, data, mask, hot_x, hot_y);
}

void vid_set_cursor_position_window (VID_DISPLAY *vptr, int32_t x, int32_t y)
{
int32_t x_delta = vid_cursor_x - x;
int32_t y_delta = vid_cursor_y - y;

if (vptr->vid_flags & SIM_VID_INPUTCAPTURED)
    return;

if ((x_delta) || (y_delta)) {
    sim_debug (SIM_VID_DBG_CURSOR, vptr->vid_dev, "vid_set_cursor_position(%d, %d) - Cursor position changed\n", x, y);
    /* Any queued mouse motion events need to have their relative
       positions adjusted since they were queued based on different info. */
    if (SDL_SemWait (vid_mouse_events.sem) == 0) {
        int32_t i;
        SIM_MOUSE_EVENT *ev;

        for (i=0; i<vid_mouse_events.count; i++) {
            ev = &vid_mouse_events.events[(vid_mouse_events.head + i)%MAX_EVENTS];
            sim_debug (SIM_VID_DBG_CURSOR, vptr->vid_dev, "Pending Mouse Motion Event Adjusted from: (%d, %d) to (%d, %d)\n", ev->x_rel, ev->y_rel, ev->x_rel + x_delta, ev->y_rel + y_delta);
            ev->x_rel += x_delta;
            ev->y_rel += y_delta;
            }
        if (SDL_SemPost (vid_mouse_events.sem))
            sim_printf ("%s: vid_set_cursor_position(): SDL_SemPost error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
        }
    else {
        sim_printf ("%s: vid_set_cursor_position(): SDL_SemWait error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
        }
    vid_cursor_x = x;
    vid_cursor_y = y;
    if (vptr->vid_cursor_visible) {
        if (!vid_post (vptr, EVENT_WARP, NULL, NULL))
            sim_printf ("%s: vid_set_cursor_position() SDL_PushEvent error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
        sim_debug (SIM_VID_DBG_CURSOR, vptr->vid_dev, "vid_set_cursor_position() - Warp Queued\n");
        }
    else {
        sim_debug (SIM_VID_DBG_CURSOR, vptr->vid_dev, "vid_set_cursor_position() - Warp Skipped\n");
        }
    }
}

void vid_set_cursor_position (int32_t x, int32_t y)
{
vid_set_cursor_position_window (&vid_first, x, y);
}

void vid_refresh_window (VID_DISPLAY *vptr)
{
/* One pending refresh per window is enough: the SDL thread presents the
   window's latest frame, then clears vid_redraw_pending.  The event only
   wakes the loop. */
if (!SDL_AtomicCAS (&vptr->vid_redraw_pending, 0, 1)) {
    sim_debug (SIM_VID_DBG_VIDEO, vptr->vid_dev, "vid_refresh() - Refresh Already Queued\n");
    return;
    }
sim_debug (SIM_VID_DBG_VIDEO, vptr->vid_dev, "vid_refresh() - Queueing Refresh Event\n");
if (!vid_post (vptr, EVENT_REDRAW, NULL, NULL)) {
    SDL_AtomicSet (&vptr->vid_redraw_pending, 0);
    sim_printf ("%s: vid_refresh() SDL_PushEvent error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    }
}

void vid_refresh (void)
{
vid_refresh_window (&vid_first);
}

static int vid_map_key (int key)
{
switch (key) {

    case SDLK_BACKSPACE:
        return SIM_KEY_BACKSPACE;

    case SDLK_TAB:
        return SIM_KEY_TAB;

    case SDLK_RETURN:
        return SIM_KEY_ENTER;

    case SDLK_ESCAPE:
        return SIM_KEY_ESC;

    case SDLK_SPACE:
        return SIM_KEY_SPACE;

    case SDLK_QUOTE:
        return SIM_KEY_SINGLE_QUOTE;

    case SDLK_COMMA:
        return SIM_KEY_COMMA;

    case SDLK_MINUS:
        return SIM_KEY_MINUS;

    case SDLK_PERIOD:
        return SIM_KEY_PERIOD;

    case SDLK_SLASH:
        return SIM_KEY_SLASH;

    case SDLK_0:
        return SIM_KEY_0;

    case SDLK_1:
        return SIM_KEY_1;

    case SDLK_2:
        return SIM_KEY_2;

    case SDLK_3:
        return SIM_KEY_3;

    case SDLK_4:
        return SIM_KEY_4;

    case SDLK_5:
        return SIM_KEY_5;

    case SDLK_6:
        return SIM_KEY_6;

    case SDLK_7:
        return SIM_KEY_7;

    case SDLK_8:
        return SIM_KEY_8;

    case SDLK_9:
        return SIM_KEY_9;

    case SDLK_SEMICOLON:
        return SIM_KEY_SEMICOLON;

    case SDLK_EQUALS:
        return SIM_KEY_EQUALS;

    case SDLK_LEFTBRACKET:
        return SIM_KEY_LEFT_BRACKET;

    case SDLK_BACKSLASH:
        return SIM_KEY_BACKSLASH;

    case SDLK_LESS:
        return SIM_KEY_LEFT_BACKSLASH;

    case SDLK_RIGHTBRACKET:
        return SIM_KEY_RIGHT_BRACKET;

    case SDLK_BACKQUOTE:
        return SIM_KEY_BACKQUOTE;

    case SDLK_a:
        return SIM_KEY_A;

    case SDLK_b:
        return SIM_KEY_B;

    case SDLK_c:
        return SIM_KEY_C;

    case SDLK_d:
        return SIM_KEY_D;

    case SDLK_e:
        return SIM_KEY_E;

    case SDLK_f:
        return SIM_KEY_F;

    case SDLK_g:
        return SIM_KEY_G;

    case SDLK_h:
        return SIM_KEY_H;

    case SDLK_i:
        return SIM_KEY_I;

    case SDLK_j:
        return SIM_KEY_J;

    case SDLK_k:
        return SIM_KEY_K;

    case SDLK_l:
        return SIM_KEY_L;

    case SDLK_m:
        return SIM_KEY_M;

    case SDLK_n:
        return SIM_KEY_N;

    case SDLK_o:
        return SIM_KEY_O;

    case SDLK_p:
        return SIM_KEY_P;

    case SDLK_q:
        return SIM_KEY_Q;

    case SDLK_r:
        return SIM_KEY_R;

    case SDLK_s:
        return SIM_KEY_S;

    case SDLK_t:
        return SIM_KEY_T;

    case SDLK_u:
        return SIM_KEY_U;

    case SDLK_v:
        return SIM_KEY_V;

    case SDLK_w:
        return SIM_KEY_W;

    case SDLK_x:
        return SIM_KEY_X;

    case SDLK_y:
        return SIM_KEY_Y;

    case SDLK_z:
        return SIM_KEY_Z;

    case SDLK_DELETE:
        return SIM_KEY_DELETE;
    case SDLK_KP_0:
        return SIM_KEY_KP_INSERT;

    case SDLK_KP_1:
        return SIM_KEY_KP_END;

    case SDLK_KP_2:
        return SIM_KEY_KP_DOWN;

    case SDLK_KP_3:
        return SIM_KEY_KP_PAGE_DOWN;

    case SDLK_KP_4:
        return SIM_KEY_KP_LEFT;

    case SDLK_KP_5:
        return SIM_KEY_KP_5;

    case SDLK_KP_6:
        return SIM_KEY_KP_RIGHT;

    case SDLK_KP_7:
        return SIM_KEY_KP_HOME;

    case SDLK_KP_8:
        return SIM_KEY_KP_UP;

    case SDLK_KP_9:
        return SIM_KEY_KP_PAGE_UP;

    case SDLK_KP_PERIOD:
        return SIM_KEY_KP_DELETE;

    case SDLK_KP_DIVIDE:
        return SIM_KEY_KP_DIVIDE;

    case SDLK_KP_MULTIPLY:
        return SIM_KEY_KP_MULTIPLY;

    case SDLK_KP_MINUS:
        return SIM_KEY_KP_SUBTRACT;

    case SDLK_KP_PLUS:
        return SIM_KEY_KP_ADD;

    case SDLK_KP_ENTER:
        return SIM_KEY_KP_ENTER;

    case SDLK_UP:
        return SIM_KEY_UP;

    case SDLK_DOWN:
        return SIM_KEY_DOWN;

    case SDLK_RIGHT:
        return SIM_KEY_RIGHT;

    case SDLK_LEFT:
        return SIM_KEY_LEFT;

    case SDLK_INSERT:
        return SIM_KEY_INSERT;

    case SDLK_HOME:
        return SIM_KEY_HOME;

    case SDLK_END:
        return SIM_KEY_END;

    case SDLK_PAGEUP:
        return SIM_KEY_PAGE_UP;

    case SDLK_PAGEDOWN:
        return SIM_KEY_PAGE_DOWN;

    case SDLK_F1:
        return SIM_KEY_F1;

    case SDLK_F2:
        return SIM_KEY_F2;

    case SDLK_F3:
        return SIM_KEY_F3;

    case SDLK_F4:
        return SIM_KEY_F4;

    case SDLK_F5:
        return SIM_KEY_F5;

    case SDLK_F6:
        return SIM_KEY_F6;

    case SDLK_F7:
        return SIM_KEY_F7;

    case SDLK_F8:
        return SIM_KEY_F8;

    case SDLK_F9:
        return SIM_KEY_F9;

    case SDLK_F10:
        return SIM_KEY_F10;

    case SDLK_F11:
        return SIM_KEY_F11;

    case SDLK_F12:
        return SIM_KEY_F12;

    case SDLK_NUMLOCKCLEAR:
        return SIM_KEY_NUM_LOCK;

    case SDLK_CAPSLOCK:
        return SIM_KEY_CAPS_LOCK;

    case SDLK_SCROLLLOCK:
        return SIM_KEY_SCRL_LOCK;

    case SDLK_RSHIFT:
        return SIM_KEY_SHIFT_R;

    case SDLK_LSHIFT:
        return SIM_KEY_SHIFT_L;

    case SDLK_RCTRL:
        return SIM_KEY_CTRL_R;

    case SDLK_LCTRL:
        return SIM_KEY_CTRL_L;

    case SDLK_RALT:
        return SIM_KEY_ALT_R;

    case SDLK_LALT:
        return SIM_KEY_ALT_L;

    case SDLK_LGUI:
        return SIM_KEY_WIN_L;

    case SDLK_RGUI:
        return SIM_KEY_WIN_R;

    case SDLK_PRINTSCREEN:
        return SIM_KEY_PRINT;

    case SDLK_PAUSE:
        return SIM_KEY_PAUSE;

    case SDLK_MENU:
        return SIM_KEY_MENU;

    default:
        return SIM_KEY_UNKNOWN;
        }
}

void vid_joy_motion (SDL_JoyAxisEvent *event)
{
    int n = sizeof motion_callback / sizeof (VID_GAMEPAD_CALLBACK);
    int i;

    for (i = 0; i < n; i++) {
        if (motion_callback[i]) {
            motion_callback[i](event->which, event->axis, event->value);
            }
        }
}

void vid_joy_button (SDL_JoyButtonEvent *event)
{
    int n = sizeof button_callback / sizeof (VID_GAMEPAD_CALLBACK);
    int i;

    for (i = 0; i < n; i++) {
        if (button_callback[i]) {
            button_callback[i](event->which, event->button, event->state);
            }
        }
}

void vid_controller_motion (SDL_ControllerAxisEvent *event)
{
    SDL_JoyAxisEvent e;
    e.which = event->which;
    e.axis = event->axis;
    e.value = event->value;
    vid_joy_motion (&e);
}

void vid_controller_button (SDL_ControllerButtonEvent *event)
{
    /* SDL_GameControllerFromInstanceID is only available from SDL
       version 2.0.4, so check the version at compile time.  The
       version is also checked at run time. */
#if (SDL_MAJOR_VERSION > 2) || (SDL_MAJOR_VERSION == 2 && \
    (SDL_MINOR_VERSION > 0) || (SDL_PATCHLEVEL >= 4))

    SDL_JoyButtonEvent e;
    SDL_GameControllerButtonBind b;
    SDL_GameController *c;
    SDL_GameControllerButton button = (SDL_GameControllerButton)event->button;

    c = vid_sdl->game_controller_from_instance_id (event->which);
    b = vid_sdl->game_controller_get_bind_for_button (c, button);
    e.which = event->which;
    e.button = b.value.button;
    e.state = event->state;
    vid_joy_button (&e);
#endif
}

static void vid_key (SDL_KeyboardEvent *event)
{
SIM_KEY_EVENT ev;
VID_DISPLAY *vptr = vid_get_event_window ((SDL_Event *)event, event->windowID);
if (vptr == NULL)
   return;

if (vptr->vid_mouse_captured) {
    static const Uint8 *KeyStates = NULL;
    static int numkeys;

    if (!KeyStates)
        KeyStates = SDL_GetKeyboardState(&numkeys);
    if ((vptr->vid_flags & SIM_VID_INPUTCAPTURED) &&
        (event->state == SDL_PRESSED) &&
        KeyStates[SDL_SCANCODE_RSHIFT] &&
        (KeyStates[SDL_SCANCODE_LCTRL] || KeyStates[SDL_SCANCODE_RCTRL])) {
        sim_debug (SIM_VID_DBG_KEY, vptr->vid_dev, "vid_key() - Cursor Release\n");
        if (SDL_SetRelativeMouseMode(SDL_FALSE) < 0)    /* release cursor, show cursor */
            sim_printf ("%s: vid_key(): SDL_SetRelativeMouseMode error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
        vptr->vid_mouse_captured = false;
        return;
        }
    }
if (!sim_is_running)
    return;
if (SDL_SemWait (vid_key_events.sem) == 0) {
    if (vid_key_events.count < MAX_EVENTS) {
        ev.key = vid_map_key (event->keysym.sym);
        ev.dev = vptr->vid_dev;
        ev.vptr = vptr;
        sim_debug (SIM_VID_DBG_KEY, vptr->vid_dev, "Keyboard Event: State: %s, Keysym(scancode,sym): (%d,%d) - %s\n", (event->state == SDL_PRESSED) ? "PRESSED" : "RELEASED", event->keysym.scancode, event->keysym.sym, vid_key_name(ev.key));
        if (event->state == SDL_PRESSED) {
            if (!vptr->vid_key_state[event->keysym.scancode]) {/* Key was not down before */
                vptr->vid_key_state[event->keysym.scancode] = true;
                ev.state = SIM_KEYPRESS_DOWN;
                }
            else
                ev.state = SIM_KEYPRESS_REPEAT;
            }
        else {
            vptr->vid_key_state[event->keysym.scancode] = false;
            ev.state = SIM_KEYPRESS_UP;
            }
        vid_key_events.events[vid_key_events.tail++] = ev;
        vid_key_events.count++;
        if (vid_key_events.tail == MAX_EVENTS)
            vid_key_events.tail = 0;
        }
    else {
        sim_debug (SIM_VID_DBG_KEY, vptr->vid_dev, "Keyboard Event DISCARDED: State: %s, Keysym: Scancode: %d, Keysym: %d\n", (event->state == SDL_PRESSED) ? "PRESSED" : "RELEASED", event->keysym.scancode, event->keysym.sym);
        }
    if (SDL_SemPost (vid_key_events.sem))
        sim_printf ("%s: vid_key(): SDL_SemPost error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    }
}

/* Describe how vptr's frame is shown in its window, for mouse mapping.
   Returns false when a logical size is set: SDL then maps mouse events
   to logical coordinates itself. */
static bool vid_get_view (VID_DISPLAY *vptr, vid_view_t *view)
{
    int logical_w, logical_h;

    SDL_RenderGetLogicalSize (vptr->vid_renderer, &logical_w, &logical_h);
    if (logical_w != 0 || logical_h != 0)
        return false;
    view->native_w = vptr->vid_width;
    view->native_h = vptr->vid_height;
    SDL_GetWindowSize (vptr->vid_window, &view->window_w, &view->window_h);
    if (SDL_GetRendererOutputSize (vptr->vid_renderer, &view->output_w,
                                   &view->output_h) != 0) {
        view->output_w = view->window_w;
        view->output_h = view->window_h;
    }
    view->stretch = (vptr->vid_flags & SIM_VID_IGNORE_VBAR) != 0;
    return true;
}

/* Map a mouse event position, in window points, to the frame buffer
   pixel under it. */
static void vid_mouse_to_native (VID_DISPLAY *vptr, int32_t *x, int32_t *y)
{
    vid_view_t view;
    int nx, ny;

    if (!vid_get_view (vptr, &view))
        return;
    vid_window_to_native (&view, *x, *y, &nx, &ny);
    *x = nx;
    *y = ny;
}

/* Warp the mouse, in the window with mouse focus, to the window point
   showing frame buffer pixel (x, y) of vptr. */
static void vid_warp_to_native (VID_DISPLAY *vptr, int x, int y)
{
    vid_view_t view;

    if (vid_get_view (vptr, &view))
        vid_native_to_window (&view, x, y, &x, &y);
    SDL_WarpMouseInWindow (NULL, x, y);
}

static void vid_mouse_move (SDL_MouseMotionEvent *event)
{
SDL_Event dummy_event;
SDL_MouseMotionEvent *dev = (SDL_MouseMotionEvent *)&dummy_event;
SIM_MOUSE_EVENT ev;
VID_DISPLAY *vptr = vid_get_event_window ((SDL_Event *)event, event->windowID);
if (vptr == NULL)
   return;

if ((!vptr->vid_mouse_captured) && (vptr->vid_flags & SIM_VID_INPUTCAPTURED))
    return;

if (!sim_is_running)
    return;
if (!vptr->vid_cursor_visible)
    return;
sim_debug (SIM_VID_DBG_MOUSE, vptr->vid_dev, "Mouse Move Event: pos:(%d,%d) rel:(%d,%d) buttons:(%d,%d,%d)\n",
           event->x, event->y, event->xrel, event->yrel, (event->state & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0, (event->state & SDL_BUTTON(SDL_BUTTON_MIDDLE)) ? 1 : 0, (event->state & SDL_BUTTON(SDL_BUTTON_RIGHT)) ? 1 : 0);
while (SDL_PeepEvents (&dummy_event, 1, SDL_GETEVENT, SDL_MOUSEMOTION, SDL_MOUSEMOTION)) {
    /* Coalesce motion activity to avoid thrashing */
    event->xrel += dev->xrel;
    event->yrel += dev->yrel;
    event->x = dev->x;
    event->y = dev->y;
    event->state = dev->state;
    sim_debug (SIM_VID_DBG_MOUSE, vptr->vid_dev, "Mouse Move Event: Additional Event Coalesced:pos:(%d,%d) rel:(%d,%d) buttons:(%d,%d,%d)\n",
        dev->x, dev->y, dev->xrel, dev->yrel, (dev->state & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0, (dev->state & SDL_BUTTON(SDL_BUTTON_MIDDLE)) ? 1 : 0, (dev->state & SDL_BUTTON(SDL_BUTTON_RIGHT)) ? 1 : 0);
    };
/* Positions (and so uncaptured motion) are in frame buffer pixels;
   captured relative motion stays in raw mouse units. */
vid_mouse_to_native (vptr, &event->x, &event->y);
if (SDL_SemWait (vid_mouse_events.sem) == 0) {
    if (!vptr->vid_mouse_captured) {
        event->xrel = (event->x - vid_cursor_x);
        event->yrel = (event->y - vid_cursor_y);
        }
    vid_mouse_b1 = (event->state & SDL_BUTTON(SDL_BUTTON_LEFT)) ? true : false;
    vid_mouse_b2 = (event->state & SDL_BUTTON(SDL_BUTTON_MIDDLE)) ? true : false;
    vid_mouse_b3 = (event->state & SDL_BUTTON(SDL_BUTTON_RIGHT)) ? true : false;
    sim_debug (SIM_VID_DBG_MOUSE, vptr->vid_dev, "Mouse Move Event: pos:(%d,%d) rel:(%d,%d) buttons:(%d,%d,%d) - Count: %d vid_cursor:(%d,%d)\n",
                                            event->x, event->y, event->xrel, event->yrel, (event->state & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0, (event->state & SDL_BUTTON(SDL_BUTTON_MIDDLE)) ? 1 : 0, (event->state & SDL_BUTTON(SDL_BUTTON_RIGHT)) ? 1 : 0, vid_mouse_events.count, vid_cursor_x, vid_cursor_y);
    if (vid_mouse_events.count < MAX_EVENTS) {
        SIM_MOUSE_EVENT *tail = &vid_mouse_events.events[(vid_mouse_events.tail+MAX_EVENTS-1)%MAX_EVENTS];

        ev.dev = vptr->vid_dev;
        ev.x_rel = event->xrel;
        ev.y_rel = event->yrel;
        ev.b1_state = vid_mouse_b1;
        ev.b2_state = vid_mouse_b2;
        ev.b3_state = vid_mouse_b3;
        ev.x_pos = event->x;
        ev.y_pos = event->y;
        if ((vid_mouse_events.count > 0) &&             /* Is there a tail event? */
            (ev.b1_state == tail->b1_state) &&          /* With the same button state? */
            (ev.b2_state == tail->b2_state) &&
            (ev.b3_state == tail->b3_state)) {          /* Merge the motion */
            tail->x_rel += ev.x_rel;
            tail->y_rel += ev.y_rel;
            tail->x_pos = ev.x_pos;
            tail->y_pos = ev.y_pos;
            sim_debug (SIM_VID_DBG_MOUSE, vptr->vid_dev, "Mouse Move Event: Coalesced into pending event: (%d,%d)\n",
                tail->x_rel, tail->y_rel);
            }
        else {                                          /* Add a new event */
            vid_mouse_events.events[vid_mouse_events.tail++] = ev;
            vid_mouse_events.count++;
            if (vid_mouse_events.tail == MAX_EVENTS)
                vid_mouse_events.tail = 0;
            }
        }
    else {
        sim_debug (SIM_VID_DBG_MOUSE, vptr->vid_dev, "Mouse Move Event Discarded: Count: %d\n", vid_mouse_events.count);
        }
    if (SDL_SemPost (vid_mouse_events.sem))
        sim_printf ("%s: vid_mouse_move(): SDL_SemPost error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    }
}

static void vid_mouse_button (SDL_MouseButtonEvent *event)
{
SDL_Event dummy_event;
SIM_MOUSE_EVENT ev;
bool state;
VID_DISPLAY *vptr = vid_get_event_window ((SDL_Event *)event, event->windowID);
if (vptr == NULL)
   return;

if ((!vptr->vid_mouse_captured) && (vptr->vid_flags & SIM_VID_INPUTCAPTURED)) {
    if ((event->state == SDL_PRESSED) &&
        (event->button == SDL_BUTTON_LEFT)) {               /* left click and cursor not captured? */
        sim_debug (SIM_VID_DBG_KEY, vptr->vid_dev, "vid_mouse_button() - Cursor Captured\n");
        if (SDL_SetRelativeMouseMode (SDL_TRUE) < 0)        /* lock cursor to window, hide cursor */
            sim_printf ("%s: vid_mouse_button(): SDL_SetRelativeMouseMode error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
        vid_warp_to_native (vptr, vptr->vid_width/2, vptr->vid_height/2);/* back to center */
        SDL_PumpEvents ();
        while (SDL_PeepEvents (&dummy_event, 1, SDL_GETEVENT, SDL_MOUSEMOTION, SDL_MOUSEMOTION)) {};
        vptr->vid_mouse_captured = true;
        }
    return;
    }
if (!sim_is_running)
    return;
state = (event->state == SDL_PRESSED) ? true : false;
vid_mouse_to_native (vptr, &event->x, &event->y);
if (SDL_SemWait (vid_mouse_events.sem) == 0) {
    switch (event->button) {
        case SDL_BUTTON_LEFT:
            vid_mouse_b1 = state;
            break;
        case SDL_BUTTON_MIDDLE:
            vid_mouse_b2 = state;
            break;
        case SDL_BUTTON_RIGHT:
            vid_mouse_b3 = state;
            break;
            }
    sim_debug (SIM_VID_DBG_MOUSE, vptr->vid_dev, "Mouse Button Event: State: %d, Button: %d, (%d,%d)\n", event->state, event->button, event->x, event->y);
    if (vid_mouse_events.count < MAX_EVENTS) {
        ev.dev = vptr->vid_dev;
        ev.x_rel = 0;
        ev.y_rel = 0;
        ev.x_pos = event->x;
        ev.y_pos = event->y;
        ev.b1_state = vid_mouse_b1;
        ev.b2_state = vid_mouse_b2;
        ev.b3_state = vid_mouse_b3;
        vid_mouse_events.events[vid_mouse_events.tail++] = ev;
        vid_mouse_events.count++;
        if (vid_mouse_events.tail == MAX_EVENTS)
            vid_mouse_events.tail = 0;
        }
    else {
        sim_debug (SIM_VID_DBG_MOUSE, vptr->vid_dev, "Mouse Button Event Discarded: Count: %d\n", vid_mouse_events.count);
        }
    if (SDL_SemPost (vid_mouse_events.sem))
        sim_printf ("%s: Mouse Button Event: SDL_SemPost error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    }
}

/* Pack a window dimension into, or out of, a user event data pointer. */
#define VID_DIM_DATA(n)  ((void *)(intptr_t)(n))
#define VID_DATA_DIM(p)  ((int)(intptr_t)(p))

void vid_set_window_size (VID_DISPLAY *vptr, int32_t w, int32_t h)
{
if (!vid_post (vptr, EVENT_SIZE, VID_DIM_DATA (w), VID_DIM_DATA (h)))
    sim_printf ("%s: vid_set_window_size() SDL_PushEvent error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
}

void vid_render_set_logical_size (VID_DISPLAY *vptr, int32_t w, int32_t h)
{
if (!vid_post (vptr, EVENT_LOGICAL, VID_DIM_DATA (w), VID_DIM_DATA (h)))
    sim_printf ("%s: vid_render_set_logical_size() SDL_PushEvent error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
}

bool vid_is_fullscreen_window (VID_DISPLAY *vptr)
{
return (SDL_GetWindowFlags (vptr->vid_window) &
        SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
}

bool vid_is_fullscreen (void)
{
return vid_is_fullscreen_window (&vid_first);
}

t_stat vid_set_fullscreen_window (VID_DISPLAY *vptr, bool flag)
{
if (!vid_post (vptr, EVENT_FULLSCREEN, flag ? vptr : NULL, NULL))
    return SCPE_IERR;
return SCPE_OK;
}

t_stat vid_set_fullscreen (bool flag)
{
return vid_set_fullscreen_window (&vid_first, flag);
}

/* Shrink and move vptr's window so that a w x h client area, together
   with the window decorations, fits on the usable area of the window's
   display (the screen minus task bars, docks and menu bars). A window
   that already fits keeps its size and is moved only as far as needed.
   Returns the client width as a percentage of w. */
static int vid_fit_to_display (VID_DISPLAY *vptr, int w, int h)
{
    vid_borders_t borders = {0, 0, 0, 0};
    vid_rect_t current = {0, 0, w, h};
    SDL_Rect bounds;
    int display = SDL_GetWindowDisplayIndex (vptr->vid_window);

    if (display < 0 || SDL_GetDisplayUsableBounds (display, &bounds) != 0) {
        SDL_SetWindowSize (vptr->vid_window, w, h);
        return 100;
    }
    /* Not every window system reports decoration sizes; assume none. */
    if (SDL_GetWindowBordersSize (vptr->vid_window, &borders.top,
                                  &borders.left, &borders.bottom,
                                  &borders.right) != 0) {
        borders.top = borders.left = borders.bottom = borders.right = 0;
    }
    SDL_GetWindowPosition (vptr->vid_window, &current.x, &current.y);

    vid_rect_t usable = {bounds.x, bounds.y, bounds.w, bounds.h};
    vid_fit_t fit = vid_fit_window (w, h, current, borders, usable);
    int cur_w, cur_h;

    SDL_GetWindowSize (vptr->vid_window, &cur_w, &cur_h);
    if (cur_w != fit.client.w || cur_h != fit.client.h)
        SDL_SetWindowSize (vptr->vid_window, fit.client.w, fit.client.h);
    if (fit.moved)
        SDL_SetWindowPosition (vptr->vid_window, fit.client.x, fit.client.y);
    sim_debug (SIM_VID_DBG_VIDEO, vptr->vid_dev,
               "Window fit: %dx%d -> %dx%d at (%d,%d), usable %dx%d at (%d,%d)"
               ", borders t%d l%d b%d r%d\n",
               w, h, fit.client.w, fit.client.h, fit.client.x, fit.client.y,
               bounds.w, bounds.h, bounds.x, bounds.y, borders.top,
               borders.left, borders.bottom, borders.right);
    return vid_fit_percent (&fit, w);
}

/* Resize vptr's window to a w x h client area, shrunk to fit its
   display if necessary, and say so if it was. Returns the client width
   as a percentage of w. */
static int vid_resize_window (VID_DISPLAY *vptr, int w, int h)
{
    int percent = vid_fit_to_display (vptr, w, h);

    if (percent < 100)
        sim_printf ("%s: %dx%d window scaled to %d%% to fit the screen\n",
                    vid_dname (vptr->vid_dev), w, h, percent);
    return percent;
}

/* The rectangle, in renderer output pixels, that vptr's frame is drawn
   into: scaled to fit the output with the frame's aspect ratio, or the
   whole output for SIM_VID_IGNORE_VBAR. The frame and output sizes
   differ when the window was shrunk to fit its display, was resized,
   is fullscreen or is on a HiDPI display. */
static void vid_stretch (VID_DISPLAY *vptr, SDL_Rect *r)
{
    int w, h;

    SDL_GetRendererOutputSize (vptr->vid_renderer, &w, &h);
    vid_rect_t box = vid_letterbox (vptr->vid_width, vptr->vid_height, w, h,
                                    (vptr->vid_flags & SIM_VID_IGNORE_VBAR) != 0);
    r->x = box.x;
    r->y = box.y;
    r->w = box.w;
    r->h = box.h;
}

/* Copy what was drawn since the last upload from vptr's frame buffer to
   its texture.  The texture is the same size as the frame, so a dirty
   rectangle lands at the same place, read with the frame's own pitch. */
static void vid_upload (VID_DISPLAY *vptr)
{
SDL_LockMutex (vptr->vid_draw_mutex);
if (vptr->vid_gpu_frame)                                /* the frame is the texture: nothing to upload */
    memset (&vptr->vid_dirty, 0, sizeof (vptr->vid_dirty));
else if (!vid_rect_is_empty (vptr->vid_dirty)) {
    vid_rect_t d = vptr->vid_dirty;
    SDL_Rect r = {d.x, d.y, d.w, d.h};
    const uint32_t *src = vptr->vid_pixels + (size_t)d.y * vptr->vid_width + d.x;

    if (SDL_UpdateTexture (vptr->vid_texture, &r, src, vptr->vid_width * (int)sizeof (*src)))
        sim_printf ("%s: vid_upload() - SDL_UpdateTexture error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    memset (&vptr->vid_dirty, 0, sizeof (vptr->vid_dirty));
    }
SDL_UnlockMutex (vptr->vid_draw_mutex);
}

/* True if vptr has drawn pixels not yet uploaded, or a GPU frame plotted
   since it was last presented.  SDL thread. */
static bool vid_has_dirty (VID_DISPLAY *vptr)
{
bool dirty;

SDL_LockMutex (vptr->vid_draw_mutex);
dirty = !vid_rect_is_empty (vptr->vid_dirty) || vptr->vid_gpu_dirty;
SDL_UnlockMutex (vptr->vid_draw_mutex);
return dirty;
}

/* Upload vptr's frame and show it, scaled into the window. */
static void vid_update (VID_DISPLAY *vptr)
{
SDL_Rect vid_dst;

vid_upload (vptr);
vid_stretch(vptr, &vid_dst);
#if SDL_VERSION_ATLEAST(2, 0, 12)
/* Filter a frame drawn smaller than its native size, so thin vectors and
   text survive being shrunk to fit the screen; keep enlarged pixels
   sharp. */
SDL_SetTextureScaleMode (vptr->vid_texture, ((vid_dst.w < vptr->vid_width) || (vid_dst.h < vptr->vid_height)) ?
                                            SDL_ScaleModeLinear : SDL_ScaleModeNearest);
#endif
sim_debug (SIM_VID_DBG_VIDEO, vptr->vid_dev, "Video Update Event: \n");
if (sim_deb)
    fflush (sim_deb);
if (SDL_RenderClear (vptr->vid_renderer))
    sim_printf ("%s: Video Update Event: SDL_RenderClear error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
if (SDL_RenderCopy (vptr->vid_renderer, vptr->vid_texture, NULL, &vid_dst))
    sim_printf ("%s: Video Update Event: SDL_RenderCopy error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
SDL_RenderPresent (vptr->vid_renderer);
vptr->vid_gpu_dirty = false;
}

/* Present a refreshed window and hold its next present for one frame
   period.  The pending flag is cleared first, so a refresh made while
   presenting is presented next time. */
static void vid_present (VID_DISPLAY *vptr, uint32_t now)
{
SDL_AtomicSet (&vptr->vid_redraw_pending, 0);
vid_update (vptr);
vptr->vid_present_due = now + VID_FRAME_PERIOD_MS;
vptr->vid_presents++;
}

static void vid_update_cursor (VID_DISPLAY *vptr, const vid_cursor_spec_t *spec)
{
bool visible = spec->visible;
SDL_Cursor *cursor = SDL_CreateCursor (spec->bits, spec->bits + spec->bytes, (int)spec->width, (int)spec->height,
                                       (int)spec->hot_x, (int)spec->hot_y);

if (!cursor) {
    sim_printf ("%s: vid_set_cursor() SDL_CreateCursor error: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    return;
    }
sim_debug (SIM_VID_DBG_VIDEO, vptr->vid_dev, "Cursor Update Event: Previously %s, Now %s, New Cursor object at: %p, Old Cursor object at: %p\n",
                            SDL_ShowCursor(-1) ? "visible" : "invisible", visible ? "visible" : "invisible", cursor, vptr->vid_cursor);
SDL_SetCursor (cursor);
if ((vptr->vid_window == SDL_GetMouseFocus ()) && visible)
    vid_warp_to_native (vptr, vid_cursor_x, vid_cursor_y);/* sync position */
if ((vptr->vid_cursor != cursor) && (vptr->vid_cursor))
    SDL_FreeCursor (vptr->vid_cursor);
vptr->vid_cursor = cursor;
SDL_ShowCursor (visible);
vptr->vid_cursor_visible = visible;
}

static void vid_warp_position (VID_DISPLAY *vptr)
{
sim_debug (SIM_VID_DBG_VIDEO, vptr->vid_dev, "Mouse Warp Event: Warp to: (%d,%d)\n", vid_cursor_x, vid_cursor_y);

SDL_PumpEvents ();
vid_warp_to_native (vptr, vid_cursor_x, vid_cursor_y);
SDL_PumpEvents ();
}

/* Free whatever resources vptr holds; safe on a partly made window.  The
   frame buffer goes under the draw mutex, so a draw racing with the
   close finds it gone; the mutex itself goes last.  A thread still
   drawing into a window while another closes it can still lose that
   race: close a window from the thread that draws into it. */
static void vid_free_window (VID_DISPLAY *vptr)
{
if (vptr->vid_cursor) {
    SDL_FreeCursor (vptr->vid_cursor);
    vptr->vid_cursor = NULL;
    }
if (vptr->vid_texture != NULL)
    SDL_DestroyTexture(vptr->vid_texture);
vptr->vid_texture = NULL;
free (vptr->vid_points);
vptr->vid_points = NULL;
vptr->vid_points_cap = 0;
if (vptr->vid_renderer != NULL)
    SDL_DestroyRenderer(vptr->vid_renderer);
vptr->vid_renderer = NULL;
if (vptr->vid_window != NULL)
    SDL_DestroyWindow(vptr->vid_window);
vptr->vid_window = NULL;
if (vptr->vid_draw_mutex != NULL) {
    SDL_mutex *mutex = vptr->vid_draw_mutex;

    SDL_LockMutex (mutex);
    free (vptr->vid_pixels);
    vptr->vid_pixels = NULL;
    vptr->vid_draw_mutex = NULL;
    SDL_UnlockMutex (mutex);
    SDL_DestroyMutex (mutex);
    }
free (vptr->vid_pixels);                                /* if the mutex never was */
vptr->vid_pixels = NULL;
}

/* Create vptr's window, renderer and texture on the SDL thread and fit
   the window to its display.  Returns 1 on success, 0 on failure (with
   nothing left allocated). */
static int vid_new_window (VID_DISPLAY *vptr)
{
SDL_CreateWindowAndRenderer (vptr->vid_width, vptr->vid_height, SDL_WINDOW_SHOWN, &vptr->vid_window, &vptr->vid_renderer);

if ((vptr->vid_window == NULL) || (vptr->vid_renderer == NULL)) {
    sim_printf ("%s: Error Creating Video Window: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    vid_free_window (vptr);
    return 0;
    }

vptr->vid_draw_mutex = SDL_CreateMutex();

if (vptr->vid_draw_mutex == NULL) {
    sim_printf ("%s: SDL_CreateMutex failed: %s\n", vid_dname(vptr->vid_dev), SDL_GetError ());
    vid_free_window (vptr);
    return 0;
    }

SDL_SetRenderDrawColor (vptr->vid_renderer, 0, 0, 0, 255);
SDL_RenderClear (vptr->vid_renderer);
SDL_RenderPresent (vptr->vid_renderer);

/* A GPU frame is a render target, if the renderer has them and can make
   one this size; otherwise the frame is uploaded as it always was. */
if ((vptr->vid_flags & SIM_VID_GPU_FRAME) && SDL_RenderTargetSupported (vptr->vid_renderer))
    vptr->vid_texture = SDL_CreateTexture (vptr->vid_renderer, SDL_PIXELFORMAT_ARGB8888,
                                           SDL_TEXTUREACCESS_TARGET,
                                           vptr->vid_width, vptr->vid_height);
vptr->vid_gpu_frame = (vptr->vid_texture != NULL);
if (!vptr->vid_gpu_frame)
    vptr->vid_texture = SDL_CreateTexture (vptr->vid_renderer,
                                     SDL_PIXELFORMAT_ARGB8888,
                                     SDL_TEXTUREACCESS_STREAMING,
                                     vptr->vid_width, vptr->vid_height);
if (!vptr->vid_texture) {
    sim_printf ("%s: Error configuring Video environment: %s\n", vid_dname(vptr->vid_dev), SDL_GetError());
    vid_free_window (vptr);
    return 0;
    }
/* Blending happens in the frame buffer; the texture is copied as is. */
SDL_SetTextureBlendMode (vptr->vid_texture, SDL_BLENDMODE_NONE);
if (vptr->vid_gpu_frame) {                              /* a target starts undefined */
    SDL_SetRenderTarget (vptr->vid_renderer, vptr->vid_texture);
    SDL_SetRenderDrawColor (vptr->vid_renderer, 0, 0, 0, 255);
    SDL_RenderClear (vptr->vid_renderer);
    SDL_SetRenderTarget (vptr->vid_renderer, NULL);
    }

/* The frame starts black, all of it to be uploaded on the first present. */
vptr->vid_pixels = (uint32_t *)malloc ((size_t)vptr->vid_width * vptr->vid_height * sizeof (*vptr->vid_pixels));
if (vptr->vid_pixels == NULL) {
    sim_printf ("%s: Can't allocate a %dx%d frame buffer\n", vid_dname(vptr->vid_dev), vptr->vid_width, vptr->vid_height);
    vid_free_window (vptr);
    return 0;
    }
vid_fill (vptr->vid_pixels, (size_t)vptr->vid_width * vptr->vid_height, VID_PIXEL_BLACK);
vptr->vid_dirty.x = vptr->vid_dirty.y = 0;
vptr->vid_dirty.w = vptr->vid_width;
vptr->vid_dirty.h = vptr->vid_height;
vptr->vid_present_due = SDL_GetTicks ();

{
int percent = vid_resize_window (vptr, vptr->vid_width, vptr->vid_height);

if (vptr->vid_flags & SIM_VID_RESIZABLE) {
    SDL_SetWindowResizable(vptr->vid_window, SDL_TRUE);
    /* Integer scaling cannot go below 1:1; a shrunk window would clip. */
    if (percent == 100)
        SDL_RenderSetIntegerScale(vptr->vid_renderer, SDL_TRUE);
    }
}

SDL_StopTextInput ();

vptr->vid_windowID = SDL_GetWindowID (vptr->vid_window);

if (vptr->vid_flags & SIM_VID_INPUTCAPTURED) {
    char title[150];

    memset (title, 0, sizeof(title));
    strlcpy (title, vptr->vid_title, sizeof(title));
    strlappendf (title, sizeof(title),
                 "                                             ReleaseKey=%s",
                 vid_release_key);
    SDL_SetWindowTitle (vptr->vid_window, title);
    }
else
    SDL_SetWindowTitle (vptr->vid_window, vptr->vid_title);

memset (&vptr->vid_key_state, 0, sizeof(vptr->vid_key_state));

SDL_AtomicIncRef (&vid_active);
return 1;
}

/* Set how later draws into vptr combine with its frame (SIM_ALPHA_*).
   Blending is done in software, in the frame buffer, so it accumulates
   the same way on every renderer and is what screenshots capture. */
t_stat vid_set_alpha_mode (VID_DISPLAY *vptr, int mode)
{
vid_blend_t blend;

switch (mode) {
    case SIM_ALPHA_NONE:
        blend = VID_BLEND_NONE;
        break;
    case SIM_ALPHA_BLEND:
        blend = VID_BLEND_BLEND;
        break;
    case SIM_ALPHA_ADD:
        blend = VID_BLEND_ADD;
        break;
    case SIM_ALPHA_MOD:
        blend = VID_BLEND_MOD;
        break;
    default:
        return SCPE_ARG;
    }
if (vptr->vid_draw_mutex != NULL)
    SDL_LockMutex (vptr->vid_draw_mutex);
vptr->vid_blend = blend;
if (vptr->vid_draw_mutex != NULL)
    SDL_UnlockMutex (vptr->vid_draw_mutex);
return SCPE_OK;
}

/* Close an open window: free its SDL resources, take it off the window
   list and count it closed. */
static void vid_destroy (VID_DISPLAY *vptr)
{
VID_DISPLAY *parent;

vptr->vid_ready = false;
vid_free_window (vptr);
for (parent = &vid_first; parent != NULL; parent = parent->next) {
    if (parent->next == vptr)
        parent->next = vptr->next;
    }
SDL_AtomicDecRef (&vid_active);
}

static const char *eventtypes[SDL_LASTEVENT];          /* SDL event names, for debug output */
static const char *windoweventtypes[256];              /* SDL window event names */

/* Fill in the event names used in debug output, once. */
static void vid_init_event_names (void)
{
static bool initialized = false;

if (!initialized) {
    initialized = true;

    eventtypes[SDL_QUIT] = "QUIT";          /**< User-requested quit */

    /* These application events have special meaning on iOS, see README-ios.txt for details */
    eventtypes[SDL_APP_TERMINATING] = "APP_TERMINATING";   /**< The application is being terminated by the OS
                                     Called on iOS in applicationWillTerminate()
                                     Called on Android in onDestroy()
                                */
    eventtypes[SDL_APP_LOWMEMORY] = "APP_LOWMEMORY";          /**< The application is low on memory, free memory if possible.
                                     Called on iOS in applicationDidReceiveMemoryWarning()
                                     Called on Android in onLowMemory()
                                */
    eventtypes[SDL_APP_WILLENTERBACKGROUND] = "APP_WILLENTERBACKGROUND"; /**< The application is about to enter the background
                                     Called on iOS in applicationWillResignActive()
                                     Called on Android in onPause()
                                */
    eventtypes[SDL_APP_DIDENTERBACKGROUND] = "APP_DIDENTERBACKGROUND"; /**< The application did enter the background and may not get CPU for some time
                                     Called on iOS in applicationDidEnterBackground()
                                     Called on Android in onPause()
                                */
    eventtypes[SDL_APP_WILLENTERFOREGROUND] = "APP_WILLENTERFOREGROUND"; /**< The application is about to enter the foreground
                                     Called on iOS in applicationWillEnterForeground()
                                     Called on Android in onResume()
                                */
    eventtypes[SDL_APP_DIDENTERFOREGROUND] = "APP_DIDENTERFOREGROUND"; /**< The application is now interactive
                                     Called on iOS in applicationDidBecomeActive()
                                     Called on Android in onResume()
                                */

    /* Window events */
    eventtypes[SDL_WINDOWEVENT] = "WINDOWEVENT"; /**< Window state change */
    eventtypes[SDL_SYSWMEVENT] = "SYSWMEVENT";             /**< System specific event */

    windoweventtypes[SDL_WINDOWEVENT_NONE] = "NONE";                /**< Never used */
    windoweventtypes[SDL_WINDOWEVENT_SHOWN] = "SHOWN";              /**< Window has been shown */
    windoweventtypes[SDL_WINDOWEVENT_HIDDEN] = "HIDDEN";            /**< Window has been hidden */
    windoweventtypes[SDL_WINDOWEVENT_EXPOSED] = "EXPOSED";          /**< Window has been exposed and should be
                                                                         redrawn */
    windoweventtypes[SDL_WINDOWEVENT_MOVED] = "MOVED";              /**< Window has been moved to data1, data2
                                     */
    windoweventtypes[SDL_WINDOWEVENT_RESIZED] = "RESIZED";          /**< Window has been resized to data1xdata2 */
    windoweventtypes[SDL_WINDOWEVENT_SIZE_CHANGED] = "SIZE_CHANGED";/**< The window size has changed, either as a result of an API call or through the system or user changing the window size. */
    windoweventtypes[SDL_WINDOWEVENT_MINIMIZED] = "MINIMIZED";      /**< Window has been minimized */
    windoweventtypes[SDL_WINDOWEVENT_MAXIMIZED] = "MAXIMIZED";      /**< Window has been maximized */
    windoweventtypes[SDL_WINDOWEVENT_RESTORED] = "RESTORED";        /**< Window has been restored to normal size
                                                                         and position */
    windoweventtypes[SDL_WINDOWEVENT_ENTER] = "ENTER";              /**< Window has gained mouse focus */
    windoweventtypes[SDL_WINDOWEVENT_LEAVE] = "LEAVE";              /**< Window has lost mouse focus */
    windoweventtypes[SDL_WINDOWEVENT_FOCUS_GAINED] = "FOCUS_GAINED";/**< Window has gained keyboard focus */
    windoweventtypes[SDL_WINDOWEVENT_FOCUS_LOST] = "FOCUS_LOST";    /**< Window has lost keyboard focus */
    windoweventtypes[SDL_WINDOWEVENT_CLOSE] = "CLOSE";              /**< The window manager requests that the
                                                                         window be closed */

    /* Keyboard events */
    eventtypes[SDL_KEYDOWN] = "KEYDOWN";                            /**< Key pressed */
    eventtypes[SDL_KEYUP] = "KEYUP";                                /**< Key released */
    eventtypes[SDL_TEXTEDITING] = "TEXTEDITING";                    /**< Keyboard text editing (composition) */
    eventtypes[SDL_TEXTINPUT] = "TEXTINPUT";                        /**< Keyboard text input */

    /* Mouse events */
    eventtypes[SDL_MOUSEMOTION] = "MOUSEMOTION";                    /**< Mouse moved */
    eventtypes[SDL_MOUSEBUTTONDOWN] = "MOUSEBUTTONDOWN";            /**< Mouse button pressed */
    eventtypes[SDL_MOUSEBUTTONUP] = "MOUSEBUTTONUP";                /**< Mouse button released */
    eventtypes[SDL_MOUSEWHEEL] = "MOUSEWHEEL";                      /**< Mouse wheel motion */

    /* Joystick events */
    eventtypes[SDL_JOYAXISMOTION] = "JOYAXISMOTION";                /**< Joystick axis motion */
    eventtypes[SDL_JOYBALLMOTION] = "JOYBALLMOTION";                /**< Joystick trackball motion */
    eventtypes[SDL_JOYHATMOTION] = "JOYHATMOTION";                  /**< Joystick hat position change */
    eventtypes[SDL_JOYBUTTONDOWN] = "JOYBUTTONDOWN";                /**< Joystick button pressed */
    eventtypes[SDL_JOYBUTTONUP] = "JOYBUTTONUP";                    /**< Joystick button released */
    eventtypes[SDL_JOYDEVICEADDED] = "JOYDEVICEADDED";              /**< A new joystick has been inserted into the system */
    eventtypes[SDL_JOYDEVICEREMOVED] = "JOYDEVICEREMOVED";          /**< An opened joystick has been removed */

    /* Game controller events */
    eventtypes[SDL_CONTROLLERAXISMOTION] = "CONTROLLERAXISMOTION";          /**< Game controller axis motion */
    eventtypes[SDL_CONTROLLERBUTTONDOWN] = "CONTROLLERBUTTONDOWN";          /**< Game controller button pressed */
    eventtypes[SDL_CONTROLLERBUTTONUP] = "CONTROLLERBUTTONUP";              /**< Game controller button released */
    eventtypes[SDL_CONTROLLERDEVICEADDED] = "CONTROLLERDEVICEADDED";        /**< A new Game controller has been inserted into the system */
    eventtypes[SDL_CONTROLLERDEVICEREMOVED] = "CONTROLLERDEVICEREMOVED";    /**< An opened Game controller has been removed */
    eventtypes[SDL_CONTROLLERDEVICEREMAPPED] = "CONTROLLERDEVICEREMAPPED";  /**< The controller mapping was updated */

    /* Touch events */
    eventtypes[SDL_FINGERDOWN] = "FINGERDOWN";
    eventtypes[SDL_FINGERUP] = "FINGERUP";
    eventtypes[SDL_FINGERMOTION] = "FINGERMOTION";

    /* Gesture events */
    eventtypes[SDL_DOLLARGESTURE] = "DOLLARGESTURE";
    eventtypes[SDL_DOLLARRECORD] = "DOLLARRECORD";
    eventtypes[SDL_MULTIGESTURE] = "MULTIGESTURE";

    /* Clipboard events */
    eventtypes[SDL_CLIPBOARDUPDATE] = "CLIPBOARDUPDATE"; /**< The clipboard changed */

    /* Drag and drop events */
    eventtypes[SDL_DROPFILE] = "DROPFILE"; /**< The system requests a file open */

#if (SDL_MINOR_VERSION > 0) || (SDL_PATCHLEVEL >= 3)
    /* Render events */
    eventtypes[SDL_RENDER_TARGETS_RESET] = "RENDER_TARGETS_RESET"; /**< The render targets have been reset */
#endif

#if (SDL_MINOR_VERSION > 0) || (SDL_PATCHLEVEL >= 4)
    /* Render events */
    eventtypes[SDL_RENDER_DEVICE_RESET] = "RENDER_DEVICE_RESET"; /**< The render device has been reset */
#endif

    /** Events ::SDL_USEREVENT through ::SDL_LASTEVENT are for your use,
     *  and should be allocated with SDL_RegisterEvents()
     */
    eventtypes[SDL_USEREVENT] = "USEREVENT";
    }
}

/* --- SDL thread: user event handlers --------------------------------- */

static bool vid_video_inited;                           /* SDL video subsystem up */

/* Start the SDL video subsystem on first use, so a simulator run that
   never opens a window never connects to the display. */
static bool vid_init_video (void)
{
if (vid_video_inited)
    return true;
if (SDL_InitSubSystem (SDL_INIT_VIDEO) != 0) {
    sim_printf ("SDL Video subsystem can't initialize: %s\n", SDL_GetError ());
    return false;
    }
vid_video_inited = true;
return true;
}

/* A refresh only wakes the loop: vid_service_windows() presents the
   window when its frame period allows. */
static void vid_on_redraw (VID_DISPLAY *vptr, SDL_UserEvent *event)
{
(void)vptr;
(void)event;
}

static void vid_on_cursor (VID_DISPLAY *vptr, SDL_UserEvent *event)
{
vid_update_cursor (vptr, (const vid_cursor_spec_t *)event->data1);
free (event->data1);
event->data1 = NULL;
}

static void vid_on_warp (VID_DISPLAY *vptr, SDL_UserEvent *event)
{
(void)event;
vid_warp_position (vptr);
}

static void vid_on_beep (VID_DISPLAY *vptr, SDL_UserEvent *event)
{
(void)vptr;
(void)event;
vid_beep_start ();
}

static void vid_on_fullscreen (VID_DISPLAY *vptr, SDL_UserEvent *event)
{
SDL_SetWindowFullscreen (vptr->vid_window, (event->data1 != NULL) ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
}

static void vid_on_size (VID_DISPLAY *vptr, SDL_UserEvent *event)
{
vid_resize_window (vptr, VID_DATA_DIM (event->data1), VID_DATA_DIM (event->data2));
}

static void vid_on_logical (VID_DISPLAY *vptr, SDL_UserEvent *event)
{
SDL_RenderSetLogicalSize (vptr->vid_renderer, VID_DATA_DIM (event->data1), VID_DATA_DIM (event->data2));
}

static void vid_on_open (vid_request_t *req)
{
VID_DISPLAY *vptr = req->vptr;
bool first = !vid_is_active ();

if (!vid_init_video () || !vid_new_window (vptr)) {
    vid_complete (req, SCPE_OPENERR);
    return;
    }
if (first)
    vid_controllers_setup (vptr->vid_dev);
if (vptr != &vid_first) {                               /* vid_first heads the list */
    vptr->next = vid_first.next;
    vid_first.next = vptr;
    }
vptr->vid_ready = true;
sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_KEY|SIM_VID_DBG_MOUSE|SIM_VID_DBG_CURSOR, vptr->vid_dev, "vid_on_open() - Window %u open\n", vptr->vid_windowID);
vid_complete (req, SCPE_OK);
}

static void vid_on_close (vid_request_t *req)
{
vid_destroy (req->vptr);
if (!vid_is_active ())
    vid_controllers_cleanup ();
vid_complete (req, SCPE_OK);
}

static void vid_on_show (vid_request_t *req)
{
vid_complete (req, _vid_show_video (req->st, req->uptr, req->val, req->desc));
}

static void vid_on_screenshot (vid_request_t *req)
{
vid_complete (req, vid_screenshot_displays (req->filename));
}

static void vid_on_call (vid_request_t *req)
{
req->call (req->call_arg);
vid_complete (req, SCPE_OK);
}

/* How the SDL thread handles each user event code.  A notification
   (notify) runs for the window named by the event's windowID, or with
   no window when window is false; a request (request) carries its
   vid_request_t in data1. */
typedef struct {
    const char *name;
    bool window;
    void (*notify) (VID_DISPLAY *vptr, SDL_UserEvent *event);
    void (*request) (vid_request_t *req);
} vid_event_entry_t;

static const vid_event_entry_t vid_event_table[] = {
    [EVENT_REDRAW]     = {"REDRAW",     true,  vid_on_redraw,     NULL},
    [EVENT_CLOSE]      = {"CLOSE",      false, NULL,              vid_on_close},
    [EVENT_CURSOR]     = {"CURSOR",     true,  vid_on_cursor,     NULL},
    [EVENT_WARP]       = {"WARP",       true,  vid_on_warp,       NULL},
    [EVENT_SHOW]       = {"SHOW",       false, NULL,              vid_on_show},
    [EVENT_OPEN]       = {"OPEN",       false, NULL,              vid_on_open},
    [EVENT_EXIT]       = {"EXIT",       false, NULL,              NULL},
    [EVENT_SCREENSHOT] = {"SCREENSHOT", false, NULL,              vid_on_screenshot},
    [EVENT_BEEP]       = {"BEEP",       false, vid_on_beep,       NULL},
    [EVENT_FULLSCREEN] = {"FULLSCREEN", true,  vid_on_fullscreen, NULL},
    [EVENT_SIZE]       = {"SIZE",       true,  vid_on_size,       NULL},
    [EVENT_LOGICAL]    = {"LOGICAL",    true,  vid_on_logical,    NULL},
    [EVENT_CALL]       = {"CALL",       false, NULL,              vid_on_call},
};
_Static_assert (sizeof (vid_event_table) / sizeof (vid_event_table[0]) == EVENT_COUNT,
                "vid_event_table needs an entry for every vid_event_code_t");

/* The table entry for code, or NULL for an unknown code. */
static const vid_event_entry_t *vid_event_entry (int code)
{
if ((code <= 0) || (code >= EVENT_COUNT) || (vid_event_table[code].name == NULL))
    return NULL;
return &vid_event_table[code];
}

static void vid_run_request (vid_event_code_t code, vid_request_t *req)
{
const vid_event_entry_t *entry = vid_event_entry (code);

if ((entry == NULL) || (entry->request == NULL)) {
    vid_complete (req, SCPE_IERR);
    return;
    }
entry->request (req);
}

/* Release what a notification for a window that is gone would have
   consumed. */
static void vid_discard_event (SDL_UserEvent *event)
{
if (event->code == EVENT_CURSOR)
    free (event->data1);                                /* a vid_cursor_spec_t */
event->data1 = event->data2 = NULL;
}

/* Handle one of our user events.  Returns false for EVENT_EXIT. */
static bool vid_dispatch_user (SDL_UserEvent *event)
{
const vid_event_entry_t *entry = vid_event_entry (event->code);
VID_DISPLAY *vptr = NULL;

if (entry == NULL) {
    sim_printf ("vid_main(): Unexpected user event code: %d\n", event->code);
    return true;
    }
if (event->code == EVENT_EXIT)
    return false;
if (entry->request != NULL) {
    vid_run_request ((vid_event_code_t)event->code, (vid_request_t *)event->data1);
    return true;
    }
if (entry->window) {
    vptr = vid_find_window (event->windowID);
    if (vptr == NULL) {                                 /* closed meanwhile */
        sim_debug (SIM_VID_DBG_VIDEO, vid_first.vid_dev, "vid_main() - %s event for closed window %u ignored\n", entry->name, event->windowID);
        vid_discard_event (event);
        return true;
        }
    }
entry->notify (vptr, event);
return true;
}

/* The renderer says its render targets were reset (a Direct3D device
   reset, say) and have lost their contents: tell each GPU frame window,
   which cannot get its picture back without being plotted again. */
static void vid_note_target_loss (void)
{
VID_DISPLAY *vptr;

for (vptr = &vid_first; vptr != NULL; vptr = vptr->next) {
    if (vptr->vid_ready && vptr->vid_gpu_frame)
        SDL_AtomicSet (&vptr->vid_target_lost, 1);
    }
}

static void vid_on_window_event (SDL_Event *event)
{
VID_DISPLAY *vptr = vid_get_event_window (event, event->window.windowID);

if (vptr == NULL)
    return;
sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_KEY|SIM_VID_DBG_MOUSE|SIM_VID_DBG_CURSOR, vptr->vid_dev, "vid_main() - Window Event: %d - %s\n", event->window.event, windoweventtypes[event->window.event]);
switch (event->window.event) {
    case SDL_WINDOWEVENT_ENTER:
        if (vptr->vid_flags & SIM_VID_INPUTCAPTURED)
            vid_warp_to_native (vptr, vptr->vid_width/2, vptr->vid_height/2);   /* center position */
        break;
    case SDL_WINDOWEVENT_EXPOSED:
    case SDL_WINDOWEVENT_SIZE_CHANGED:
        vid_update (vptr);
        break;
    default:
        sim_debug (SIM_VID_DBG_VIDEO, vptr->vid_dev, "Did not handle window event: %d - %s\n", event->window.event, windoweventtypes[event->window.event]);
        break;
    }
}

/* Handle one SDL event on the SDL thread.  Returns false when the event
   loop should stop (the simulator thread is done). */
static bool vid_dispatch_event (SDL_Event *event)
{
if (event->type == vid_event_type)
    return vid_dispatch_user (&event->user);

switch (event->type) {
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        vid_key (&event->key);
        break;

    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        vid_mouse_button (&event->button);
        break;

    case SDL_MOUSEMOTION:
        vid_mouse_move (&event->motion);
        break;

    case SDL_JOYAXISMOTION:
        vid_joy_motion (&event->jaxis);
        break;

    case SDL_JOYBUTTONUP:
    case SDL_JOYBUTTONDOWN:
        vid_joy_button (&event->jbutton);
        break;

    case SDL_CONTROLLERAXISMOTION:
        vid_controller_motion (&event->caxis);
        break;

    case SDL_CONTROLLERBUTTONUP:
    case SDL_CONTROLLERBUTTONDOWN:
        vid_controller_button (&event->cbutton);
        break;

    case SDL_WINDOWEVENT:
        vid_on_window_event (event);
        break;

    case SDL_RENDER_TARGETS_RESET:
    case SDL_RENDER_DEVICE_RESET:
        vid_note_target_loss ();
        break;

    case SDL_QUIT:
        sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_KEY|SIM_VID_DBG_MOUSE|SIM_VID_DBG_CURSOR, vid_first.vid_dev, "vid_main() - QUIT Event - %s\n", vid_quit_callback ? "Signaled" : "Ignored");
        if (vid_quit_callback)
            vid_quit_callback ();
        break;

    default:
        sim_debug (SIM_VID_DBG_VIDEO|SIM_VID_DBG_KEY|SIM_VID_DBG_MOUSE|SIM_VID_DBG_CURSOR, vid_first.vid_dev, "vid_main() - Ignored Event: Type: %s(%d)\n", eventtypes[event->type], event->type);
        break;
    }
return true;
}

/* --- SDL thread: frames ----------------------------------------------- */

static int vid_beep_service (void);

/* Run vptr's frame callback if its step clock is due.  Whatever the
   callback draws is presented without a refresh. */
static void vid_run_frame_callback (VID_DISPLAY *vptr, uint32_t now)
{
bool gpu = vptr->vid_gpu_frame;

if (!vid_clock_tick (&vptr->vid_frame_clock, now))
    return;
/* A GPU frame's plots all go to its target; switching to it once, here,
   lets the renderer batch a whole frame of them. */
if (gpu)
    SDL_SetRenderTarget (vptr->vid_renderer, vptr->vid_texture);
vptr->vid_frame_cb (vptr, vptr->vid_frame_arg);
if (gpu && vptr->vid_ready)                             /* not closed by its callback */
    SDL_SetRenderTarget (vptr->vid_renderer, NULL);
if (vptr->vid_ready && vid_has_dirty (vptr))
    SDL_AtomicSet (&vptr->vid_redraw_pending, 1);
}

/* The loop's work between events: run due frame callbacks, present the
   refreshed windows whose frame period is up, and stop the beep's audio
   once it is silent.  Returns how long the loop may sleep before there
   is more to do, in milliseconds, or -1 for "until an event arrives". */
static int vid_service_windows (void)
{
uint32_t now = SDL_GetTicks ();
int sleep = vid_beep_service ();
VID_DISPLAY *vptr;

for (vptr = &vid_first; vptr != NULL; vptr = vptr->next) {
    if (vptr->vid_ready && (vptr->vid_frame_cb != NULL))
        vid_run_frame_callback (vptr, now);
    if (!vptr->vid_ready)                               /* not open, or closed by its callback */
        continue;
    if (vptr->vid_frame_cb != NULL)
        vid_sleep_until (&sleep, vid_clock_wait (&vptr->vid_frame_clock, now));
    if (SDL_AtomicGet (&vptr->vid_redraw_pending)) {
        if (vid_ms_reached (vptr->vid_present_due, now))
            vid_present (vptr, now);
        else
            vid_sleep_until (&sleep, vid_ms_until (vptr->vid_present_due, now));
        }
    }
return sleep;
}

typedef struct {
    VID_DISPLAY *vptr;
    uint32_t period_ms;
    VID_FRAME_CALLBACK callback;
    void *arg;
} vid_frame_args_t;

/* The body of vid_set_frame_callback(), on the SDL thread. */
static void vid_install_frame_callback (void *arg)
{
vid_frame_args_t *a = (vid_frame_args_t *)arg;
VID_DISPLAY *vptr = a->vptr;

vptr->vid_frame_cb = a->callback;
vptr->vid_frame_arg = a->arg;
if (a->callback != NULL)
    vid_clock_start (&vptr->vid_frame_clock, a->period_ms, SDL_GetTicks ());
}

t_stat vid_set_frame_callback (VID_DISPLAY *vptr, uint32_t period_ms, VID_FRAME_CALLBACK callback, void *arg)
{
vid_frame_args_t a = {vptr, period_ms, callback, arg};
vid_request_t req;

if ((callback != NULL) && (period_ms == 0))
    return SCPE_ARG;
if (!SDL_AtomicGet (&vid_loop_running)) {              /* no SDL thread: nothing runs it */
    vid_install_frame_callback (&a);
    return SCPE_OK;
    }
memset (&req, 0, sizeof (req));
req.call = vid_install_frame_callback;
req.call_arg = &a;
return vid_request (EVENT_CALL, &req);
}

/* --- Process entry point ---------------------------------------------- */

#define VID_SIM_STACK_SIZE  (8u * 1024u * 1024u)        /* simulator thread stack */

static VID_SIM_MAIN vid_sim_main;
static int vid_sim_argc;
static char **vid_sim_argv;

/* Start fn on a new thread with an 8 MB stack, or with the default
   stack if SDL cannot provide that.  Returns NULL if no thread could be
   started. */
static SDL_Thread *vid_start_thread (SDL_ThreadFunction fn, const char *name, void *data)
{
SDL_Thread *thread = vid_sdl->create_thread (fn, name, VID_SIM_STACK_SIZE, data);

if (thread == NULL)
    thread = vid_sdl->create_thread (fn, name, 0, data);
return thread;
}

/* The simulator thread: run sim_main, then tell the event loop to stop. */
static int vid_sim_thread (void *arg)
{
int stat;

(void)arg;
stat = vid_sim_main (vid_sim_argc, vid_sim_argv);
while (!vid_post (NULL, EVENT_EXIT, NULL, NULL) &&
       SDL_AtomicGet (&vid_loop_running))
    sim_os_ms_sleep (10);
return stat;
}

/* Set up what the event loop and requests need. */
static bool vid_loop_init (void)
{
if (SDL_Init (SDL_INIT_EVENTS) != 0)
    return false;
vid_event_type = SDL_RegisterEvents (1);
vid_request_lock = SDL_CreateMutex ();
vid_request_cond = SDL_CreateCond ();
return (vid_event_type != (Uint32)-1) && (vid_request_lock != NULL) && (vid_request_cond != NULL);
}

static void vid_loop_quit (void)
{
VID_DISPLAY *vptr, *next;

for (vptr = &vid_first; vptr != NULL; vptr = next) {   /* windows left open */
    next = vptr->next;
    if (vptr->vid_ready)
        vid_destroy (vptr);
    }
vid_controllers_cleanup ();
vid_beep_cleanup ();
if (vid_request_cond != NULL)
    SDL_DestroyCond (vid_request_cond);
if (vid_request_lock != NULL)
    SDL_DestroyMutex (vid_request_lock);
vid_request_cond = NULL;
vid_request_lock = NULL;
vid_video_inited = false;
SDL_Quit ();
}

int vid_main (int argc, char *argv[], VID_SIM_MAIN sim_main)
{
SDL_Event event;
SDL_Thread *thread;
int status = 0;

SDL_SetMainReady ();
/* SDL disables the screen saver by default; leave it enabled. */
SDL_SetHint (SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
vid_init_event_names ();

if (!vid_loop_init ()) {
    fprintf (stderr, "SDL event loop can't start (%s); video is disabled\n", SDL_GetError ());
    vid_loop_quit ();
    return sim_main (argc, argv);
    }
vid_sim_main = sim_main;
vid_sim_argc = argc;
vid_sim_argv = argv;
vid_loop_thread = SDL_ThreadID ();
SDL_AtomicSet (&vid_loop_running, 1);

thread = vid_start_thread (vid_sim_thread, "simh-main", NULL);
if (thread == NULL) {
    SDL_AtomicSet (&vid_loop_running, 0);
    fprintf (stderr, "Can't start the simulator thread (%s); video is disabled\n", SDL_GetError ());
    vid_loop_quit ();
    return sim_main (argc, argv);
    }

for (;;) {
    int sleep = vid_service_windows ();

    if (sleep < 0) {                                    /* nothing due: wait for an event */
        if (SDL_WaitEvent (&event) != 1) {
            sim_printf ("vid_main() - SDL_WaitEvent error: %s\n", SDL_GetError ());
            sim_os_ms_sleep (10);
            continue;
            }
        }
    else if (SDL_WaitEventTimeout (&event, sleep) != 1)
        continue;                                       /* timed out: something is due */
    if (!vid_dispatch_event (&event))
        break;
    }
SDL_AtomicSet (&vid_loop_running, 0);
SDL_WaitThread (thread, &status);
vid_loop_quit ();
return status;
}

/* Test seam: start fn on a thread as vid_main() starts the simulator
   thread, wait for it, and return its result in *result. */
bool sim_video_test_run_thread (int (*fn) (void *), void *data, int *result)
{
SDL_Thread *thread = vid_start_thread (fn, "simh-test", data);

if (thread == NULL)
    return false;
SDL_WaitThread (thread, result);
return true;
}

/* Run fn(arg) on the SDL thread and wait for it to finish.  Returns
   SCPE_OPENERR if no event loop is running. */
t_stat sim_video_test_call (void (*fn) (void *), void *arg)
{
vid_request_t req;

memset (&req, 0, sizeof (req));
req.call = fn;
req.call_arg = arg;
return vid_request (EVENT_CALL, &req);
}

/* Name of user event code, or NULL if the dispatch table has none. */
const char *sim_video_test_event_name (int code)
{
const vid_event_entry_t *entry = vid_event_entry (code);

return (entry != NULL) ? entry->name : NULL;
}

int sim_video_test_event_count (void)
{
return EVENT_COUNT;
}

static bool vid_copy_frame (VID_DISPLAY *vptr, void *pixels, int pitch);

bool sim_video_test_read_frame (VID_DISPLAY *vptr, uint32_t *pixels)
{
return vid_copy_frame (vptr, pixels, vptr->vid_width * (int)sizeof (*pixels));
}

typedef struct {
    VID_DISPLAY *vptr;
    uint32_t *pixels;
    bool ok;
} vid_screen_args_t;

/* The body of sim_video_test_read_screen(), on the SDL thread. */
static void vid_read_screen_now (void *arg)
{
vid_screen_args_t *a = (vid_screen_args_t *)arg;

a->ok = vid_copy_frame (a->vptr, a->pixels, a->vptr->vid_width * (int)sizeof (*a->pixels));
}

bool sim_video_test_read_screen (VID_DISPLAY *vptr, uint32_t *pixels)
{
vid_screen_args_t a = {vptr, pixels, false};

if (sim_video_test_call (vid_read_screen_now, &a) != SCPE_OK)  /* no SDL thread: read here */
    vid_read_screen_now (&a);
return a.ok;
}

typedef struct {
    VID_DISPLAY *vptr;
    unsigned presents;
} vid_presents_args_t;

static void vid_count_presents (void *arg)
{
vid_presents_args_t *a = (vid_presents_args_t *)arg;

a->presents = a->vptr->vid_presents;
}

unsigned sim_video_test_presents (VID_DISPLAY *vptr)
{
vid_presents_args_t a = {vptr, 0};

sim_video_test_call (vid_count_presents, &a);
return a.presents;
}

const char *vid_version(void)
{
static char SDLVersion[160];
SDL_version compiled = { 0, }, running = { 0, };

SDL_GetVersion(&running);

SDL_VERSION(&compiled);

SDLVersion[sizeof (SDLVersion) - 1] = '\0';
if ((compiled.major == running.major) &&
    (compiled.minor == running.minor) &&
    (compiled.patch == running.patch))
    snprintf(SDLVersion, sizeof (SDLVersion) - 1, "SDL Version %d.%d.%d",
                        compiled.major, compiled.minor, compiled.patch);
else
    snprintf(SDLVersion, sizeof (SDLVersion) - 1, "SDL Version (Compiled: %d.%d.%d, Runtime: %d.%d.%d)",
                        compiled.major, compiled.minor, compiled.patch,
                        running.major, running.minor, running.patch);
#if defined (HAVE_LIBPNG)
{
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);

    if (strcmp (PNG_LIBPNG_VER_STRING, png_get_libpng_ver (png)))
        snprintf(&SDLVersion[strlen (SDLVersion)], sizeof (SDLVersion) - (strlen (SDLVersion) + 1),
                            ", PNG Version (Compiled: %s, Runtime: %s)",
                            PNG_LIBPNG_VER_STRING, png_get_libpng_ver (png));
    else
        snprintf(&SDLVersion[strlen (SDLVersion)], sizeof (SDLVersion) - (strlen (SDLVersion) + 1),
                            ", PNG Version %s", PNG_LIBPNG_VER_STRING);
    png_destroy_read_struct(&png, NULL, NULL);
#if defined (ZLIB_VERSION)
    if (strcmp (ZLIB_VERSION, zlibVersion ()))
        snprintf(&SDLVersion[strlen (SDLVersion)], sizeof (SDLVersion) - (strlen (SDLVersion) + 1),
                            ", zlib: (Compiled: %s, Runtime: %s)", ZLIB_VERSION, zlibVersion ());
    else
        snprintf(&SDLVersion[strlen (SDLVersion)], sizeof (SDLVersion) - (strlen (SDLVersion) + 1),
                            ", zlib: %s", ZLIB_VERSION);
#endif
    }
#endif
return (const char *)SDLVersion;
}

t_stat vid_set_release_key (FILE* st, UNIT* uptr, int32_t val, const void* desc)
{
/* Generic SET command signature.
   This implementation does not use every parameter. */
(void) st;
(void) uptr;
(void) val;
(void) desc;

return SCPE_NOFNC;
}

t_stat vid_show_release_key (FILE* st, UNIT* uptr, int32_t val, const void* desc)
{
/* Generic SHOW command signature.
   This implementation does not use every parameter. */
(void) uptr;
(void) val;
(void) desc;

VID_DISPLAY *vptr;
for (vptr = &vid_first; vptr != NULL; vptr = vptr->next) {
    if (vptr->vid_flags & SIM_VID_INPUTCAPTURED) {
        fprintf (st, "ReleaseKey=%s", vid_release_key);
        return SCPE_OK;
        }
    }
return SCPE_OK;
}

static t_stat _vid_show_video (FILE* st, UNIT* uptr, int32_t val, const void* desc)
{
int i;
VID_DISPLAY *vptr;

fprintf (st, "Video support using SDL: %s\n", vid_version());
if (vid_on_loop_thread ())
    fprintf (st, "  SDL Events being processed on the main process thread\n");
if (!vid_is_active ()) {
    if (!vid_init_video ())
        return sim_messagef (SCPE_OPENERR, "SDL_Init() failed.  Video subsystem is unavailable.\n");
    }
else {
    for (vptr = &vid_first; vptr != NULL; vptr = vptr->next) {
        if (!vptr->vid_active_window)
            continue;
        fprintf (st, "  Currently Active Video Window: (%d by %d pixels)\n", vptr->vid_width, vptr->vid_height);
        fprintf (st, "  ");
        vid_show_release_key (st, uptr, val, desc);
        }
    fprintf (st, "\n");
    fprintf (st, "  SDL Video Driver: %s\n", SDL_GetCurrentVideoDriver());
    }
for (i = 0; i < SDL_GetNumVideoDisplays(); ++i) {
    SDL_DisplayMode display;

    if (SDL_GetCurrentDisplayMode(i, &display)) {
        fprintf (st, "Could not get display mode for video display #%d: %s", i, SDL_GetError());
        }
    else {
        fprintf (st, "  Display %s(#%d): current display mode is %dx%dpx @ %dhz. \n", SDL_GetDisplayName(i), i, display.w, display.h, display.refresh_rate);
        }
    }
fprintf (st, "  Available SDL Renderers:\n");
for (i = 0; i < SDL_GetNumRenderDrivers(); ++i) {
    SDL_RendererInfo info;

    if (SDL_GetRenderDriverInfo (i, &info)) {
        fprintf (st, "Could not get render driver info for driver #%d: %s", i, SDL_GetError());
        }
    else {
        uint32_t j, k;
        static struct {uint32_t format; const char *name;} PixelFormats[] = {
            {SDL_PIXELFORMAT_INDEX1LSB,     "Index1LSB"},
            {SDL_PIXELFORMAT_INDEX1MSB,     "Index1MSB"},
            {SDL_PIXELFORMAT_INDEX4LSB,     "Index4LSB"},
            {SDL_PIXELFORMAT_INDEX4MSB,     "Index4MSB"},
            {SDL_PIXELFORMAT_INDEX8,        "Index8"},
            {SDL_PIXELFORMAT_RGB332,        "RGB332"},
            {SDL_PIXELFORMAT_RGB444,        "RGB444"},
            {SDL_PIXELFORMAT_RGB555,        "RGB555"},
            {SDL_PIXELFORMAT_BGR555,        "BGR555"},
            {SDL_PIXELFORMAT_ARGB4444,      "ARGB4444"},
            {SDL_PIXELFORMAT_RGBA4444,      "RGBA4444"},
            {SDL_PIXELFORMAT_ABGR4444,      "ABGR4444"},
            {SDL_PIXELFORMAT_BGRA4444,      "BGRA4444"},
            {SDL_PIXELFORMAT_ARGB1555,      "ARGB1555"},
            {SDL_PIXELFORMAT_RGBA5551,      "RGBA5551"},
            {SDL_PIXELFORMAT_ABGR1555,      "ABGR1555"},
            {SDL_PIXELFORMAT_BGRA5551,      "BGRA5551"},
            {SDL_PIXELFORMAT_RGB565,        "RGB565"},
            {SDL_PIXELFORMAT_BGR565,        "BGR565"},
            {SDL_PIXELFORMAT_RGB24,         "RGB24"},
            {SDL_PIXELFORMAT_BGR24,         "BGR24"},
            {SDL_PIXELFORMAT_RGB888,        "RGB888"},
            {SDL_PIXELFORMAT_RGBX8888,      "RGBX8888"},
            {SDL_PIXELFORMAT_BGR888,        "BGR888"},
            {SDL_PIXELFORMAT_BGRX8888,      "BGRX8888"},
            {SDL_PIXELFORMAT_ARGB8888,      "ARGB8888"},
            {SDL_PIXELFORMAT_RGBA8888,      "RGBA8888"},
            {SDL_PIXELFORMAT_ABGR8888,      "ABGR8888"},
            {SDL_PIXELFORMAT_BGRA8888,      "BGRA8888"},
            {SDL_PIXELFORMAT_ARGB2101010,   "ARGB2101010"},
            {SDL_PIXELFORMAT_YV12,          "YV12"},
            {SDL_PIXELFORMAT_IYUV,          "IYUV"},
            {SDL_PIXELFORMAT_YUY2,          "YUY2"},
            {SDL_PIXELFORMAT_UYVY,          "UYVY"},
            {SDL_PIXELFORMAT_YVYU,          "YVYU"},
            {SDL_PIXELFORMAT_UNKNOWN,       "Unknown"}};

        fprintf (st, "     Render #%d - %s\n", i, info.name);
        fprintf (st, "        Flags: 0x%X - ", info.flags);
        if (info.flags & SDL_RENDERER_SOFTWARE)
            fprintf (st, "Software|");
        if (info.flags & SDL_RENDERER_ACCELERATED)
            fprintf (st, "Accelerated|");
        if (info.flags & SDL_RENDERER_PRESENTVSYNC)
            fprintf (st, "PresentVSync|");
        if (info.flags & SDL_RENDERER_TARGETTEXTURE)
            fprintf (st, "TargetTexture|");
        fprintf (st, "\n");
        if ((info.max_texture_height != 0) || (info.max_texture_width != 0))
            fprintf (st, "        Max Texture: %d by %d\n", info.max_texture_height, info.max_texture_width);
        fprintf (st, "        Pixel Formats:\n");
        for (j=0; j<info.num_texture_formats; j++) {
            for (k=0; 1; k++) {
                if (PixelFormats[k].format == info.texture_formats[j]) {
                    fprintf (st, "            %s\n", PixelFormats[k].name);
                    break;
                    }
                if (PixelFormats[k].format == SDL_PIXELFORMAT_UNKNOWN) {
                    fprintf (st, "            %s - 0x%X\n", PixelFormats[k].name, info.texture_formats[j]);
                    break;
                    }
                }
            }
        }
    }
if (vid_is_active ()) {
    SDL_RendererInfo info;

    info.name = "";

    for (vptr = &vid_first; vptr != NULL; vptr = vptr->next) {
        if (vptr->vid_active_window) {
            SDL_GetRendererInfo (vptr->vid_renderer, &info);
            break;
            }
        }
    fprintf (st, "  Currently Active Renderer: %s\n", info.name);
    }
{
    static const char *hints[] = {
#if defined (SDL_HINT_FRAMEBUFFER_ACCELERATION)
                SDL_HINT_FRAMEBUFFER_ACCELERATION   ,
#endif
#if defined (SDL_HINT_RENDER_DRIVER)
                SDL_HINT_RENDER_DRIVER              ,
#endif
#if defined (SDL_HINT_RENDER_OPENGL_SHADERS)
                SDL_HINT_RENDER_OPENGL_SHADERS      ,
#endif
#if defined (SDL_HINT_RENDER_DIRECT3D_THREADSAFE)
                SDL_HINT_RENDER_DIRECT3D_THREADSAFE ,
#endif
#if defined (SDL_HINT_RENDER_DIRECT3D11_DEBUG)
                SDL_HINT_RENDER_DIRECT3D11_DEBUG    ,
#endif
#if defined (SDL_HINT_RENDER_SCALE_QUALITY)
                SDL_HINT_RENDER_SCALE_QUALITY       ,
#endif
#if defined (SDL_HINT_RENDER_VSYNC)
                SDL_HINT_RENDER_VSYNC               ,
#endif
#if defined (SDL_HINT_VIDEO_ALLOW_SCREENSAVER)
                SDL_HINT_VIDEO_ALLOW_SCREENSAVER    ,
#endif
#if defined (SDL_HINT_VIDEO_X11_XVIDMODE)
                SDL_HINT_VIDEO_X11_XVIDMODE         ,
#endif
#if defined (SDL_HINT_VIDEO_X11_XINERAMA)
                SDL_HINT_VIDEO_X11_XINERAMA         ,
#endif
#if defined (SDL_HINT_VIDEO_X11_XRANDR)
                SDL_HINT_VIDEO_X11_XRANDR           ,
#endif
#if defined (SDL_HINT_GRAB_KEYBOARD)
                SDL_HINT_GRAB_KEYBOARD              ,
#endif
#if defined (SDL_HINT_MOUSE_RELATIVE_MODE_WARP)
                SDL_HINT_MOUSE_RELATIVE_MODE_WARP    ,
#endif
#if defined (SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS)
                SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS   ,
#endif
#if defined (SDL_HINT_IDLE_TIMER_DISABLED)
                SDL_HINT_IDLE_TIMER_DISABLED ,
#endif
#if defined (SDL_HINT_ORIENTATIONS)
                SDL_HINT_ORIENTATIONS ,
#endif
#if defined (SDL_HINT_ACCELEROMETER_AS_JOYSTICK)
                SDL_HINT_ACCELEROMETER_AS_JOYSTICK ,
#endif
#if defined (SDL_HINT_XINPUT_ENABLED)
                SDL_HINT_XINPUT_ENABLED ,
#endif
#if defined (SDL_HINT_GAMECONTROLLERCONFIG)
                SDL_HINT_GAMECONTROLLERCONFIG ,
#endif
#if defined (SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS)
                SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS ,
#endif
#if defined (SDL_HINT_ALLOW_TOPMOST)
                SDL_HINT_ALLOW_TOPMOST ,
#endif
#if defined (SDL_HINT_TIMER_RESOLUTION)
                SDL_HINT_TIMER_RESOLUTION ,
#endif
#if defined (SDL_HINT_VIDEO_HIGHDPI_DISABLED)
                SDL_HINT_VIDEO_HIGHDPI_DISABLED ,
#endif
#if defined (SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK)
                SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK ,
#endif
#if defined (SDL_HINT_VIDEO_WIN_D3DCOMPILER)
                SDL_HINT_VIDEO_WIN_D3DCOMPILER              ,
#endif
#if defined (SDL_HINT_VIDEO_WINDOW_SHARE_PIXEL_FORMAT)
                SDL_HINT_VIDEO_WINDOW_SHARE_PIXEL_FORMAT    ,
#endif
#if defined (SDL_HINT_WINRT_PRIVACY_POLICY_URL)
                SDL_HINT_WINRT_PRIVACY_POLICY_URL ,
#endif
#if defined (SDL_HINT_WINRT_PRIVACY_POLICY_LABEL)
                SDL_HINT_WINRT_PRIVACY_POLICY_LABEL ,
#endif
#if defined (SDL_HINT_WINRT_HANDLE_BACK_BUTTON)
                SDL_HINT_WINRT_HANDLE_BACK_BUTTON ,
#endif
#if defined (SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES)
                SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES,
#endif
                NULL};
    fprintf (st, "  Currently Active SDL Hints:\n");
    for (i=0; hints[i]; i++) {
        if (SDL_GetHint (hints[i]))
            fprintf (st, "      %s = %s\n", hints[i], SDL_GetHint (hints[i]));
        }
    }
return SCPE_OK;
}

t_stat vid_show_video (FILE* st, UNIT* uptr, int32_t val, const void* desc)
{
vid_request_t req;

if (!SDL_AtomicGet (&vid_loop_running))                 /* no SDL thread: run here */
    return _vid_show_video (st, uptr, val, desc);
memset (&req, 0, sizeof (req));
req.st = st;
req.uptr = uptr;
req.val = val;
req.desc = desc;
return vid_request (EVENT_SHOW, &req);
}

/* Copy vptr's frame buffer, as ARGB8888 rows pitch bytes apart, to
   pixels: what screenshots capture.  Returns false if the window has no
   frame buffer. */
static bool vid_copy_frame (VID_DISPLAY *vptr, void *pixels, int pitch)
{
    size_t row = (size_t)vptr->vid_width * sizeof (*vptr->vid_pixels);
    bool ok = false;
    int y;

    if (vptr->vid_gpu_frame) {                          /* the target is the frame: SDL thread */
        SDL_Renderer *r = vptr->vid_renderer;

        if ((r == NULL) || (SDL_SetRenderTarget (r, vptr->vid_texture) != 0))
            return false;
        ok = SDL_RenderReadPixels (r, NULL, SDL_PIXELFORMAT_ARGB8888, pixels, pitch) == 0;
        SDL_SetRenderTarget (r, NULL);
        return ok;
        }
    if (vptr->vid_draw_mutex == NULL)
        return false;
    SDL_LockMutex (vptr->vid_draw_mutex);
    if (vptr->vid_pixels != NULL) {
        for (y = 0; y < vptr->vid_height; y++)
            memcpy ((uint8_t *)pixels + (size_t)y * pitch, vptr->vid_pixels + (size_t)y * vptr->vid_width, row);
        ok = true;
        }
    SDL_UnlockMutex (vptr->vid_draw_mutex);
    return ok;
}

/* Read vptr's texture back from the GPU, at its native size, as ARGB8888
   pixels: proves for tests that presents upload the frame intact.  The
   texture is drawn into a frame-sized render target and read from there,
   since the backbuffer is scaled with the window and GPU renderers leave
   it undefined after a present; without render targets, reads the
   backbuffer.  Returns 0 on success or a negative SDL error code. */
static int vid_read_texture (VID_DISPLAY *vptr, void *pixels, int pitch)
{
    SDL_Renderer *r = vptr->vid_renderer;
    SDL_Texture *target = NULL;
    int stat;

    if (SDL_RenderTargetSupported (r)) {
        target = SDL_CreateTexture (r, SDL_PIXELFORMAT_ARGB8888,
                                    SDL_TEXTUREACCESS_TARGET,
                                    vptr->vid_width, vptr->vid_height);
        if (target != NULL) {
            SDL_SetRenderTarget (r, target);
            SDL_RenderClear (r);
            SDL_RenderCopy (r, vptr->vid_texture, NULL, NULL);
            }
        }
    stat = SDL_RenderReadPixels (r, NULL, SDL_PIXELFORMAT_ARGB8888, pixels,
                                 pitch);
    if (target != NULL) {
        SDL_SetRenderTarget (r, NULL);
        SDL_DestroyTexture (target);
        }
    return stat;
}

static t_stat _vid_screenshot (VID_DISPLAY *vptr, const char *filename)
{
int stat;
char *fullname = NULL;
size_t fullname_size;

if (!vid_is_active ()) {
    sim_printf ("No video display is active\n");
    return SCPE_UDIS | SCPE_NOMESSAGE;
    }
fullname_size = strlen(filename) + 5;
fullname = (char *)malloc (fullname_size);
if (!fullname)
    return SCPE_MEM;
{
    SDL_Surface *sshot;

    /* ARGB8888 is a packed format: these masks apply to the 32-bit pixel
       value, whatever the host byte order. */
    sshot = vid_sdl->create_rgb_surface (
        0, vptr->vid_width, vptr->vid_height, 32, 0x00ff0000,
        0x0000ff00, 0x000000ff, 0xff000000);
    if (!sshot) {
        free(fullname);
        return SCPE_MEM;
        }
    if (!vid_copy_frame (vptr, sshot->pixels, sshot->pitch)) {
        SDL_FreeSurface(sshot);
        sim_printf ("Error creating screenshot: the window has no frame\n");
        free(fullname);
        return SCPE_ARG | SCPE_NOMESSAGE;
        }
#if defined(HAVE_LIBPNG)
    if (!match_ext (filename, "bmp")) {
        snprintf (fullname, fullname_size, "%s%s", filename,
                  match_ext (filename, "png") ? "" : ".png");
        stat = SDL_SavePNG(sshot, fullname);
        }
    else {
        strlcpy (fullname, filename, fullname_size);
        stat = SDL_SaveBMP(sshot, fullname);
        }
#else
    snprintf (fullname, fullname_size, "%s%s", filename,
              match_ext (filename, "bmp") ? "" : ".bmp");
    stat = SDL_SaveBMP(sshot, fullname);
#endif /* defined(HAVE_LIBPNG) */
    SDL_FreeSurface(sshot);
    }
if (stat) {
    sim_printf ("Error saving screenshot to %s: %s\n", fullname, SDL_GetError());
    free (fullname);
    return SCPE_IOERR | SCPE_NOMESSAGE;
    }
else {
    if (!sim_quiet)
        sim_printf ("Screenshot saved to %s\n", fullname);
    free (fullname);
    return SCPE_OK;
    }
}

/* Format the per-window screenshot name used by screenshot events. */
static void vid_format_screenshot_name(char *name, size_t name_size,
                                       const char *filename, int index,
                                       bool multiple)
{
    const char *extension = strrchr(filename, '.');
    size_t prefix_len;

    if (extension)
        prefix_len = (size_t)(extension - filename);
    else {
        prefix_len = strlen(filename);
        extension = "";
        }

    strlcpy(name, filename, name_size);
    if (prefix_len >= name_size)
        return;

    name[prefix_len] = '\0';
    if (multiple)
        snprintf(name + prefix_len, name_size - prefix_len, "%d%s", index,
                 extension);
    else
        snprintf(name + prefix_len, name_size - prefix_len, "%s", extension);
}

/* Test seam for screenshot-event filename formatting. */
void sim_video_test_format_screenshot_name(char *name, size_t name_size,
                                           const char *filename, int index,
                                           bool multiple)
{
    vid_format_screenshot_name(name, name_size, filename, index, multiple);
}

/* Capture each active display without involving SDL event dispatch.
   Return the same unavailable-display status as _vid_screenshot() if
   no active display is available to capture. */
static t_stat vid_screenshot_displays(const char *filename)
{
VID_DISPLAY *vptr;
int i = 0;
size_t name_size = strlen (filename) + 5;
char *name = (char *)malloc (name_size);
t_stat stat = SCPE_UDIS | SCPE_NOMESSAGE;
if (name == NULL) {
    return SCPE_NXM;
    }
for (vptr = &vid_first; vptr != NULL; vptr = vptr->next) {
    if (!vptr->vid_ready)                               /* not open */
        continue;
    if (SDL_AtomicGet (&vid_active) > 1)
        vid_format_screenshot_name (name, name_size, filename, i++, true);
    else
        vid_format_screenshot_name (name, name_size, filename, i, false);
    stat = _vid_screenshot (vptr, name);
    if (stat != SCPE_OK) {
        free (name);
        return stat;
        }
    }
free (name);
return stat;
}

/* Test seam for direct screenshot capture without SDL event dispatch. */
t_stat sim_video_test_screenshot_displays(const char *filename)
{
return vid_screenshot_displays (filename);
}

/* Test seam: a screenshot request through the SDL event loop. */
t_stat sim_video_test_screenshot_event(const char *filename)
{
return vid_screenshot (filename);
}

/* Pattern pixel for the window probe: distinct for every (x, y) of a
   frame up to 4096 pixels on a side, fully opaque. */
static uint32_t probe_pixel (int x, int y)
{
    return 0xff000000u | ((uint32_t)(y & 0xfff) << 12) | (uint32_t)(x & 0xfff);
}

/* The body of sim_video_test_probe_window(), run on the SDL thread. */
static t_stat vid_probe_window (uint32_t width, uint32_t height, int flags,
                                int alpha_mode, sim_video_fit_probe *probe)
{
    static VID_DISPLAY vptr_probe;
    VID_DISPLAY *vptr = &vptr_probe;
    size_t count = (size_t)width * height;
    uint32_t *frame, *readback;
    int32_t x, y;

    memset (vptr, 0, sizeof (*vptr));
    memset (probe, 0, sizeof (*probe));
    if (!vid_init_video ())
        return SCPE_OPENERR;
    strlcpy (vptr->vid_title, "probe", sizeof (vptr->vid_title));
    vptr->vid_flags = flags;
    vptr->vid_width = (int32_t)width;
    vptr->vid_height = (int32_t)height;
    if (!vid_new_window (vptr))
        return SCPE_OPENERR;
    if (vid_set_alpha_mode (vptr, alpha_mode) != SCPE_OK) {
        vid_destroy (vptr);
        return SCPE_ARG;
        }

    SDL_GetWindowSize (vptr->vid_window, &probe->window_w, &probe->window_h);
    probe->percent = (int)((int64_t)probe->window_w * 100 / width);
    x = probe->window_w / 2;
    y = probe->window_h / 2;
    vid_mouse_to_native (vptr, &x, &y);
    probe->center_x = x;
    probe->center_y = y;

    /* Draw a pattern in two halves, as a simulator would, present it
       scaled, then read back both the frame buffer and the texture. */
    frame = (uint32_t *)malloc (count * sizeof (*frame));
    readback = (uint32_t *)calloc (count, sizeof (*readback));
    if (frame != NULL && readback != NULL) {
        int32_t half = (int32_t)height / 2;
        int pitch = (int)(width * sizeof (*readback));

        for (y = 0; y < (int32_t)height; y++)
            for (x = 0; x < (int32_t)width; x++)
                frame[(size_t)y * width + x] = probe_pixel (x, y);
        /* Present between the halves, so the second upload is a partial
           one: only the dirty bottom half, read at the frame's pitch. */
        vid_draw_window (vptr, 0, 0, (int32_t)width, half, frame);
        vid_update (vptr);
        vid_draw_window (vptr, 0, half, (int32_t)width, (int32_t)height - half, &frame[(size_t)half * width]);
        vid_update (vptr);
        probe->frame_read = vid_copy_frame (vptr, readback, pitch) &&
                            memcmp (frame, readback, count * sizeof (*frame)) == 0;
        memset (readback, 0, count * sizeof (*readback));
        probe->texture_read = (vid_read_texture (vptr, readback, pitch) == 0) &&
                              memcmp (frame, readback, count * sizeof (*frame)) == 0;
        }
    free (frame);
    free (readback);
    vid_destroy (vptr);
    return SCPE_OK;
}

typedef struct {
    uint32_t width, height;
    int flags, alpha_mode;
    sim_video_fit_probe *probe;
    t_stat stat;
} vid_probe_args_t;

static void vid_probe_call (void *arg)
{
    vid_probe_args_t *a = (vid_probe_args_t *)arg;

    a->stat = vid_probe_window (a->width, a->height, a->flags, a->alpha_mode, a->probe);
}

t_stat sim_video_test_probe_window(uint32_t width, uint32_t height,
                                   int flags, int alpha_mode,
                                   sim_video_fit_probe *probe)
{
    vid_probe_args_t a = {width, height, flags, alpha_mode, probe, SCPE_IERR};
    vid_request_t req;
    t_stat stat;

    if (!SDL_AtomicGet (&vid_loop_running)) {           /* no SDL thread: run here */
        vid_probe_call (&a);
        return a.stat;
    }
    memset (&req, 0, sizeof (req));
    req.call = vid_probe_call;
    req.call_arg = &a;
    stat = vid_request (EVENT_CALL, &req);
    return (stat == SCPE_OK) ? a.stat : stat;
}

t_stat vid_screenshot (const char *filename)
{
vid_request_t req;

if (!SDL_AtomicGet (&vid_loop_running))                 /* no SDL thread: run here */
    return vid_screenshot_displays (filename);
memset (&req, 0, sizeof (req));
req.filename = filename;
return vid_request (EVENT_SCREENSHOT, &req);
}

/*
    The beep.  The audio device opens on the first beep, on the SDL thread.
    Its callback, on SDL's audio thread, takes every buffer of samples from
    the vid_beep_t state machine (simvideo/video_beep.c); the SDL thread
    requests beeps with the device locked, and pauses the device again once
    the state machine is idle, so a silent simulator keeps no audio stream
    running.
 */

#define VID_BEEP_RATE        11025                      /* samples per second */
#define VID_BEEP_TONE_HZ     330
#define VID_BEEP_AMPLITUDE   20000
#define VID_BEEP_GAP_MS      75                         /* silence between beeps */
#define VID_BEEP_MAX_PENDING 8                          /* queued beeps beyond this drop */
#define VID_BEEP_POLL_MS     50                         /* check for the end this often */

static SDL_atomic_t vid_beep_ms = {BEEP_LONG};          /* requested duration */
static SDL_AudioDeviceID vid_beep_device;               /* 0 until opened */
static bool vid_beep_unavailable;                       /* opening failed: don't retry */
static bool vid_beep_audio_inited;                      /* SDL audio subsystem is up */
static bool vid_beep_running;                           /* device unpaused */
static vid_beep_t vid_beep_machine;                     /* guarded by the device lock */
static int16_t *vid_beep_tone;
static int vid_beep_tone_ms;                            /* vid_beep_tone's duration */

static void vid_audio_callback (void *ctx, Uint8 *stream, int length)
{
(void)ctx;
vid_beep_fill (&vid_beep_machine, (int16_t *)stream, (size_t)length / sizeof (int16_t));
}

/* Make the tone for the requested duration, if it changed and nothing is
   playing.  Called with the device locked (or not yet open). */
static void vid_beep_make (void)
{
int ms = SDL_AtomicGet (&vid_beep_ms);
size_t n = vid_beep_samples (ms, VID_BEEP_RATE);
int16_t *tone;

if ((vid_beep_tone != NULL) && ((ms == vid_beep_tone_ms) || !vid_beep_is_idle (&vid_beep_machine)))
    return;
tone = (int16_t *)malloc ((n > 0 ? n : 1) * sizeof (*tone));
if (tone == NULL)
    return;                                             /* keep the old tone */
vid_beep_make_tone (tone, n, VID_BEEP_TONE_HZ, VID_BEEP_RATE, VID_BEEP_AMPLITUDE);
free (vid_beep_tone);
vid_beep_tone = tone;
vid_beep_tone_ms = ms;
vid_beep_init (&vid_beep_machine, tone, n, vid_beep_samples (VID_BEEP_GAP_MS, VID_BEEP_RATE), VID_BEEP_MAX_PENDING);
}

/* Open the audio device, once.  Returns false if there is no audio. */
static bool vid_beep_open (void)
{
SDL_AudioSpec want;

if (vid_beep_device != 0)
    return true;
if (vid_beep_unavailable)
    return false;
vid_beep_make ();
if (vid_beep_tone == NULL) {
    vid_beep_unavailable = true;
    return false;
    }
if (!vid_beep_audio_inited) {
    if (SDL_InitSubSystem (SDL_INIT_AUDIO) != 0) {
        sim_debug (SIM_VID_DBG_VIDEO, vid_first.vid_dev, "Beep: no audio: %s\n", SDL_GetError ());
        vid_beep_unavailable = true;
        return false;
        }
    vid_beep_audio_inited = true;
    }
memset (&want, 0, sizeof (want));
want.freq = VID_BEEP_RATE;
want.format = AUDIO_S16SYS;
want.channels = 1;
want.samples = 512;                                     /* ~46 ms: beeps start promptly */
want.callback = vid_audio_callback;
vid_beep_device = SDL_OpenAudioDevice (NULL, 0, &want, NULL, 0);
if (vid_beep_device == 0) {
    sim_debug (SIM_VID_DBG_VIDEO, vid_first.vid_dev, "Beep: can't open audio: %s\n", SDL_GetError ());
    vid_beep_unavailable = true;
    return false;
    }
return true;
}

/* Sound one beep, after any that are playing.  Never waits for it. */
static void vid_beep_start (void)
{
bool start;

if (!vid_beep_open ())
    return;
SDL_LockAudioDevice (vid_beep_device);
vid_beep_make ();                                       /* a new duration, if idle */
start = vid_beep_request (&vid_beep_machine);
SDL_UnlockAudioDevice (vid_beep_device);
if (start || !vid_beep_running) {
    SDL_PauseAudioDevice (vid_beep_device, 0);
    vid_beep_running = true;
    }
}

/* Pause the audio device once the beeps have played out.  Returns how
   long the loop may sleep before checking again, or -1 if audio is not
   running. */
static int vid_beep_service (void)
{
bool idle;

if (!vid_beep_running)
    return -1;
SDL_LockAudioDevice (vid_beep_device);
idle = vid_beep_is_idle (&vid_beep_machine);
SDL_UnlockAudioDevice (vid_beep_device);
if (!idle)
    return VID_BEEP_POLL_MS;
SDL_PauseAudioDevice (vid_beep_device, 1);
vid_beep_running = false;
return -1;
}

static void vid_beep_cleanup (void)
{
if (vid_beep_device != 0)
    SDL_CloseAudioDevice (vid_beep_device);
vid_beep_device = 0;
vid_beep_running = false;
free (vid_beep_tone);
vid_beep_tone = NULL;
vid_beep_tone_ms = 0;
vid_beep_init (&vid_beep_machine, NULL, 0, 0, 0);
if (vid_beep_audio_inited)
    SDL_QuitSubSystem (SDL_INIT_AUDIO);
vid_beep_audio_inited = false;
vid_beep_unavailable = false;
}

void vid_beep (void)
{
if (!vid_post (NULL, EVENT_BEEP, NULL, NULL))
    vid_beep_start ();                                  /* no SDL thread: beep here */
}

void vid_set_beep_duration (VID_BEEP_DURATION duration)
{
SDL_AtomicSet (&vid_beep_ms, (int)duration);
}

/* Test seams: the beep's state, through the device lock. */
bool sim_video_test_beep_idle (void)
{
bool idle;

if (vid_beep_device == 0)
    return vid_beep_is_idle (&vid_beep_machine);
SDL_LockAudioDevice (vid_beep_device);
idle = vid_beep_is_idle (&vid_beep_machine);
SDL_UnlockAudioDevice (vid_beep_device);
return idle;
}

bool sim_video_test_beep_has_audio (void)
{
return vid_beep_device != 0;
}

size_t sim_video_test_beep_tone_samples (void)
{
return (vid_beep_tone != NULL) ? vid_beep_machine.tone_len : 0;
}

#else /* !(defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL)) */
/* Non-implemented versions. */

bool vid_is_active (void)
{
return false;
}

bool vid_sim_has_own_thread (void)
{
return false;
}

t_stat vid_open (DEVICE *dptr, const char *title, uint32_t width, uint32_t height, int flags)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) dptr;
(void) title;
(void) width;
(void) height;
(void) flags;

return SCPE_NOFNC;
}

t_stat vid_close (void)
{
return SCPE_OK;
}

t_stat vid_close_all (void)
{
return SCPE_OK;
}

t_stat vid_poll_kb (SIM_KEY_EVENT *ev)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) ev;

return SCPE_EOF;
}

t_stat vid_poll_mouse (SIM_MOUSE_EVENT *ev)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) ev;

return SCPE_EOF;
}

uint32_t vid_map_rgb (uint8_t r, uint8_t g, uint8_t b)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) r;
(void) g;
(void) b;

return 0;
}

void vid_draw (int32_t x, int32_t y, int32_t w, int32_t h, uint32_t *buf)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) x;
(void) y;
(void) w;
(void) h;
(void) buf;

return;
}

t_stat vid_set_cursor (bool visible, uint32_t width, uint32_t height, uint8_t *data, uint8_t *mask, uint32_t hot_x, uint32_t hot_y)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) visible;
(void) width;
(void) height;
(void) data;
(void) mask;
(void) hot_x;
(void) hot_y;

return SCPE_NOFNC;
}

void vid_set_cursor_position (int32_t x, int32_t y)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) x;
(void) y;

return;
}

void vid_refresh (void)
{
return;
}

void vid_beep (void)
{
return;
}

void vid_set_beep_duration (VID_BEEP_DURATION duration)
{
(void) duration;
}

t_stat vid_set_frame_callback (VID_DISPLAY *vptr, uint32_t period_ms, VID_FRAME_CALLBACK callback, void *arg)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) period_ms;
(void) callback;
(void) arg;

return SCPE_NOFNC;
}

const char *vid_version (void)
{
return "No Video Support";
}

t_stat vid_set_release_key (FILE* st, UNIT* uptr, int32_t val, const void* desc)
{
/* Generic SET command signature.
   This implementation does not use every parameter. */
(void) st;
(void) uptr;
(void) val;
(void) desc;

return SCPE_NOFNC;
}

t_stat vid_show_release_key (FILE* st, UNIT* uptr, int32_t val, const void* desc)
{
/* Generic SHOW command signature.
   This implementation does not use every parameter. */
(void) uptr;
(void) val;
(void) desc;

fprintf (st, "no release key");
return SCPE_OK;
}

t_stat vid_show_video (FILE* st, UNIT* uptr, int32_t val, const void* desc)
{
/* Generic SHOW command signature.
   This implementation does not use every parameter. */
(void) uptr;
(void) val;
(void) desc;

fprintf (st, "video support unavailable\n");
return SCPE_OK;
}

t_stat vid_screenshot (const char *filename)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) filename;

sim_printf ("video support unavailable\n");
return SCPE_NOFNC|SCPE_NOMESSAGE;
}

bool vid_is_fullscreen (void)
{
sim_printf ("video support unavailable\n");
return false;
}

t_stat vid_set_fullscreen (bool flag)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) flag;

sim_printf ("video support unavailable\n");
return SCPE_OK;
}

t_stat vid_open_window (VID_DISPLAY **vptr, DEVICE *dptr, const char *title, uint32_t width, uint32_t height, int flags)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) dptr;
(void) title;
(void) width;
(void) height;
(void) flags;

*vptr = NULL;
return SCPE_NOFNC;
}

t_stat vid_close_window (VID_DISPLAY *vptr)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;

return SCPE_OK;
}

uint32_t vid_map_rgb_window (VID_DISPLAY *vptr, uint8_t r, uint8_t g, uint8_t b)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) r;
(void) g;
(void) b;

return 0;
}

void vid_draw_window (VID_DISPLAY *vptr, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t *buf)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) x;
(void) y;
(void) w;
(void) h;
(void) buf;

return;
}

void vid_refresh_window (VID_DISPLAY *vptr)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;

return;
}

bool vid_is_gpu_frame_window (VID_DISPLAY *vptr)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;

return false;
}

void vid_plot_window (VID_DISPLAY *vptr, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t black,
                      int pos_shift, int32_t nruns, const VID_PLOT_RUN *runs, const uint16_t *pos)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) x;
(void) y;
(void) w;
(void) h;
(void) black;
(void) pos_shift;
(void) nruns;
(void) runs;
(void) pos;

return;
}

bool vid_take_target_lost (VID_DISPLAY *vptr)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;

return false;
}

t_stat vid_set_cursor_window (VID_DISPLAY *vptr, bool visible, uint32_t width, uint32_t height, uint8_t *data, uint8_t *mask, uint32_t hot_x, uint32_t hot_y)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) visible;
(void) width;
(void) height;
(void) data;
(void) mask;
(void) hot_x;
(void) hot_y;

return SCPE_NOFNC;
}

bool vid_is_fullscreen_window (VID_DISPLAY *vptr)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;

sim_printf ("video support unavailable\n");
return false;
}

t_stat vid_set_fullscreen_window (VID_DISPLAY *vptr, bool flag)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) flag;

sim_printf ("video support unavailable\n");
return SCPE_OK;
}

void vid_set_cursor_position_window (VID_DISPLAY *vptr, int32_t x, int32_t y)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) x;
(void) y;

return;
}

void vid_set_window_size (VID_DISPLAY *vptr, int32_t w, int32_t h)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) w;
(void) h;

return;
}

void vid_render_set_logical_size (VID_DISPLAY *vptr, int32_t w, int32_t h)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) vptr;
(void) w;
(void) h;

return;
}

const char *vid_key_name (uint32_t key)
{
/* Generic video API signature.
   This implementation does not use every parameter. */
(void) key;

return "";
}

#endif /* defined(USE_SIM_VIDEO) */
