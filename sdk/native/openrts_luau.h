/*
 * openRTS native modules for Luau (docs/mods-api.md, "Native modules").
 *
 * A mod's own DLL that its Luau code loads with require("@native/<name>").
 * The DLL does not link Luau: it works with the values through this table
 * of the host's functions. Pure C; any language that can build a DLL with
 * a C export can write one.
 *
 * The file:   <mod>/native/<server|client>/<name>.win64.dll
 *             (<name>.linux64.so on Linux)
 * mod.json5:  native: ["<name>"], permissions: ["native", ...]
 * The export: const OrtsLuauModule* orts_luau_module(uint32_t host_api_version)
 *
 * A native module is a program with the whole computer's rights. openRTS
 * loads it only from a mod the player (or the server's admin) put in
 * MODS_OPENRTS by hand, only with the setting "Mods' native modules" on
 * and only after this very file (its SHA-256) was confirmed. Nothing a
 * server sends is ever loaded as one.
 *
 * Rules of the road:
 *  - Every call comes on the game's thread. The host's functions are called
 *    only from inside a call openRTS made (open, a function, a finalizer,
 *    close), on that thread, with the state that call was given.
 *  - No host function unwinds through the DLL: each one that can fail gives
 *    0 (or NULL) back, and last_error() says why. A function of the module
 *    raises a Luau error by `return host->error(state, "text")`, or passes
 *    the host's last error on by `return -1`.
 *  - A call is not interrupted, and native code counts no operations (the
 *    mods' deterministic budget counts Luau's own code only). Its time is
 *    measured instead: a mod whose native call ran past the mod's real
 *    time watchdog is paused after the call, and the processor's time it
 *    took counts in the mod's load. A module that hangs hangs the game;
 *    one that crashes crashes it.
 *  - The values live on a stack, as in Lua: an index from 1 is counted from
 *    the call's first argument, a negative one from the top (-1 the last).
 *
 * Every struct begins with its size and grows only by appending; a module
 * built against an older header keeps working (train_plugin.h's rule).
 */
#ifndef OPENRTS_LUAU_H
#define OPENRTS_LUAU_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ORTS_LUAU_API_VERSION 1u

#if defined(_WIN32)
#define ORTS_LUAU_EXPORT __declspec(dllexport)
#else
#define ORTS_LUAU_EXPORT __attribute__((visibility("default")))
#endif

typedef struct OrtsLuauHost OrtsLuauHost;

/* One call's values. The host's own data follows `host`. */
typedef struct OrtsLuauState {
    const OrtsLuauHost* host;
} OrtsLuauState;

/* What a value is (type()). */
enum {
    ORTS_LUAU_NONE = -1,     /* no value at that index */
    ORTS_LUAU_NIL = 0,
    ORTS_LUAU_BOOLEAN = 1,
    ORTS_LUAU_NUMBER = 2,
    ORTS_LUAU_STRING = 3,
    ORTS_LUAU_VECTOR = 4,    /* the mods' Vector */
    ORTS_LUAU_BUFFER = 5,    /* Luau's buffer: bytes */
    ORTS_LUAU_TABLE = 6,
    ORTS_LUAU_FUNCTION = 7,
    ORTS_LUAU_USERDATA = 8,  /* a native module's own object (push_userdata) */
    ORTS_LUAU_OBJECT = 9     /* openRTS's: a train, a car, an event, a connection ... */
};

/* log()'s levels. */
enum { ORTS_LUAU_INFO = 0, ORTS_LUAU_WARNING = 1, ORTS_LUAU_ERROR = 2 };

/*
 * A function of the module as Luau calls it: its arguments at 1..top().
 * Gives back how many values, the last ones pushed, are its results; or -1
 * to raise a Luau error (the text: error()'s, else the host's last one).
 */
typedef int (*OrtsLuauFunction)(OrtsLuauState* state, void* data);

/*
 * A kind of the module's own objects (push_userdata): a static of the
 * module, told apart by its address. `finalize` (may be NULL) runs once
 * for each object: when Luau collects it, or when the module is closed,
 * whichever comes first. In it and in close() only unref(), log(), time()
 * and clock() work.
 */
typedef struct OrtsLuauType {
    uint32_t size; /* sizeof(OrtsLuauType) */
    const char* name; /* typeof() and messages give it */
    void (*finalize)(OrtsLuauState* state, void* object);
} OrtsLuauType;

struct OrtsLuauHost {
    uint32_t size;        /* bytes of this struct as the host built it */
    uint32_t api_version; /* ORTS_LUAU_API_VERSION of the host */

