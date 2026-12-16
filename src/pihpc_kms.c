/* PiHPC KMS platform layer -- see pihpc_kms.h. SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>

#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "pihpc_kms.h"

static double now_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void die(const char *msg)
{
    fprintf(stderr, "pihpc_kms: %s\n", msg);
    exit(EXIT_FAILURE);
}

/* ------------------------------------------------------------------ */
/* Display                                                             */
/* ------------------------------------------------------------------ */

static drmModeConnector *find_connector(int fd, drmModeRes *res)
{
    for (int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[i]);
        if (conn && conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0)
            return conn;
        drmModeFreeConnector(conn);
    }
    return NULL;
}

/* Find a DRM device that can drive a connected display. On a Pi 3 the
 * vc4 display device is usually card0; on a Pi 4/5 card0 may be the
 * render-only v3d device and the display is card1. */
static int open_drm(pihpc_kms_t *kms, drmModeRes **res_out, drmModeConnector **conn_out)
{
    const char *forced = getenv("PIHPC_DRM_DEVICE");
    char path[64];
    for (int i = 0; i < 8; i++) {
        if (forced) {
            if (i > 0)
                break;
            snprintf(path, sizeof(path), "%s", forced);
        } else {
            snprintf(path, sizeof(path), "/dev/dri/card%d", i);
        }
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0)
            continue;
        drmModeRes *res = drmModeGetResources(fd);
        if (!res) {
            close(fd);
            continue;
        }
        drmModeConnector *conn = find_connector(fd, res);
        if (!conn) {
            drmModeFreeResources(res);
            close(fd);
            continue;
        }
        kms->drm_fd = fd;
        *res_out = res;
        *conn_out = conn;
        fprintf(stderr, "pihpc_kms: using %s\n", path);
        return 0;
    }
    return -1;
}

static drmModeModeInfo *pick_mode(drmModeConnector *conn)
{
    const char *want = getenv("PIHPC_MODE");
    unsigned w = 0, h = 0;
    if (want && sscanf(want, "%ux%u", &w, &h) == 2) {
        for (int i = 0; i < conn->count_modes; i++)
            if (conn->modes[i].hdisplay == w && conn->modes[i].vdisplay == h)
                return &conn->modes[i];
        fprintf(stderr, "pihpc_kms: mode %s not available, using preferred\n", want);
    }
    for (int i = 0; i < conn->count_modes; i++)
        if (conn->modes[i].type & DRM_MODE_TYPE_PREFERRED)
            return &conn->modes[i];
    return &conn->modes[0];
}

static uint32_t pick_crtc(int fd, drmModeRes *res, drmModeConnector *conn)
{
    if (conn->encoder_id) {
        drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoder_id);
        if (enc) {
            uint32_t crtc = enc->crtc_id;
            drmModeFreeEncoder(enc);
            if (crtc)
                return crtc;
        }
    }
    for (int e = 0; e < conn->count_encoders; e++) {
        drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoders[e]);
        if (!enc)
            continue;
        for (int c = 0; c < res->count_crtcs; c++) {
            if (enc->possible_crtcs & (1u << c)) {
                drmModeFreeEncoder(enc);
                return res->crtcs[c];
            }
        }
        drmModeFreeEncoder(enc);
    }
    return 0;
}

static void destroy_fb(struct gbm_bo *bo, void *data)
{
    int fd = gbm_device_get_fd(gbm_bo_get_device(bo));
    uint32_t fb = (uint32_t)(uintptr_t)data;
    if (fb)
        drmModeRmFB(fd, fb);
}

static uint32_t fb_for_bo(pihpc_kms_t *kms, struct gbm_bo *bo)
{
    uint32_t fb = (uint32_t)(uintptr_t)gbm_bo_get_user_data(bo);
    if (fb)
        return fb;
    uint32_t handle = gbm_bo_get_handle(bo).u32;
    uint32_t stride = gbm_bo_get_stride(bo);
    if (drmModeAddFB(kms->drm_fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo),
                     24, 32, stride, handle, &fb))
        die("drmModeAddFB failed");
    gbm_bo_set_user_data(bo, (void *)(uintptr_t)fb, destroy_fb);
    return fb;
}

