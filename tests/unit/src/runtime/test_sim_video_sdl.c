#include <stddef.h>
#include <stdlib.h>

#include "test_cmocka.h"

#include "sim_threads.h"
#include "sim_video_internal.h"

static void use_dummy_sdl_drivers(void)
{
#if defined(_WIN32)
    _putenv_s("SDL_AUDIODRIVER", "dummy");
    _putenv_s("SDL_VIDEODRIVER", "dummy");
#else
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    setenv("SDL_VIDEODRIVER", "dummy", 1);
#endif
}

typedef struct {
    int init_subsystem_count;
    Uint32 init_subsystem_flags;
    int init_subsystem_result;
    int quit_subsystem_count;
    Uint32 quit_subsystem_flags;
    int joystick_event_state_count;
    int joystick_event_state_result;
    int game_controller_event_state_count;
    int game_controller_event_state_result;
    int num_joysticks_result;
    int num_joysticks_count;
    int is_game_controller_count;
    SDL_bool is_game_controller[4];
    int game_controller_open_count;
    int joystick_open_count;
    int game_controller_close_count;
    int joystick_close_count;
    SDL_GameControllerButtonBind button_bind;
    int create_rgb_surface_count;
    int expected_surface_width;
    int expected_surface_height;
} fake_sdl_state;

static fake_sdl_state fake_sdl;
static const fake_sdl_state default_fake_sdl = {
    .init_subsystem_result = 0,
    .joystick_event_state_result = SDL_ENABLE,
    .game_controller_event_state_result = SDL_ENABLE,
    .button_bind = {
        .bindType = SDL_CONTROLLER_BINDTYPE_BUTTON,
        .value.button = 9,
    },
    .expected_surface_width = 16,
    .expected_surface_height = 16,
};
static int fake_controller;
static int fake_joystick;
static int fake_controller_from_instance;

static void fake_get_version(SDL_version *ver)
{
    ver->major = 2;
    ver->minor = 0;
    ver->patch = 4;
}

static int fake_init_subsystem(Uint32 flags)
{
    fake_sdl.init_subsystem_count++;
    fake_sdl.init_subsystem_flags = flags;
    return fake_sdl.init_subsystem_result;
}

static void fake_quit_subsystem(Uint32 flags)
{
    fake_sdl.quit_subsystem_count++;
    fake_sdl.quit_subsystem_flags = flags;
}

static int fake_joystick_event_state(int state)
{
    assert_int_equal(state, SDL_ENABLE);
    fake_sdl.joystick_event_state_count++;
    return fake_sdl.joystick_event_state_result;
}

static int fake_game_controller_event_state(int state)
{
    assert_int_equal(state, SDL_ENABLE);
    fake_sdl.game_controller_event_state_count++;
    return fake_sdl.game_controller_event_state_result;
}

static int fake_num_joysticks(void)
{
    fake_sdl.num_joysticks_count++;
    return fake_sdl.num_joysticks_result;
}

static SDL_bool fake_is_game_controller(int joystick_index)
{
    assert_true(joystick_index >= 0);
    assert_true(joystick_index < 4);
    fake_sdl.is_game_controller_count++;
    return fake_sdl.is_game_controller[joystick_index];
}

static SDL_GameController *fake_game_controller_open(int joystick_index)
{
    assert_int_equal(joystick_index, 0);
    fake_sdl.game_controller_open_count++;
    return (SDL_GameController *)&fake_controller;
}

static void fake_game_controller_close(SDL_GameController *gamecontroller)
{
    assert_ptr_equal(gamecontroller, (SDL_GameController *)&fake_controller);
    fake_sdl.game_controller_close_count++;
}

static const char *fake_game_controller_name_for_index(int joystick_index)
{
    assert_int_equal(joystick_index, 0);
    return "controller";
}

static SDL_Joystick *fake_joystick_open(int device_index)
{
    assert_int_equal(device_index, 1);
    fake_sdl.joystick_open_count++;
    return (SDL_Joystick *)&fake_joystick;
}

static void fake_joystick_close(SDL_Joystick *joystick)
{
    assert_ptr_equal(joystick, (SDL_Joystick *)&fake_joystick);
    fake_sdl.joystick_close_count++;
}

static const char *fake_joystick_name_for_index(int device_index)
{
    assert_int_equal(device_index, 1);
    return "joystick";
}

static int fake_joystick_num_axes(SDL_Joystick *joystick)
{
    assert_ptr_equal(joystick, (SDL_Joystick *)&fake_joystick);
    return 2;
}

static int fake_joystick_num_buttons(SDL_Joystick *joystick)
{
    assert_ptr_equal(joystick, (SDL_Joystick *)&fake_joystick);
    return 3;
}

static SDL_GameController *fake_game_controller_from_instance_id(
    SDL_JoystickID joystick_id)
{
    assert_int_equal(joystick_id, 12);
    return (SDL_GameController *)&fake_controller_from_instance;
}

static SDL_GameControllerButtonBind fake_game_controller_get_bind_for_button(
    SDL_GameController *gamecontroller, SDL_GameControllerButton button)
{
    assert_ptr_equal(gamecontroller,
                     (SDL_GameController *)&fake_controller_from_instance);
    assert_int_equal(button, SDL_CONTROLLER_BUTTON_A);
    return fake_sdl.button_bind;
}

static SDL_Surface *fake_create_rgb_surface(Uint32 flags, int width, int height,
                                            int depth, Uint32 rmask,
                                            Uint32 gmask, Uint32 bmask,
                                            Uint32 amask)
{
    (void)flags;
    (void)rmask;
    (void)gmask;
    (void)bmask;
    (void)amask;

    assert_int_equal(width, fake_sdl.expected_surface_width);
    assert_int_equal(height, fake_sdl.expected_surface_height);
    assert_int_equal(depth, 32);
    fake_sdl.create_rgb_surface_count++;
    return NULL;
}

static const sim_video_sdl_hooks fake_sdl_hooks = {
    .get_version = fake_get_version,
    .init_subsystem = fake_init_subsystem,
    .quit_subsystem = fake_quit_subsystem,
    .joystick_event_state = fake_joystick_event_state,
    .game_controller_event_state = fake_game_controller_event_state,
    .num_joysticks = fake_num_joysticks,
    .is_game_controller = fake_is_game_controller,
    .game_controller_open = fake_game_controller_open,
    .game_controller_close = fake_game_controller_close,
    .game_controller_name_for_index = fake_game_controller_name_for_index,
    .joystick_open = fake_joystick_open,
    .joystick_close = fake_joystick_close,
    .joystick_name_for_index = fake_joystick_name_for_index,
    .joystick_num_axes = fake_joystick_num_axes,
    .joystick_num_buttons = fake_joystick_num_buttons,
    .game_controller_from_instance_id = fake_game_controller_from_instance_id,
    .game_controller_get_bind_for_button =
        fake_game_controller_get_bind_for_button,
    .create_rgb_surface = fake_create_rgb_surface,
};

static void reset_fake_sdl_defaults(void)
{
    fake_sdl = default_fake_sdl;
}