    /* --- the stack ------------------------------------------------------ */
    int (*top)(OrtsLuauState*);                  /* how many values */
    int (*set_top)(OrtsLuauState*, int top);     /* drops the values above, or adds nils */
    int (*push_copy)(OrtsLuauState*, int index); /* the value again, on top */
    int (*remove)(OrtsLuauState*, int index);    /* takes the value out; those above move down */
    int (*type)(OrtsLuauState*, int index);      /* ORTS_LUAU_* */
    /* "number", "Train", the OrtsLuauType's name ...: until the call ends. */
    const char* (*type_name)(OrtsLuauState*, int index);

    /* --- reading: 0 (NULL) when the value is not of that kind ------------ */
    int (*to_boolean)(OrtsLuauState*, int index); /* nil and false: 0, the rest 1 */
    int (*to_number)(OrtsLuauState*, int index, double* out);
    /* The bytes of a string (it may hold zeros): until the value leaves the stack. */
    const char* (*to_string)(OrtsLuauState*, int index, size_t* length);
    int (*to_vector)(OrtsLuauState*, int index, double out[3]);
    void* (*to_buffer)(OrtsLuauState*, int index, size_t* size);
    /* The module's object of that kind; NULL: another kind's, or finalized. */
    void* (*to_userdata)(OrtsLuauState*, int index, const OrtsLuauType* type);

    /* --- pushing --------------------------------------------------------- */
    int (*push_nil)(OrtsLuauState*);
    int (*push_boolean)(OrtsLuauState*, int value);
    int (*push_number)(OrtsLuauState*, double value);
    int (*push_string)(OrtsLuauState*, const char* bytes, size_t length);
    int (*push_vector)(OrtsLuauState*, double x, double y, double z);
    void* (*push_buffer)(OrtsLuauState*, size_t size); /* zeroed bytes */
    int (*push_table)(OrtsLuauState*);
    /* `name` is for error messages; `data` comes back in every call. */
    int (*push_function)(OrtsLuauState*, OrtsLuauFunction function, void* data, const char* name);
    /* A new object of `size` zeroed bytes, 16-aligned; Luau owns its memory. */
    void* (*push_userdata)(OrtsLuauState*, size_t size, const OrtsLuauType* type);
    /*
     * The table of the kind's methods (made at the first call): what
     * `object:Name(...)` and `object.Name` find. Fill it once, in open().
     */
    int (*push_methods)(OrtsLuauState*, const OrtsLuauType* type);

    /* --- tables, as they are: no metamethods ----------------------------- */
    int (*get_field)(OrtsLuauState*, int table, const char* name);  /* pushes table[name] */
    int (*set_field)(OrtsLuauState*, int table, const char* name);  /* table[name] = the top value, popped */
    int (*get_index)(OrtsLuauState*, int table, int n);             /* pushes table[n] */
    int (*set_index)(OrtsLuauState*, int table, int n);             /* table[n] = the top value, popped */
    int (*get)(OrtsLuauState*, int table); /* the key on top is replaced by table[key] */
    int (*set)(OrtsLuauState*, int table); /* table[key] = value: the key and, above it, the value popped */
    /* The length of a table (#t), a string or a buffer. */
    int (*length)(OrtsLuauState*, int index, size_t* out);
    /*
     * Walks a table: `*position` 0 at the start; 1 with the next key and
     * its value pushed, 0 at the end (nothing pushed). Do not change the
     * table while walking it.
     */
    int (*next)(OrtsLuauState*, int table, int* position);

    /* --- the mods' API: the same doors the mod's Luau code goes through --- */
    /*
     * Pushes require("@openrts/<module>") of this mod: "trains", "track",
     * "world", "time", "components", "net", "storage", "util" ... What the
     * mod has no permission for is refused here as it is in Luau.
     */
    int (*import)(OrtsLuauState*, const char* module);
    /*
     * A member of any value by the API's rules (a handle's described field
     * or event, a component's, a table's with its metatable): pushes
     * object.name; sets object.name to the top value (popped). The same
     * rights, phases and "read only: changed by its commands" as in Luau.
     */
    int (*get_member)(OrtsLuauState*, int object, const char* name);
    int (*set_member)(OrtsLuauState*, int object, const char* name);
    /*
     * object:name(...): the arguments are the top `arguments` values; they
     * are replaced by `results` values (-1: all of them). A described
     * method goes as it does from Luau: its side, its phase, a command with
     * its policy. An event is connected by call_method(event, "Connect").
     */
    int (*call_method)(OrtsLuauState*, int object, const char* name, int arguments, int results);
    /*
     * Calls the function under its `arguments` top values; they and it are
     * replaced by `results` values (-1: all). 0: it raised an error (the
     * function and the arguments are gone, last_error() has the text).
     */
    int (*call)(OrtsLuauState*, int arguments, int results);

