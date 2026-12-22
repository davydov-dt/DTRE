#include "mp_rooms.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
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

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string error;
};

[[nodiscard]] HttpResponse request_json(const std::string& method, const std::string& url, const std::string& body,
                                        const std::string& bearer, const int timeout_ms = 0) {
    HttpResponse response;
    const auto address = wide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts)) {
        response.error = "Не удалось разобрать адрес relay.";
        return response;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (path.empty()) path = L"/";
    InternetHandle session;
    session.handle = WinHttpOpen(L"DTRE/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.handle) {
        response.error = "Нет доступа к WinHTTP.";
        return response;
    }
    if (timeout_ms > 0) WinHttpSetTimeouts(session.handle, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
    else WinHttpSetTimeouts(session.handle, 5000, 5000, 10000, 15000);
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
    DWORD secure_protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    WinHttpSetOption(session.handle, WINHTTP_OPTION_SECURE_PROTOCOLS, &secure_protocols, sizeof secure_protocols);
#endif
    InternetHandle connection;
    connection.handle = WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0);
    if (!connection.handle) {
        response.error = "Relay не отвечает.";
        return response;
    }
    InternetHandle request;
    const auto wide_method = wide(method);
    request.handle = WinHttpOpenRequest(connection.handle, wide_method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!request.handle) {
        response.error = "Не удалось создать запрос.";
        return response;
    }
    std::wstring headers = L"Content-Type: application/json\r\nAccept: application/json\r\n";
    if (!bearer.empty()) headers += L"Authorization: Bearer " + wide(bearer) + L"\r\n";
    const DWORD body_size = static_cast<DWORD>(body.size());
    const LPVOID body_data = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data());
    if (!WinHttpSendRequest(request.handle, headers.c_str(), static_cast<DWORD>(-1), body_data, body_size, body_size, 0)) {
        response.error = "Relay не ответил.";
        return response;
    }
    if (!WinHttpReceiveResponse(request.handle, nullptr)) {
        response.error = "Relay не ответил.";
        return response;
    }
    DWORD status = 0, length = sizeof(status);
    WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX);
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

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string error;
};

[[nodiscard]] HttpResponse request_json(const std::string&, const std::string&, const std::string&, const std::string&, const int = 0) {
    return {.error = "Комнаты доступны только в Windows."};
}

#endif

// A JSON value, enough for the relay's answers (the same shape as the
// multiplayer schedule's parser).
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
            return true;
        }
        if (text.compare(at, 4, "null") == 0) {
            at += 4;
            value.kind = Json::Kind::null;
            return true;
        }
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

[[nodiscard]] bool parse(const std::string& body, Json& root) {
    Parser parser{body};
    if (!parser.parse_value(root)) return false;
    parser.skip_space();
    return parser.at == body.size();
}

[[nodiscard]] std::string text_of(const Json* value) {
    if (!value) return {};
    if (value->kind == Json::Kind::string) return value->text;
    if (value->kind == Json::Kind::number) {
        char buffer[32]{};
        if (value->number == static_cast<double>(static_cast<long long>(value->number)))
            std::snprintf(buffer, sizeof buffer, "%lld", static_cast<long long>(value->number));
        else
            std::snprintf(buffer, sizeof buffer, "%g", value->number);
        return buffer;
    }
    return {};
}

[[nodiscard]] int int_of(const Json* value, const int fallback = 0) {
    if (!value) return fallback;
    if (value->kind == Json::Kind::number) return static_cast<int>(value->number);
    if (value->kind == Json::Kind::string) return std::atoi(value->text.c_str());
    return fallback;
}

[[nodiscard]] long long long_of(const Json* value) {
    if (!value) return 0;
    if (value->kind == Json::Kind::number) return static_cast<long long>(value->number);
    if (value->kind == Json::Kind::string) return std::atoll(value->text.c_str());
    return 0;
}

[[nodiscard]] std::string json_escape(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

// The relay's {"error":{"code":...,"message":...}} as a line for the menu.
[[nodiscard]] std::string error_of(const HttpResponse& response) {
    if (!response.error.empty()) return response.error;
    std::string code, message;
    Json root;
    if (parse(response.body, root) && root.kind == Json::Kind::object) {
        if (const auto* error = root.get("error"); error && error->kind == Json::Kind::object) {
            code = text_of(error->get("code"));
            message = text_of(error->get("message"));
        }
    }
    if (code == "unauthorized" || response.status == 401) return "Вход в аккаунт dark-team.ru больше не действует — войдите снова.";
    if (code == "auth_unavailable" || response.status == 503) return "Сервис аккаунтов dark-team.ru сейчас недоступен — попробуйте позже.";
    if (code == "not_found" || response.status == 404) return "Комната не найдена (возможно, хост её уже закрыл).";
    if (code == "full" || response.status == 409 && message.find("full") != std::string::npos) return "В комнате нет свободных мест.";
    if (code == "too_many_rooms") return "У аккаунта уже слишком много открытых комнат.";
    if (code == "busy") return "Relay сейчас перегружен — попробуйте позже.";
    if (code == "bad_request" && !message.empty()) return "Relay отклонил запрос: " + message + ".";
    if (!message.empty()) return message;
    if (response.status == 409) return "В комнате нет свободных мест.";
    return "Relay ответил ошибкой " + std::to_string(response.status) + ".";
}

} // namespace

