// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/platform/http.hpp>

#include <algorithm>
#include <cctype>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

namespace openrts::platform {

std::optional<std::string> HttpResponse::header(const std::string_view name) const {
    for (const auto& [key, value] : headers) {
        if (key.size() != name.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < key.size() && same; ++i)
            same = std::tolower(static_cast<unsigned char>(key[i])) == std::tolower(static_cast<unsigned char>(name[i]));
        if (same) return value;
    }
    return std::nullopt;
}

#ifdef _WIN32
namespace {

[[nodiscard]] std::wstring widen(const std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

[[nodiscard]] std::string narrow(const std::wstring_view text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// WinHTTP's own message for its error (in the system's language), else the number.
[[nodiscard]] std::string winhttp_message(const DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM |
                                            FORMAT_MESSAGE_IGNORE_INSERTS,
                                        GetModuleHandleW(L"winhttp.dll"), code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::string text;
    if (length > 0 && buffer) {
        text = narrow(std::wstring_view(buffer, length));
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '.')) text.pop_back();
    }
    if (buffer) LocalFree(buffer);
    return text.empty() ? "error " + std::to_string(code) : text + " (" + std::to_string(code) + ")";
}

struct Internet {
    HINTERNET handle = nullptr;
    explicit Internet(HINTERNET h) : handle(h) {}
    ~Internet() {
        if (handle) WinHttpCloseHandle(handle);
    }
    Internet(const Internet&) = delete;
    Internet& operator=(const Internet&) = delete;
};

// The raw headers ("Name: value" lines after the status line).
[[nodiscard]] std::vector<std::pair<std::string, std::string>> read_headers(HINTERNET request) {
    std::vector<std::pair<std::string, std::string>> out;
    DWORD size = 0;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &size, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return out;
    std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &size, WINHTTP_NO_HEADER_INDEX))
        return out;
    const auto text = narrow(std::wstring_view(buffer.data(), size / sizeof(wchar_t)));
    std::size_t at = 0;
    bool first = true;
    while (at < text.size()) {
        auto end = text.find("\r\n", at);
        if (end == std::string::npos) end = text.size();
        const std::string_view line(text.data() + at, end - at);
        at = end + 2;
        if (std::exchange(first, false)) continue; // the status line
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        std::string name(line.substr(0, colon));
        for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        auto value = line.substr(colon + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
        out.emplace_back(std::move(name), std::string(value));
    }
    return out;
}

// http:// to this computer itself (local tests of a site): 127.0.0.1,
// localhost, [::1], with or without a port.
[[nodiscard]] bool loopback_http(const std::string& url) {
    for (const char* host : {"http://127.0.0.1", "http://localhost", "http://[::1]"}) {
        const std::string_view prefix(host);
        if (url.rfind(prefix, 0) != 0) continue;
        if (url.size() == prefix.size()) return true;
        const char next = url[prefix.size()];
        if (next == ':' || next == '/' || next == '?') return true;
    }
    return false;
}

// One request: GET without a body, or another method with one.
HttpResponse perform(const std::wstring& method, const std::string& url, const std::string& user_agent,
                     const std::vector<std::pair<std::string, std::string>>& extra_headers, const std::string& body, const std::size_t most,
                     const std::function<bool(const char*, std::size_t)>& sink, const bool allow_loopback) {
    HttpResponse response;
    const bool secure = url.rfind("https://", 0) == 0;
    if (!secure && !(allow_loopback && loopback_http(url))) {
        response.error = "not an https address: " + url;
        return response;
    }
    if (user_agent.empty()) {
        response.error = "no User-Agent";
        return response;
    }
    const auto wide = widen(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts)) {
        response.error = winhttp_message(GetLastError());
        return response;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.lpszExtraInfo) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    // The system's proxy (Windows 8.1 on), else the older default.
    const auto agent = widen(user_agent);
    Internet session(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.handle)
        session.handle = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.handle) {
        response.error = winhttp_message(GetLastError());
        return response;
    }
    WinHttpSetTimeouts(session.handle, 10000, 10000, 15000, 30000);
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
    // GitHub and the accounts require TLS 1.2. Windows 8.1/10 have it in
    // WinHTTP by default; Windows 7 needs the update that adds it, and
    // asking for it explicitly keeps an older registry setting from falling
    // back to TLS 1.0.
    DWORD secure_protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    WinHttpSetOption(session.handle, WINHTTP_OPTION_SECURE_PROTOCOLS, &secure_protocols, sizeof secure_protocols);
