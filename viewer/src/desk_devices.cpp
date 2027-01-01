// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The configuration manager's device notifications are Windows 8+: set
// before any header that brings <windows.h> (the compiler's pre-included
// hooks bring mingw's default 0x0601).
#ifdef _WIN32
#if !defined(_WIN32_WINNT) || (_WIN32_WINNT < 0x0602)
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#if !defined(WINVER) || (WINVER < 0x0602)
#undef WINVER
#define WINVER 0x0602
#endif
#endif

#include "desk_devices.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
// The configuration manager's device notifications are Windows 8+.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#ifndef WINVER
#define WINVER _WIN32_WINNT
#endif
#include <windows.h>
// After windows.h.
#include <cfgmgr32.h>
#include <hidsdi.h>
#include <hidusage.h>
#ifndef HID_USAGE_GENERIC_MULTI_AXIS_CONTROLLER
#define HID_USAGE_GENERIC_MULTI_AXIS_CONTROLLER 0x08
#endif
#elif defined(OPENRTS_HAS_GLFW)
#include <GLFW/glfw3.h>
#endif

#include <openrts/core/json5.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

const DeskAxis* DeskDevice::axis(const std::string_view wanted) const noexcept {
    for (const auto& a : axes)
        if (a.name == wanted) return &a;
    return nullptr;
}

const DeskButton* DeskDevice::button(const std::string_view wanted) const noexcept {
    for (const auto& b : buttons)
        if (b.name == wanted) return &b;
    return nullptr;
}

std::string DeskRegistry::take(const std::uint16_t vendor, const std::uint16_t product, const std::string& serial, const std::string& path,
                               const std::string& name, const std::vector<std::string>& here) {
    char make[16];
    std::snprintf(make, sizeof make, "%04x:%04x", vendor, product);
    const std::string base(make);
    const auto of_make = [&](const Known& k) { return k.id == base || k.id.starts_with(base + "#"); };
    const auto free = [&](const Known& k) { return of_make(k) && std::find(here.begin(), here.end(), k.id) == here.end(); };
    Known* found = nullptr;
    for (auto& k : known_)
        if (!found && !serial.empty() && k.serial == serial && free(k)) found = &k;
    for (auto& k : known_)
        if (!found && !path.empty() && k.path == path && free(k)) found = &k;
    const auto number = [&](const std::string& id) { return id == base ? 1 : std::atoi(id.c_str() + base.size() + 1); };
    if (!found) {
        for (auto& k : known_)
            if (free(k) && (!found || number(k.id) < number(found->id))) found = &k;
    }
    if (!found) {
        int next = 1;
        for (bool again = true; again;) {
            again = false;
            for (const auto& k : known_) {
                if (of_make(k) && number(k.id) == next) {
                    ++next;
                    again = true;
                }
            }
        }
        known_.push_back({.id = next == 1 ? base : base + "#" + std::to_string(next)});
        found = &known_.back();
    }
    found->serial = serial;
    found->path = path;
    if (!name.empty()) found->name = name;
    return found->id;
}