static int setup_fake_sdl_hooks(void **state)
{
    (void)state;

    sim_video_reset_test_hooks();
    reset_fake_sdl_defaults();
    sim_video_set_test_sdl_hooks(&fake_sdl_hooks);
    return 0;
}

static int teardown_video_window(void **state)
{
    (void)state;

    sim_video_reset_test_hooks();
    remove("zimh-unit-video-screenshot.bmp");
    assert_int_equal(vid_close_all(), SCPE_OK);
    return 0;
}

static void test_key_name_formats_known_and_unknown_keys(void **state)
{
    (void)state;

    assert_string_equal(vid_key_name(SIM_KEY_A), "SIM_KEY_A");
    assert_string_equal(vid_key_name(9999), "UNKNOWN KEY: 9999");
}

static void test_window_title_combines_simulator_and_window_title(void **state)
{
    char title[128];

    (void)state;

    sim_video_test_format_window_title(title, sizeof(title), NULL, "panel");
    assert_string_equal(title, "zimh-unit - panel");
}

static void test_screenshot_name_preserves_current_suffix_rules(void **state)
{
    char name[32];

    (void)state;

    sim_video_test_format_screenshot_name(name, sizeof(name), "screen.bmp", 0,
                                          false);
    assert_string_equal(name, "screen.bmp");

    sim_video_test_format_screenshot_name(name, sizeof(name), "screen.bmp", 2,
                                          true);
    assert_string_equal(name, "screen2.bmp");

    sim_video_test_format_screenshot_name(name, sizeof(name), "screen", 3,
                                          true);
    assert_string_equal(name, "screen3");
}


static void test_screenshot_direct_path_reports_surface_allocation_failure(
    void **state)
{
    const char *path = "zimh-unit-video-screenshot.bmp";

    (void)state;

    remove(path);

    assert_int_equal(vid_open(NULL, "screenshot", 16, 16, 0), SCPE_OK);

    reset_fake_sdl_defaults();
    sim_video_set_test_sdl_hooks(&fake_sdl_hooks);

    assert_int_equal(sim_video_test_screenshot_displays(path), SCPE_MEM);
    assert_int_equal(fake_sdl.create_rgb_surface_count, 1);
}

static void
test_screenshot_event_handler_reports_surface_allocation_failure(void **state)
{
    const char *path = "zimh-unit-video-screenshot.bmp";

    (void)state;

    remove(path);

    assert_int_equal(vid_open(NULL, "screenshot", 16, 16, 0), SCPE_OK);

    reset_fake_sdl_defaults();
    sim_video_set_test_sdl_hooks(&fake_sdl_hooks);

    assert_int_equal(sim_video_test_screenshot_event(path), SCPE_MEM);
    assert_int_equal(fake_sdl.create_rgb_surface_count, 1);
}

static void test_screenshot_direct_path_reports_no_display(void **state)
{
    (void)state;

    assert_int_equal(vid_close_all(), SCPE_OK);

    assert_int_equal(sim_video_test_screenshot_displays("unused.bmp"),
                     SCPE_UDIS | SCPE_NOMESSAGE);
}


static void test_window_that_fits_keeps_native_size(void **state)
{
    sim_video_fit_probe probe;

    (void)state;

    assert_int_equal(sim_video_test_probe_window(640, 480, 0, SIM_ALPHA_NONE,
                                                 &probe),
                     SCPE_OK);
    assert_int_equal(probe.window_w, 640);
    assert_int_equal(probe.window_h, 480);
    assert_int_equal(probe.percent, 100);
    assert_int_equal(probe.center_x, 320);
    assert_int_equal(probe.center_y, 240);
    assert_true(probe.frame_read);
    assert_true(probe.texture_read);
}

static void test_tall_window_shrinks_to_fit_display(void **state)
{
    sim_video_fit_probe probe;

    (void)state;

    /* The IMLAC case: a 1024x1024 frame on a 768-pixel-tall screen. */
    assert_int_equal(sim_video_test_probe_window(1024, 1024, 0, SIM_ALPHA_NONE,
                                                 &probe),
                     SCPE_OK);
    assert_int_equal(probe.window_w, 768);
    assert_int_equal(probe.window_h, 768);
    assert_int_equal(probe.percent, 75);
    /* The mouse at the window's center is at the frame's center. */
    assert_int_equal(probe.center_x, 512);
    assert_int_equal(probe.center_y, 512);
    /* Screenshots still capture the whole frame at native size. */
    assert_true(probe.frame_read);
    assert_true(probe.texture_read);
}

static void test_wide_frame_shrinks_with_its_aspect_ratio(void **state)
{
    sim_video_fit_probe probe;

    (void)state;

    /* VR48-like 1152x1024: height-limited to 864x768. */
    assert_int_equal(sim_video_test_probe_window(1152, 1024, 0, SIM_ALPHA_NONE,
                                                 &probe),
                     SCPE_OK);
    assert_int_equal(probe.window_w, 864);
    assert_int_equal(probe.window_h, 768);
    assert_int_equal(probe.percent, 75);
    assert_int_equal(probe.center_x, 576);
    assert_int_equal(probe.center_y, 512);
    assert_true(probe.frame_read);
    assert_true(probe.texture_read);
}

static void test_shrunk_resizable_window_still_fits(void **state)
{
    sim_video_fit_probe probe;

    (void)state;

    assert_int_equal(sim_video_test_probe_window(2048, 768,
                                                 SIM_VID_RESIZABLE,
                                                 SIM_ALPHA_NONE, &probe),
                     SCPE_OK);
    assert_int_equal(probe.window_w, 1024);
    assert_int_equal(probe.window_h, 384);
    /* At 2:1, window point 512 covers pixels 1024-1025; its center is
       the left edge of 1025. */
    assert_int_equal(probe.center_x, 1025);
    assert_int_equal(probe.center_y, 385);
    assert_true(probe.frame_read);
    assert_true(probe.texture_read);
}

static void test_blended_window_draws_and_uploads(void **state)
{
    sim_video_fit_probe probe;

    (void)state;

    /* The PDP-10 color scope blends regions into the frame. Blending is
       done in the frame buffer, so GPU renderers discarding the
       backbuffer on present cannot lose it; drawn in two halves, the
       frame must read back whole, even with the window shrunk. */
    assert_int_equal(sim_video_test_probe_window(1024, 1024, 0,
                                                 SIM_ALPHA_BLEND, &probe),
                     SCPE_OK);
    assert_int_equal(probe.window_h, 768);
    assert_true(probe.frame_read);
    assert_true(probe.texture_read);
}

static void test_bad_alpha_mode_is_rejected(void **state)
{
    sim_video_fit_probe probe;

    (void)state;

    assert_int_equal(sim_video_test_probe_window(64, 64, 0, 0, &probe),
                     SCPE_ARG);
}

static void dummy_gamepad_callback(int control, int value, int state)
{
    (void)control;
    (void)value;
    (void)state;
}

static int teardown_gamepad_callbacks(void **state)
{
    (void)state;

    sim_video_reset_test_hooks();
    sim_video_test_set_active(0);
    return 0;
}