std::string relay_api_base() {
    if (const char* value = std::getenv("OPENRTS_RELAY_API"); value && *value) {
        std::string text(value);
        while (!text.empty() && text.back() == '/') text.pop_back();
        return text;
    }
    return "https://builds.dark-team.ru:18444";
}

std::string relay_data_address(const std::string& host, const int native_port, const int tls_port) {
    const int port = native_port > 0 ? native_port : tls_port;
    return host + ":" + std::to_string(port);
}

RoomList list_rooms(const std::string& token) {
    RoomList result;
    const auto response = request_json("GET", relay_api_base() + "/api/mp/rooms", {}, token);
    result.status = response.status;
    if (!response.error.empty() || response.status != 200) {
        result.error = error_of(response);
        return result;
    }
    Json root;
    if (!parse(response.body, root) || root.kind != Json::Kind::object) {
        result.error = "Relay прислал неразборчивый ответ.";
        return result;
    }
    if (const auto* rooms = root.get("rooms"); rooms && rooms->kind == Json::Kind::array) {
        for (const auto& item : rooms->array) {
            if (item.kind != Json::Kind::object) continue;
            RoomSummary room;
            room.id = text_of(item.get("roomId"));
            room.title = text_of(item.get("title"));
            room.route = text_of(item.get("route"));
            room.host = text_of(item.get("host"));
            room.protocol = text_of(item.get("protocol"));
            room.gameVersion = text_of(item.get("gameVersion"));
            room.routeHash = text_of(item.get("routeHash"));
            room.players = int_of(item.get("players"));
            room.maxPlayers = int_of(item.get("maxPlayers"));
            if (!room.id.empty()) result.rooms.push_back(std::move(room));
        }
    }
    result.ok = true;
    return result;
}

RoomCreated create_room(const std::string& token, const std::string& visibility, const std::string& title,
                        const std::string& route, const int max_players) {
    RoomCreated result;
    std::string body = "{\"visibility\":\"" + json_escape(visibility) + "\",\"title\":\"" + json_escape(title) +
                       "\",\"route\":\"" + json_escape(route) + "\",\"maxPlayers\":" + std::to_string(max_players) + "}";
    const auto response = request_json("POST", relay_api_base() + "/api/mp/rooms", body, token);
    result.status = response.status;
    if (!response.error.empty() || response.status != 201) {
        result.error = error_of(response);
        return result;
    }
    Json root;
    if (!parse(response.body, root) || root.kind != Json::Kind::object) {
        result.error = "Relay прислал неразборчивый ответ.";
        return result;
    }
    result.roomId = text_of(root.get("roomId"));
    result.hostSecret = text_of(root.get("hostSecret"));
    result.dataHost = text_of(root.get("dataHost"));
    result.dataPort = int_of(root.get("dataPort"));
    result.nativeDataPort = int_of(root.get("nativeDataPort"));
    result.expiresAt = long_of(root.get("expiresAt"));
    result.ok = !result.roomId.empty() && !result.hostSecret.empty() && !result.dataHost.empty();
    if (!result.ok) result.error = "Relay не выдал комнату.";
    return result;
}

RoomJoin join_room(const std::string& token, const std::string& room_id) {
    RoomJoin result;
    const auto response = request_json("POST", relay_api_base() + "/api/mp/rooms/" + room_id + "/join", "{}", token);
    result.status = response.status;
    if (!response.error.empty() || response.status != 200) {
        result.error = error_of(response);
        return result;
    }
    Json root;
    if (!parse(response.body, root) || root.kind != Json::Kind::object) {
        result.error = "Relay прислал неразборчивый ответ.";
        return result;
    }
    result.roomId = text_of(root.get("roomId"));
    result.ticket = text_of(root.get("ticket"));
    result.dataHost = text_of(root.get("dataHost"));
    result.dataPort = int_of(root.get("dataPort"));
    result.nativeDataPort = int_of(root.get("nativeDataPort"));
    result.expiresAt = long_of(root.get("expiresAt"));
    result.ok = !result.roomId.empty() && !result.ticket.empty() && !result.dataHost.empty();
    if (!result.ok) result.error = "Relay не выдал пропуск.";
    return result;
}

RoomHeartbeat heartbeat_room(const std::string& token, const std::string& room_id) {
    RoomHeartbeat result;
    const auto response = request_json("POST", relay_api_base() + "/api/mp/rooms/" + room_id + "/heartbeat", "{}", token);
    result.status = response.status;
    if (!response.error.empty() || response.status != 200) {
        result.error = error_of(response);
        return result;
    }
    Json root;
    if (!parse(response.body, root) || root.kind != Json::Kind::object) {
        result.error = "Relay прислал неразборчивый ответ.";
        return result;
    }
    result.expiresAt = long_of(root.get("expiresAt"));
    result.players = int_of(root.get("players"));
    result.maxPlayers = int_of(root.get("maxPlayers"));
    result.ok = true;
    return result;
}

bool close_room(const std::string& token, const std::string& room_id, std::string* error) {
    const auto response = request_json("POST", relay_api_base() + "/api/mp/rooms/" + room_id + "/close", "{}", token, 3000);
    if (!response.error.empty() || response.status != 200) {
        if (error) *error = error_of(response);
        return false;
    }
    return true;
}

} // namespace openrts::game::mp
