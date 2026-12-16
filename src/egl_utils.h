/*
The MIT License (MIT)

Copyright (c) 2014 Adam Simpson

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
*/

/*
 * Raspberry Pi / Linux KMS backend.
 * Originally built on Broadcom's dispmanx API; now uses the standard
 * DRM/KMS + GBM + EGL stack through pihpc_kms.c, so it runs on current
 * Raspberry Pi OS releases (vc4/v3d Mesa drivers) without X11 or Wayland.
 */

#ifndef EGL_UTILS_H
#define EGL_UTILS_H

#include <GLES2/gl2.h>
#include <stdbool.h>
#include <stdint.h>
#include <linux/input.h>

#include "pihpc_kms.h"
#include "renderer.h"
#include "controls.h"

typedef struct gl_t {
    uint32_t screen_width;
    uint32_t screen_height;

    pihpc_kms_t kms;
    pihpc_input_t input;

    // Pointer position in pixels, lower-left origin
    int cursor_x;
    int cursor_y;

    void *user_pointer; // mimics GLFW user pointer

    bool window_should_close;
} gl_t;

void init_ogl(gl_t *state, render_t *render_state);
void exit_ogl(gl_t *state);
void swap_ogl(gl_t *state);
void check_user_input(gl_t *state);
void handle_key(gl_t *state, struct input_event *event);
void handle_mouse(gl_t *state, struct input_event *event);
bool window_should_close(gl_t *state);
void pixel_to_gl(gl_t *state, int pixel_x, int pixel_y, float *gl_x, float *gl_y);
void exit_with_selected_program(render_t *render_state, gl_t *gl_state);

#endif