void pihpc_kms_init(pihpc_kms_t *kms)
{
    memset(kms, 0, sizeof(*kms));
    kms->drm_fd = -1;

    drmModeRes *res = NULL;
    drmModeConnector *conn = NULL;
    if (open_drm(kms, &res, &conn) != 0)
        die("no DRM device with a connected display found.\n"
            "  Is a monitor plugged in, is dtoverlay=vc4-kms-v3d set in config.txt,\n"
            "  and is this user in the 'video' and 'render' groups?");

    static drmModeModeInfo mode;
    mode = *pick_mode(conn);
    kms->mode = &mode;
    kms->width = mode.hdisplay;
    kms->height = mode.vdisplay;
    kms->connector_id = conn->connector_id;
    kms->crtc_id = pick_crtc(kms->drm_fd, res, conn);
    if (!kms->crtc_id)
        die("no usable CRTC for connector");
    kms->saved_crtc = drmModeGetCrtc(kms->drm_fd, kms->crtc_id);
    drmModeFreeConnector(conn);
    drmModeFreeResources(res);
    fprintf(stderr, "pihpc_kms: mode %ux%u@%u\n", kms->width, kms->height, mode.vrefresh);

    kms->gbm = gbm_create_device(kms->drm_fd);
    if (!kms->gbm)
        die("gbm_create_device failed");
    kms->gbm_surface = gbm_surface_create(kms->gbm, kms->width, kms->height,
                                          GBM_FORMAT_XRGB8888,
                                          GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    if (!kms->gbm_surface)
        die("gbm_surface_create failed");

    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (get_platform_display)
        kms->display = get_platform_display(EGL_PLATFORM_GBM_KHR, kms->gbm, NULL);
    else
        kms->display = eglGetDisplay((EGLNativeDisplayType)kms->gbm);
    if (kms->display == EGL_NO_DISPLAY || !eglInitialize(kms->display, NULL, NULL))
        die("EGL initialisation failed");
    if (!eglBindAPI(EGL_OPENGL_ES_API))
        die("eglBindAPI(EGL_OPENGL_ES_API) failed");

    static const EGLint config_attribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 0,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE
    };
    EGLint count = 0;
    eglChooseConfig(kms->display, config_attribs, NULL, 0, &count);
    if (count <= 0)
        die("no EGL configs");
    EGLConfig *configs = calloc(count, sizeof(EGLConfig));
    eglChooseConfig(kms->display, config_attribs, configs, count, &count);
    EGLConfig config = NULL;
    for (int i = 0; i < count; i++) {
        EGLint visual;
        if (eglGetConfigAttrib(kms->display, configs[i], EGL_NATIVE_VISUAL_ID, &visual) &&
            visual == GBM_FORMAT_XRGB8888) {
            config = configs[i];
            break;
        }
    }
    free(configs);
    if (!config)
        die("no EGL config matching GBM_FORMAT_XRGB8888");

    static const EGLint context_attribs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    kms->context = eglCreateContext(kms->display, config, EGL_NO_CONTEXT, context_attribs);
    if (kms->context == EGL_NO_CONTEXT)
        die("eglCreateContext failed");
    kms->surface = eglCreateWindowSurface(kms->display, config,
                                          (EGLNativeWindowType)kms->gbm_surface, NULL);
    if (kms->surface == EGL_NO_SURFACE)
        die("eglCreateWindowSurface failed");
    if (!eglMakeCurrent(kms->display, kms->surface, kms->surface, kms->context))
        die("eglMakeCurrent failed");
}

static void page_flip_handler(int fd, unsigned int frame, unsigned int sec,
                              unsigned int usec, void *data)
{
    (void)fd; (void)frame; (void)sec; (void)usec;
    pihpc_kms_t *kms = data;
    kms->flip_pending = 0;
    if (kms->retiring_bo) {
        gbm_surface_release_buffer(kms->gbm_surface, kms->retiring_bo);
        kms->retiring_bo = NULL;
    }
}

/* Wait (bounded) for an outstanding page flip to complete. */
static void wait_flip(pihpc_kms_t *kms, int timeout_ms)
{
    drmEventContext ev = { .version = 2, .page_flip_handler = page_flip_handler };
    while (kms->flip_pending && timeout_ms > 0) {
        struct pollfd pfd = { .fd = kms->drm_fd, .events = POLLIN };
        if (poll(&pfd, 1, 50) > 0)
            drmHandleEvent(kms->drm_fd, &ev);
        timeout_ms -= 50;
    }
}

