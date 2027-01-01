// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

/*
 * openRTS's extension of the RTS locomotive DLL interface (ts.h).
 *
 * A DLL finds these functions as it finds RTS's own host functions: with
 * GetProcAddress on the program's module (the program the DLL is loaded
 * into: openRTS's DLL host). rts1.exe has none of them, so a DLL that checks
 * for NULL runs in RTS as before and shows its displays only in openRTS.
 *
 * The displays are documents in RML and RCSS (RmlUi) that a shape names in
 * its `<shape>.s.openrts` (Display ( ... )): a destination board on the body, a
 * screen in the cab. A DLL sets their variables ("Value" in the shape's
 * file); the document shows them through data bindings ({{Destination}}).
 * Version 2 adds yes / no values, lists (data-for), drawing with commands
 * (the canvas, as Garry's Mod's surface library) and the player's clicks on
 * the displays' buttons (data-event-click). docs/train-displays.md.
 *
 * This header is self-contained (C or C++, x86 or x64) and may be copied
 * into a DLL's sources. A DLL written for version 1 works unchanged: the
 * functions of version 1 are as they were.
 */
#ifndef OPENRTS_TS_H
#define OPENRTS_TS_H

#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The extension's version (OpenRTS_ExtensionVersion's answer). */
#define OPENRTS_TS_EXTENSION 2

/* Which displays a value is for. */
#define OPENRTS_DISPLAY_CAR 0   /* the displays of the calling DLL's car: its body and its cab */
#define OPENRTS_DISPLAY_TRAIN 1 /* the displays of every car of its train (a destination on all of them) */

/*
 * Each function takes the Locomotive the DLL was given (Init, Run), the
 * scope (OPENRTS_DISPLAY_*), the display's name as its Display ( "name" )
 * gives it (case not minded) and the variable's name (case minded, as in
 * the document). A value is kept till it is set again, also before the
 * display is first drawn. They answer 1 when taken, 0 when not (an unknown
 * locomotive, a name missing).
 */
typedef int(__cdecl* OpenRTS_ExtensionVersion_t)(void);
/* A text in UTF-8. */
typedef int(__cdecl* OpenRTS_SetDisplayText_t)(const void* loco, int scope, const char* display, const char* variable,
                                               const char* utf8);
/* A text in UTF-16 (wchar_t of Windows), as RTS's own names are. */
typedef int(__cdecl* OpenRTS_SetDisplayTextW_t)(const void* loco, int scope, const wchar_t* display, const wchar_t* variable,
                                                const wchar_t* text);
/* A number. */
typedef int(__cdecl* OpenRTS_SetDisplayNumber_t)(const void* loco, int scope, const char* display, const char* variable, double value);

/* --- Version 2 ------------------------------------------------------------ */

/* A yes / no (data-if="Door", data-class-on="Door"): 0 no, else yes. */
typedef int(__cdecl* OpenRTS_SetDisplayBool_t)(const void* loco, int scope, const char* display, const char* variable, int value);
/* A picture's path, from the document's folder ("/" first: from the game's
   root), for <img data-attr-src="Variable"/>. */
typedef int(__cdecl* OpenRTS_SetDisplayImage_t)(const void* loco, int scope, const char* display, const char* variable,
                                                const char* path);
/* A list (data-for="item : Stations"): its length (0 .. 256), then its
   items' fields ({{item.Name}}: field "Name"; a list of plain values
   ({{item}}): field NULL or ""). Items past the length are not shown. */
typedef int(__cdecl* OpenRTS_SetDisplayListSize_t)(const void* loco, int scope, const char* display, const char* list, int size);
typedef int(__cdecl* OpenRTS_SetDisplayListText_t)(const void* loco, int scope, const char* display, const char* list, int index,
                                                   const char* field, const char* utf8);
typedef int(__cdecl* OpenRTS_SetDisplayListNumber_t)(const void* loco, int scope, const char* display, const char* list, int index,
                                                     const char* field, double value);

