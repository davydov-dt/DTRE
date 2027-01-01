// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Included ahead of ImGui's GLFW side (CMakeLists.txt, openrts_imgui; the
// library's source stays as it is). It says every frame whether its window
// lets the mouse through, and GLFW sets the window's style anew each time:
// on Windows some 0.1 ms a frame in the messages of a style's change. Here
// only a change is said.

#include <GLFW/glfw3.h>

inline void openrts_set_window_attrib(GLFWwindow* window, const int attribute, const int value) {
#ifdef GLFW_MOUSE_PASSTHROUGH
    if (attribute == GLFW_MOUSE_PASSTHROUGH && glfwGetWindowAttrib(window, attribute) == value) return;
#endif
    glfwSetWindowAttrib(window, attribute, value);
}
#define glfwSetWindowAttrib openrts_set_window_attrib

// It asks the system about every monitor every frame too: its mode, its work
// area and its scale, some 15 us a frame. Asked four times a second here
// (and at once for another monitor): the panels' limits follow a moved
// taskbar that much later.
struct OpenrtsMonitorAnswers {
    GLFWmonitor* monitor = nullptr;
    double mode_at = -1.0, area_at = -1.0, scale_at = -1.0;
    const GLFWvidmode* mode = nullptr;
    int x = 0, y = 0, width = 0, height = 0;
    float scale_x = 1.0f, scale_y = 1.0f;
    bool stale(double& at) const {
        const double now = glfwGetTime();
        if (at >= 0.0 && now >= at && now - at < 0.25) return false;
        at = now;
        return true;
    }
};
inline OpenrtsMonitorAnswers& openrts_monitor_answers(GLFWmonitor* monitor) {
    static OpenrtsMonitorAnswers kept[8];
    static OpenrtsMonitorAnswers other; // more monitors than that: asked every time
    for (auto& each : kept) {
        if (each.monitor == monitor) return each;
        if (!each.monitor) {
            each.monitor = monitor;
            return each;
        }
    }
    other = {};
    return other;
}
inline const GLFWvidmode* openrts_get_video_mode(GLFWmonitor* monitor) {
    auto& kept = openrts_monitor_answers(monitor);
    if (kept.stale(kept.mode_at)) kept.mode = glfwGetVideoMode(monitor);
    return kept.mode;
}
inline void openrts_get_monitor_workarea(GLFWmonitor* monitor, int* x, int* y, int* width, int* height) {
    auto& kept = openrts_monitor_answers(monitor);
    if (kept.stale(kept.area_at)) glfwGetMonitorWorkarea(monitor, &kept.x, &kept.y, &kept.width, &kept.height);
    if (x) *x = kept.x;
    if (y) *y = kept.y;
    if (width) *width = kept.width;
    if (height) *height = kept.height;
}
inline void openrts_get_monitor_content_scale(GLFWmonitor* monitor, float* x, float* y) {
    auto& kept = openrts_monitor_answers(monitor);
    if (kept.stale(kept.scale_at)) glfwGetMonitorContentScale(monitor, &kept.scale_x, &kept.scale_y);
    if (x) *x = kept.scale_x;
    if (y) *y = kept.scale_y;
}
#define glfwGetVideoMode openrts_get_video_mode
#define glfwGetMonitorWorkarea openrts_get_monitor_workarea
#define glfwGetMonitorContentScale openrts_get_monitor_content_scale