void pihpc_kms_swap(pihpc_kms_t *kms)
{
    eglSwapBuffers(kms->display, kms->surface);
    struct gbm_bo *bo = gbm_surface_lock_front_buffer(kms->gbm_surface);
    if (!bo)
        die("gbm_surface_lock_front_buffer failed");
    uint32_t fb = fb_for_bo(kms, bo);

    if (!kms->crtc_set) {
        if (drmModeSetCrtc(kms->drm_fd, kms->crtc_id, fb, 0, 0, &kms->connector_id, 1,
                           (drmModeModeInfo *)kms->mode)) {
            fprintf(stderr, "pihpc_kms: drmModeSetCrtc failed: %s\n", strerror(errno));
            die("could not take over the display. Another program (a desktop session?)\n"
                "  probably owns it: stop it, or build with PLATFORM=glfw to run in a window.");
        }
        kms->crtc_set = true;
        if (kms->previous_bo)
            gbm_surface_release_buffer(kms->gbm_surface, kms->previous_bo);
        kms->previous_bo = bo;
        return;
    }

    /* A buffer may only go back to GBM once the flip that replaced it on
     * screen has completed, so it is released from the flip handler. */
    wait_flip(kms, 1000);
    if (kms->flip_pending) {
        /* display stalled (unplugged? DPMS?): drop this frame */
        gbm_surface_release_buffer(kms->gbm_surface, bo);
        return;
    }
    if (drmModePageFlip(kms->drm_fd, kms->crtc_id, fb, DRM_MODE_PAGE_FLIP_EVENT, kms) != 0) {
        gbm_surface_release_buffer(kms->gbm_surface, bo);
        return;
    }
    kms->flip_pending = 1;
    kms->retiring_bo = kms->previous_bo;
    kms->previous_bo = bo;
    wait_flip(kms, 100); /* usually completes at the next vblank */
}