/*
 * The canvas: a drawing on a display, made anew whenever the DLL wants (each
 * Run for a moving one), drawn over its document till the next one. Between
 * OpenRTS_CanvasBegin and OpenRTS_CanvasEnd every command adds to it; End
 * sends it. Coordinates are the display's pixels (its Size), x right, y down.
 * At most 1024 commands a drawing (more are refused: 0), texts of 512 bytes.
 * The commands are Garry's Mod's surface library's; the inline functions
 * below give them their names.
 */
typedef int(__cdecl* OpenRTS_CanvasBegin_t)(const void* loco, int scope, const char* display);
typedef int(__cdecl* OpenRTS_CanvasCommand_t)(const void* loco, int op, const float* values, int count, const char* utf8);
typedef int(__cdecl* OpenRTS_CanvasEnd_t)(const void* loco);

/* The commands (OpenRTS_CanvasCommand's op) and what they take. */
#define OPENRTS_CANVAS_DRAW_COLOR 1             /* r g b [a]: 0..255 */
#define OPENRTS_CANVAS_RECT 2                   /* x y w h */
#define OPENRTS_CANVAS_OUTLINED_RECT 3          /* x y w h [thickness] */
#define OPENRTS_CANVAS_LINE 4                   /* x0 y0 x1 y1 [width] */
#define OPENRTS_CANVAS_POLY 5                   /* x y u v, ... (3 .. 64 points) */
#define OPENRTS_CANVAS_TEXT_COLOR 6             /* r g b [a] */
#define OPENRTS_CANVAS_FONT 7                   /* text: the family; [size bold italic] */
#define OPENRTS_CANVAS_TEXT_POS 8               /* x y */
#define OPENRTS_CANVAS_TEXT 9                   /* text (UTF-8); [align: 0 left, 1 centre, 2 right] */
#define OPENRTS_CANVAS_MATERIAL 10              /* text: a picture's path; "" none */
#define OPENRTS_CANVAS_TEXTURED_RECT 11         /* x y w h */
#define OPENRTS_CANVAS_TEXTURED_RECT_UV 12      /* x y w h u0 v0 u1 v1 */
#define OPENRTS_CANVAS_TEXTURED_RECT_ROTATED 13 /* x y w h degrees: x y the centre, counter-clockwise */
#define OPENRTS_CANVAS_SCISSOR 14               /* x y w h; none: off */
#define OPENRTS_CANVAS_CIRCLE 15                /* x y radius [thickness]: 0 filled */

/*
 * A click of the player's on a display's button (an element with
 * data-event-click="name(argument)" in the document), the step after it: the
 * display's name in lower case, the handler's name, its first argument as
 * text and as a number, and the car (its place in the consist, 0 first).
 * Each call gives the next; 0 when none is left. The clicks of the DLL's own
 * car's displays (scope OPENRTS_DISPLAY_CAR), or of its whole train's
 * (OPENRTS_DISPLAY_TRAIN); those not taken during the step are dropped.
 */
typedef struct OpenRTS_DisplayEvent {
    char display[65];
    char event[65];
    char value[256];
    double number;
    int car;
} OpenRTS_DisplayEvent;
typedef int(__cdecl* OpenRTS_NextDisplayEvent_t)(const void* loco, int scope, OpenRTS_DisplayEvent* event);

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef struct OpenRTS_TS {
    OpenRTS_ExtensionVersion_t ExtensionVersion;
    OpenRTS_SetDisplayText_t SetDisplayText;
    OpenRTS_SetDisplayTextW_t SetDisplayTextW;
    OpenRTS_SetDisplayNumber_t SetDisplayNumber;
    /* Version 2: NULL with version 1. */
    OpenRTS_SetDisplayBool_t SetDisplayBool;
    OpenRTS_SetDisplayImage_t SetDisplayImage;
    OpenRTS_SetDisplayListSize_t SetDisplayListSize;
    OpenRTS_SetDisplayListText_t SetDisplayListText;
    OpenRTS_SetDisplayListNumber_t SetDisplayListNumber;
    OpenRTS_CanvasBegin_t CanvasBegin;
    OpenRTS_CanvasCommand_t CanvasCommand;
    OpenRTS_CanvasEnd_t CanvasEnd;
    OpenRTS_NextDisplayEvent_t NextDisplayEvent;
} OpenRTS_TS;

