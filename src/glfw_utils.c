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
#include <assert.h>
#include <string.h>

#include "glfw_utils.h"
#include "renderer.h"
#include "controls.h"
#include "exit_menu_gl.h"

#define WINDOW_TITLE "SPH"

static float screen_scale = 1;
static void glfw_handle_key(GLFWwindow* window, int key);

// Gamepad buttons mapped to the keyboard controls (same layout as the
// Raspberry Pi KMS build and the original Tiny Titan xboxdrv config)
static const int gamepad_key_map[GLFW_GAMEPAD_BUTTON_LAST+1] = {
    [GLFW_GAMEPAD_BUTTON_A] = GLFW_KEY_A,
    [GLFW_GAMEPAD_BUTTON_B] = GLFW_KEY_B,
    [GLFW_GAMEPAD_BUTTON_X] = GLFW_KEY_X,
    [GLFW_GAMEPAD_BUTTON_Y] = GLFW_KEY_Y,
    [GLFW_GAMEPAD_BUTTON_LEFT_BUMPER] = GLFW_KEY_PAGE_DOWN,
    [GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER] = GLFW_KEY_PAGE_UP,
    [GLFW_GAMEPAD_BUTTON_BACK] = GLFW_KEY_TAB,
    [GLFW_GAMEPAD_BUTTON_GUIDE] = GLFW_KEY_TAB,
    [GLFW_GAMEPAD_BUTTON_START] = GLFW_KEY_P,
    [GLFW_GAMEPAD_BUTTON_LEFT_THUMB] = 0,
    [GLFW_GAMEPAD_BUTTON_RIGHT_THUMB] = 0,
    [GLFW_GAMEPAD_BUTTON_DPAD_UP] = GLFW_KEY_UP,
    [GLFW_GAMEPAD_BUTTON_DPAD_RIGHT] = GLFW_KEY_RIGHT,
    [GLFW_GAMEPAD_BUTTON_DPAD_DOWN] = GLFW_KEY_DOWN,
    [GLFW_GAMEPAD_BUTTON_DPAD_LEFT] = GLFW_KEY_LEFT,
};

static float stick(float v)
{
    const float dead = 0.2f;
    if(v > -dead && v < dead) return 0.0f;
    float s = (v < 0 ? -v : v) - dead;
    s /= (1.0f - dead);
    return v < 0 ? -s*s : s*s;
}

static void poll_gamepads(gl_t *state)
{
    render_t *render_state = glfwGetWindowUserPointer(state->window);
    double now = glfwGetTime();
    double dt = now - state->last_poll;
    if(dt > 0.1) dt = 0.1;
    state->last_poll = now;

    for(int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; jid++) {
        GLFWgamepadstate pad;
        if(!glfwJoystickIsGamepad(jid) || !glfwGetGamepadState(jid, &pad))
            continue;

        bool any_dpad = false;
        for(int b = 0; b <= GLFW_GAMEPAD_BUTTON_LAST; b++) {
            int key = gamepad_key_map[b];
            bool dpad = b >= GLFW_GAMEPAD_BUTTON_DPAD_UP && b <= GLFW_GAMEPAD_BUTTON_DPAD_LEFT;
            if(pad.buttons[b] && dpad)
                any_dpad = true;
            if(key && pad.buttons[b] && !state->gamepad_buttons[jid][b]) {
                glfw_handle_key(state->window, key);
                if(dpad)
                    state->next_repeat[jid] = now + 0.3;
            }
            else if(key && dpad && pad.buttons[b] && now >= state->next_repeat[jid]) {
                glfw_handle_key(state->window, key);
                state->next_repeat[jid] = now + 0.15;
            }
            state->gamepad_buttons[jid][b] = pad.buttons[b];
        }
        (void)any_dpad;

        // Triggers: left toggles liquid, right toggles dividers
        int trig_axes[2] = {GLFW_GAMEPAD_AXIS_LEFT_TRIGGER, GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER};
        int trig_keys[2] = {GLFW_KEY_L, GLFW_KEY_D};
        for(int t = 0; t < 2; t++) {
            float v = pad.axes[trig_axes[t]];
            if(!state->gamepad_triggers[jid][t] && v > 0.0f) {
                state->gamepad_triggers[jid][t] = true;
                glfw_handle_key(state->window, trig_keys[t]);
            } else if(state->gamepad_triggers[jid][t] && v < -0.4f) {
                state->gamepad_triggers[jid][t] = false;
            }
        }

        // Left stick moves the mover / menu cursor
        float lx = stick(pad.axes[GLFW_GAMEPAD_AXIS_LEFT_X]);
        float ly = stick(pad.axes[GLFW_GAMEPAD_AXIS_LEFT_Y]);
        if(lx != 0.0f || ly != 0.0f) {
            set_activity_time(render_state);
            state->cursor_x += lx * 2.5f * dt;
            state->cursor_y -= ly * 2.5f * dt;
            if(state->cursor_x < -1.0f) state->cursor_x = -1.0f;
            if(state->cursor_x >  1.0f) state->cursor_x =  1.0f;
            if(state->cursor_y < -1.0f) state->cursor_y = -1.0f;
            if(state->cursor_y >  1.0f) state->cursor_y =  1.0f;
            set_mover_gl_center(render_state, state->cursor_x, state->cursor_y);
        }

        // Right stick resizes the mover
        float rx = stick(pad.axes[GLFW_GAMEPAD_AXIS_RIGHT_X]);
        float ry = stick(pad.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y]);
        static double next_resize = 0.0;
        if((rx != 0.0f || ry != 0.0f) && now >= next_resize) {
            set_activity_time(render_state);
            if(ry < 0.0f) increase_mover_height(render_state);
            if(ry > 0.0f) decrease_mover_height(render_state);
            if(rx > 0.0f) increase_mover_width(render_state);
            if(rx < 0.0f) decrease_mover_width(render_state);
            next_resize = now + 0.12;
        }
    }
}