/* Gamepad callbacks are optional and may be registered before video opens. */
static void test_gamepad_callbacks_register_before_open(void **state)
{
    (void)state;

    assert_int_equal(
        vid_register_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);
    assert_int_equal(
        vid_register_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_ALATT);
    assert_int_equal(
        vid_register_gamepad_button_callback(dummy_gamepad_callback),
        SCPE_OK);
}

static void test_gamepad_callbacks_unregister(void **state)
{
    (void)state;

    assert_int_equal(
        vid_register_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);
    assert_int_equal(
        vid_register_gamepad_button_callback(dummy_gamepad_callback),
        SCPE_OK);

    assert_int_equal(
        vid_unregister_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);
    assert_int_equal(
        vid_unregister_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_NOATT);
    assert_int_equal(
        vid_unregister_gamepad_button_callback(dummy_gamepad_callback),
        SCPE_OK);
}

static void test_late_gamepad_registration_initializes_controllers_once(
    void **state)
{
    (void)state;

    sim_video_test_set_active(1);

    assert_int_equal(
        vid_register_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);
    assert_int_equal(fake_sdl.init_subsystem_count, 1);
    assert_int_equal(fake_sdl.init_subsystem_flags, SDL_INIT_GAMECONTROLLER);

    assert_int_equal(
        vid_register_gamepad_button_callback(dummy_gamepad_callback),
        SCPE_OK);
    assert_int_equal(fake_sdl.init_subsystem_count, 1);
}

static void test_gamepad_cleanup_closes_opened_handles(void **state)
{
    (void)state;

    fake_sdl.num_joysticks_result = 2;
    fake_sdl.is_game_controller[0] = SDL_TRUE;
    fake_sdl.is_game_controller[1] = SDL_FALSE;

    assert_int_equal(
        vid_register_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);

    sim_video_test_setup_gamepad_controllers(NULL);

    assert_int_equal(fake_sdl.num_joysticks_count, 1);
    assert_int_equal(fake_sdl.is_game_controller_count, 2);
    assert_int_equal(fake_sdl.game_controller_open_count, 1);
    assert_int_equal(fake_sdl.joystick_open_count, 1);
    assert_int_equal(fake_sdl.game_controller_close_count, 0);
    assert_int_equal(fake_sdl.joystick_close_count, 0);

    sim_video_test_cleanup_gamepad_controllers();

    assert_int_equal(fake_sdl.game_controller_close_count, 1);
    assert_int_equal(fake_sdl.joystick_close_count, 1);
    assert_int_equal(fake_sdl.quit_subsystem_count, 1);
    assert_int_equal(fake_sdl.quit_subsystem_flags, SDL_INIT_GAMECONTROLLER);
}

static void test_unregistering_last_callback_cleans_up_gamepad_handles(
    void **state)
{
    (void)state;

    fake_sdl.num_joysticks_result = 1;
    fake_sdl.is_game_controller[0] = SDL_TRUE;

    assert_int_equal(
        vid_register_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);

    sim_video_test_setup_gamepad_controllers(NULL);

    assert_int_equal(fake_sdl.game_controller_open_count, 1);
    assert_int_equal(fake_sdl.game_controller_close_count, 0);

    assert_int_equal(
        vid_unregister_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);

    assert_int_equal(fake_sdl.game_controller_close_count, 1);
    assert_int_equal(fake_sdl.quit_subsystem_count, 1);
    assert_int_equal(fake_sdl.quit_subsystem_flags, SDL_INIT_GAMECONTROLLER);
}

static void test_gamepad_setup_failure_resets_initialization(void **state)
{
    (void)state;

    fake_sdl.joystick_event_state_result = -1;

    assert_int_equal(
        vid_register_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);

    sim_video_test_setup_gamepad_controllers(NULL);

    assert_int_equal(fake_sdl.init_subsystem_count, 1);
    assert_int_equal(fake_sdl.quit_subsystem_count, 1);
    assert_int_equal(fake_sdl.quit_subsystem_flags, SDL_INIT_GAMECONTROLLER);

    fake_sdl.joystick_event_state_result = SDL_ENABLE;
    sim_video_test_setup_gamepad_controllers(NULL);

    assert_int_equal(fake_sdl.init_subsystem_count, 2);
    assert_int_equal(fake_sdl.num_joysticks_count, 1);
}

static void test_gamepad_init_failure_resets_initialization(void **state)
{
    (void)state;

    fake_sdl.init_subsystem_result = -1;

    assert_int_equal(
        vid_register_gamepad_motion_callback(dummy_gamepad_callback),
        SCPE_OK);

    sim_video_test_setup_gamepad_controllers(NULL);

    assert_int_equal(fake_sdl.init_subsystem_count, 1);
    assert_int_equal(fake_sdl.joystick_event_state_count, 0);
    assert_int_equal(fake_sdl.quit_subsystem_count, 0);

    fake_sdl.init_subsystem_result = 0;
    sim_video_test_setup_gamepad_controllers(NULL);

    assert_int_equal(fake_sdl.init_subsystem_count, 2);
    assert_int_equal(fake_sdl.joystick_event_state_count, 1);
}

typedef struct {
    int count;
    int device;
    int control;
    int value;
} callback_event;

static callback_event motion_event;
static callback_event button_event;

static void record_motion_event(int device, int control, int value)
{
    motion_event.count++;
    motion_event.device = device;
    motion_event.control = control;
    motion_event.value = value;
}

static void record_button_event(int device, int control, int value)
{
    button_event.count++;
    button_event.device = device;
    button_event.control = control;
    button_event.value = value;
}

static void test_gamepad_events_reach_registered_callbacks(void **state)
{
    SDL_JoyAxisEvent joy_axis_event = {0};
    SDL_JoyButtonEvent joy_button_event = {0};
    SDL_ControllerAxisEvent controller_axis_event = {0};
    SDL_ControllerButtonEvent controller_button_event = {0};

    (void)state;

    motion_event = (callback_event){0};
    button_event = (callback_event){0};

    assert_int_equal(vid_register_gamepad_motion_callback(record_motion_event),
                     SCPE_OK);
    assert_int_equal(vid_register_gamepad_button_callback(record_button_event),
                     SCPE_OK);

    joy_axis_event.which = 7;
    joy_axis_event.axis = 2;
    joy_axis_event.value = -123;
    vid_joy_motion(&joy_axis_event);

    assert_int_equal(motion_event.count, 1);
    assert_int_equal(motion_event.device, 7);
    assert_int_equal(motion_event.control, 2);
    assert_int_equal(motion_event.value, -123);

    controller_axis_event.which = 8;
    controller_axis_event.axis = 3;
    controller_axis_event.value = 456;
    vid_controller_motion(&controller_axis_event);

    assert_int_equal(motion_event.count, 2);
    assert_int_equal(motion_event.device, 8);
    assert_int_equal(motion_event.control, 3);
    assert_int_equal(motion_event.value, 456);

    joy_button_event.which = 11;
    joy_button_event.button = 4;
    joy_button_event.state = SDL_PRESSED;
    vid_joy_button(&joy_button_event);

    assert_int_equal(button_event.count, 1);
    assert_int_equal(button_event.device, 11);
    assert_int_equal(button_event.control, 4);
    assert_int_equal(button_event.value, SDL_PRESSED);

#if (SDL_MAJOR_VERSION > 2) || (SDL_MAJOR_VERSION == 2 && \
    (SDL_MINOR_VERSION > 0) || (SDL_PATCHLEVEL >= 4))
    controller_button_event.which = 12;
    controller_button_event.button = SDL_CONTROLLER_BUTTON_A;
    controller_button_event.state = SDL_RELEASED;
    vid_controller_button(&controller_button_event);

    assert_int_equal(button_event.count, 2);
    assert_int_equal(button_event.device, 12);
    assert_int_equal(button_event.control, 9);
    assert_int_equal(button_event.value, SDL_RELEASED);
