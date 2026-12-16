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

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "egl_utils.h"
#include "renderer.h"
#include "controls.h"
#include "exit_menu_gl.h"

bool window_should_close(gl_t *state)
{
    return state->window_should_close;
}

// Description: Sets the display, OpenGL|ES context and input devices
void init_ogl(gl_t *state, render_t *render_state)
{
    memset(state, 0, sizeof(gl_t));
    state->window_should_close = false;

    // Set a user pointer up
    state->user_pointer = render_state;

    pihpc_kms_init(&state->kms);
    state->screen_width = state->kms.width;
    state->screen_height = state->kms.height;
    glViewport(0, 0, state->screen_width, state->screen_height);

    state->cursor_x = state->screen_width / 2;
    state->cursor_y = state->screen_height / 2;

    pihpc_input_init(&state->input, state->screen_width, state->screen_height);
}

void swap_ogl(gl_t *state)
{
    pihpc_kms_swap(&state->kms);
}

void exit_ogl(gl_t *state)
{
    // clear screen
    glClear(GL_COLOR_BUFFER_BIT);
    pihpc_kms_swap(&state->kms);

    pihpc_input_shutdown(&state->input);
    pihpc_kms_shutdown(&state->kms);

    printf("close\n");
}

void handle_key(gl_t *state, struct input_event *event)
{
    // Get render_state from gl_state
    render_t *render_state = (render_t*)state->user_pointer;

    // Recognize single key press events
    if(event->value == 1 && event->code > 0)
    {
        switch(event->code)
        {
            case KEY_RIGHT:
                increase_parameter(render_state);
                break;
            case KEY_LEFT:
                decrease_parameter(render_state);
                break;
            case KEY_UP:
                move_parameter_up(render_state);
                break;
            case KEY_DOWN:
                move_parameter_down(render_state);
                break;
            case KEY_PAGEUP:
                add_partition(render_state);
                break;
            case KEY_PAGEDOWN:
                remove_partition(render_state);
                break;
            case KEY_X:
                set_fluid_x(render_state);
                break;
            case KEY_Y:
                set_fluid_y(render_state);
                break;
            case KEY_A:
                if(render_state->quit_mode)
                    exit_with_selected_program(render_state, state);
                set_fluid_a(render_state);
                break;
            case KEY_B:
                set_fluid_b(render_state);
                break;
            case KEY_L:
                toggle_liquid(render_state);
                break;
            case BTN_BACK:
                toggle_dividers(render_state);
                break;
            case BTN_FORWARD:
                toggle_dividers(render_state);
                break;
            case KEY_ESC:
                toggle_pause(render_state);
                break;
            case KEY_TAB:
                toggle_quit_mode(render_state);
                break;
        }
    }
}

// Handle pointer movement. pihpc_input reports REL_Y positive upwards.
void handle_mouse(gl_t *state, struct input_event *event)
{
    // Get render_state from gl_state
    render_t *render_state = (render_t*)state->user_pointer;
    float ogl_x, ogl_y;

    switch(event->code)
    {
        case REL_X:
        case REL_Y:
            if(event->code == REL_X)
                state->cursor_x += event->value;
            else
                state->cursor_y += event->value;
            // Make sure not to go out of bounds
            if(state->cursor_x < 0) state->cursor_x = 0;
            if(state->cursor_x > (int)state->screen_width) state->cursor_x = state->screen_width;
            if(state->cursor_y < 0) state->cursor_y = 0;
            if(state->cursor_y > (int)state->screen_height) state->cursor_y = state->screen_height;
            // convert to OpenGL screen coordinates from pixels
            pixel_to_gl(state, state->cursor_x, state->cursor_y, &ogl_x, &ogl_y);
            set_mover_gl_center(render_state, ogl_x, ogl_y);
            break;
        case REL_WHEEL:
            if(event->value > 0)
                increase_mover_height(render_state);
            else if(event->value < 0)
                decrease_mover_height(render_state);
            break;
        case REL_HWHEEL:
            if(event->value > 0)
                increase_mover_width(render_state);
            else if(event->value < 0)
                decrease_mover_width(render_state);
            break;
    }
}

static void input_callback(void *user, const struct input_event *event)
{
    gl_t *state = (gl_t*)user;
    render_t *render_state = (render_t*)state->user_pointer;

    // Let renderer know of activity
    set_activity_time(render_state);

    struct input_event ev = *event;
    if(ev.type == EV_KEY)
        handle_key(state, &ev);
    else if(ev.type == EV_REL)
        handle_mouse(state, &ev);
}

void check_user_input(gl_t *state)
{
    pihpc_input_poll(&state->input, input_callback, state);
}

// Convert pixel coordinates, lower left origin, to gl coordinates, center origin
void pixel_to_gl(gl_t *state, int pixel_x, int pixel_y, float *gl_x, float *gl_y)
{
    float half_x = state->screen_width/2.0;
    float half_y = state->screen_height/2.0;
    *gl_x = pixel_x/half_x - 1.0;
    *gl_y = pixel_y/half_y - 1.0;
}

// Exit and set return value for specific program if one selected
void exit_with_selected_program(render_t *render_state, gl_t *gl_state)
{
    if(render_state->exit_menu_state->mandelbrot_state->selected) {
        gl_state->window_should_close = true;
        render_state->return_value = 10;
    }
    else if (render_state->exit_menu_state->sph_state->selected) {
	gl_state->window_should_close = true;
        render_state->return_value = 20;
    }
    else if (render_state->exit_menu_state->terminal_state->selected) {
        gl_state->window_should_close = true;
        render_state->return_value = 0;
    }
}