/* Looks the functions up; each is NULL where the program lacks it (RTS). */
static __inline void OpenRTS_LoadTS(OpenRTS_TS* api) {
    HMODULE program = GetModuleHandleW(NULL);
    api->ExtensionVersion = (OpenRTS_ExtensionVersion_t)(void*)GetProcAddress(program, "OpenRTS_ExtensionVersion");
    api->SetDisplayText = (OpenRTS_SetDisplayText_t)(void*)GetProcAddress(program, "OpenRTS_SetDisplayText");
    api->SetDisplayTextW = (OpenRTS_SetDisplayTextW_t)(void*)GetProcAddress(program, "OpenRTS_SetDisplayTextW");
    api->SetDisplayNumber = (OpenRTS_SetDisplayNumber_t)(void*)GetProcAddress(program, "OpenRTS_SetDisplayNumber");
    api->SetDisplayBool = (OpenRTS_SetDisplayBool_t)(void*)GetProcAddress(program, "OpenRTS_SetDisplayBool");
    api->SetDisplayImage = (OpenRTS_SetDisplayImage_t)(void*)GetProcAddress(program, "OpenRTS_SetDisplayImage");
    api->SetDisplayListSize = (OpenRTS_SetDisplayListSize_t)(void*)GetProcAddress(program, "OpenRTS_SetDisplayListSize");
    api->SetDisplayListText = (OpenRTS_SetDisplayListText_t)(void*)GetProcAddress(program, "OpenRTS_SetDisplayListText");
    api->SetDisplayListNumber = (OpenRTS_SetDisplayListNumber_t)(void*)GetProcAddress(program, "OpenRTS_SetDisplayListNumber");
    api->CanvasBegin = (OpenRTS_CanvasBegin_t)(void*)GetProcAddress(program, "OpenRTS_CanvasBegin");
    api->CanvasCommand = (OpenRTS_CanvasCommand_t)(void*)GetProcAddress(program, "OpenRTS_CanvasCommand");
    api->CanvasEnd = (OpenRTS_CanvasEnd_t)(void*)GetProcAddress(program, "OpenRTS_CanvasEnd");
    api->NextDisplayEvent = (OpenRTS_NextDisplayEvent_t)(void*)GetProcAddress(program, "OpenRTS_NextDisplayEvent");
}