#endif
}

/* --- Event loop on the main thread (stage 2) -------------------------- */

static SDL_threadID loop_thread_seen;

static void record_thread(void *arg)
{
    (void)arg;
    loop_thread_seen = SDL_ThreadID();
}

static void test_tests_run_beside_the_event_loop(void **state)
{
    (void)state;

    /* main() handed the process main thread to vid_main(), which runs
       these tests on the simulator thread. */
    loop_thread_seen = 0;
    assert_int_equal(sim_video_test_call(record_thread, NULL), SCPE_OK);
    assert_true(loop_thread_seen != 0);
    assert_true(loop_thread_seen != SDL_ThreadID());
}

static int use_big_stack(void *arg)
{
    /* 6 MB of stack: more than any platform's default thread stack. */
    volatile char big[6 * 1024 * 1024];

    (void)arg;
    big[0] = 1;
    big[sizeof(big) - 1] = 2;
    return big[0] + big[sizeof(big) - 1];
}

static void test_simulator_thread_has_an_8mb_stack(void **state)
{
    int result = 0;

    (void)state;

    assert_true(sim_video_test_run_thread(use_big_stack, NULL, &result));
    assert_int_equal(result, 3);
}

static bool own_thread_on_loop;

static void check_not_own_thread(void *arg)
{
    (void)arg;
    own_thread_on_loop = vid_sim_has_own_thread();
}

/* SHOW VERSION's view: these tests run on the simulator thread that
   vid_main() started, so it has its own thread with an 8 MB stack (or
   more, if the host rounds up). */
static void test_show_version_sees_the_simulator_thread(void **state)
{
    size_t size = 0;

    (void)state;

    assert_true(vid_sim_has_own_thread());
    assert_true(sim_os_thread_stack_size(&size));
    assert_true(size >= 8u * 1024u * 1024u);
    assert_int_equal(sim_video_test_call(check_not_own_thread, NULL), SCPE_OK);
    assert_false(own_thread_on_loop);
}

static size_t thread_stack_sizes[4];
static int thread_starts;

static SDL_Thread *fake_create_thread(SDL_ThreadFunction fn, const char *name,
                                      size_t stack_size, void *data)
{
    if (thread_starts < 4)
        thread_stack_sizes[thread_starts] = stack_size;
    thread_starts++;
    if (stack_size != 0)
        return NULL; /* no custom stacks here */
    return SDL_CreateThread(fn, name, data);
}

static SDL_Thread *failing_create_thread(SDL_ThreadFunction fn,
                                         const char *name, size_t stack_size,
                                         void *data)
{
    (void)fn;
    (void)name;
    (void)stack_size;
    (void)data;
    thread_starts++;
    return NULL;
}

static int return_seven(void *arg)
{
    (void)arg;
    return 7;
}

static void test_thread_falls_back_to_the_default_stack(void **state)
{
    sim_video_sdl_hooks hooks = fake_sdl_hooks;
    int result = 0;

    (void)state;

    hooks.create_thread = fake_create_thread;
    thread_starts = 0;
    sim_video_set_test_sdl_hooks(&hooks);
    assert_true(sim_video_test_run_thread(return_seven, NULL, &result));
    assert_int_equal(result, 7);
    assert_int_equal(thread_starts, 2);
    assert_int_equal(thread_stack_sizes[0], 8 * 1024 * 1024);
    assert_int_equal(thread_stack_sizes[1], 0);
}

static void test_thread_start_failure_is_reported(void **state)
{
    sim_video_sdl_hooks hooks = fake_sdl_hooks;
    int result = 0;

    (void)state;

    hooks.create_thread = failing_create_thread;
    thread_starts = 0;
    sim_video_set_test_sdl_hooks(&hooks);
    assert_false(sim_video_test_run_thread(return_seven, NULL, &result));
    assert_int_equal(thread_starts, 2);
}

static void test_every_event_code_has_a_handler(void **state)
{
    int count = sim_video_test_event_count();

    (void)state;

    for (int code = 1; code < count; code++)
        assert_non_null(sim_video_test_event_name(code));
    assert_null(sim_video_test_event_name(0));
    assert_null(sim_video_test_event_name(count));
    assert_string_equal(sim_video_test_event_name(1), "REDRAW");
}

static void test_open_and_close_through_the_loop(void **state)
{
    VID_DISPLAY *a = NULL, *b = NULL;

    (void)state;

    assert_false(vid_is_active());
    assert_int_equal(vid_open_window(&a, NULL, "a", 64, 48, 0), SCPE_OK);
    assert_non_null(a);
    assert_true(vid_is_active());
    assert_int_equal(vid_open_window(&b, NULL, "b", 32, 32, 0), SCPE_OK);

    assert_int_equal(vid_close_window(a), SCPE_OK);
    assert_true(vid_is_active()); /* b is still open */
    assert_int_equal(vid_close_window(b), SCPE_OK);
    assert_false(vid_is_active());
    free(a);
    free(b);
}

static void test_draw_after_close_is_discarded(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t pixels[4] = {0};

    (void)state;

    assert_int_equal(vid_open_window(&w, NULL, "w", 16, 16, 0), SCPE_OK);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    /* A late draw and refresh for the closed window reach the loop and
       are dropped there, payload freed. */
    vid_draw_window(w, 0, 0, 2, 2, pixels);
    vid_refresh_window(w);
    assert_int_equal(sim_video_test_call(record_thread, NULL), SCPE_OK);
    assert_false(vid_is_active());
    free(w);
}

static void test_show_video_runs_on_the_loop(void **state)
{
    FILE *f = tmpfile();
    char text[4096];
    size_t n;

    (void)state;

    assert_non_null(f);
    assert_int_equal(vid_show_video(f, NULL, 0, NULL), SCPE_OK);
    rewind(f);
    n = fread(text, 1, sizeof(text) - 1, f);
    text[n] = '\0';
    fclose(f);
    assert_non_null(strstr(text, "Video support using SDL"));
    assert_non_null(strstr(text, "main process thread"));
}