// ---------------------------------------------------------------------------
#ifdef _WIN32

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] std::string to_utf8(const std::wstring_view text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>((std::max)(size, 0)), '\0');
    if (size > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// HID's names of the axes a desk has: Generic Desktop (page 1) and
// Simulation Controls (page 2; the Arduino library's rudder, throttle ...).
[[nodiscard]] std::string axis_name(const USAGE page, const USAGE usage) {
    struct Name {
        USAGE page, usage;
        const char* text;
    };
    static constexpr Name names[] = {
        {1, 0x30, "X"},        {1, 0x31, "Y"},        {1, 0x32, "Z"},           {1, 0x33, "Rx"},       {1, 0x34, "Ry"},
        {1, 0x35, "Rz"},       {1, 0x36, "Slider"},   {1, 0x37, "Dial"},        {1, 0x38, "Wheel"},    {2, 0xB0, "Aileron"},
        {2, 0xB8, "Elevator"}, {2, 0xBA, "Rudder"},   {2, 0xBB, "Throttle"},    {2, 0xC4, "Accelerator"}, {2, 0xC5, "Brake"},
        {2, 0xC6, "Clutch"},   {2, 0xC7, "Shifter"},  {2, 0xC8, "Steering"},
    };
    for (const auto& n : names)
        if (n.page == page && n.usage == usage) return n.text;
    char text[24];
    std::snprintf(text, sizeof text, "Axis %02X:%02X", page, usage);
    return text;
}

constexpr const char* hat_ways[4] = {" up", " right", " down", " left"};
constexpr USAGE hat_usage = 0x39;

// One device open for reading, on the reader's thread only.
struct OpenDesk {
    struct Value {
        HIDP_VALUE_CAPS caps{};
        USAGE usage = 0;
        enum class Kind : std::uint8_t { axis, hat, relative } kind = Kind::axis;
        std::size_t at = 0; // in shown.axes, or the first of its shown.buttons
    };
    struct Buttons {
        std::uint8_t report = 0;
        USAGE first = 0, last = 0;
        std::size_t at = 0; // the first in shown.buttons
    };

    std::wstring path;
    HANDLE file = INVALID_HANDLE_VALUE;
    HANDLE event = nullptr;
    OVERLAPPED reading{};
    bool pending = false;
    PHIDP_PREPARSED_DATA parsed = nullptr;
    HIDP_CAPS caps{};
    std::vector<Value> values;
    std::vector<Buttons> buttons;
    std::vector<char> report;
    DeskDevice shown;
    bool spoke = false;                   // a report of its own came
    std::optional<DeskDevice> asked;      // what it answered when asked (see scan), till it speaks itself
    Clock::time_point asked_from{};       // taken for true from here on

    OpenDesk() = default;
    OpenDesk(const OpenDesk&) = delete;
    OpenDesk& operator=(const OpenDesk&) = delete;
    ~OpenDesk() {
        if (pending) {
            CancelIoEx(file, &reading);
            DWORD read = 0;
            GetOverlappedResult(file, &reading, &read, TRUE);
        }
        if (parsed) HidD_FreePreparsedData(parsed);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (event) CloseHandle(event);
    }

    // What the device has, by its report descriptor. False: nothing for a desk.
    bool describe() {
        std::vector<HIDP_BUTTON_CAPS> button_caps(caps.NumberInputButtonCaps);
        USHORT count = caps.NumberInputButtonCaps;
        if (count != 0 && HidP_GetButtonCaps(HidP_Input, button_caps.data(), &count, parsed) != HIDP_STATUS_SUCCESS) count = 0;
        button_caps.resize(count);
        std::sort(button_caps.begin(), button_caps.end(), [](const HIDP_BUTTON_CAPS& a, const HIDP_BUTTON_CAPS& b) {
            return (a.IsRange ? a.Range.UsageMin : a.NotRange.Usage) < (b.IsRange ? b.Range.UsageMin : b.NotRange.Usage);
        });
        for (const auto& c : button_caps) {
            if (c.UsagePage != HID_USAGE_PAGE_BUTTON) continue;
            const USAGE first = c.IsRange ? c.Range.UsageMin : c.NotRange.Usage;
            const USAGE last = (std::min)(c.IsRange ? c.Range.UsageMax : c.NotRange.Usage, static_cast<USAGE>(512));
            if (first == 0 || last < first) continue;
            buttons.push_back({.report = c.ReportID, .first = first, .last = last, .at = shown.buttons.size()});
            for (unsigned u = first; u <= last; ++u) shown.buttons.push_back({.name = std::to_string(u)});
        }
        std::vector<HIDP_VALUE_CAPS> value_caps(caps.NumberInputValueCaps);
        count = caps.NumberInputValueCaps;
        if (count != 0 && HidP_GetValueCaps(HidP_Input, value_caps.data(), &count, parsed) != HIDP_STATUS_SUCCESS) count = 0;
        value_caps.resize(count);
        // By their usages (X, Y, Z ...), not the report's order, which HidP gives backwards.
        std::vector<Value> all;
        for (const auto& c : value_caps) {
            const bool desktop = c.UsagePage == HID_USAGE_PAGE_GENERIC, simulation = c.UsagePage == HID_USAGE_PAGE_SIMULATION;
            if (!desktop && !simulation) continue;
            const USAGE first = c.IsRange ? c.Range.UsageMin : c.NotRange.Usage;
            const USAGE last = c.IsRange ? c.Range.UsageMax : c.NotRange.Usage;
            if (!c.IsRange && c.ReportCount > 1) continue; // an array of values under one usage: no axis
            for (unsigned u = first; u <= last && all.size() < 64; ++u) {
                const bool hat = desktop && u == hat_usage;
                if (desktop && !hat && (u < 0x30 || u > 0x38)) continue;
                all.push_back({.caps = c,
                               .usage = static_cast<USAGE>(u),
                               .kind = hat ? Value::Kind::hat : c.IsAbsolute ? Value::Kind::axis : Value::Kind::relative});
            }
        }
        std::stable_sort(all.begin(), all.end(), [](const Value& a, const Value& b) {
            return std::pair{a.caps.UsagePage, a.usage} < std::pair{b.caps.UsagePage, b.usage};
        });
        std::vector<std::string> used;
        for (auto& v : all) {
            const std::string plain = v.kind == Value::Kind::hat ? "Hat" : axis_name(v.caps.UsagePage, v.usage);
            const auto alike = std::count(used.begin(), used.end(), plain);
            used.push_back(plain);
            const std::string name = alike == 0 ? plain : plain + std::to_string(alike + 1);
            if (v.kind == Value::Kind::axis) {
                v.at = shown.axes.size();
                shown.axes.push_back({.name = name});
            } else if (v.kind == Value::Kind::hat) {
                v.at = shown.buttons.size();
                for (const char* way : hat_ways) shown.buttons.push_back({.name = name + way});
            } else {
                // An encoder's turns as presses of two buttons.
                v.at = shown.buttons.size();
                shown.buttons.push_back({.name = name + "+", .down = false});
                shown.buttons.push_back({.name = name + "-", .down = false});
            }
        }
        values = std::move(all);
        report.resize((std::max<std::size_t>)(caps.InputReportByteLength, 1));
        return !shown.axes.empty() || !shown.buttons.empty();
    }

    static void press(DeskButton& b, const bool down) {
        // Only from let go: a switch found on when the device came is no press.
        if (down && b.down == false) ++b.presses;
        b.down = down;
    }

    // A report's values into `to`. True: something changed.
    bool take(char* data, const ULONG size, DeskDevice& to) const {
        const auto id = static_cast<std::uint8_t>(data[0]);
        bool changed = false;
        if (!buttons.empty()) {
            std::vector<USAGE> down(HidP_MaxUsageListLength(HidP_Input, HID_USAGE_PAGE_BUTTON, parsed));
            ULONG count = static_cast<ULONG>(down.size());
            const auto status = HidP_GetUsages(HidP_Input, HID_USAGE_PAGE_BUTTON, 0, down.data(), &count, parsed, data, size);
            if (status == HIDP_STATUS_SUCCESS) {
                down.resize(count);
                for (const auto& range : buttons) {
                    if (range.report != 0 && range.report != id) continue;
                    for (unsigned u = range.first; u <= range.last; ++u) {
                        auto& b = to.buttons[range.at + (u - range.first)];
                        const bool now = std::find(down.begin(), down.end(), static_cast<USAGE>(u)) != down.end();
                        if (b.down == now) continue;
                        press(b, now);
                        changed = true;
                    }
                }
            }
        }
        for (const auto& v : values) {
            if (v.caps.ReportID != 0 && v.caps.ReportID != id) continue;
            ULONG raw = 0;
            if (HidP_GetUsageValue(HidP_Input, v.caps.UsagePage, v.caps.LinkCollection, v.usage, &raw, parsed, data, size) != HIDP_STATUS_SUCCESS)
                continue;
            const unsigned bits = (std::min<unsigned>)(v.caps.BitSize, 32u);
            const std::uint64_t mask = bits >= 32 ? 0xFFFFFFFFull : (1ull << bits) - 1ull;
            std::int64_t low = v.caps.LogicalMin, high = v.caps.LogicalMax;
            // A descriptor that says 0 .. 65535 in two bytes is read as 0 .. -1.
            if (high <= low) {
                low = 0;
                high = static_cast<std::int64_t>(mask);
            }
            auto value = static_cast<std::int64_t>(raw & mask);
            if ((low < 0 || v.kind == Value::Kind::relative) && bits > 0 && (value & (1ll << (bits - 1))) != 0) value -= static_cast<std::int64_t>(mask) + 1;
            if (v.kind == Value::Kind::axis) {
                const auto share = static_cast<float>(std::clamp(static_cast<double>(value - low) / static_cast<double>(high - low), 0.0, 1.0));
                auto& a = to.axes[v.at];
                if (a.value == share) continue;
                a.value = share;
                changed = true;
            } else if (v.kind == Value::Kind::hat) {
                // Eight ways (or four) clockwise from up; outside the range: let go.
                const std::int64_t ways = high - low + 1;
                int eighth = -1;
                if (value >= low && value <= high && ways > 0) eighth = static_cast<int>((value - low) * 8 / ways);
                for (int k = 0; k < 4; ++k) {
                    const int off = eighth < 0 ? 4 : ((eighth - 2 * k) % 8 + 8) % 8;
                    const bool now = off <= 1 || off == 7;
                    auto& b = to.buttons[v.at + static_cast<std::size_t>(k)];
                    if (b.down == now) continue;
                    press(b, now);
                    changed = true;
                }
            } else if (value != 0) {
                to.buttons[v.at + (value > 0 ? 0 : 1)].presses += static_cast<std::uint32_t>((std::min<std::int64_t>)(std::abs(value), 16));
                changed = true;
            }
        }
        return changed;
    }

    bool read_next() {
        ResetEvent(event);
        reading = {};
        reading.hEvent = event;
        if (ReadFile(file, report.data(), static_cast<DWORD>(report.size()), nullptr, &reading) || GetLastError() == ERROR_IO_PENDING) {
            pending = true;
            return true;
        }
        return false;
    }
};

class HidDesks final : public DeskSource {
public:
    explicit HidDesks(std::vector<DeskRegistry::Known> known) {
        registry_.set_known(std::move(known));
        stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        changed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        thread_ = std::thread([this] { run(); });
    }
    ~HidDesks() override {
        SetEvent(stop_);
        if (thread_.joinable()) thread_.join();
        CloseHandle(stop_);
        CloseHandle(changed_);
    }

    bool read(std::vector<DeskDevice>& out) override {
        if (revision_.load(std::memory_order_acquire) == seen_) return false;
        const std::lock_guard lock(mutex_);
        seen_ = revision_.load(std::memory_order_relaxed);
        out = published_;
        return true;
    }

    [[nodiscard]] std::vector<DeskRegistry::Known> known() const {
        const std::lock_guard lock(mutex_);
        return registry_.known();
    }

private:
    static DWORD CALLBACK on_change(HCMNOTIFICATION, void* context, const CM_NOTIFY_ACTION action, PCM_NOTIFY_EVENT_DATA, DWORD) {
        if (action == CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL || action == CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL)
            SetEvent(static_cast<HidDesks*>(context)->changed_);
        return ERROR_SUCCESS;
    }

    void run() {
        GUID hid{};
        HidD_GetHidGuid(&hid);
        CM_NOTIFY_FILTER filter{};
        filter.cbSize = sizeof filter;
        filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
        filter.u.DeviceInterface.ClassGuid = hid;
        HCMNOTIFICATION notification = nullptr;
        const bool told = CM_Register_Notification(&filter, this, on_change, &notification) == CR_SUCCESS;
        scan(hid);
        for (;;) {
            std::vector<HANDLE> events{stop_, changed_};
            for (const auto& d : desks_)
                if (events.size() < MAXIMUM_WAIT_OBJECTS) events.push_back(d->event);
            // Not told of changes (it should not be): looked for every 3 s.
            DWORD wait = told ? INFINITE : 3000;
            const auto now = Clock::now();
            for (const auto& d : desks_) {
                if (!d->asked) continue;
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(d->asked_from - now).count();
                wait = (std::min)(wait, static_cast<DWORD>((std::max<long long>)(left, 0) + 1));
            }
            const DWORD what = WaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), FALSE, wait);
            if (what == WAIT_OBJECT_0 || what == WAIT_FAILED) break;
            bool changed = false;
            if (what == WAIT_OBJECT_0 + 1 || (what == WAIT_TIMEOUT && !told)) {
                // A device's several interfaces come one after another.
                if (WaitForSingleObject(stop_, 200) == WAIT_OBJECT_0) break;
                ResetEvent(changed_);
                scan(hid);
                continue;
            }
            // Every device whose event is set: a chatty one does not hide the rest.
            for (std::size_t i = 0; i < desks_.size();) {
                auto& d = *desks_[i];
                if (d.pending && WaitForSingleObject(d.event, 0) == WAIT_OBJECT_0) {
                    DWORD size = 0;
                    const bool good = GetOverlappedResult(d.file, &d.reading, &size, FALSE) != 0;
                    d.pending = false;
                    if (good && size > 0) {
                        const bool first = !d.spoke;
                        d.spoke = true;
                        d.asked.reset();
                        if (d.take(d.report.data(), size, d.shown) || first) changed = true;
                    }
                    if (!good || !d.read_next()) {
                        gone(i);
                        changed = true;
                        continue;
                    }
                }
                if (d.asked && Clock::now() >= d.asked_from) {
                    // It says nothing by itself (it reports changes only): as it answered.
                    d.shown = std::move(*d.asked);
                    d.asked.reset();
                    changed = true;
                }
                ++i;
            }
            if (changed) publish();
        }
        if (notification) CM_Unregister_Notification(notification);
        desks_.clear();
    }

    void gone(const std::size_t at) {
        std::cout << trf("control desk %s: gone", desks_[at]->shown.id.c_str()) << std::endl;
        desks_.erase(desks_.begin() + static_cast<std::ptrdiff_t>(at));
    }

    void scan(GUID& hid) {
        ULONG size = 0;
        std::vector<wchar_t> list;
        for (int tries = 0; tries < 3; ++tries) {
            if (CM_Get_Device_Interface_List_SizeW(&size, &hid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) return;
            list.assign(size, L'\0');
            const auto got = CM_Get_Device_Interface_ListW(&hid, nullptr, list.data(), size, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
            if (got == CR_SUCCESS) break;
            if (got != CR_BUFFER_SMALL) return;
        }
        std::vector<std::wstring> paths;
        for (const wchar_t* p = list.data(); p < list.data() + list.size() && *p; p += std::wcslen(p) + 1) paths.emplace_back(p);
        std::sort(paths.begin(), paths.end());
        for (std::size_t i = 0; i < desks_.size();) {
            if (std::find(paths.begin(), paths.end(), desks_[i]->path) == paths.end()) gone(i);
            else ++i;
        }
        for (const auto& path : paths) {
            if (std::any_of(desks_.begin(), desks_.end(), [&](const auto& d) { return d->path == path; })) continue;
            if (std::find(not_desks_.begin(), not_desks_.end(), path) != not_desks_.end()) continue;
            if (auto desk = open(path)) desks_.push_back(std::move(desk));
            else not_desks_.push_back(path);
        }
        std::erase_if(not_desks_, [&](const std::wstring& p) { return std::find(paths.begin(), paths.end(), p) == paths.end(); });
        publish();
    }

    // The device when it is a game controller; null: another kind (asked for
    // no access: a keyboard or a mouse is never read).
    std::unique_ptr<OpenDesk> open(const std::wstring& path) {
        auto d = std::make_unique<OpenDesk>();
        d->path = path;
        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof attributes;
        {
            const HANDLE look = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (look == INVALID_HANDLE_VALUE) return nullptr;
            const bool known = HidD_GetAttributes(look, &attributes) && HidD_GetPreparsedData(look, &d->parsed);
            CloseHandle(look);
            if (!known || HidP_GetCaps(d->parsed, &d->caps) != HIDP_STATUS_SUCCESS) return nullptr;
        }
        const bool desktop = d->caps.UsagePage == HID_USAGE_PAGE_GENERIC
                             && (d->caps.Usage == HID_USAGE_GENERIC_JOYSTICK || d->caps.Usage == HID_USAGE_GENERIC_GAMEPAD
                                 || d->caps.Usage == HID_USAGE_GENERIC_MULTI_AXIS_CONTROLLER);
        if (!desktop && d->caps.UsagePage != HID_USAGE_PAGE_SIMULATION) return nullptr;
        d->file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (d->file == INVALID_HANDLE_VALUE || !d->describe()) return nullptr;
        d->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        wchar_t text[128]{};
        std::string name, serial;
        if (HidD_GetProductString(d->file, text, sizeof text - sizeof(wchar_t))) name = to_utf8(text);
        std::fill(std::begin(text), std::end(text), L'\0');
        if (HidD_GetSerialNumberString(d->file, text, sizeof text - sizeof(wchar_t))) serial = to_utf8(text);
        if (name.empty()) name = "HID";
        std::vector<std::string> here;
        for (const auto& other : desks_) here.push_back(other->shown.id);
        {
            const std::lock_guard lock(mutex_);
            d->shown.id = registry_.take(attributes.VendorID, attributes.ProductID, serial, to_utf8(path), name, here);
        }
        d->shown.name = name;
        d->shown.session = ++sessions_;
        if (!d->read_next()) return nullptr;
        // Where its handles stand now: many boards report changes only. What
        // it answers is taken after half a second without a word of its own
        // (some answer zeros till they have measured once).
        ask(*d);
        std::cout << trf("control desk %s: %s, axes %zu, buttons %zu", d->shown.id.c_str(), name.c_str(), d->shown.axes.size(), d->shown.buttons.size())
                  << std::endl;
        return d;
    }

    void ask(OpenDesk& d) {
        std::vector<std::uint8_t> reports;
        const auto add = [&](const std::uint8_t id) {
            if (std::find(reports.begin(), reports.end(), id) == reports.end()) reports.push_back(id);
        };
        for (const auto& v : d.values) add(v.caps.ReportID);
        for (const auto& b : d.buttons) add(b.report);
        DeskDevice answer = d.shown;
        bool any = false;
        for (const auto id : reports) {
            std::vector<char> data(d.report.size(), 0);
            data[0] = static_cast<char>(id);
            if (!HidD_GetInputReport(d.file, data.data(), static_cast<ULONG>(data.size()))) continue;
            d.take(data.data(), static_cast<ULONG>(data.size()), answer);
            any = true;
        }
        if (!any) return;
        d.asked = std::move(answer);
        d.asked_from = Clock::now() + std::chrono::milliseconds(500);
    }

    void publish() {
        const std::lock_guard lock(mutex_);
        published_.clear();
        for (const auto& d : desks_) published_.push_back(d->shown);
        revision_.fetch_add(1, std::memory_order_release);
    }

    HANDLE stop_ = nullptr, changed_ = nullptr;
    std::thread thread_;
    mutable std::mutex mutex_;
    std::vector<DeskDevice> published_;
    std::atomic<std::uint64_t> revision_{0};
    std::uint64_t seen_ = 0;
    DeskRegistry registry_;
    // The reader's thread's.
    std::vector<std::unique_ptr<OpenDesk>> desks_;
    std::vector<std::wstring> not_desks_; // other HID devices, looked at once
    std::uint32_t sessions_ = 0;
};

} // namespace