#endif
#ifdef WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL
    // HTTP/2 where the system has it (Windows 10 1607 on); refused quietly before.
    DWORD protocols = WINHTTP_PROTOCOL_FLAG_HTTP2;
    WinHttpSetOption(session.handle, WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL, &protocols, sizeof(protocols));
#endif
    Internet connection(WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0));
    Internet handle(connection.handle ? WinHttpOpenRequest(connection.handle, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                           WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0)
                                      : nullptr);
    if (!handle.handle) {
        response.error = winhttp_message(GetLastError());
        return response;
    }
    std::wstring headers;
    for (const auto& [name, value] : extra_headers) headers += widen(name) + L": " + widen(value) + L"\r\n";
    // The body in one piece (a few MB at most here).
    void* data = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data());
    const auto size_sent = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(handle.handle, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                            headers.empty() ? 0 : static_cast<DWORD>(-1L), data, size_sent, size_sent, 0) ||
        !WinHttpReceiveResponse(handle.handle, nullptr)) {
        response.error = winhttp_message(GetLastError());
        return response;
    }
    DWORD status = 0;
    DWORD size = sizeof(status);
    WinHttpQueryHeaders(handle.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                        WINHTTP_NO_HEADER_INDEX);
    response.status = static_cast<int>(status);
    response.headers = read_headers(handle.handle);
    std::vector<char> buffer(64 * 1024);
    std::size_t total = 0;
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(handle.handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
            response.error = winhttp_message(GetLastError());
            return response;
        }
        if (read == 0) return response;
        total += read;
        if (total > most) {
            response.error = "the answer is larger than " + std::to_string(most) + " bytes";
            return response;
        }
        if (sink) {
            // The caller knows why (its own cancel, a file it could not
            // write: a full disk was told "cancelled", 2026-12-19) and says so.
            if (!sink(buffer.data(), read)) {
                response.error = "stopped by the receiver";
                return response;
            }
        } else {
            response.body.append(buffer.data(), read);
        }
    }
}

} // namespace

HttpResponse http_get(const HttpRequest& request, const std::function<bool(const char*, std::size_t)>& sink) {
    return perform(L"GET", request.url, request.user_agent, request.headers, {}, request.most, sink, false);
}

HttpResponse http_send(const HttpSend& request) {
    return perform(widen(request.method), request.url, request.user_agent, request.headers, request.body, request.most, {}, true);
}

#else

HttpResponse http_get(const HttpRequest&, const std::function<bool(const char*, std::size_t)>&) {
    HttpResponse response;
    response.error = "the network is reached on Windows only";
    return response;
}

HttpResponse http_send(const HttpSend&) {
    HttpResponse response;
    response.error = "the network is reached on Windows only";
    return response;
}

#endif

std::optional<std::string> http_get_text(const std::string& url, const std::string_view user_agent, std::string& error,
                                         const std::vector<std::pair<std::string, std::string>>& headers) {
    auto response = http_get({.url = url, .user_agent = std::string(user_agent), .headers = headers});
    if (!response.error.empty()) {
        error = response.error;
        return std::nullopt;
    }
    if (response.status != 200) {
        error = "HTTP " + std::to_string(response.status);
        return std::nullopt;
    }
    return std::move(response.body);
}

} // namespace openrts::platform
