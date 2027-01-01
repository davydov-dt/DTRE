// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The reflection: a type described once, in a function beside it that the
// type itself knows nothing of (docs/scripting.md, "The reflection";
// docs/scene.md):
//
//     void describe(reflect::Type<Light>& t) {
//         t.name("Light");
//         t.field("range", &Light::range, {.label = "Reach", .unit = "m", .min = 0.0});
//         t.choice("kind", &Light::kind, {{LightKind::cone, "cone"}, {LightKind::sphere, "sphere"}});
//         t.property("lit", &Light::lit);                  // a getter: read only
//         t.property("loads", &Cargo::loads, &Cargo::restore); // and a setter
//         t.method("flash", &Light::flash, {.side = Side::server, .phase = Phase::command, .parameters = {"seconds"}});
//         t.event("burnt_out", {.signature = "()"});
//         t.version(2);                                    // the files' members changed
//         t.migrate(1, [](core::json5::Value& members) { rename_member(members, "reach", "range"); });
//     }
//
// Found by its argument (put it in the type's namespace), made once by
// type_of<T>(). From it: the scene's files, JSON5 and built (to_json5,
// from_json5, reflect/binary.hpp), undo, the editor's inspector (the label
// and unit, tr() Russian first), the Luau handles (fields got and set by
// name, methods called, events connected), the network's replicated fields
// (replicated_to_json5); later MCP's schemas. Not Unreal's: no code
// generator, C++ owns the objects.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <openrts/core/json5.hpp>

namespace openrts::reflect {

// An object of the scene, by its id (0: none).
struct ObjectRef {
    std::uint64_t id = 0;
    bool operator==(const ObjectRef&) const = default;
};

// A file by its VFS path (docs/vfs.md): a model, a texture, a sound.
struct AssetPath {
    std::string path;
    bool operator==(const AssetPath&) const = default;
};

enum class Kind : std::uint8_t {
    boolean,
    integer,   // whole numbers of any width
    real,      // float, double
    text,      // std::string
    vector,    // glm vectors (2..4) and quaternions
    choice,    // an enum, by the names given
    object,    // ObjectRef
    asset,     // AssetPath
    list,      // std::vector, std::array
    structure, // a described type
};

// The width a number is kept in: how it is written (a float's with as few
// digits as read back the same float), the range a whole number must fit.
enum class Scalar : std::uint8_t { none, i8, u8, i16, u16, i32, u32, i64, u64, f32, f64 };

// What the inspector shows (the file holds only names and values). English:
// shown through tr(), each label and unit has its Russian (ui/src/text_fields.cpp).
struct Meta {
    std::string_view label;
    std::string_view unit;
    std::optional<double> min, max;
    bool colour = false;     // a vector picked as a colour
    bool replicated = false; // sent to the players (docs/scripting.md, "Replication"): replicated_to_json5
    std::string_view asset;  // AssetPath: the kind of asset ("model", "texture")
    // Replicated only with the whole thing, when it first comes to a player:
    // its later changes stay the server's (Luau's Replicated = "Initial").
    bool initial = false;
    // The engine's own (a place in a shape's list, a track database index):
    // saved and edited as any field, never shown to Luau (docs/mods-api.md §4.2).
    bool internal = false;
    // It shapes the thing as it is made (a car's length, its model, its
    // axles): set only while the thing is made, read at any time.
    bool spawn = false;
    // For an inspector that sorts a long list of fields (a car's): what the
    // field stands under ("Brakes"; none: as the structure it is in), and
    // whether it is one of the few shown at once, the rest under "More".
    std::string_view group;
    bool essential = false;
    // Words parted by '|', each with its Russian as the label: a list's
    // items' in their order; a choice's values' in the order they are given,
    // or a small whole number's from 0; a whole number's bits' from the lowest.
    std::string_view items;
    std::string_view names;
    std::string_view bits;
    // Seldom given: left out of the files while it is false, 0, "", an empty
    // list or none (a member added later, the files written before it alike).
    bool sparse = false;
};

// Who may call a method or hear an event (docs/mods-api.md, the Side column).
enum class Side : std::uint8_t { both, server, client };

// What a method does. `read` answers at once and changes nothing. `command`
// changes the state: from the server's mods it is a command applied in its
// phase of the tick, with the rights, staleness and conflict checks of a
// field's write (docs/mods-api.md §2.3, §2.4); a side's own thing takes it at
// once.
enum class Phase : std::uint8_t { read, command };

// Several commands of one method on one thing made in one tick:
// - ordered: all of them are done, in the order they were made (the
//   default: account:Deposit(100) and account:Deposit(200) are 300);
// - replace: the latest one of a source stays, as a field's write does
//   (within a mod the later replaces the earlier; between mods the first
//   wins, the same arguments are done with no change, others conflict):
//   for setters (SetPosition);
// - merge: joined by the method's own rule. No method has one yet; until
//   then such commands are done as ordered ones.
enum class Policy : std::uint8_t { ordered, replace, merge };

// What t.method() is given besides the function.
struct MethodMeta {
    Side side = Side::both;
    Phase phase = Phase::read;
    Policy policy = Policy::ordered; // a command's
    // Its parameters' names in order, snake_case ("seconds"); those left out
    // are "a1", "a2" ...
    std::vector<std::string_view> parameters;
    // As the types' file writes it ("(typeName: string) -> Component?"): for
    // a method the host binds; one called by values has its own made.
    std::string_view signature;
};

struct EventMeta {
    Side side = Side::both;
    // What its handlers are given ("(name: string, old: any)").
    std::string_view signature;
};

// A value as scripts, the network and the inspector pass it: none (an
// optional left empty; lists and structures are reached by their items), a
// bool, a whole number, a real, a text (a string, an asset's path, a
// choice's name), a vector (x, y, z, w: a quaternion's w last).
using Vector = std::array<double, 4>;
using Value = std::variant<std::monostate, bool, std::int64_t, double, std::string, Vector>;

struct TypeInfo;

// What a value is and how to reach it, on the value's own address.
struct ValueType {
    Kind kind = Kind::boolean;
    Scalar scalar = Scalar::none;
    std::uint8_t arity = 1;  // a vector's 2..4
    bool quaternion = false;
    bool optional = false;   // std::optional: none is null in the file
    std::vector<std::pair<std::int64_t, std::string>> choices; // a choice's values and names
    const TypeInfo* structure = nullptr;
    std::shared_ptr<const ValueType> element; // a list's items
    std::size_t fixed = 0;   // a std::array's size (0: a std::vector)

