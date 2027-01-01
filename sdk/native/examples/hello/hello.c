// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

/*
 * hello: an example native module for openRTS mods (docs/mods-api.md,
 * "Native modules"). Pure C, no Luau linked: everything goes through the
 * host's table (sdk/native/openrts_luau.h).
 *
 * In Luau:
 *     local hello = require("@native/hello")
 *     hello.Greet("Kuban")              --> "Hello, Kuban!"
 *     hello.Sum({1, 2, 3})              --> 6
 *     local c = hello.Counter(10)       -- an object of the module's own
 *     c:Add(5); c:Value()               --> 15
 *     hello.Live()                      --> how many counters are alive
 *     hello.Keep(function(x) return x * 2 end)
 *     hello.CallKept(21)                --> 42 (the kept Luau function called)
 *     hello.Describe("CarData")         --> components.Describe("CarData")
 *     hello.CountSteps(); hello.Steps() --> the ticks seen since (time.Step)
 *     hello.GameTime()                  --> the game's clock, s
 *     hello.Folder()                    --> where the module is installed
 *     hello.Fail("why")                 -- raises a Luau error
 *     hello.Busy(0.05)                  -- works for 50 ms: native code is not
 *                                          interrupted, its time is measured
 *
 * Build: cmake -S . -B build && cmake --build build --config Release
 * Install: the built hello.win64.dll goes to
 *     MODS_OPENRTS/native_hello/native/server/hello.win64.dll
 * (and native/client/ for the player's side) beside mod/ of this folder.
 */
#include <openrts_luau.h>

#include <stdio.h>

/* The module's state: one for each load of the DLL. */
static int live_counters = 0;
static int steps_seen = 0;
static uint32_t kept_function = 0;
static uint32_t step_connection = 0;

/* --- plain functions -------------------------------------------------------- */

static int greet(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    size_t length = 0;
    const char* name = h->to_string(s, 1, &length);
    char text[160];
    (void)data;
    if (!name) return h->error(s, "Greet(name): a string expected");
    snprintf(text, sizeof text, "Hello, %.*s!", (int)(length > 100 ? 100 : length), name);
    return dtre_luau_push_text(s, text) ? 1 : -1;
}

/* Sum({numbers}): a table walked by its indices. */
static int sum(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    size_t count = 0, i;
    double total = 0.0;
    (void)data;
    if (h->type(s, 1) != DTRE_LUAU_TABLE || !h->length(s, 1, &count)) return h->error(s, "Sum(list): a table expected");
    for (i = 1; i <= count; ++i) {
        double value = 0.0;
        if (!h->get_index(s, 1, (int)i)) return -1;
        if (!h->to_number(s, -1, &value)) return h->error(s, "Sum(list): a number expected in the list");
        total += value;
        dtre_luau_pop(s, 1);
    }
    return h->push_number(s, total) ? 1 : -1;
}

/* --- an object of the module's own ------------------------------------------- */

typedef struct Counter {
    double value;
} Counter;

static void counter_finalize(DtreLuauState* s, void* object) {
    (void)s;
    (void)object;
    --live_counters;
}

static const DtreLuauType counter_type = {sizeof(DtreLuauType), "HelloCounter", counter_finalize};

static int counter_new(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    double start = 0.0;
    Counter* counter;
    (void)data;
    (void)h->to_number(s, 1, &start); /* none given: from 0 */
    counter = (Counter*)h->push_userdata(s, sizeof(Counter), &counter_type);
    if (!counter) return -1;
    counter->value = start;
    ++live_counters;
    return 1;
}

static int counter_add(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    Counter* counter = (Counter*)h->to_userdata(s, 1, &counter_type);
    double by = 1.0;
    (void)data;
    if (!counter) return h->error(s, "counter:Add(n): a HelloCounter expected");
    (void)h->to_number(s, 2, &by);
    counter->value += by;
    return h->push_number(s, counter->value) ? 1 : -1;
}

static int counter_value(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    const Counter* counter = (const Counter*)h->to_userdata(s, 1, &counter_type);
    (void)data;
    if (!counter) return h->error(s, "counter:Value(): a HelloCounter expected");
    return h->push_number(s, counter->value) ? 1 : -1;
}

static int live(DtreLuauState* s, void* data) {
    (void)data;
    return s->host->push_number(s, live_counters) ? 1 : -1;
}

/* --- a Luau function kept between calls -------------------------------------- */

static int keep(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    (void)data;
    if (h->type(s, 1) != DTRE_LUAU_FUNCTION) return h->error(s, "Keep(f): a function expected");
    if (kept_function) h->unref(s, kept_function);
    kept_function = h->ref(s, 1);
    return kept_function ? 0 : -1;
}