    /* --- values kept between calls --------------------------------------- */
    /* 0: not kept. The module's refs are dropped by the host when it closes. */
    uint32_t (*ref)(OrtsLuauState*, int index);
    int (*push_ref)(OrtsLuauState*, uint32_t ref);
    void (*unref)(OrtsLuauState*, uint32_t ref);

    /* --- errors, the journal, the time ------------------------------------ */
    /* Sets the error's text and gives -1: `return host->error(state, "...")`. */
    int (*error)(OrtsLuauState*, const char* text);
    /* Why the last host function failed; "" when none did. Until the next host call. */
    const char* (*last_error)(OrtsLuauState*);
    /* A line in the mod's journal (the "Scripts" window, the server's log). */
    void (*log)(OrtsLuauState*, int level, const char* text);
    double (*time)(OrtsLuauState*);  /* the game's clock, s (time.Now) */
    double (*clock)(OrtsLuauState*); /* real seconds that only grow: for measuring */
    /*
     * Where the module's file is installed: the mod's native/<side> folder
     * on disk, UTF-8 ("" when the mod is a ZIP). The DLL itself runs from a
     * copy elsewhere, so files beside it are found by this.
     */
    const char* (*folder)(OrtsLuauState*);
};

/* What the DLL's export gives the host. */
typedef struct OrtsLuauModule {
    uint32_t size;        /* sizeof(OrtsLuauModule) */
    uint32_t api_version; /* ORTS_LUAU_API_VERSION the module was built with */
    /*
     * Pushes the module's value (a table of its functions) and gives 1; or
     * raises an error as a function does. Called once for each mod's side
     * that requires the module.
     */
    int (*open)(const OrtsLuauHost* host, OrtsLuauState* state);
    /*
     * The last call (may be NULL): the mod is closed or reloaded. The
     * objects still alive were finalized just before it; the functions the
     * module gave to Luau raise an error from now on.
     */
    void (*close)(OrtsLuauState* state);
} OrtsLuauModule;

/*
 * The DLL's only export. `host_api_version` is the host's
 * ORTS_LUAU_API_VERSION; NULL: the module cannot work with it.
 */
typedef const OrtsLuauModule* (*OrtsLuauModuleEntry)(uint32_t host_api_version);

/* --- helpers: all through the table above ------------------------------- */

static inline int orts_luau_pop(OrtsLuauState* s, int count) {
    return s->host->set_top(s, s->host->top(s) - count);
}

static inline int orts_luau_push_text(OrtsLuauState* s, const char* text) {
    return s->host->push_string(s, text, strlen(text));
}

/* table[name] = a function of the module. */
static inline int orts_luau_set_function(OrtsLuauState* s, int table, const char* name, OrtsLuauFunction function, void* data) {
    const OrtsLuauHost* h = s->host;
    if (table < 0) --table; /* the function goes on top of it */
    return h->push_function(s, function, data, name) && h->set_field(s, table, name);
}

/* Pushes components.Describe(type): a described type's fields, methods and events. */
static inline int orts_luau_describe(OrtsLuauState* s, const char* type) {
    const OrtsLuauHost* h = s->host;
    const int base = h->top(s);
    if (h->import(s, "components") && h->get_member(s, -1, "Describe") && orts_luau_push_text(s, type) && h->call(s, 1, 1)) {
        return h->remove(s, base + 1); /* the components module under the description */
    }
    h->set_top(s, base);
    return 0;
}

/*
 * Connects a function of the module to an event of `object` (a handle's
 * described event, a module's as time.Step): object.<event>:Connect(f).
 * Pushes the connection (its Disconnect is call_method's).
 */
static inline int orts_luau_connect(OrtsLuauState* s, int object, const char* event, OrtsLuauFunction function, void* data) {
    const OrtsLuauHost* h = s->host;
    const int base = h->top(s);
    if (h->get_member(s, object, event) && h->push_function(s, function, data, event) && h->call_method(s, base + 1, "Connect", 1, 1)) {
        return h->remove(s, base + 1); /* the event under its connection */
    }
    h->set_top(s, base);
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* OPENRTS_LUAU_H */