    std::function<Value(const void*)> get;          // scalars
    std::function<bool(void*, const Value&)> set;   // false: it does not fit
    std::function<std::size_t(const void*)> size;   // lists
    std::function<void(void*, std::size_t)> resize; // a std::array keeps its size
    std::function<void*(const void*, std::size_t)> item;
};

// A field (reached in the object) or a property (by its getter, and its
// setter when it has one).
struct Member {
    std::string name; // snake_case, as in the files (Luau shows it in PascalCase)
    Meta meta;
    ValueType type;
    bool property = false;
    bool read_only = false;
    std::function<void*(const void*)> address;              // a field
    std::function<std::shared_ptr<void>(const void*)> load; // a property's value, by its getter
    std::function<void(void*, void*)> store;                // given back, by its setter

    // A scalar's value (none for a list or structure).
    [[nodiscard]] Value get(const void* object) const;
    // False: read only, a list or structure, or the value does not fit.
    bool set(void* object, const Value& value) const;
    // In the files: fields, and properties with a setter.
    [[nodiscard]] bool saved() const noexcept { return !read_only; }
};

struct Parameter {
    std::string name; // snake_case
    ValueType type;
};

// Something the type does (t.method): called by values, or bound by the
// host when it takes or gives what values do not carry (handles, tables).
struct Method {
    std::string name; // snake_case, as MCP has it (Luau shows it in PascalCase)
    Side side = Side::both;
    Phase phase = Phase::read;
    Policy policy = Policy::ordered;
    std::vector<Parameter> parameters;
    bool returns = false; // gives a value back (`result` says of what type)
    ValueType result;
    std::string signature; // "(seconds: number) -> boolean"
    // Calls it with its arguments by value, in the parameters' order (a
    // trailing optional one may be left out). False: their count or one of
    // them does not fit; nothing was called. Null: bound by the host.
    std::function<bool(void* object, std::span<const Value> arguments, Value& result)> call;
};

// Something the type tells (t.event): who listens and how is the host's
// (the Luau handles: h.Changed:Connect).
struct Event {
    std::string name; // snake_case (Luau: PascalCase)
    Side side = Side::both;
    std::string signature; // "(name: string, old: any)"
};

struct TypeInfo {
    std::string name;
    std::vector<Member> members;
    // An old name of a field → its name now: files written before still read.
    std::vector<std::pair<std::string, std::string>> renamed;
    std::vector<Method> methods;
    std::vector<Event> events;

