#pragma once

// The network's one request: a GET over HTTPS (Windows: WinHTTP through
// the system's proxy, HTTP/2 where the system has it; elsewhere it fails).
// Taken out of the start menu's updates (game/src/update.cpp) for the map
// editor's tile overlays (docs/editor.md 3.4); both use it.

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::platform {

struct HttpRequest {
    std::string url;        // https:// only (anything else refused)
    std::string user_agent; // the program's own, stable across requests (required)
    // More headers ("If-None-Match", ...); none that asks not to cache.
    std::vector<std::pair<std::string, std::string>> headers;
    // The body's most bytes (more: refused, the request stopped).
    std::size_t most = 8u << 20;
};

struct HttpResponse {
    int status = 0; // 0: no answer (`error` says why)
    std::string body;
    // The answer's headers, their names in lower case.
    std::vector<std::pair<std::string, std::string>> headers;
    std::string error;
    [[nodiscard]] std::optional<std::string> header(std::string_view name) const;
};

// One GET; redirects followed. The body of any status comes back (a 304
// has none); `sink`, when given, takes the body as it comes instead (false
// stops it: `error` then only says it was stopped, the caller tells why:
// its cancel, a file it could not write).
[[nodiscard]] HttpResponse http_get(const HttpRequest& request, const std::function<bool(const char*, std::size_t)>& sink = {});

// The usual case: a 200's body, else nullopt and why ("HTTP 404", the
// system's message).
[[nodiscard]] std::optional<std::string> http_get_text(const std::string& url, std::string_view user_agent, std::string& error,
                                                       const std::vector<std::pair<std::string, std::string>>& headers = {});

} // namespace openrts::platform
