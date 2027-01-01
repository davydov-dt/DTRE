// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The editor's MCP server (docs/editor.md, "MCP"): the Model Context
// Protocol's JSON-RPC 2.0 over its Streamable HTTP transport, plain JSON
// answers (no SSE). Both eras: a client on the 2026-07-28 revision sends
// each request with its version in `_meta` and the MCP-Protocol-Version,
// Mcp-Method and Mcp-Name headers (server/discover tells it what is here);
// an older one (2025-03-26 .. 2025-11-25) begins with `initialize`.
// The endpoint has no sockets (http_server.hpp gives it them): a test
// drives it with requests directly.

#include <openrts/core/json5.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::mcp {

namespace json5 = core::json5;

// Building JSON values.
[[nodiscard]] json5::Value null_value();
[[nodiscard]] json5::Value boolean_value(bool value);
[[nodiscard]] json5::Value number_value(double value);
[[nodiscard]] json5::Value string_value(std::string text);
[[nodiscard]] json5::Value array_value(std::vector<json5::Value> items = {});
[[nodiscard]] json5::Value object_value(std::vector<std::pair<std::string, json5::Value>> members = {});
// Sets or replaces a member of an object.
void set_member(json5::Value& object, std::string key, json5::Value value);
// A JSON schema of an object with these properties ({name, schema}), the
// `required` ones listed.
[[nodiscard]] json5::Value object_schema(std::vector<std::pair<std::string, json5::Value>> properties,
                                         std::vector<std::string> required = {});
[[nodiscard]] json5::Value typed_schema(std::string type, std::string description);
[[nodiscard]] json5::Value enum_schema(std::vector<std::string> values, std::string description);
// Standard base64 (an image's bytes).
[[nodiscard]] std::string base64(std::string_view bytes);

// What a tool gives back: MCP's content items ({type: "text", text},
// {type: "image", data, mimeType}); a failure is a result with isError.
struct ToolResult {
    std::vector<json5::Value> content;
    bool error = false;
};
[[nodiscard]] json5::Value text_item(std::string text);
[[nodiscard]] json5::Value image_item(std::string base64_data, std::string mime_type);
[[nodiscard]] ToolResult text_result(std::string text, bool error = false);

// A tool answers once through its Reply, at once or later (a snapshot
// waits for the next frame drawn).
using Reply = std::function<void(ToolResult)>;

struct Tool {
    std::string name;
    std::string title;
    std::string description; // English: for the model
    json5::Value input_schema;
    bool changes = false; // it changes something: refused in the read-only mode
    std::function<void(const json5::Value& arguments, Reply reply)> call;
};

struct Resource {
    std::string uri;
    std::string name;
    std::string description;
    std::string mime_type = "text/plain";
    std::function<std::string()> read; // on the main thread
};

// Resources by a URI template (RFC 6570 level 1: openrts://editor/scene/{x}/{z}),
// listed by resources/templates/list. A URI starting with the template's part
// before its first { is given to `read`; nullopt: no such resource.
struct ResourceTemplate {
    std::string uri_template;
    std::string name;
    std::string description;
    std::string mime_type = "text/plain";
    std::function<std::optional<std::string>(const std::string& uri)> read; // on the main thread
};

struct HttpRequest {
    std::string method; // GET, POST ...
    std::string target; // /mcp
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    // A header's value by its name in any case, or nullptr.
    [[nodiscard]] const std::string* header(std::string_view name) const;
};

struct HttpResponse {
    int status = 200;
    std::string content_type;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
};

struct ServerInfo {
    std::string name = "openrts-editor";
    std::string title = "openRTS map editor";
    std::string version;
    std::string instructions; // for the model
};

// The protocol versions served, the newest first.
[[nodiscard]] const std::vector<std::string>& supported_versions();

class Endpoint {
public:
    // `token`: what Authorization: Bearer must carry (empty: none asked);
    // `port`: the one listened on, for the Origin check.
    Endpoint(ServerInfo info, std::string token, std::uint16_t port);

    // Before the server starts (the lists are read from its thread).
    void add_tool(Tool tool);
    void add_resource(Resource resource);
    void add_resource_template(ResourceTemplate resource);
    void set_port(std::uint16_t port) noexcept { port_ = port; }
    void set_read_only(bool read_only) noexcept { read_only_ = read_only; }
    [[nodiscard]] bool read_only() const noexcept { return read_only_; }

    // How a tool's call reaches the main thread: `post` queues a job there
    // (the default runs it at once, as a test wants).
    using Post = std::function<void(std::function<void()>)>;
    void set_post(Post post) { post_ = std::move(post); }
    void set_timeout(std::chrono::milliseconds timeout) noexcept { timeout_ = timeout; }
    // Asked before each call, on the thread it runs on, for what to do
    // should the call throw: what it began is to be cancelled.
    using Guard = std::function<std::function<void()>()>;
    void set_guard(Guard guard) { guard_ = std::move(guard); }

    // One request, on any thread (a tool's call waits for the main thread).
    [[nodiscard]] HttpResponse handle(const HttpRequest& request);

    // The last client that said who it is ("Claude Code 2.1"), for the
    // status bar; and the requests answered.
    [[nodiscard]] std::string client() const;
    [[nodiscard]] std::uint64_t requests() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    std::uint16_t port_ = 0;
    bool read_only_ = false;
    Post post_;
    Guard guard_;
    std::chrono::milliseconds timeout_{60000};
};

} // namespace openrts::mcp