    // The version of its members as the files have them (t.version): written
    // with them when past 1 ("version"), so the type has no member of that
    // name. Members of an older version go through the steps from theirs to
    // this one before they are read.
    int version = 1;
    struct Step {
        int from{}; // from this version to the next
        std::function<void(core::json5::Value& members)> run;
    };
    std::vector<Step> steps;
    // In place of the steps, all at once (a Luau class's Migrate): given the
    // version the members came from.
    std::function<void(core::json5::Value& members, int from)> migrate;

    // Where a structure keeps the members it does not know (a newer build's:
    // t.unknown), so that they are written back wherever it is nested. None:
    // they are told and left out (a component keeps its own by
    // Reading::unknown).
    using Unknown = std::vector<std::pair<std::string, core::json5::Value>>;
    std::function<Unknown*(const void*)> unknown;

    // By name, or by an old name.
    [[nodiscard]] const Member* find(std::string_view name) const noexcept;
    [[nodiscard]] const Method* find_method(std::string_view name) const noexcept;
    [[nodiscard]] const Event* find_event(std::string_view name) const noexcept;
};

template <typename T>
class Type;

// T has a describe(Type<T>&) (found by its argument). A class only: Type<T>
// has members of T.
template <typename T>
concept Described = std::is_class_v<T> && requires(Type<T>& type) { describe(type); };

// T's description, made once.
template <typename T>
const TypeInfo& type_of();

namespace detail {

template <typename>
inline constexpr bool always_false = false;

template <typename T>
struct Glm {
    static constexpr bool vector = false;
    static constexpr bool quaternion = false;
};
template <glm::length_t L, typename T, glm::qualifier Q>
struct Glm<glm::vec<L, T, Q>> {
    static constexpr bool vector = true;
    static constexpr bool quaternion = false;
    static constexpr std::uint8_t arity = static_cast<std::uint8_t>(L);
    using Item = T;
};
template <typename T, glm::qualifier Q>
struct Glm<glm::qua<T, Q>> {
    static constexpr bool vector = false;
    static constexpr bool quaternion = true;
    static constexpr std::uint8_t arity = 4;
    using Item = T;
};

template <typename T>
struct List {
    static constexpr bool any = false;
};
template <typename T, typename A>
struct List<std::vector<T, A>> {
    static constexpr bool any = true;
    static constexpr std::size_t fixed = 0;
    using Item = T;
};
template <typename T, std::size_t N>
struct List<std::array<T, N>> {
    static constexpr bool any = true;
    static constexpr std::size_t fixed = N;
    using Item = T;
};

template <typename T>
struct Optional : std::false_type {};
template <typename T>
struct Optional<std::optional<T>> : std::true_type {
    using Item = T;
};

template <typename T>
constexpr Scalar scalar_of() {
    if constexpr (std::is_same_v<T, float>) return Scalar::f32;
    else if constexpr (std::is_floating_point_v<T>) return Scalar::f64;
    else if constexpr (std::is_signed_v<T>)
        return sizeof(T) == 1 ? Scalar::i8 : sizeof(T) == 2 ? Scalar::i16 : sizeof(T) == 4 ? Scalar::i32 : Scalar::i64;
    else
        return sizeof(T) == 1 ? Scalar::u8 : sizeof(T) == 2 ? Scalar::u16 : sizeof(T) == 4 ? Scalar::u32 : Scalar::u64;
}

// A whole number (or a whole real) in T's range.
template <typename T>
bool to_whole(const Value& value, T& out) {
    std::int64_t whole = 0;
    if (const auto* number = std::get_if<std::int64_t>(&value)) {
        whole = *number;
    } else if (const auto* real = std::get_if<double>(&value)) {
        if (!(*real >= -9.2233720368547758e18 && *real < 9.2233720368547758e18)) return false;
        whole = static_cast<std::int64_t>(*real);
        if (static_cast<double>(whole) != *real) return false;
    } else {
        return false;
    }
    if (!std::in_range<T>(whole)) return false;
    out = static_cast<T>(whole);
    return true;
}

bool to_real(const Value& value, double& out);

// What a function gives and takes: a member function's parameters; a free
// function's or a lambda's with the object first (`All`).
template <typename F>
struct Signature;
template <typename R, typename C, typename... A>
struct Signature<R (C::*)(A...)> {
    using Result = R;
    using All = std::tuple<std::remove_cvref_t<A>...>;
};
template <typename R, typename C, typename... A>
struct Signature<R (C::*)(A...) const> : Signature<R (C::*)(A...)> {};
template <typename R, typename C, typename... A>
struct Signature<R (C::*)(A...) noexcept> : Signature<R (C::*)(A...)> {};
template <typename R, typename C, typename... A>
struct Signature<R (C::*)(A...) const noexcept> : Signature<R (C::*)(A...)> {};
template <typename R, typename... A>
struct Signature<R (*)(A...)> {
    using Result = R;
    using All = std::tuple<std::remove_cvref_t<A>...>;
};
template <typename R, typename... A>
struct Signature<R (*)(A...) noexcept> : Signature<R (*)(A...)> {};

template <typename Tuple>
struct Tail;
template <typename Head, typename... Rest>
struct Tail<std::tuple<Head, Rest...>> {
    using Type = std::tuple<Rest...>;
};

// A method's parameters without the object.
template <typename F>
struct Parameters {
    using Type = typename Tail<typename Signature<decltype(&F::operator())>::All>::Type; // a lambda
    using Result = typename Signature<decltype(&F::operator())>::Result;
};
template <typename F>
    requires std::is_member_function_pointer_v<F>
struct Parameters<F> {
    using Type = typename Signature<F>::All;
    using Result = typename Signature<F>::Result;
};
template <typename F>
    requires std::is_pointer_v<F>
struct Parameters<F> {
    using Type = typename Tail<typename Signature<F>::All>::Type;
    using Result = typename Signature<F>::Result;
};

std::string signature_text(const std::vector<Parameter>& parameters, bool returns, const ValueType& result);
// A description just made: its steps in order; a wrong one (a versioned
// type with a member "version", a step from a version it never had) throws
// std::logic_error at the first type_of<T>().
void check(TypeInfo& type);

} // namespace detail

// How a value of C++ type M is reached and converted.
template <typename M>
ValueType value_type() {
    ValueType type;
    if constexpr (detail::Optional<M>::value) {
        using Item = typename detail::Optional<M>::Item;
        type = value_type<Item>();
        static_assert(!detail::List<Item>::any && !Described<Item>, "reflect: an optional holds a single value");
        type.optional = true;
        auto get = type.get;
        auto set = type.set;
        type.get = [get](const void* p) -> Value {
            const auto& held = *static_cast<const M*>(p);
            return held ? get(&*held) : Value{};
        };
        type.set = [set](void* p, const Value& value) {
            auto& held = *static_cast<M*>(p);
            if (std::holds_alternative<std::monostate>(value)) {
                held.reset();
                return true;
            }
            Item item = held.value_or(Item{});
            if (!set(&item, value)) return false;
            held = std::move(item);
            return true;
        };
    } else if constexpr (std::is_same_v<M, bool>) {
        type.kind = Kind::boolean;
        type.get = [](const void* p) -> Value { return *static_cast<const bool*>(p); };
        type.set = [](void* p, const Value& value) {
            const auto* held = std::get_if<bool>(&value);
            if (held) *static_cast<bool*>(p) = *held;
            return held != nullptr;
        };
    } else if constexpr (std::is_enum_v<M>) {
        static_assert(detail::always_false<M>, "reflect: an enum is described by choice()");
    } else if constexpr (std::is_integral_v<M>) {
        type.kind = Kind::integer;
        type.scalar = detail::scalar_of<M>();
        type.get = [](const void* p) -> Value { return static_cast<std::int64_t>(*static_cast<const M*>(p)); };
        type.set = [](void* p, const Value& value) { return detail::to_whole(value, *static_cast<M*>(p)); };
    } else if constexpr (std::is_floating_point_v<M>) {
        type.kind = Kind::real;
        type.scalar = detail::scalar_of<M>();
        type.get = [](const void* p) -> Value { return static_cast<double>(*static_cast<const M*>(p)); };
        type.set = [](void* p, const Value& value) {
            double real = 0.0;
            if (!detail::to_real(value, real)) return false;
            *static_cast<M*>(p) = static_cast<M>(real);
            return true;
        };
    } else if constexpr (std::is_same_v<M, std::string> || std::is_same_v<M, AssetPath>) {
        type.kind = std::is_same_v<M, std::string> ? Kind::text : Kind::asset;
        type.get = [](const void* p) -> Value {
            if constexpr (std::is_same_v<M, std::string>) return *static_cast<const M*>(p);
            else return static_cast<const M*>(p)->path;
        };
        type.set = [](void* p, const Value& value) {
            const auto* held = std::get_if<std::string>(&value);
            if (!held) return false;
            if constexpr (std::is_same_v<M, std::string>) *static_cast<M*>(p) = *held;
            else static_cast<M*>(p)->path = *held;
            return true;
        };
    } else if constexpr (std::is_same_v<M, ObjectRef>) {
        type.kind = Kind::object;
        type.scalar = Scalar::u64;
        type.get = [](const void* p) -> Value { return static_cast<std::int64_t>(static_cast<const M*>(p)->id); };
        type.set = [](void* p, const Value& value) {
            if (std::holds_alternative<std::monostate>(value)) {
                static_cast<M*>(p)->id = 0;
                return true;
            }
            return detail::to_whole(value, static_cast<M*>(p)->id);
        };
    } else if constexpr (detail::Glm<M>::vector || detail::Glm<M>::quaternion) {
        using Item = typename detail::Glm<M>::Item;
        constexpr std::uint8_t arity = detail::Glm<M>::arity;
        type.kind = Kind::vector;
        type.scalar = detail::scalar_of<Item>();
        type.arity = arity;
        type.quaternion = detail::Glm<M>::quaternion;
        type.get = [](const void* p) -> Value {
            const auto& held = *static_cast<const M*>(p);
            Vector out{};
            if constexpr (detail::Glm<M>::quaternion) {
                out = {held.x, held.y, held.z, held.w};
            } else {
                for (glm::length_t i = 0; i < static_cast<glm::length_t>(arity); ++i) out[static_cast<std::size_t>(i)] = held[i];
            }
            return out;
        };
        type.set = [](void* p, const Value& value) {
            const auto* given = std::get_if<Vector>(&value);
            if (!given) return false;
            auto& held = *static_cast<M*>(p);
            if constexpr (detail::Glm<M>::quaternion) {
                held.x = static_cast<Item>((*given)[0]);
                held.y = static_cast<Item>((*given)[1]);
                held.z = static_cast<Item>((*given)[2]);
                held.w = static_cast<Item>((*given)[3]);
            } else {
                for (glm::length_t i = 0; i < static_cast<glm::length_t>(arity); ++i)
                    held[i] = static_cast<Item>((*given)[static_cast<std::size_t>(i)]);
            }
            return true;
        };
    } else if constexpr (detail::List<M>::any) {
        using Item = typename detail::List<M>::Item;
        static_assert(!std::is_same_v<Item, bool>, "reflect: std::vector<bool> has no items to point at");
        type.kind = Kind::list;
        type.fixed = detail::List<M>::fixed;
        type.element = std::make_shared<const ValueType>(value_type<Item>());
        type.size = [](const void* p) { return static_cast<const M*>(p)->size(); };
        type.resize = [](void* p, const std::size_t count) {
            if constexpr (detail::List<M>::fixed == 0) static_cast<M*>(p)->resize(count);
            else (void)p, (void)count;
        };
        type.item = [](const void* p, const std::size_t i) -> void* {
            return const_cast<Item*>(&(*static_cast<const M*>(p))[i]);
        };
    } else if constexpr (Described<M>) {
        type.kind = Kind::structure;
        type.structure = &type_of<M>();
    } else {
        static_assert(detail::always_false<M>, "reflect: a type of field not known (a struct needs its describe())");
    }
    return type;
}

// An enum's values by the names given (written by name, read by name or number).
template <typename E>
ValueType choice_type(std::vector<std::pair<std::int64_t, std::string>> names) {
    using U = std::underlying_type_t<E>;
    ValueType type;
    type.kind = Kind::choice;
    type.scalar = detail::scalar_of<U>();
    type.choices = names;
    type.get = [names](const void* p) -> Value {
        const auto held = static_cast<std::int64_t>(static_cast<U>(*static_cast<const E*>(p)));
        for (const auto& [value, name] : names) {
            if (value == held) return name;
        }
        return held;
    };
    type.set = [names](void* p, const Value& value) {
        if (const auto* name = std::get_if<std::string>(&value)) {
            for (const auto& [number, known] : names) {
                if (known != *name) continue;
                *static_cast<E*>(p) = static_cast<E>(static_cast<U>(number));
                return true;
            }
            return false;
        }
        U number{};
        if (!detail::to_whole(value, number)) return false;
        *static_cast<E*>(p) = static_cast<E>(number);
        return true;
    };
    return type;
}

// What describe() is given: adds T's members in the order they are shown and
// written.
template <typename T>
class Type {
public:
    explicit Type(TypeInfo& info) : info_(info) {}

