/*
 * Tiny Titan KMS platform layer
 *
 * Replaces the Broadcom dispmanx/"/opt/vc" EGL path (removed from Raspberry Pi
 * OS in Bullseye) with the standard Linux stack used by the open-source
 * vc4/v3d Mesa drivers:
 *
 *   display: DRM/KMS modesetting + GBM buffers + EGL, OpenGL ES 2.0 context
 *   input:   raw evdev, with hotplug, for keyboards, mice and gamepads
 *
 * It runs fullscreen without X11 or Wayland (e.g. Raspberry Pi OS Lite).
 *
 * Gamepads are translated into the same keyboard/mouse events the original
 * Tiny Titan xboxdrv configuration produced, so the applications' existing
 * key/mouse handlers keep working and the original button layout is kept:
 *
 *   A/B/X/Y      -> KEY_A / KEY_B / KEY_X / KEY_Y
 *   LB / RB      -> KEY_PAGEDOWN / KEY_PAGEUP
 *   LT / RT      -> KEY_L / BTN_FORWARD
 *   D-pad        -> arrow keys (auto-repeat while held)
 *   Back / Guide -> KEY_TAB  (program menu)
 *   Start        -> KEY_ESC  (pause)
 *   Left stick   -> REL_X / REL_Y pointer motion
 *   Right stick  -> REL_HWHEEL / REL_WHEEL
 *
 * Pointer convention: REL_Y is positive *upwards* (screen/OpenGL convention).
 * Real mice report the opposite, so their REL_Y is negated here.
 *
 * Environment variables:
 *   TT_DRM_DEVICE   force a DRM device, e.g. /dev/dri/card1
 *   TT_MODE         force a mode, e.g. 1280x720
 *   TT_INPUT_NOGRAB do not grab input devices exclusively
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef TT_KMS_H
#define TT_KMS_H

#include <stdbool.h>
#include <stdint.h>
#include <linux/input.h>

#include <EGL/egl.h>
#include <GLES2/gl2.h>

struct gbm_device;
struct gbm_surface;
struct gbm_bo;
struct _drmModeCrtc;

typedef struct tt_kms_t {
    int drm_fd;
    uint32_t connector_id;
    uint32_t crtc_id;
    uint32_t width, height;
    void *mode;                     /* drmModeModeInfo* */
    struct _drmModeCrtc *saved_crtc;

    struct gbm_device *gbm;
    struct gbm_surface *gbm_surface;
    struct gbm_bo *previous_bo;   /* on screen (or about to be) */
    struct gbm_bo *retiring_bo;   /* released when the pending flip completes */
    int flip_pending;
    bool crtc_set;

    EGLDisplay display;
    EGLContext context;
    EGLSurface surface;
} tt_kms_t;

/* Opens the display and makes a fullscreen GLES2 context current.
 * Exits with a helpful message on failure. */
void tt_kms_init(tt_kms_t *kms);
void tt_kms_swap(tt_kms_t *kms);
void tt_kms_shutdown(tt_kms_t *kms);

#define TT_MAX_INPUT_DEVICES 16

typedef struct tt_input_device_t {
    int fd;
    char path[300];
    bool is_mouse;
    bool is_gamepad;
    /* gamepad state */
    struct input_absinfo abs[ABS_CNT];
    bool has_abs[ABS_CNT];
    float axis[ABS_CNT];            /* normalised -1..1 (sticks) or 0..1 (triggers) */
    bool trigger_down[2];
    int hat_x, hat_y;
    double hat_next_repeat;
    double rstick_next_repeat;
} tt_input_device_t;

typedef struct tt_input_t {
    tt_input_device_t devices[TT_MAX_INPUT_DEVICES];
    int num_devices;
    struct { unsigned long ino; long ctime; } rejected[64];  /* device nodes that are not input we use */
    int num_rejected;
    int screen_width, screen_height;
    double last_scan;
    double last_poll;
    float pointer_residual_x, pointer_residual_y;
    bool grab;
} tt_input_t;

typedef void (*tt_input_callback)(void *user, const struct input_event *event);

void tt_input_init(tt_input_t *input, int screen_width, int screen_height);
/* Reads all pending events and emits translated EV_KEY / EV_REL events. */
void tt_input_poll(tt_input_t *input, tt_input_callback callback, void *user);
void tt_input_shutdown(tt_input_t *input);

#endif
