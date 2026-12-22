#include "mp_schedule.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#endif

namespace openrts::game::mp {
namespace {

#ifdef _WIN32

struct InternetHandle {
    HINTERNET handle = nullptr;
    ~InternetHandle() {
        if (handle) WinHttpCloseHandle(handle);
    }
};

[[nodiscard]] std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

struct Response {
    int status = 0;
    std::string body;
    std::string error;
};

// A GET of one small JSON document; the token is sent when given.
[[nodiscard]] Response get_json(const std::string& url, const std::string& bearer) {
    Response response;
    const auto address = wide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts)) {
        response.error = "the address is not understood";
        return response;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength > 0) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    InternetHandle session;
    session.handle =
        WinHttpOpen(L"DTRE/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.handle) {
        response.error = "WinHTTP did not start";
        return response;
    }
    WinHttpSetTimeouts(session.handle, 5000, 5000, 10000, 15000);
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
    DWORD secure_protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    WinHttpSetOption(session.handle, WINHTTP_OPTION_SECURE_PROTOCOLS, &secure_protocols, sizeof secure_protocols);
#endif
    InternetHandle connection;
    connection.handle = WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0);
    if (!connection.handle) {
        response.error = "the site did not answer";
        return response;
    }
    InternetHandle request;
    request.handle = WinHttpOpenRequest(connection.handle, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!request.handle) {
        response.error = "the request was not made";
        return response;
    }
    std::wstring headers;
    if (!bearer.empty()) headers = L"Authorization: Bearer " + wide(bearer) + L"\r\n";
    if (!WinHttpSendRequest(request.handle, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                            headers.empty() ? 0 : static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        response.error = "the request was not sent";
        return response;
    }
    if (!WinHttpReceiveResponse(request.handle, nullptr)) {
        response.error = "the site did not answer";
        return response;
    }
    DWORD status = 0, length = sizeof(status);
    WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &length, WINHTTP_NO_HEADER_INDEX);
    response.status = static_cast<int>(status);
    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request.handle, &available) && available > 0) {
        std::string chunk(available, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request.handle, chunk.data(), available, &read) || read == 0) break;
        response.body.append(chunk.data(), read);
    }
    return response;
}

#else

struct Response {
    int status = 0;
    std::string body;
    std::string error;
};

[[nodiscard]] Response get_json(const std::string&, const std::string&) {
    Response response;
    response.error = "only Windows can ask the site";
    return response;
}

#endif

// A JSON value, just enough for the site's event: objects, arrays, strings,
// numbers, booleans and null.
struct Json {
    enum class Kind { null, boolean, number, string, array, object };

    Kind kind = Kind::null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<Json> array;
    std::vector<std::pair<std::string, Json>> object;

    [[nodiscard]] const Json* get(const std::string& key) const {
        for (const auto& [name, value] : object)
            if (name == key) return &value;
        return nullptr;
    }
};

void append_utf8(std::string& out, const unsigned int code) {
    if (code < 0x80) out.push_back(static_cast<char>(code));
    else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (code >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

struct Parser {
    const std::string& text;
    std::size_t at = 0;
    int depth = 0;

    void skip_space() {
        while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at]))) ++at;
    }

    [[nodiscard]] bool fail() {
        at = text.size();
        return false;
    }

    [[nodiscard]] bool parse_string(std::string& out) {
        if (at >= text.size() || text[at] != '"') return fail();
        ++at;
        while (at < text.size()) {
            const char c = text[at++];
            if (c == '"') return true;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (at >= text.size()) return fail();
            const char escaped = text[at++];
            switch (escaped) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned int code = 0;
                for (int i = 0; i < 4; ++i) {
                    if (at >= text.size()) return fail();
                    const char digit = text[at++];
                    code <<= 4;
                    if (digit >= '0' && digit <= '9') code |= static_cast<unsigned int>(digit - '0');
                    else if (digit >= 'a' && digit <= 'f') code |= static_cast<unsigned int>(digit - 'a' + 10);
                    else if (digit >= 'A' && digit <= 'F') code |= static_cast<unsigned int>(digit - 'A' + 10);
                    else return fail();
                }
                append_utf8(out, code);
                break;
            }
            default: return fail();
            }
        }
        return fail();
    }

    [[nodiscard]] bool parse_value(Json& value) {
        if (depth > 32) return fail();
        skip_space();
        if (at >= text.size()) return fail();
        const char c = text[at];
        if (c == '{') {
            ++at;
            ++depth;
            value.kind = Json::Kind::object;
            skip_space();
            if (at < text.size() && text[at] == '}') {
                ++at;
                --depth;
                return true;
            }
            while (true) {
                skip_space();
                std::string key;
                if (!parse_string(key)) return fail();
                skip_space();
                if (at >= text.size() || text[at] != ':') return fail();
                ++at;
                Json member;
                if (!parse_value(member)) return fail();
                value.object.emplace_back(std::move(key), std::move(member));
                skip_space();
                if (at >= text.size()) return fail();
                if (text[at] == ',') {
                    ++at;
                    continue;
                }
                if (text[at] == '}') {
                    ++at;
                    --depth;
                    return true;
                }
                return fail();
            }
        }
        if (c == '[') {
            ++at;
            ++depth;
            value.kind = Json::Kind::array;
            skip_space();
            if (at < text.size() && text[at] == ']') {
                ++at;
                --depth;
                return true;
            }
            while (true) {
                Json item;
                if (!parse_value(item)) return fail();
                value.array.push_back(std::move(item));
                skip_space();
                if (at >= text.size()) return fail();
                if (text[at] == ',') {
                    ++at;
                    continue;
                }
                if (text[at] == ']') {
                    ++at;
                    --depth;
                    return true;
                }
                return fail();
            }
        }
        if (c == '"') {
            value.kind = Json::Kind::string;
            return parse_string(value.text);
        }
        if (text.compare(at, 4, "true") == 0) {
            at += 4;
            value.kind = Json::Kind::boolean;
            value.boolean = true;
            return true;
        }
        if (text.compare(at, 5, "false") == 0) {
            at += 5;
            value.kind = Json::Kind::boolean;
            value.boolean = false;
            return true;
        }
        if (text.compare(at, 4, "null") == 0) {
            at += 4;
            value.kind = Json::Kind::null;
            return true;
        }
        // A number: lua's encoder and PHP's both write a plain one.
        const std::size_t start = at;
        if (at < text.size() && (text[at] == '-' || text[at] == '+')) ++at;
        while (at < text.size() && (std::isdigit(static_cast<unsigned char>(text[at])) || text[at] == '.' || text[at] == 'e' ||
                                    text[at] == 'E' || text[at] == '-' || text[at] == '+'))
            ++at;
        if (at == start) return fail();
        value.kind = Json::Kind::number;
        value.number = std::strtod(text.substr(start, at - start).c_str(), nullptr);
        return true;
    }
};