    void name(const std::string_view name) { info_.name = name; }

    template <typename M>
    void field(const std::string_view name, M T::*pointer, const Meta& meta = {}) {
        auto& member = add(name, meta);
        member.type = value_type<M>();
        member.address = [pointer](const void* object) -> void* {
            return const_cast<M*>(&(static_cast<const T*>(object)->*pointer));
        };
    }

    template <typename E>
    void choice(const std::string_view name, E T::*pointer,
                std::initializer_list<std::pair<std::type_identity_t<E>, std::string_view>> names, const Meta& meta = {}) {
        static_assert(std::is_enum_v<E>, "reflect: choice() is for an enum");
        std::vector<std::pair<std::int64_t, std::string>> list;
        for (const auto& [value, label] : names)
            list.emplace_back(static_cast<std::int64_t>(static_cast<std::underlying_type_t<E>>(value)), std::string(label));
        auto& member = add(name, meta);
        member.type = choice_type<E>(std::move(list));
        member.address = [pointer](const void* object) -> void* {
            return const_cast<E*>(&(static_cast<const T*>(object)->*pointer));
        };
    }

    // Read only: a getter (a member function or anything callable with a
    // const T&).
    template <typename Getter>
    void property(const std::string_view name, Getter getter, const Meta& meta = {}) {
        using V = std::remove_cvref_t<std::invoke_result_t<Getter, const T&>>;
        auto& member = add(name, meta);
        member.type = value_type<V>();
        member.property = true;
        member.read_only = true;
        member.load = [getter](const void* object) -> std::shared_ptr<void> {
            return std::make_shared<V>(std::invoke(getter, *static_cast<const T*>(object)));
        };
    }