std::unique_ptr<DeskSource> system_desks(std::vector<DeskRegistry::Known> known) { return std::make_unique<HidDesks>(std::move(known)); }

std::vector<DeskRegistry::Known> known_desks(const DeskSource& source) {
    const auto* hid = dynamic_cast<const HidDesks*>(&source);
    return hid ? hid->known() : std::vector<DeskRegistry::Known>{};
}

#else // elsewhere: GLFW's joysticks, read on the caller's (the main) thread

namespace {

class GlfwDesks final : public DeskSource {
public:
    explicit GlfwDesks(std::vector<DeskRegistry::Known> known) { registry_.set_known(std::move(known)); }

    bool read(std::vector<DeskDevice>& out) override {
        std::vector<DeskDevice> now;
#ifdef OPENRTS_HAS_GLFW
        std::vector<std::string> here;
        for (int j = GLFW_JOYSTICK_1; j <= GLFW_JOYSTICK_LAST; ++j) {
            const auto slot = static_cast<std::size_t>(j - GLFW_JOYSTICK_1);
            if (glfwJoystickPresent(j) != GLFW_TRUE) {
                slots_[slot] = {};
                continue;
            }
            auto& d = slots_[slot];
            if (d.id.empty()) {
                // The GUID as SDL's: the bus, 0, the vendor, 0, the product (little-endian hex).
                const std::string guid = glfwGetJoystickGUID(j) ? glfwGetJoystickGUID(j) : "";
                const auto word = [&](const std::size_t at) -> std::uint16_t {
                    if (guid.size() < at + 4) return 0;
                    const auto byte = [&](const std::size_t k) {
                        unsigned v = 0;
                        std::from_chars(guid.data() + k, guid.data() + k + 2, v, 16);
                        return v;
                    };
                    return static_cast<std::uint16_t>(byte(at) | byte(at + 2) << 8);
                };
                const char* name = glfwGetJoystickName(j);
                d.name = name ? name : "";
                for (const auto& s : slots_)
                    if (&s != &d && !s.id.empty()) here.push_back(s.id);
                d.id = registry_.take(word(8), word(16), "", "slot" + std::to_string(j), d.name, here);
                d.session = ++sessions_;
                int count = 0;
                static constexpr const char* axis_names[] = {"X", "Y", "Z", "Rx", "Ry", "Rz", "Slider", "Slider2"};
                (void)glfwGetJoystickAxes(j, &count);
                for (int i = 0; i < count; ++i) d.axes.push_back({.name = i < 8 ? axis_names[i] : "Axis " + std::to_string(i + 1)});
                (void)glfwGetJoystickButtons(j, &count);
                for (int i = 0; i < count; ++i) d.buttons.push_back({.name = std::to_string(i + 1)});
            }
            int count = 0;
            if (const float* axes = glfwGetJoystickAxes(j, &count))
                for (std::size_t i = 0; i < d.axes.size() && i < static_cast<std::size_t>(count); ++i) d.axes[i].value = (axes[i] + 1.0f) * 0.5f;
            if (const unsigned char* buttons = glfwGetJoystickButtons(j, &count)) {
                for (std::size_t i = 0; i < d.buttons.size() && i < static_cast<std::size_t>(count); ++i) {
                    const bool down = buttons[i] == GLFW_PRESS;
                    if (down && d.buttons[i].down == false) ++d.buttons[i].presses;
                    d.buttons[i].down = down;
                }
            }
            now.push_back(d);
        }
#endif
        out = std::move(now);
        return true;
    }