/* The canvas's commands by their names in Garry's Mod's surface library. */
static __inline int OpenRTS_Canvas_(const OpenRTS_TS* api, const void* loco, int op, const float* values, int count, const char* text) {
    return api && api->CanvasCommand ? api->CanvasCommand(loco, op, values, count, text) : 0;
}
static __inline int OpenRTS_SetDrawColor(const OpenRTS_TS* api, const void* loco, int r, int g, int b, int a) {
    float v[4];
    v[0] = (float)r; v[1] = (float)g; v[2] = (float)b; v[3] = (float)a;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_DRAW_COLOR, v, 4, 0);
}
static __inline int OpenRTS_SetTextColor(const OpenRTS_TS* api, const void* loco, int r, int g, int b, int a) {
    float v[4];
    v[0] = (float)r; v[1] = (float)g; v[2] = (float)b; v[3] = (float)a;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_TEXT_COLOR, v, 4, 0);
}
static __inline int OpenRTS_DrawRect(const OpenRTS_TS* api, const void* loco, float x, float y, float w, float h) {
    float v[4];
    v[0] = x; v[1] = y; v[2] = w; v[3] = h;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_RECT, v, 4, 0);
}
static __inline int OpenRTS_DrawOutlinedRect(const OpenRTS_TS* api, const void* loco, float x, float y, float w, float h, float thickness) {
    float v[5];
    v[0] = x; v[1] = y; v[2] = w; v[3] = h; v[4] = thickness;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_OUTLINED_RECT, v, 5, 0);
}
static __inline int OpenRTS_DrawLine(const OpenRTS_TS* api, const void* loco, float x0, float y0, float x1, float y1, float width) {
    float v[5];
    v[0] = x0; v[1] = y0; v[2] = x1; v[3] = y1; v[4] = width;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_LINE, v, 5, 0);
}
/* points: x y u v of each, count of them (3 .. 64). */
static __inline int OpenRTS_DrawPoly(const OpenRTS_TS* api, const void* loco, const float* points, int count) {
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_POLY, points, count * 4, 0);
}
static __inline int OpenRTS_DrawCircle(const OpenRTS_TS* api, const void* loco, float x, float y, float radius, float thickness) {
    float v[4];
    v[0] = x; v[1] = y; v[2] = radius; v[3] = thickness;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_CIRCLE, v, 4, 0);
}
static __inline int OpenRTS_SetFont(const OpenRTS_TS* api, const void* loco, const char* family, float size, int bold, int italic) {
    float v[3];
    v[0] = size; v[1] = bold ? 1.0f : 0.0f; v[2] = italic ? 1.0f : 0.0f;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_FONT, v, 3, family);
}
static __inline int OpenRTS_SetTextPos(const OpenRTS_TS* api, const void* loco, float x, float y) {
    float v[2];
    v[0] = x; v[1] = y;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_TEXT_POS, v, 2, 0);
}
/* align: 0 from the text's place on (the next text goes on after it), 1 centred on it, 2 ending at it. */
static __inline int OpenRTS_DrawText(const OpenRTS_TS* api, const void* loco, const char* utf8, int align) {
    float v[1];
    v[0] = (float)align;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_TEXT, v, 1, utf8);
}
static __inline int OpenRTS_SetMaterial(const OpenRTS_TS* api, const void* loco, const char* path) {
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_MATERIAL, 0, 0, path ? path : "");
}
static __inline int OpenRTS_DrawTexturedRect(const OpenRTS_TS* api, const void* loco, float x, float y, float w, float h) {
    float v[4];
    v[0] = x; v[1] = y; v[2] = w; v[3] = h;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_TEXTURED_RECT, v, 4, 0);
}
static __inline int OpenRTS_DrawTexturedRectUV(const OpenRTS_TS* api, const void* loco, float x, float y, float w, float h, float u0,
                                               float v0, float u1, float v1) {
    float v[8];
    v[0] = x; v[1] = y; v[2] = w; v[3] = h; v[4] = u0; v[5] = v0; v[6] = u1; v[7] = v1;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_TEXTURED_RECT_UV, v, 8, 0);
}
static __inline int OpenRTS_DrawTexturedRectRotated(const OpenRTS_TS* api, const void* loco, float x, float y, float w, float h,
                                                    float degrees) {
    float v[5];
    v[0] = x; v[1] = y; v[2] = w; v[3] = h; v[4] = degrees;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_TEXTURED_RECT_ROTATED, v, 5, 0);
}
/* w or h 0 or less: nothing drawn; OpenRTS_ClearScissor: everywhere again. */
static __inline int OpenRTS_SetScissor(const OpenRTS_TS* api, const void* loco, float x, float y, float w, float h) {
    float v[4];
    v[0] = x; v[1] = y; v[2] = w; v[3] = h;
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_SCISSOR, v, 4, 0);
}
static __inline int OpenRTS_ClearScissor(const OpenRTS_TS* api, const void* loco) {
    return OpenRTS_Canvas_(api, loco, OPENRTS_CANVAS_SCISSOR, 0, 0, 0);
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENRTS_TS_H */