    // A getter and a setter (given the value, moved).
    template <typename Getter, typename Setter>
    void property(const std::string_view name, Getter getter, Setter setter, const Meta& meta = {}) {
        using V = std::remove_cvref_t<std::invoke_result_t<Getter, const T&>>;
        property(name, getter, meta);
        auto& member = info_.members.back();
        member.read_only = false;
        member.store = [setter](void* object, void* value) {
            std::invoke(setter, *static_cast<T*>(object), std::move(*static_cast<V*>(value)));
        };
    }

    // A field renamed: files with the old name still read.
    void renamed(const std::string_view old_name, const std::string_view name) {
        info_.renamed.emplace_back(std::string(old_name), std::string(name));
    }

    // A method called by values: a member function, or a function or lambda
    // taking the object first. Its parameters and its result are single
    // values (numbers, bool, texts, vectors, ObjectRef, AssetPath, optional
    // of them); what takes or gives more is bound by the host (below).
    template <typename F>
        requires(!std::is_same_v<std::remove_cvref_t<F>, MethodMeta>)
    void method(const std::string_view name, F function, const MethodMeta& meta = {}) {
        using P = detail::Parameters<F>;
        auto& method = add_method(name, meta);
        bind(method, std::move(function), static_cast<typename P::Type*>(nullptr), static_cast<std::type_identity<typename P::Result>*>(nullptr));
        if (!meta.signature.empty()) method.signature = meta.signature; // its own words for it
    }