/* CallKept(...): the kept function called with the same arguments. */
static int call_kept(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    const int arguments = h->top(s);
    int i;
    (void)data;
    if (!kept_function) return h->error(s, "CallKept: nothing kept (call Keep(f) first)");
    if (!h->push_ref(s, kept_function)) return -1;
    for (i = 1; i <= arguments; ++i) {
        if (!h->push_copy(s, i)) return -1;
    }
    if (!h->call(s, arguments, -1)) return -1; /* the function's own error goes on */
    return h->top(s) - arguments;
}

/* --- the mods' API from native code ------------------------------------------- */

/* Describe(type): reflection, the same as components.Describe in Luau. */
static int describe(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    const char* type = h->to_string(s, 1, NULL);
    (void)data;
    if (!type) return h->error(s, "Describe(type): a string expected");
    return dtre_luau_describe(s, type) ? 1 : -1;
}

static int on_step(DtreLuauState* s, void* data) {
    (void)s;
    (void)data;
    ++steps_seen;
    return 0;
}

/* CountSteps(): a function of the module connected to time.Step. */
static int count_steps(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    (void)data;
    if (step_connection) return 0;
    if (!h->import(s, "time")) return -1;
    if (!dtre_luau_connect(s, -1, "Step", on_step, NULL)) return -1;
    step_connection = h->ref(s, -1); /* kept: Disconnect is its method */
    return 0;
}

static int steps(DtreLuauState* s, void* data) {
    (void)data;
    return s->host->push_number(s, steps_seen) ? 1 : -1;
}

static int game_time(DtreLuauState* s, void* data) {
    (void)data;
    return s->host->push_number(s, s->host->time(s)) ? 1 : -1;
}

static int folder(DtreLuauState* s, void* data) {
    (void)data;
    return dtre_luau_push_text(s, s->host->folder(s)) ? 1 : -1;
}

/* --- errors and time ----------------------------------------------------------- */

static int fail(DtreLuauState* s, void* data) {
    const char* why = s->host->to_string(s, 1, NULL);
    (void)data;
    return s->host->error(s, why ? why : "hello.Fail was called");
}

/* Busy(seconds): works that long. Nothing stops native code: openRTS only
 * measures it, and pauses the mod after a call that ran past the limit. */
static int busy(DtreLuauState* s, void* data) {
    const DtreLuauHost* h = s->host;
    double seconds = 0.0, until;
    volatile double x = 0.0;
    (void)data;
    (void)h->to_number(s, 1, &seconds);
    if (seconds > 2.0) seconds = 2.0;
    until = h->clock(s) + seconds;
    while (h->clock(s) < until) x += 1.0;
    return 0;
}

/* --- the module ------------------------------------------------------------------ */

static int hello_open(const DtreLuauHost* h, DtreLuauState* s) {
    int ok = h->push_table(s);
    ok = ok && dtre_luau_set_function(s, -1, "Greet", greet, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Sum", sum, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Counter", counter_new, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Live", live, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Keep", keep, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "CallKept", call_kept, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Describe", describe, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "CountSteps", count_steps, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Steps", steps, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "GameTime", game_time, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Folder", folder, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Fail", fail, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Busy", busy, NULL);
    /* The counters' methods: counter:Add(n), counter:Value(). */
    ok = ok && h->push_methods(s, &counter_type);
    ok = ok && dtre_luau_set_function(s, -1, "Add", counter_add, NULL);
    ok = ok && dtre_luau_set_function(s, -1, "Value", counter_value, NULL);
    ok = ok && dtre_luau_pop(s, 1);
    if (!ok) return -1;
    h->log(s, DTRE_LUAU_INFO, "the native module is open");
    return 1;
}

static void hello_close(DtreLuauState* s) {
    /* The counters still alive were finalized just before this. */
    char text[96];
    snprintf(text, sizeof text, "closed after %d steps, %d counters left", steps_seen, live_counters);
    s->host->log(s, DTRE_LUAU_INFO, text);
    if (kept_function) s->host->unref(s, kept_function);
    if (step_connection) s->host->unref(s, step_connection);
    kept_function = step_connection = 0;
}

static const DtreLuauModule hello_module = {sizeof(DtreLuauModule), DTRE_LUAU_API_VERSION, hello_open, hello_close};

DTRE_LUAU_EXPORT const DtreLuauModule* dtre_luau_module(uint32_t host_api_version) {
    /* A host older than the functions this module calls: it cannot work. */
    return host_api_version >= 1u ? &hello_module : NULL;
}