    [[nodiscard]] const DeskRegistry& registry() const noexcept { return registry_; }

private:
    DeskRegistry registry_;
    std::vector<DeskDevice> slots_{16};
    std::uint32_t sessions_ = 0;
};

} // namespace

std::unique_ptr<DeskSource> system_desks(std::vector<DeskRegistry::Known> known) { return std::make_unique<GlfwDesks>(std::move(known)); }

std::vector<DeskRegistry::Known> known_desks(const DeskSource& source) {
    const auto* glfw = dynamic_cast<const GlfwDesks*>(&source);
    return glfw ? glfw->registry().known() : std::vector<DeskRegistry::Known>{};
}

#endif

// ---------------------------------------------------------------------------
// The scripted desk.

std::unique_ptr<ScriptedDesks> ScriptedDesks::load(const std::filesystem::path& file, std::string& error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = "cannot be opened";
        return nullptr;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return parse(text, error);
}

std::unique_ptr<ScriptedDesks> ScriptedDesks::parse(const std::string_view text, std::string& error) {
    const auto read = core::json5::parse(text);
    if (!read.ok() || !read.value->is_object()) {
        error = read.ok() ? "no object" : read.error;
        return nullptr;
    }
    auto out = std::make_unique<ScriptedDesks>();
    if (const auto* devices = read.value->find("devices"); devices && devices->is_array()) {
        for (const auto& d : devices->items) {
            Device made;
            if (const auto* id = d.find("id"); id && id->is_string()) made.shown.id = id->string;
            if (const auto* name = d.find("name"); name && name->is_string()) made.shown.name = name->string;
            if (const auto* axes = d.find("axes"); axes && axes->is_array())
                for (const auto& a : axes->items) made.shown.axes.push_back({.name = a.string});
            if (const auto* buttons = d.find("buttons"); buttons && buttons->is_number())
                for (int i = 1; i <= static_cast<int>(buttons->number); ++i) made.shown.buttons.push_back({.name = std::to_string(i), .down = false});
            if (made.shown.id.empty()) {
                error = "a device without an id";
                return nullptr;
            }
            made.shown.session = ++out->sessions_;
            out->devices_.push_back(std::move(made));
        }
    }
    if (const auto* events = read.value->find("events"); events && events->is_array()) {
        for (const auto& e : events->items) {
            Event made;
            const auto number = [&](const char* key) {
                const auto* v = e.find(key);
                return v && v->is_number() ? std::optional<double>{v->number} : std::nullopt;
            };
            const auto truth = [&](const char* key) {
                const auto* v = e.find(key);
                return v && v->is_boolean() ? std::optional<bool>{v->boolean} : std::nullopt;
            };
            made.at = number("at").value_or(0.0);
            made.over = number("over").value_or(0.0);
            made.device = static_cast<std::size_t>((std::max)(number("device").value_or(0.0), 0.0));
            if (const auto to = number("to")) made.to = static_cast<float>(*to);
            made.down = truth("down");
            made.here = truth("here");
            if (const auto* a = e.find("axis"); a && a->is_string()) made.axis = a->string;
            if (const auto* b = e.find("button"); b && b->is_string()) made.button = b->string;
            if (made.device >= out->devices_.size()) {
                error = e.where() + ": no such device";
                return nullptr;
            }
            out->events_.push_back(std::move(made));
        }
        std::stable_sort(out->events_.begin(), out->events_.end(), [](const Event& a, const Event& b) { return a.at < b.at; });
    }
    return out;
}