void pihpc_kms_shutdown(pihpc_kms_t *kms)
{
    if (kms->drm_fd >= 0)
        wait_flip(kms, 1000);
    if (kms->saved_crtc) {
        drmModeCrtc *c = kms->saved_crtc;
        drmModeSetCrtc(kms->drm_fd, c->crtc_id, c->buffer_id, c->x, c->y,
                       &kms->connector_id, 1, &c->mode);
        drmModeFreeCrtc(c);
        kms->saved_crtc = NULL;
    }
    /* buffers go back to the surface before EGL and GBM are torn down */
    if (kms->retiring_bo)
        gbm_surface_release_buffer(kms->gbm_surface, kms->retiring_bo);
    if (kms->previous_bo)
        gbm_surface_release_buffer(kms->gbm_surface, kms->previous_bo);
    kms->retiring_bo = kms->previous_bo = NULL;
    if (kms->display != EGL_NO_DISPLAY) {
        eglMakeCurrent(kms->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (kms->surface != EGL_NO_SURFACE)
            eglDestroySurface(kms->display, kms->surface);
        if (kms->context != EGL_NO_CONTEXT)
            eglDestroyContext(kms->display, kms->context);
        eglTerminate(kms->display);
    }
    if (kms->gbm_surface)
        gbm_surface_destroy(kms->gbm_surface);
    if (kms->gbm)
        gbm_device_destroy(kms->gbm);
    if (kms->drm_fd >= 0)
        close(kms->drm_fd);
    kms->drm_fd = -1;
}

/* ------------------------------------------------------------------ */
/* Input                                                               */
/* ------------------------------------------------------------------ */

#define BITS_PER_LONG (sizeof(long) * 8)
#define NLONGS(x) (((x) + BITS_PER_LONG - 1) / BITS_PER_LONG)
static int test_bit(const unsigned long *bits, int bit)
{
    return (bits[bit / BITS_PER_LONG] >> (bit % BITS_PER_LONG)) & 1;
}

static const float STICK_DEADZONE = 0.2f;
static const double DPAD_REPEAT = 0.15;    /* seconds, as the old xboxdrv autofire */
static const double RSTICK_REPEAT = 0.12;

static void emit(pihpc_input_callback cb, void *user, int type, int code, int value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;
    cb(user, &ev);
}

static void open_device(pihpc_input_t *in, const char *path)
{
    if (in->num_devices >= PIHPC_MAX_INPUT_DEVICES)
        return;
    for (int i = 0; i < in->num_devices; i++)
        if (strcmp(in->devices[i].path, path) == 0)
            return;

    /* Remember nodes that are not useful input so they are not re-opened
     * every scan; a hot-plugged device gets a fresh node (new inode/ctime). */
    struct stat st;
    if (stat(path, &st) != 0)
        return;
    for (int i = 0; i < in->num_rejected; i++)
        if (in->rejected[i].ino == (unsigned long)st.st_ino && in->rejected[i].ctime == (long)st.st_ctime)
            return;

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return;

    unsigned long evbits[NLONGS(EV_CNT)] = {0};
    unsigned long keybits[NLONGS(KEY_CNT)] = {0};
    unsigned long relbits[NLONGS(REL_CNT)] = {0};
    unsigned long absbits[NLONGS(ABS_CNT)] = {0};
    ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits);
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
    ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relbits)), relbits);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits);

    bool is_keyboard = test_bit(evbits, EV_KEY) && test_bit(keybits, KEY_A) && test_bit(keybits, KEY_ESC);
    bool is_mouse = test_bit(evbits, EV_REL) && test_bit(relbits, REL_X) && test_bit(relbits, REL_Y);
    bool is_gamepad = test_bit(evbits, EV_KEY) && test_bit(keybits, BTN_SOUTH);

    if (!is_keyboard && !is_mouse && !is_gamepad) {
        close(fd);
        int slot = in->num_rejected < 64 ? in->num_rejected++ : 63;
        in->rejected[slot].ino = (unsigned long)st.st_ino;
        in->rejected[slot].ctime = (long)st.st_ctime;
        return;
    }

    pihpc_input_device_t *d = &in->devices[in->num_devices++];
    memset(d, 0, sizeof(*d));
    d->fd = fd;
    snprintf(d->path, sizeof(d->path), "%s", path);
    d->is_mouse = is_mouse;
    d->is_gamepad = is_gamepad;
    if (is_gamepad) {
        for (int a = 0; a < ABS_CNT; a++) {
            if (test_bit(absbits, a) && ioctl(fd, EVIOCGABS(a), &d->abs[a]) == 0)
                d->has_abs[a] = true;
        }
    }
    if (in->grab)
        ioctl(fd, EVIOCGRAB, 1);

    char name[128] = "?";
    ioctl(fd, EVIOCGNAME(sizeof(name)), name);
    fprintf(stderr, "pihpc_input: %s: %s (%s%s%s)\n", path, name,
            is_keyboard ? "keyboard " : "", is_mouse ? "mouse " : "",
            is_gamepad ? "gamepad" : "");
}

static void close_device(pihpc_input_t *in, int index)
{
    close(in->devices[index].fd);
    in->devices[index] = in->devices[in->num_devices - 1];
    in->num_devices--;
}

static void scan_devices(pihpc_input_t *in)
{
    DIR *dir = opendir("/dev/input");
    if (!dir)
        return;
    struct dirent *ent;
    while ((ent = readdir(dir))) {
        if (strncmp(ent->d_name, "event", 5) != 0)
            continue;
        char path[300];
        snprintf(path, sizeof(path), "/dev/input/%s", ent->d_name);
        open_device(in, path);
    }
    closedir(dir);
}

void pihpc_input_init(pihpc_input_t *in, int screen_width, int screen_height)
{
    memset(in, 0, sizeof(*in));
    in->screen_width = screen_width;
    in->screen_height = screen_height;
    in->grab = getenv("PIHPC_INPUT_NOGRAB") == NULL;
    in->last_poll = now_seconds();
    scan_devices(in);
    in->last_scan = in->last_poll;
    if (in->num_devices == 0)
        fprintf(stderr, "pihpc_input: no input devices yet (is this user in the 'input' group?)\n");
}

void pihpc_input_shutdown(pihpc_input_t *in)
{
    while (in->num_devices > 0)
        close_device(in, 0);
}