[[nodiscard]] std::string scalar(const Json* value) {
    if (!value) return {};
    switch (value->kind) {
    case Json::Kind::string: return value->text;
    case Json::Kind::number: {
        char text[32]{};
        if (value->number == static_cast<double>(static_cast<long long>(value->number)))
            std::snprintf(text, sizeof(text), "%lld", static_cast<long long>(value->number));
        else
            std::snprintf(text, sizeof(text), "%g", value->number);
        return text;
    }
    case Json::Kind::boolean: return value->boolean ? "true" : "false";
    default: return {};
    }
}

[[nodiscard]] std::string field(const Json& object, const char* key) { return scalar(object.get(key)); }

[[nodiscard]] bool flag(const Json& object, const char* key) {
    const Json* value = object.get(key);
    if (!value) return false;
    if (value->kind == Json::Kind::boolean) return value->boolean;
    if (value->kind == Json::Kind::number) return value->number != 0.0;
    return !value->text.empty() && value->text != "0" && value->text != "false";
}

// The site's outfits are either names or records: whatever reads as one.
[[nodiscard]] std::string outfit_text(const Json& value) {
    if (value.kind == Json::Kind::string) return value.text;
    if (value.kind != Json::Kind::object) return scalar(&value);
    for (const char* key : {"name", "title", "outfit", "loco", "locomotive", "label"}) {
        const auto text = field(value, key);
        if (!text.empty()) return text;
    }
    return {};
}

[[nodiscard]] bool parse_event(const std::string& body, Event& event) {
    Parser parser{body};
    Json root;
    if (!parser.parse_value(root)) return false;
    // The event may sit at the top or under "event".
    const Json* current = &root;
    if (root.kind == Json::Kind::object && !root.get("route")) {
        if (const Json* nested = root.get("event")) current = nested;
        else if (const Json* nested = root.get("mp")) current = nested;
    }
    if (current->kind != Json::Kind::object) return false;
    const Json& object = *current;
    event.id = field(object, "id");
    event.date = field(object, "date");
    event.route = field(object, "route");
    event.type = field(object, "mp_type");
    event.power = field(object, "power_type");
    event.outfits_open = field(object, "outfit_start");
    event.outfits_close = field(object, "outfit_end");
    event.schedule_link = field(object, "link_schedule");
    event.profile_link = field(object, "link_profile");
    event.savpe_link = field(object, "link_savpe");
    event.ps_link = field(object, "link_ps");
    event.allow_multi_outfit = flag(object, "allow_multi_outfit");
    event.extra_freight = flag(object, "extra_freight");
    event.extra_maintenance = flag(object, "extra_maintenance");
    event.extra_maneuver = flag(object, "extra_maneuver");
    event.extra_postal = flag(object, "extra_postal");
    if (const Json* taken = object.get("taken_outfits")) {
        if (taken->kind == Json::Kind::array) {
            for (const auto& item : taken->array) {
                auto text = outfit_text(item);
                if (!text.empty()) event.taken_outfits.push_back(std::move(text));
            }
        } else if (taken->kind == Json::Kind::object) {
            for (const auto& [name, value] : taken->object) {
                auto text = outfit_text(value);
                event.taken_outfits.push_back(text.empty() ? name : text);
            }
        }
    }
    return true;
}

} // namespace

Result fetch_current(const std::string& token) {
    Result result;
    const auto response = get_json("https://dark-team.ru/api/mp/current", token);
    result.status = response.status;
    if (!response.error.empty()) {
        result.error = response.error;
        return result;
    }
    if (response.status == 404) {
        result.ok = true;
        result.no_event = true;
        return result;
    }
    if (response.status != 200) {
        result.error = "the site answered " + std::to_string(response.status);
        return result;
    }
    Event event;
    if (!parse_event(response.body, event) || (event.id.empty() && event.route.empty() && event.date.empty())) {
        result.error = "the site's answer is not an event";
        return result;
    }
    result.ok = true;
    result.event = std::move(event);
    return result;
}

} // namespace openrts::game::mp