bool ScriptedDesks::read(std::vector<DeskDevice>& out) {
    bool changed = !std::exchange(read_, true);
    for (auto& e : events_) {
        if (e.done || e.at > now_) continue;
        auto& d = devices_[e.device];
        if (e.here) {
            if (*e.here && !d.here) d.shown.session = ++sessions_;
            d.here = *e.here;
            e.done = true;
            changed = true;
            continue;
        }
        if (!e.axis.empty()) {
            for (auto& a : d.shown.axes) {
                if (a.name != e.axis || !e.to) continue;
                if (!e.from) e.from = a.value.value_or(*e.to);
                const double share = e.over > 0.0 ? std::clamp((now_ - e.at) / e.over, 0.0, 1.0) : 1.0;
                a.value = *e.from + (*e.to - *e.from) * static_cast<float>(share);
                e.done = share >= 1.0;
                changed = true;
            }
            if (!e.from) e.done = true;
            continue;
        }
        for (auto& b : d.shown.buttons) {
            if (b.name != e.button || !e.down) continue;
            if (*e.down && b.down != true) ++b.presses;
            b.down = *e.down;
        }
        e.done = true;
        changed = true;
    }
    if (!changed) return false;
    out.clear();
    for (const auto& d : devices_)
        if (d.here) out.push_back(d.shown);
    return true;
}

} // namespace openrts::viewer