static void test_screenshot_captures_what_was_drawn(void **state)
{
    const char *path = "zimh-unit-video-screenshot.bmp";
    uint32_t pixels[16 * 16];
    SDL_Surface *shot;
    uint8_t r, g, b;
    uint8_t *row;
    uint32_t px = 0;

    (void)state;

    remove(path);
    assert_int_equal(vid_open(NULL, "screenshot", 16, 16, 0), SCPE_OK);
    for (int i = 0; i < 16 * 16; i++)
        pixels[i] = vid_map_rgb((uint8_t)(i * 7), (uint8_t)i, 0x40);
    vid_draw(0, 0, 16, 16, pixels);
    vid_refresh();
    assert_int_equal(vid_screenshot(path), SCPE_OK);

    shot = SDL_LoadBMP(path);
    assert_non_null(shot);
    assert_int_equal(shot->w, 16);
    assert_int_equal(shot->h, 16);
    /* Pixel (3, 5); BMP rows load top-down. */
    row = (uint8_t *)shot->pixels + 5 * shot->pitch;
    memcpy(&px, row + 3 * shot->format->BytesPerPixel,
           shot->format->BytesPerPixel);
    SDL_GetRGB(px, shot->format, &r, &g, &b);
    assert_int_equal(r, (uint8_t)((5 * 16 + 3) * 7));
    assert_int_equal(g, (uint8_t)(5 * 16 + 3));
    assert_int_equal(b, 0x40);
    SDL_FreeSurface(shot);
}

/* --- Frame buffer and frame loop (stage 3) ---------------------------- */

#define BLACK 0xff000000u

/* Wait up to ms milliseconds for pred(arg); returns its last answer. */
static bool wait_for(bool (*pred)(void *), void *arg, int ms)
{
    Uint32 start = SDL_GetTicks();

    while (!pred(arg)) {
        if ((int)(SDL_GetTicks() - start) > ms)
            return false;
        SDL_Delay(5);
    }
    return true;
}

static bool presented(void *arg)
{
    return sim_video_test_presents((VID_DISPLAY *)arg) > 0;
}

static void test_draw_shows_on_refresh_only(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t px = 0xff123456u, frame[8 * 8];

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "w", 8, 8, 0), SCPE_OK);
    vid_draw_window(w, 3, 4, 1, 1, &px);
    /* Drawn, but not refreshed: nothing is presented. */
    SDL_Delay(50);
    assert_int_equal(sim_video_test_presents(w), 0);
    assert_true(sim_video_test_read_frame(w, frame));
    assert_int_equal(frame[4 * 8 + 3], px);
    assert_int_equal(frame[0], BLACK);

    vid_refresh_window(w);
    assert_true(wait_for(presented, w, 2000));
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_refresh_storm_is_paced(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t px = 0xffffffffu;
    Uint32 start, elapsed;
    unsigned presents;
    int i;

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "w", 8, 8, 0), SCPE_OK);
    /* Refresh as fast as possible for 200 ms. */
    start = SDL_GetTicks();
    for (i = 0; SDL_GetTicks() - start < 200; i++) {
        vid_draw_window(w, i % 8, 0, 1, 1, &px);
        vid_refresh_window(w);
    }
    SDL_Delay(50);
    presents = sim_video_test_presents(w);
    elapsed = SDL_GetTicks() - start;
    /* At most one present per 16 ms frame, plus the first. */
    assert_true(presents >= 1);
    assert_true(presents <= elapsed / 16 + 2);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_draws_are_clipped_to_the_frame(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t a[4 * 4], b[4 * 4], frame[8 * 8];
    int x, y;

    (void)state;
    for (x = 0; x < 16; x++) {
        a[x] = 0xffaa0000u + (uint32_t)x; /* which source pixel landed */
        b[x] = 0xff00bb00u + (uint32_t)x;
    }
    assert_int_equal(vid_open_window(&w, NULL, "w", 8, 8, 0), SCPE_OK);
    vid_draw_window(w, -2, -2, 4, 4, a);    /* top-left overhang */
    vid_draw_window(w, 6, 6, 4, 4, b);      /* bottom-right overhang */
    vid_draw_window(w, 100, 100, 4, 4, a);  /* entirely outside */
    vid_draw_window(w, 0, 0, 0, 4, a);      /* empty */
    assert_true(sim_video_test_read_frame(w, frame));
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            uint32_t want = BLACK;

            if (x < 2 && y < 2)
                want = a[(y + 2) * 4 + (x + 2)];
            else if (x >= 6 && y >= 6)
                want = b[(y - 6) * 4 + (x - 6)];
            assert_int_equal(frame[y * 8 + x], want);
        }
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_blending_accumulates_in_the_frame(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t white = vid_map_rgb(255, 255, 255);
    uint32_t veil, frame[1];

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "w", 1, 1, 0), SCPE_OK);
    veil = vid_map_rgba_window(w, 0, 0, 0, 128);
    assert_int_equal(vid_set_alpha_mode(w, SIM_ALPHA_BLEND), SCPE_OK);
    vid_draw_window(w, 0, 0, 1, 1, &white);
    vid_draw_window(w, 0, 0, 1, 1, &veil);
    assert_true(sim_video_test_read_frame(w, frame));
    assert_int_equal(frame[0], 0xff7f7f7fu); /* 255 * 127/255, twice */
    vid_draw_window(w, 0, 0, 1, 1, &veil);
    assert_true(sim_video_test_read_frame(w, frame));
    assert_int_equal(frame[0], 0xff3f3f3fu);

    /* Without an alpha mode a draw replaces the pixel, alpha and all. */
    assert_int_equal(vid_set_alpha_mode(w, SIM_ALPHA_NONE), SCPE_OK);
    vid_draw_window(w, 0, 0, 1, 1, &veil);
    assert_true(sim_video_test_read_frame(w, frame));
    assert_int_equal(frame[0], veil);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_colors_map_without_an_open_window(void **state)
{
    (void)state;
    assert_false(vid_is_active());
    assert_int_equal(vid_map_rgb(1, 2, 3), 0xff010203u);
    assert_int_equal(vid_map_rgba_window(NULL, 1, 2, 3, 4), 0x04010203u);
}

typedef struct {
    SDL_atomic_t calls;
    SDL_threadID thread;
    bool close_self;
} frame_counter;

static void count_frames(VID_DISPLAY *vptr, void *arg)
{
    frame_counter *c = (frame_counter *)arg;
    uint32_t px = 0xff000000u | (uint32_t)SDL_AtomicGet(&c->calls);

    c->thread = SDL_ThreadID();
    SDL_AtomicIncRef(&c->calls);
    vid_draw_window(vptr, 0, 0, 1, 1, &px);
    if (c->close_self)
        vid_close_window(vptr);
}

static bool three_frames(void *arg)
{
    return SDL_AtomicGet(&((frame_counter *)arg)->calls) >= 3;
}