    // A method the host binds (the Luau handles: ModHost::bind_method): the
    // description has its name, side, phase and signature.
    void method(const std::string_view name, const MethodMeta& meta) {
        auto& method = add_method(name, meta);
        method.signature = meta.signature;
    }

    void event(const std::string_view name, const EventMeta& meta = {}) {
        auto& event = info_.events.emplace_back();
        event.name = name;
        event.side = meta.side;
        event.signature = meta.signature;
    }

    // A structure's own place for the members it does not know.
    void unknown(TypeInfo::Unknown T::*pointer) {
        info_.unknown = [pointer](const void* object) { return const_cast<TypeInfo::Unknown*>(&(static_cast<const T*>(object)->*pointer)); };
    }

    // The version of the members in the files, from 1 (the default). With a
    // change the files cannot read as they are: the next number here and a
    // migrate() from the last one.
    void version(const int version) { info_.version = version; }

    // The members a file of version `from` has (a JSON5 object, as written)
    // made those of `from + 1`: rename_member, take_member, or by hand.
    void migrate(const int from, std::function<void(core::json5::Value& members)> step) {
        info_.steps.push_back({from, std::move(step)});
    }

private:
    Method& add_method(const std::string_view name, const MethodMeta& meta) {
        auto& method = info_.methods.emplace_back();
        method.name = name;
        method.side = meta.side;
        method.phase = meta.phase;
        method.policy = meta.policy;
        for (const auto parameter : meta.parameters) method.parameters.push_back({std::string(parameter), {}});
        return method;
    }