void check_user_input(gl_t *state)
{
    // Poll GLFW for key press or mouse input
    glfwPollEvents();
    poll_gamepads(state);
}

void error_callback(int error, const char* description)
{
    fputs(description, stderr);
}


bool window_should_close(gl_t *state)
{
    if(glfwWindowShouldClose(state->window))
	    return true;
    else
	    return false;
}

static void glfw_handle_key(GLFWwindow* window, int key)
{
    // Get render_state from GLFW user pointer
    render_t *render_state = glfwGetWindowUserPointer(window);

    {
        // Let renderer know of activity
        set_activity_time(render_state);

        switch(key)
        { 
            case GLFW_KEY_ESCAPE:
                #ifdef EXIT_SIMPLE
                exit_now(render_state, window);
                #else
                toggle_quit_mode(render_state);
                #endif        
	        break;
            case GLFW_KEY_RIGHT:
                increase_parameter(render_state);
                break;
            case GLFW_KEY_LEFT:
                decrease_parameter(render_state);
                break;
            case GLFW_KEY_UP:
                move_parameter_up(render_state);
                break;
            case GLFW_KEY_DOWN:
                move_parameter_down(render_state);
                break;
            case GLFW_KEY_TAB:
                toggle_quit_mode(render_state);
                break;
            case GLFW_KEY_LEFT_BRACKET:
            case GLFW_KEY_PAGE_DOWN:
                remove_partition(render_state);
                break;
            case GLFW_KEY_RIGHT_BRACKET:
            case GLFW_KEY_PAGE_UP:
                add_partition(render_state);
                break;
            case GLFW_KEY_X:
                set_fluid_x(render_state);
                break;
            case GLFW_KEY_Y:
                set_fluid_y(render_state);
                break;
            case GLFW_KEY_A:
                if(render_state->quit_mode)
                    exit_with_selected_program(render_state, window);
                set_fluid_a(render_state);
                break;
            case GLFW_KEY_B:
                set_fluid_b(render_state);
                break;
            case GLFW_KEY_D:
                toggle_dividers(render_state);
                break;
            case GLFW_KEY_P:
                toggle_pause(render_state);
                break;
            case GLFW_KEY_L:
                toggle_liquid(render_state);
                break;
        }
    }
}

static void key_callback(GLFWwindow* window, int key, int scancode, int action, int mods)
{
    if(action == GLFW_PRESS || action == GLFW_REPEAT)
        glfw_handle_key(window, key);
}

static void mouse_callback(GLFWwindow* window, double xpos, double ypos)
{
    // Get render_state from GLFW user pointer
    render_t *render_state = glfwGetWindowUserPointer(window);

    // Let renderer know of activity
    set_activity_time(render_state);

    float new_x, new_y;
    new_y = (render_state->screen_height*screen_scale - ypos); // Flip y = 0
    new_y = new_y/(0.5*render_state->screen_height*screen_scale) - 1.0;
    new_x = xpos/(0.5*render_state->screen_width*screen_scale) - 1.0;

    set_mover_gl_center(render_state, new_x, new_y);
}