static float normalise_stick(const struct input_absinfo *info, int value)
{
    float centre = 0.5f * (info->minimum + info->maximum);
    float half = 0.5f * (info->maximum - info->minimum);
    if (half <= 0)
        return 0;
    float v = (value - centre) / half;
    if (fabsf(v) < STICK_DEADZONE)
        return 0;
    /* rescale so motion starts smoothly at the edge of the deadzone */
    float s = (fabsf(v) - STICK_DEADZONE) / (1.0f - STICK_DEADZONE);
    if (s > 1)
        s = 1;
    return v < 0 ? -s : s;
}

static float normalise_trigger(const struct input_absinfo *info, int value)
{
    float range = info->maximum - info->minimum;
    return range > 0 ? (value - info->minimum) / range : 0;
}

static int gamepad_key(int code)
{
    switch (code) {
    case BTN_SOUTH:      return KEY_A;
    case BTN_EAST:       return KEY_B;
    case BTN_X:          return KEY_X;  /* xpad reports the X button as BTN_X */
    case BTN_Y:          return KEY_Y;
    case BTN_TL:         return KEY_PAGEDOWN;
    case BTN_TR:         return KEY_PAGEUP;
    case BTN_TL2:        return KEY_L;
    case BTN_TR2:        return BTN_FORWARD;
    case BTN_SELECT:     return KEY_TAB;
    case BTN_MODE:       return KEY_TAB;
    case BTN_START:      return KEY_ESC;
    case BTN_DPAD_UP:    return KEY_UP;
    case BTN_DPAD_DOWN:  return KEY_DOWN;
    case BTN_DPAD_LEFT:  return KEY_LEFT;
    case BTN_DPAD_RIGHT: return KEY_RIGHT;
    default:             return -1;
    }
}

static void handle_gamepad_abs(pihpc_input_device_t *d, const struct input_event *ev,
                               pihpc_input_callback cb, void *user, double now)
{
    if (ev->code >= ABS_CNT || !d->has_abs[ev->code])
        return;
    const struct input_absinfo *info = &d->abs[ev->code];
    switch (ev->code) {
    case ABS_X: case ABS_Y: case ABS_RX: case ABS_RY:
        d->axis[ev->code] = normalise_stick(info, ev->value);
        if ((ev->code == ABS_RX || ev->code == ABS_RY) && d->axis[ev->code] != 0 &&
            d->rstick_next_repeat < now)
            d->rstick_next_repeat = now; /* fire immediately on first deflection */
        break;
    case ABS_Z: case ABS_RZ: {
        int idx = ev->code == ABS_Z ? 0 : 1;
        float t = normalise_trigger(info, ev->value);
        if (!d->trigger_down[idx] && t > 0.5f) {
            d->trigger_down[idx] = true;
            emit(cb, user, EV_KEY, idx ? BTN_FORWARD : KEY_L, 1);
        } else if (d->trigger_down[idx] && t < 0.3f) {
            d->trigger_down[idx] = false;
            emit(cb, user, EV_KEY, idx ? BTN_FORWARD : KEY_L, 0);
        }
        break;
    }
    case ABS_HAT0X: case ABS_HAT0Y: {
        int *hat = ev->code == ABS_HAT0X ? &d->hat_x : &d->hat_y;
        int old = *hat;
        int val = ev->value > 0 ? 1 : (ev->value < 0 ? -1 : 0);
        if (val == old)
            break;
        int neg = ev->code == ABS_HAT0X ? KEY_LEFT : KEY_UP;
        int pos = ev->code == ABS_HAT0X ? KEY_RIGHT : KEY_DOWN;
        if (old)
            emit(cb, user, EV_KEY, old < 0 ? neg : pos, 0);
        if (val)
            emit(cb, user, EV_KEY, val < 0 ? neg : pos, 1);
        *hat = val;
        d->hat_next_repeat = now + DPAD_REPEAT;
        break;
    }
    }
}