    template <typename F, typename R, typename... A>
    void bind(Method& method, F function, std::tuple<A...>*, std::type_identity<R>*) {
        static_assert(((!detail::List<A>::any && !Described<A>) && ...), "reflect: a method's parameter is a single value");
        static_assert(std::is_void_v<R> || (!detail::List<std::remove_cvref_t<R>>::any && !Described<std::remove_cvref_t<R>>),
                      "reflect: a method gives back a single value");
        struct Types {
            std::vector<ValueType> parameters;
            ValueType result;
        };
        auto types = std::make_shared<Types>();
        types->parameters = {value_type<A>()...};
        method.parameters.resize(sizeof...(A));
        for (std::size_t i = 0; i < sizeof...(A); ++i) {
            if (method.parameters[i].name.empty()) method.parameters[i].name = "a" + std::to_string(i + 1);
            method.parameters[i].type = types->parameters[i];
        }
        if constexpr (!std::is_void_v<R>) {
            types->result = value_type<std::remove_cvref_t<R>>();
            method.returns = true;
            method.result = types->result;
        }
        method.signature = detail::signature_text(method.parameters, method.returns, method.result);
        method.call = [function = std::move(function), types](void* object, const std::span<const Value> arguments, Value& result) -> bool {
            if (arguments.size() > sizeof...(A)) return false;
            std::tuple<A...> held{};
            // Each given argument into its place; one left out must be optional.
            const auto fill = [&]<std::size_t... I>(std::index_sequence<I...>) {
                return ((I < arguments.size() ? types->parameters[I].set(&std::get<I>(held), arguments[I]) : types->parameters[I].optional) && ...);
            };
            if (!fill(std::index_sequence_for<A...>{})) return false;
            auto& self = *static_cast<T*>(object);
            if constexpr (std::is_void_v<R>) {
                std::apply([&](A&... a) { std::invoke(function, self, std::move(a)...); }, held);
                result = Value{};
            } else {
                auto given = std::apply([&](A&... a) -> std::remove_cvref_t<R> { return std::invoke(function, self, std::move(a)...); }, held);
                result = types->result.get(&given);
            }
            return true;
        };
    }