// scroll wheel callback
void wheel_callback(GLFWwindow* window, double x, double y)
{
    // Get render_state from GLFW user pointer
    render_t *render_state = glfwGetWindowUserPointer(window);

    // Let renderer know of activity
    set_activity_time(render_state);    

    // Call increase/decrease mover calls
    if(y > 0.0)
	    increase_mover_height(render_state);
    else if(y < 0.0)
	    decrease_mover_height(render_state);
    if(x > 0.0)
        increase_mover_width(render_state);
    else if(x < 0.0)
        decrease_mover_width(render_state);
}

// Description: Sets the display, OpenGL context and screen stuff
void init_ogl(gl_t *state, render_t *render_state)
{
    // Set error callback
    glfwSetErrorCallback(error_callback);

    // Initialize GLFW
    if(!glfwInit())
        exit(EXIT_FAILURE);

    // Create window
#if defined(GLES)
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#else
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#endif

    glfwWindowHint(GLFW_RESIZABLE, GL_FALSE);

    // Full screen by default; PIHPC_WINDOWED=1 (1280x720) or PIHPC_WINDOWED=WxH for a window
    const char *windowed = getenv("PIHPC_WINDOWED");
    if(windowed && windowed[0] && strcmp(windowed, "0") != 0) {
        int w = 1280, h = 720, pw, ph;
        if(sscanf(windowed, "%dx%d", &pw, &ph) == 2 && pw > 0 && ph > 0) {
            w = pw;
            h = ph;
        }
        state->window = glfwCreateWindow(w, h, WINDOW_TITLE, NULL, NULL);
    } else {
        const GLFWvidmode *mode = glfwGetVideoMode(glfwGetPrimaryMonitor());
        state->window = glfwCreateWindow(mode->width, mode->height, WINDOW_TITLE, glfwGetPrimaryMonitor(), NULL);
    }
    if(!state->window) {
        fprintf(stderr, "Failed to create a window/OpenGL context\n");
        exit(EXIT_FAILURE);
    }

    // Set current context to window
    glfwMakeContextCurrent(state->window);

    int window_width, window_height;
    glfwGetWindowSize(state->window, &window_width, &window_height);
    glfwGetFramebufferSize(state->window, &state->screen_width, &state->screen_height);
    glViewport(0, 0, state->screen_width, state->screen_height);

    // Retina screens don't have a 1 to 1 ratio
    screen_scale = window_width / (float)state->screen_width;

#if !defined(GLES) && !defined(__APPLE__)
    // Initialize GLEW
    glewExperimental = GL_TRUE;
    glewInit();
#endif

    // Set key callback
    glfwSetKeyCallback(state->window, key_callback);

    // Set mouse cursor callback
    glfwSetCursorPosCallback(state->window, mouse_callback);

    // Set scroll wheel callback
    glfwSetScrollCallback(state->window, wheel_callback);

    // Add render state to window pointer
    // Used for key callbacks
    glfwSetWindowUserPointer(state->window, render_state);

    // Disable regular cursor
    glfwSetInputMode(state->window, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);

    // Disable vsync for true FPS testing
    // Default limit 60 fps
//    glfwSwapInterval(0);

    // Set background color and clear buffers
    glClearColor(0.15f, 0.25f, 0.35f, 1.0f);
    glClear( GL_COLOR_BUFFER_BIT );
}

void swap_ogl(gl_t *state)
{
    glfwSwapBuffers(state->window);

//    glfwPollEvents();
}

void exit_ogl(gl_t *state)
{
//    glDeleteProgram(state->shaderProgram);
//    glDeleteShader(fragmentShader);
//    glDeleteShader(vertexShader);
//    glDeleteBuffers(1, &vbo);
//    glDeleteVertexArrays(1, &vao);

    glfwDestroyWindow(state->window);
    glfwTerminate();

    printf("close\n");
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
void exit_with_selected_program(render_t *render_state, GLFWwindow* window)
{
    if(render_state->exit_menu_state->mandelbrot_state->selected) {
        glfwSetWindowShouldClose(window, GL_TRUE);
        render_state->return_value = 10;
    }
    else if (render_state->exit_menu_state->sph_state->selected) {
        glfwSetWindowShouldClose(window, GL_TRUE);
        render_state->return_value = 20;
    }
    else if (render_state->exit_menu_state->terminal_state->selected) {
        glfwSetWindowShouldClose(window, GL_TRUE);
        render_state->return_value = 0;
    }
}

// Exit without using program selector
void exit_now(render_t *render_state, GLFWwindow* window) {
  glfwSetWindowShouldClose(window, GL_TRUE);
  render_state->return_value = 0;
}