static void test_frame_callback_runs_on_its_step_clock(void **state)
{
    VID_DISPLAY *w = NULL;
    frame_counter c;
    int calls;

    (void)state;
    memset(&c, 0, sizeof(c));
    assert_int_equal(vid_open_window(&w, NULL, "w", 4, 4, 0), SCPE_OK);
    assert_int_equal(vid_set_frame_callback(w, 0, count_frames, &c), SCPE_ARG);
    assert_int_equal(vid_set_frame_callback(w, 10, count_frames, &c), SCPE_OK);
    assert_true(wait_for(three_frames, &c, 3000));
    /* On the SDL thread, and what it drew was presented unasked. */
    assert_true(c.thread != SDL_ThreadID());
    assert_true(wait_for(presented, w, 2000));

    assert_int_equal(vid_set_frame_callback(w, 10, NULL, NULL), SCPE_OK);
    calls = SDL_AtomicGet(&c.calls);
    SDL_Delay(60);
    assert_int_equal(SDL_AtomicGet(&c.calls), calls);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_a_callback_may_close_its_window(void **state)
{
    VID_DISPLAY *w = NULL;
    frame_counter c;

    (void)state;
    memset(&c, 0, sizeof(c));
    c.close_self = true;
    assert_int_equal(vid_open_window(&w, NULL, "w", 4, 4, 0), SCPE_OK);
    assert_int_equal(vid_set_frame_callback(w, 5, count_frames, &c), SCPE_OK);
    SDL_Delay(100);
    assert_int_equal(SDL_AtomicGet(&c.calls), 1); /* closed: never again */
    assert_false(vid_is_active());
    free(w);
}

static void test_close_all_closes_every_window(void **state)
{
    VID_DISPLAY *a = NULL, *b = NULL;

    (void)state;
    assert_int_equal(vid_open(NULL, "first", 8, 8, 0), SCPE_OK);
    assert_int_equal(vid_open_window(&a, NULL, "a", 8, 8, 0), SCPE_OK);
    assert_int_equal(vid_open_window(&b, NULL, "b", 8, 8, 0), SCPE_OK);
    assert_int_equal(vid_close_all(), SCPE_OK);
    assert_false(vid_is_active());
    free(a);
    free(b);
}

static void test_cursor_is_made_on_the_loop(void **state)
{
    VID_DISPLAY *w = NULL;
    uint8_t data[8] = {0xff, 0x81, 0x81, 0x81, 0x81, 0x81, 0x81, 0xff};
    uint8_t mask[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "w", 8, 8, 0), SCPE_OK);
    /* The cursor bits are copied: the caller's buffers may go away. */
    assert_int_equal(vid_set_cursor_window(w, true, 8, 8, data, mask, 0, 0), SCPE_OK);
    memset(data, 0, sizeof(data));
    assert_int_equal(sim_video_test_call(record_thread, NULL), SCPE_OK);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

/* --- GPU frame windows ---------------------------------------------------- */

#define RED   0xffff0000u
#define GREEN 0xff00ff00u

typedef struct {
    VID_DISPLAY *w;
    int x, y, tw, th;
    int shift;
    int nruns;
    const VID_PLOT_RUN *runs;
    const uint16_t *pos;
} plot_args;

static void plot_now(void *arg)
{
    plot_args *a = (plot_args *)arg;

    vid_plot_window(a->w, a->x, a->y, a->tw, a->th, BLACK, a->shift, a->nruns, a->runs, a->pos);
}

/* Plot a tile on the SDL thread, as a frame callback would. */
static void plot_on_loop(plot_args *a)
{
    assert_int_equal(sim_video_test_call(plot_now, a), SCPE_OK);
}

/* What the window shows, as a frame of w by h pixels. */
static void read_screen(VID_DISPLAY *w, uint32_t *frame)
{
    assert_true(sim_video_test_read_screen(w, frame));
}

static void test_gpu_frame_is_granted_when_asked_for(void **state)
{
    VID_DISPLAY *plain = NULL, *gpu = NULL;

    (void)state;
    assert_int_equal(vid_open_window(&plain, NULL, "plain", 16, 16, 0), SCPE_OK);
    assert_int_equal(vid_open_window(&gpu, NULL, "gpu", 16, 16, SIM_VID_GPU_FRAME), SCPE_OK);
    assert_false(vid_is_gpu_frame_window(plain));
    assert_true(vid_is_gpu_frame_window(gpu));
    assert_int_equal(vid_close_window(plain), SCPE_OK);
    assert_int_equal(vid_close_window(gpu), SCPE_OK);
    free(plain);
    free(gpu);
}

static void test_gpu_frame_starts_black(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t frame[16 * 16];

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "gpu", 16, 16, SIM_VID_GPU_FRAME), SCPE_OK);
    read_screen(w, frame);
    for (int i = 0; i < 16 * 16; i++)
        assert_int_equal(frame[i], BLACK);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_plot_sets_each_run_and_clears_the_rest_of_its_tile(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t frame[16 * 16];
    /* Positions are (row << 2) | column in a 4x3 tile at (4, 2). */
    static const VID_PLOT_RUN runs[] = {{RED, 2}, {GREEN, 1}};
    static const uint16_t pos[] = {(0 << 2) | 0, (1 << 2) | 2, (2 << 2) | 3};
    plot_args a = {NULL, 4, 2, 4, 3, 2, 2, runs, pos};

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "gpu", 16, 16, SIM_VID_GPU_FRAME), SCPE_OK);
    a.w = w;
    plot_on_loop(&a);
    read_screen(w, frame);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            uint32_t want = BLACK;

            if (x == 4 && y == 2)
                want = RED;
            if (x == 6 && y == 3)
                want = RED;
            if (x == 7 && y == 4)
                want = GREEN;
            assert_int_equal(frame[y * 16 + x], want);
        }

    /* A plot with no runs clears its tile and touches nothing else. */
    plot_args other = {w, 12, 12, 2, 2, 1, 1, &(VID_PLOT_RUN){GREEN, 1}, &(uint16_t){0}};
    plot_on_loop(&other);
    a.nruns = 0;
    plot_on_loop(&a);
    read_screen(w, frame);
    assert_int_equal(frame[2 * 16 + 4], BLACK);
    assert_int_equal(frame[4 * 16 + 7], BLACK);
    assert_int_equal(frame[12 * 16 + 12], GREEN);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_plot_ignores_positions_outside_its_tile(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t frame[8 * 8];
    /* A 2x2 tile at (1, 1) with shift 2: column 3 and row 2 are outside. */
    static const VID_PLOT_RUN runs[] = {{RED, 3}};
    static const uint16_t pos[] = {(0 << 2) | 3, (2 << 2) | 0, (1 << 2) | 1};
    plot_args a = {NULL, 1, 1, 2, 2, 2, 1, runs, pos};

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "gpu", 8, 8, SIM_VID_GPU_FRAME), SCPE_OK);
    a.w = w;
    plot_on_loop(&a);
    read_screen(w, frame);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            assert_int_equal(frame[y * 8 + x], (x == 2 && y == 2) ? RED : BLACK);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_plot_of_a_full_tile_draws_every_point(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t frame[32 * 32];
    VID_PLOT_RUN runs[2] = {{RED, 512}, {GREEN, 512}};
    uint16_t pos[1024];
    plot_args a = {NULL, 0, 0, 32, 32, 5, 2, runs, pos};

    (void)state;
    /* Even rows red, odd rows green. */
    for (int i = 0; i < 512; i++) {
        int row = (i / 32) * 2, col = i % 32;

        pos[i] = (uint16_t)((row << 5) | col);
        pos[512 + i] = (uint16_t)(((row + 1) << 5) | col);
    }
    assert_int_equal(vid_open_window(&w, NULL, "gpu", 32, 32, SIM_VID_GPU_FRAME), SCPE_OK);
    a.w = w;
    plot_on_loop(&a);
    read_screen(w, frame);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++)
            assert_int_equal(frame[y * 32 + x], (y % 2) ? GREEN : RED);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_plot_on_a_plain_window_draws_into_its_frame(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t frame[16 * 16];
    uint32_t old = 0xff112233u;
    static const VID_PLOT_RUN runs[] = {{RED, 2}, {GREEN, 1}};
    static const uint16_t pos[] = {(0 << 2) | 0, (1 << 2) | 2, (2 << 2) | 3};

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "plain", 16, 16, 0), SCPE_OK);
    vid_draw_window(w, 5, 2, 1, 1, &old);       /* inside the tile: cleared */
    /* From any thread, since it only draws. */
    vid_plot_window(w, 4, 2, 4, 3, BLACK, 2, 2, runs, pos);
    assert_true(sim_video_test_read_frame(w, frame));
    assert_int_equal(frame[2 * 16 + 4], RED);
    assert_int_equal(frame[2 * 16 + 5], BLACK);
    assert_int_equal(frame[3 * 16 + 6], RED);
    assert_int_equal(frame[4 * 16 + 7], GREEN);
    assert_int_equal(frame[0], BLACK);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_frame_buffer_draws_do_not_reach_a_gpu_frame(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t white = 0xffffffffu, frame[8 * 8];

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "gpu", 8, 8, SIM_VID_GPU_FRAME), SCPE_OK);
    vid_draw_window(w, 3, 3, 1, 1, &white);
    vid_refresh_window(w);
    assert_true(wait_for(presented, w, 2000));
    read_screen(w, frame);
    for (int i = 0; i < 8 * 8; i++)
        assert_int_equal(frame[i], BLACK);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