/* Continuous effects of held sticks / d-pad, applied once per poll. */
static void apply_gamepad_motion(pihpc_input_t *in, pihpc_input_device_t *d,
                                 pihpc_input_callback cb, void *user, double now, double dt)
{
    float lx = d->axis[ABS_X], ly = d->axis[ABS_Y];
    if (lx != 0 || ly != 0) {
        /* full deflection crosses the screen width in ~0.8s; squared for precision */
        float speed = in->screen_width * 1.25f;
        in->pointer_residual_x += lx * fabsf(lx) * speed * dt;
        in->pointer_residual_y += -ly * fabsf(ly) * speed * dt; /* stick up = +y */
        int dx = (int)in->pointer_residual_x, dy = (int)in->pointer_residual_y;
        in->pointer_residual_x -= dx;
        in->pointer_residual_y -= dy;
        if (dx)
            emit(cb, user, EV_REL, REL_X, dx);
        if (dy)
            emit(cb, user, EV_REL, REL_Y, dy);
    }

    float rx = d->axis[ABS_RX], ry = d->axis[ABS_RY];
    if ((rx != 0 || ry != 0) && now >= d->rstick_next_repeat) {
        if (fabsf(ry) >= fabsf(rx))
            emit(cb, user, EV_REL, REL_WHEEL, ry < 0 ? 1 : -1);
        else
            emit(cb, user, EV_REL, REL_HWHEEL, rx > 0 ? 1 : -1);
        d->rstick_next_repeat = now + RSTICK_REPEAT;
    }

    if ((d->hat_x || d->hat_y) && now >= d->hat_next_repeat) {
        if (d->hat_x)
            emit(cb, user, EV_KEY, d->hat_x < 0 ? KEY_LEFT : KEY_RIGHT, 1);
        if (d->hat_y)
            emit(cb, user, EV_KEY, d->hat_y < 0 ? KEY_UP : KEY_DOWN, 1);
        d->hat_next_repeat = now + DPAD_REPEAT;
    }
}

void pihpc_input_poll(pihpc_input_t *in, pihpc_input_callback cb, void *user)
{
    double now = now_seconds();
    double dt = now - in->last_poll;
    if (dt > 0.1)
        dt = 0.1;
    in->last_poll = now;

    if (now - in->last_scan > 2.0) {   /* pick up hot-plugged devices */
        scan_devices(in);
        in->last_scan = now;
    }

    for (int i = 0; i < in->num_devices; i++) {
        pihpc_input_device_t *d = &in->devices[i];
        struct input_event events[32];
        for (;;) {
            ssize_t bytes = read(d->fd, events, sizeof(events));
            if (bytes < 0) {
                if (errno == ENODEV) {      /* unplugged */
                    fprintf(stderr, "pihpc_input: %s removed\n", d->path);
                    close_device(in, i);
                    i--;
                }
                break;
            }
            int n = bytes / sizeof(struct input_event);
            for (int e = 0; e < n; e++) {
                struct input_event *ev = &events[e];
                if (ev->type == EV_KEY && ev->value != 2) {
                    int mapped = d->is_gamepad ? gamepad_key(ev->code) : -1;
                    emit(cb, user, EV_KEY, mapped >= 0 ? mapped : ev->code, ev->value);
                    if (d->is_gamepad && ev->value == 1 &&
                        (mapped == KEY_UP || mapped == KEY_DOWN ||
                         mapped == KEY_LEFT || mapped == KEY_RIGHT)) {
                        /* digital d-pad buttons: treat like the hat for repeat */
                        d->hat_x = mapped == KEY_LEFT ? -1 : mapped == KEY_RIGHT ? 1 : d->hat_x;
                        d->hat_y = mapped == KEY_UP ? -1 : mapped == KEY_DOWN ? 1 : d->hat_y;
                        d->hat_next_repeat = now + DPAD_REPEAT;
                    } else if (d->is_gamepad && ev->value == 0) {
                        if (mapped == KEY_LEFT || mapped == KEY_RIGHT) d->hat_x = 0;
                        if (mapped == KEY_UP || mapped == KEY_DOWN) d->hat_y = 0;
                    }
                } else if (ev->type == EV_REL && d->is_mouse) {
                    int value = ev->code == REL_Y ? -ev->value : ev->value;
                    emit(cb, user, EV_REL, ev->code, value);
                } else if (ev->type == EV_ABS && d->is_gamepad) {
                    handle_gamepad_abs(d, ev, cb, user, now);
                }
            }
            if (bytes < (ssize_t)sizeof(events))
                break;
        }
    }

    for (int i = 0; i < in->num_devices; i++)
        if (in->devices[i].is_gamepad)
            apply_gamepad_motion(in, &in->devices[i], cb, user, now, dt);
}