    Member& add(const std::string_view name, const Meta& meta) {
        auto& member = info_.members.emplace_back();
        member.name = name;
        member.meta = meta;
        return member;
    }

    TypeInfo& info_;
};

template <typename T>
const TypeInfo& type_of() {
    static_assert(Described<T>, "reflect: no describe(reflect::Type<T>&) for this type");
    static const TypeInfo info = [] {
        TypeInfo made;
        Type<T> type(made);
        describe(type);
        detail::check(made);
        return made;
    }();
    return info;
}

// The files' side: a described object as a JSON5 object of its saved
// members in their order (fields, properties with a setter); a float's
// numbers marked single.
[[nodiscard]] core::json5::Value to_json5(const TypeInfo& type, const void* object);
[[nodiscard]] core::json5::Value to_json5(const ValueType& type, const void* value);

struct Reading {
    // What was wrong, with its place ("line 3, column 7: Light.range: a
    // number expected"); the member keeps what it had (its default).
    std::vector<std::string> issues;
    // The members the type does not know (a newer build's), kept as they
    // were when given; an issue otherwise.
    std::vector<std::pair<std::string, core::json5::Value>>* unknown = nullptr;
    // A member that is not the type's (a component's "type").
    std::string_view skip;
    // The members are a running game's of this build (the network's): read
    // as this version's whatever "version" they have, no migration.
    bool live = false;
};

// Reads a JSON5 object into a described object: a member missing keeps what
// it has. Members of an older version of the type (their "version", 1 when
// they have none) are migrated first; a newer version's are read as far as
// they are known, with an issue.
void from_json5(const TypeInfo& type, void* object, const core::json5::Value& source, Reading& reading);

// The version the members of `source` were written with: their "version",
// 1 when they have none (or when the type has a member of that name).
[[nodiscard]] int stored_version(const TypeInfo& type, const core::json5::Value& source);
// The members of version `from` made this version's (the type's steps, or
// its migrate), and their "version" with them.
void migrate(const TypeInfo& type, core::json5::Value& members, int from);

// For a migration's step. A member renamed (false: there was none of the
// old name); one taken out (none: there was none).
bool rename_member(core::json5::Value& members, std::string_view old_name, std::string_view name);
std::optional<core::json5::Value> take_member(core::json5::Value& members, std::string_view name);
void set_member(core::json5::Value& members, std::string_view name, core::json5::Value value);

// A value inside a described object by its path: members by their names
// through structures ("brakes.max_brake_force"), a list's item by its
// number from 1 ("couplings.2.stiffness_tension"). `object` null: the
// types only (no address, a list's length not checked).
struct Place {
    const ValueType* type = nullptr; // null: `error` says why
    void* address = nullptr;
    const Member* member = nullptr;  // the last member named on the way: its Meta
    bool internal = false;           // a member on the way is the engine's own
    bool spawn = false;              // a member on the way is set only as the thing is made
    std::string error;
};
[[nodiscard]] Place place_of(const TypeInfo& type, void* object, std::string_view path);
// One value read as from_json5 reads a member's (a wrong one: an issue, the
// value kept); `name` is what the issues call it.
void from_json5(const ValueType& type, void* value, const core::json5::Value& source, Reading& reading, std::string_view name);

// The network's side (docs/scripting.md, "Replication"): the replicated
// members of a described object as a JSON5 object, read back by from_json5
// (Reading::live). `whole`: all of them, for a receiver new to the thing;
// else those `changed` says changed (by the member's place in
// TypeInfo::members), without the ones sent only at first (Meta::initial).
[[nodiscard]] core::json5::Value replicated_to_json5(const TypeInfo& type, const void* object, bool whole,
                                                     const std::function<bool(std::size_t member)>& changed);

// A typed view of type_of<T>() for the common case.
template <typename T>
[[nodiscard]] core::json5::Value to_json5(const T& object) {
    return to_json5(type_of<T>(), &object);
}
template <typename T>
void from_json5(T& object, const core::json5::Value& source, Reading& reading) {
    from_json5(type_of<T>(), &object, source, reading);
}

} // namespace openrts::reflect