typedef struct {
    plot_args plot;
    SDL_atomic_t calls;
} plot_once;

static void plot_in_callback(VID_DISPLAY *vptr, void *arg)
{
    plot_once *c = (plot_once *)arg;

    (void)vptr;
    if (SDL_AtomicIncRef(&c->calls) == 0)
        plot_now(&c->plot);
}

static void test_plot_in_a_frame_callback_is_presented_unasked(void **state)
{
    VID_DISPLAY *w = NULL;
    uint32_t frame[8 * 8];
    static const VID_PLOT_RUN runs[] = {{RED, 1}};
    static const uint16_t pos[] = {(1 << 1) | 1};
    plot_once c = {{NULL, 2, 2, 2, 2, 1, 1, runs, pos}, {0}};

    (void)state;
    assert_int_equal(vid_open_window(&w, NULL, "gpu", 8, 8, SIM_VID_GPU_FRAME), SCPE_OK);
    c.plot.w = w;
    assert_int_equal(vid_set_frame_callback(w, 10, plot_in_callback, &c), SCPE_OK);
    assert_true(wait_for(presented, w, 3000));
    assert_int_equal(vid_set_frame_callback(w, 10, NULL, NULL), SCPE_OK);
    read_screen(w, frame);
    assert_int_equal(frame[3 * 8 + 3], RED);
    assert_int_equal(frame[2 * 8 + 2], BLACK);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static void test_screenshot_captures_a_gpu_frame(void **state)
{
    const char *path = "zimh-unit-video-gpu-screenshot.bmp";
    VID_DISPLAY *w = NULL;
    static const VID_PLOT_RUN runs[] = {{RED, 1}};
    static const uint16_t pos[] = {(1 << 2) | 2};
    plot_args a = {NULL, 3, 4, 4, 4, 2, 1, runs, pos};
    SDL_Surface *shot;
    uint8_t r, g, b;
    uint8_t *row;
    uint32_t px = 0;

    (void)state;
    remove(path);
    assert_int_equal(vid_open_window(&w, NULL, "gpu", 16, 16, SIM_VID_GPU_FRAME), SCPE_OK);
    a.w = w;
    plot_on_loop(&a);                           /* lights (5, 5) */
    assert_int_equal(vid_screenshot(path), SCPE_OK);
    shot = SDL_LoadBMP(path);
    assert_non_null(shot);
    assert_int_equal(shot->w, 16);
    assert_int_equal(shot->h, 16);
    row = (uint8_t *)shot->pixels + 5 * shot->pitch;
    memcpy(&px, row + 5 * shot->format->BytesPerPixel, shot->format->BytesPerPixel);
    SDL_GetRGB(px, shot->format, &r, &g, &b);
    assert_int_equal(r, 255);
    assert_int_equal(g, 0);
    assert_int_equal(b, 0);
    SDL_FreeSurface(shot);
    assert_int_equal(vid_close_window(w), SCPE_OK);
    free(w);
}

static bool target_loss_seen;

static bool target_loss_reported(void *arg)
{
    if (vid_take_target_lost((VID_DISPLAY *)arg))
        target_loss_seen = true;
    return target_loss_seen;
}

static void push_render_event(Uint32 type)
{
    SDL_Event event;

    memset(&event, 0, sizeof(event));
    event.type = type;
    assert_int_equal(SDL_PushEvent(&event), 1);
}

static void test_a_render_reset_tells_a_gpu_frame_it_was_lost(void **state)
{
    VID_DISPLAY *gpu = NULL, *plain = NULL;

    (void)state;
    assert_int_equal(vid_open_window(&gpu, NULL, "gpu", 8, 8, SIM_VID_GPU_FRAME), SCPE_OK);
    assert_int_equal(vid_open_window(&plain, NULL, "plain", 8, 8, 0), SCPE_OK);
    assert_false(vid_take_target_lost(gpu));

    target_loss_seen = false;
    push_render_event(SDL_RENDER_TARGETS_RESET);
    assert_true(wait_for(target_loss_reported, gpu, 2000));
    assert_false(vid_take_target_lost(gpu));    /* taken: reported once */

    target_loss_seen = false;
    push_render_event(SDL_RENDER_DEVICE_RESET);
    assert_true(wait_for(target_loss_reported, gpu, 2000));

    /* A window drawn from a frame buffer has nothing to lose. */
    SDL_Delay(50);
    assert_false(vid_take_target_lost(plain));
    assert_int_equal(vid_close_window(gpu), SCPE_OK);
    assert_int_equal(vid_close_window(plain), SCPE_OK);
    free(gpu);
    free(plain);
}

/* --- Beep (stage 4) ----------------------------------------------------- */

static bool beep_idle(void *arg)
{
    (void)arg;
    return sim_video_test_beep_idle();
}

static void test_beep_does_not_wait(void **state)
{
    Uint32 start;

    (void)state;
    vid_set_beep_duration(BEEP_LONG);
    start = SDL_GetTicks();
    vid_beep();
    vid_beep();
    /* Two 400 ms beeps used to block the simulator for a second. */
    assert_true(SDL_GetTicks() - start < 200);
    assert_int_equal(sim_video_test_call(record_thread, NULL), SCPE_OK);
    if (!sim_video_test_beep_has_audio())
        skip();
    assert_int_equal(sim_video_test_beep_tone_samples(), 4410);
    assert_true(wait_for(beep_idle, NULL, 5000));
}

static void test_beep_duration_takes_effect_on_the_next_beep(void **state)
{
    (void)state;
    vid_set_beep_duration(BEEP_SHORT);
    vid_beep();
    assert_int_equal(sim_video_test_call(record_thread, NULL), SCPE_OK);
    if (!sim_video_test_beep_has_audio()) {
        vid_set_beep_duration(BEEP_LONG);
        skip();
    }
    assert_int_equal(sim_video_test_beep_tone_samples(), 992); /* 90 ms */
    assert_true(wait_for(beep_idle, NULL, 5000));
    vid_set_beep_duration(BEEP_LONG);
}

static int run_tests(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_tests_run_beside_the_event_loop),
        cmocka_unit_test(test_simulator_thread_has_an_8mb_stack),
        cmocka_unit_test(test_show_version_sees_the_simulator_thread),
        cmocka_unit_test_teardown(test_thread_falls_back_to_the_default_stack,
                                  teardown_video_window),
        cmocka_unit_test_teardown(test_thread_start_failure_is_reported,
                                  teardown_video_window),
        cmocka_unit_test(test_every_event_code_has_a_handler),
        cmocka_unit_test_teardown(test_open_and_close_through_the_loop,
                                  teardown_video_window),
        cmocka_unit_test_teardown(test_draw_after_close_is_discarded,
                                  teardown_video_window),
        cmocka_unit_test(test_show_video_runs_on_the_loop),
        cmocka_unit_test_teardown(test_screenshot_captures_what_was_drawn,
                                  teardown_video_window),
        cmocka_unit_test_teardown(test_draw_shows_on_refresh_only, teardown_video_window),
        cmocka_unit_test_teardown(test_refresh_storm_is_paced, teardown_video_window),
        cmocka_unit_test_teardown(test_draws_are_clipped_to_the_frame, teardown_video_window),
        cmocka_unit_test_teardown(test_blending_accumulates_in_the_frame, teardown_video_window),
        cmocka_unit_test(test_colors_map_without_an_open_window),
        cmocka_unit_test_teardown(test_frame_callback_runs_on_its_step_clock, teardown_video_window),
        cmocka_unit_test_teardown(test_a_callback_may_close_its_window, teardown_video_window),
        cmocka_unit_test_teardown(test_close_all_closes_every_window, teardown_video_window),
        cmocka_unit_test_teardown(test_cursor_is_made_on_the_loop, teardown_video_window),
        cmocka_unit_test_teardown(test_gpu_frame_is_granted_when_asked_for, teardown_video_window),
        cmocka_unit_test_teardown(test_gpu_frame_starts_black, teardown_video_window),
        cmocka_unit_test_teardown(test_plot_sets_each_run_and_clears_the_rest_of_its_tile,
                                  teardown_video_window),
        cmocka_unit_test_teardown(test_plot_ignores_positions_outside_its_tile, teardown_video_window),
        cmocka_unit_test_teardown(test_plot_of_a_full_tile_draws_every_point, teardown_video_window),
        cmocka_unit_test_teardown(test_plot_on_a_plain_window_draws_into_its_frame,
                                  teardown_video_window),
        cmocka_unit_test_teardown(test_frame_buffer_draws_do_not_reach_a_gpu_frame,
                                  teardown_video_window),
        cmocka_unit_test_teardown(test_plot_in_a_frame_callback_is_presented_unasked,
                                  teardown_video_window),
        cmocka_unit_test_teardown(test_screenshot_captures_a_gpu_frame, teardown_video_window),
        cmocka_unit_test_teardown(test_a_render_reset_tells_a_gpu_frame_it_was_lost,
                                  teardown_video_window),
        cmocka_unit_test(test_beep_does_not_wait),
        cmocka_unit_test(test_beep_duration_takes_effect_on_the_next_beep),
        cmocka_unit_test(test_key_name_formats_known_and_unknown_keys),
        cmocka_unit_test(test_window_title_combines_simulator_and_window_title),
        cmocka_unit_test(test_screenshot_name_preserves_current_suffix_rules),
        cmocka_unit_test_teardown(
            test_screenshot_direct_path_reports_surface_allocation_failure,
            teardown_video_window),
        cmocka_unit_test_teardown(
            test_screenshot_event_handler_reports_surface_allocation_failure,
            teardown_video_window),
        cmocka_unit_test_teardown(test_screenshot_direct_path_reports_no_display,
                                  teardown_video_window),
        cmocka_unit_test_teardown(test_window_that_fits_keeps_native_size, teardown_video_window),
        cmocka_unit_test_teardown(test_tall_window_shrinks_to_fit_display, teardown_video_window),
        cmocka_unit_test_teardown(test_wide_frame_shrinks_with_its_aspect_ratio, teardown_video_window),
        cmocka_unit_test_teardown(test_shrunk_resizable_window_still_fits, teardown_video_window),
        cmocka_unit_test_teardown(test_blended_window_draws_and_uploads, teardown_video_window),
        cmocka_unit_test_teardown(test_bad_alpha_mode_is_rejected, teardown_video_window),
        cmocka_unit_test_teardown(test_gamepad_callbacks_register_before_open,
                                  teardown_gamepad_callbacks),
        cmocka_unit_test_teardown(test_gamepad_callbacks_unregister,
                                  teardown_gamepad_callbacks),
        cmocka_unit_test_setup_teardown(
            test_late_gamepad_registration_initializes_controllers_once,
            setup_fake_sdl_hooks, teardown_gamepad_callbacks),
        cmocka_unit_test_setup_teardown(
            test_gamepad_cleanup_closes_opened_handles, setup_fake_sdl_hooks,
            teardown_gamepad_callbacks),
        cmocka_unit_test_setup_teardown(
            test_unregistering_last_callback_cleans_up_gamepad_handles,
            setup_fake_sdl_hooks, teardown_gamepad_callbacks),
        cmocka_unit_test_setup_teardown(
            test_gamepad_setup_failure_resets_initialization,
            setup_fake_sdl_hooks, teardown_gamepad_callbacks),
        cmocka_unit_test_setup_teardown(
            test_gamepad_init_failure_resets_initialization,
            setup_fake_sdl_hooks, teardown_gamepad_callbacks),
        cmocka_unit_test_setup_teardown(
            test_gamepad_events_reach_registered_callbacks,
            setup_fake_sdl_hooks, teardown_gamepad_callbacks),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}

/* Like a simulator, hand the main thread to the SDL event loop and run
   the tests on the simulator thread. The dummy drivers give one
   1024x768 display without window decorations, and no audio. */
int main(int argc, char *argv[])
{
    use_dummy_sdl_drivers();
    return vid_main(argc, argv, run_tests);
}
