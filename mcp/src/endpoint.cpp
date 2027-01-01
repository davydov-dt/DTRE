// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/mcp/endpoint.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <optional>

namespace openrts::mcp {

namespace {

constexpr const char* modern_version = "2026-07-28";

// JSON-RPC's and MCP's error codes.
constexpr int parse_error = -32700;
constexpr int invalid_request = -32600;
constexpr int method_not_found = -32601;
constexpr int invalid_params = -32602;
constexpr int internal_error = -32603;
constexpr int header_mismatch = -32020;
constexpr int unsupported_version = -32022;

// Every number in it is one (the parser reads JSON5: NaN and Infinity too).
[[nodiscard]] bool finite(const json5::Value& value) {
    if (value.is_number()) return std::isfinite(value.number);
    return std::all_of(value.items.begin(), value.items.end(), [](const json5::Value& v) { return finite(v); })
           && std::all_of(value.members.begin(), value.members.end(), [](const auto& m) { return finite(m.second); });
}

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

[[nodiscard]] const json5::Value* member(const json5::Value* object, const std::string_view key) {
    return object && object->is_object() ? object->find(key) : nullptr;
}

[[nodiscard]] std::string string_of(const json5::Value* value) {
    return value && value->is_string() ? value->string : std::string{};
}

[[nodiscard]] HttpResponse json_response(const int status, const json5::Value& body) {
    return {.status = status, .content_type = "application/json", .body = json5::write(body, {.strict = true})};
}

[[nodiscard]] json5::Value error_body(const json5::Value& id, const int code, std::string message, json5::Value data = {}) {
    auto error = object_value({{"code", number_value(code)}, {"message", string_value(std::move(message))}});
    if (!data.is_null()) set_member(error, "data", std::move(data));
    return object_value({{"jsonrpc", string_value("2.0")}, {"id", id}, {"error", std::move(error)}});
}

[[nodiscard]] json5::Value result_body(const json5::Value& id, json5::Value result) {
    return object_value({{"jsonrpc", string_value("2.0")}, {"id", id}, {"result", std::move(result)}});
}

// A header's value as the 2026-07-28 revision may send it: =?base64?...?=
// for one that is not ASCII.
[[nodiscard]] std::string header_text(const std::string* value) {
    if (!value) return {};
    const std::string& text = *value;
    if (!text.starts_with("=?base64?") || !text.ends_with("?=")) return text;
    const std::string_view coded = std::string_view(text).substr(9, text.size() - 11);
    std::string out;
    std::uint32_t bits = 0;
    int count = 0;
    for (const char c : coded) {
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        if (v < 0) continue;
        bits = (bits << 6) | static_cast<std::uint32_t>(v);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out.push_back(static_cast<char>((bits >> count) & 0xFF));
        }
    }
    return out;
}

} // namespace

json5::Value null_value() {
    return {};
}

json5::Value boolean_value(const bool value) {
    json5::Value v;
    v.kind = json5::Kind::boolean;
    v.boolean = value;
    return v;
}

json5::Value number_value(const double value) {
    json5::Value v;
    v.kind = json5::Kind::number;
    v.number = value;
    return v;
}

json5::Value string_value(std::string text) {
    json5::Value v;
    v.kind = json5::Kind::string;
    v.string = std::move(text);
    return v;
}

json5::Value array_value(std::vector<json5::Value> items) {
    json5::Value v;
    v.kind = json5::Kind::array;
    v.items = std::move(items);
    return v;
}

json5::Value object_value(std::vector<std::pair<std::string, json5::Value>> members) {
    json5::Value v;
    v.kind = json5::Kind::object;
    v.members = std::move(members);
    return v;
}

void set_member(json5::Value& object, std::string key, json5::Value value) {
    if (!object.is_object()) object = object_value();
    for (auto& [name, had] : object.members) {
        if (name == key) {
            had = std::move(value);
            return;
        }
    }
    object.members.emplace_back(std::move(key), std::move(value));
}

json5::Value object_schema(std::vector<std::pair<std::string, json5::Value>> properties, std::vector<std::string> required) {
    auto schema = object_value({{"type", string_value("object")}, {"properties", object_value(std::move(properties))}});
    if (!required.empty()) {
        std::vector<json5::Value> names;
        for (auto& name : required) names.push_back(string_value(std::move(name)));
        set_member(schema, "required", array_value(std::move(names)));
    }
    return schema;
}

json5::Value typed_schema(std::string type, std::string description) {
    return object_value({{"type", string_value(std::move(type))}, {"description", string_value(std::move(description))}});
}

json5::Value enum_schema(std::vector<std::string> values, std::string description) {
    std::vector<json5::Value> items;
    for (auto& value : values) items.push_back(string_value(std::move(value)));
    return object_value({{"type", string_value("string")}, {"enum", array_value(std::move(items))},
                         {"description", string_value(std::move(description))}});
}

std::string base64(const std::string_view bytes) {
    static constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 3 <= bytes.size(); i += 3) {
        const std::uint32_t n = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])) << 16
                                | static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 1])) << 8
                                | static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 2]));
        out += digits[(n >> 18) & 63];
        out += digits[(n >> 12) & 63];
        out += digits[(n >> 6) & 63];
        out += digits[n & 63];
    }
    if (const auto left = bytes.size() - i; left > 0) {
        std::uint32_t n = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])) << 16;
        if (left == 2) n |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 1])) << 8;
        out += digits[(n >> 18) & 63];
        out += digits[(n >> 12) & 63];
        out += left == 2 ? digits[(n >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

json5::Value text_item(std::string text) {
    return object_value({{"type", string_value("text")}, {"text", string_value(std::move(text))}});
}

json5::Value image_item(std::string base64_data, std::string mime_type) {
    return object_value({{"type", string_value("image")}, {"data", string_value(std::move(base64_data))},
                         {"mimeType", string_value(std::move(mime_type))}});
}

ToolResult text_result(std::string text, const bool error) {
    return {.content = {text_item(std::move(text))}, .error = error};
}

const std::string* HttpRequest::header(const std::string_view name) const {
    const auto wanted = lower(name);
    for (const auto& [key, value] : headers) {
        if (lower(key) == wanted) return &value;
    }
    return nullptr;
}

const std::vector<std::string>& supported_versions() {
    static const std::vector<std::string> versions{modern_version, "2025-11-25", "2025-06-18", "2025-03-26"};
    return versions;
}

struct Endpoint::Impl {
    ServerInfo info;
    std::string token;
    std::vector<Tool> tools;
    std::vector<Resource> resources;
    std::vector<ResourceTemplate> templates;
    mutable std::mutex mutex;
    std::string client;
    std::atomic<std::uint64_t> requests{0};
};

Endpoint::Endpoint(ServerInfo info, std::string token, const std::uint16_t port) : impl_(std::make_shared<Impl>()), port_(port) {
    impl_->info = std::move(info);
    impl_->token = std::move(token);
}

void Endpoint::add_tool(Tool tool) {
    impl_->tools.push_back(std::move(tool));
}

void Endpoint::add_resource(Resource resource) {
    impl_->resources.push_back(std::move(resource));
}

void Endpoint::add_resource_template(ResourceTemplate resource) {
    impl_->templates.push_back(std::move(resource));
}

std::string Endpoint::client() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->client;
}

std::uint64_t Endpoint::requests() const noexcept {
    return impl_->requests.load();
}

HttpResponse Endpoint::handle(const HttpRequest& request) {
    auto& impl = *impl_;
    const auto path = request.target.substr(0, request.target.find('?'));
    if (path != "/mcp") return {.status = 404, .content_type = "text/plain", .body = "openRTS: the MCP endpoint is /mcp\n"};
    // DNS rebinding (the transport's security warning): a page in a
    // browser may not reach the editor; clients outside one send no Origin.
    if (const auto* origin = request.header("Origin")) {
        const auto port = std::to_string(port_);
        const auto o = lower(*origin);
        if (o != "http://127.0.0.1:" + port && o != "http://localhost:" + port && o != "http://[::1]:" + port)
            return json_response(403, error_body({}, invalid_request, "Forbidden: this Origin may not use the editor's MCP server"));
    }
    if (!impl.token.empty()) {
        const auto* given = request.header("Authorization");
        if (!given || *given != "Bearer " + impl.token) {
            auto response = json_response(401, error_body({}, invalid_request, "Unauthorized: Authorization: Bearer <the editor's MCP token>"));
            response.headers.emplace_back("WWW-Authenticate", "Bearer");
            return response;
        }
    }
    if (request.method != "POST") {
        // No SSE stream and no sessions to end.
        HttpResponse response{.status = 405, .content_type = "text/plain", .body = "openRTS: POST JSON-RPC requests to /mcp\n"};
        response.headers.emplace_back("Allow", "POST");
        return response;
    }
    ++impl.requests;
    const auto parsed = json5::parse(request.body);
    if (!parsed.ok()) return json_response(400, error_body({}, parse_error, "Parse error: " + parsed.error));
    const json5::Value& message = *parsed.value;
    if (!message.is_object() || string_of(message.find("jsonrpc")) != "2.0")
        return json_response(400, error_body({}, invalid_request, "Invalid Request: one JSON-RPC 2.0 object"));
    const json5::Value* id = message.find("id");
    const json5::Value* method_value = message.find("method");
    // A notification (no id) or a response: taken, nothing to answer.
    if (!id || !method_value) return {.status = 202};
    if (!method_value->is_string()) return json_response(400, error_body(*id, invalid_request, "Invalid Request: no method"));
    const std::string& method = method_value->string;
    const json5::Value* params = message.find("params");
    if (params && !params->is_object()) return json_response(400, error_body(*id, invalid_params, "params is not an object"));

    // The era: initialize is the older clients'; a request with its version
    // in _meta (or the 2026-07-28 header) is the newer's, checked as that
    // revision asks.
    const auto* meta = member(params, "_meta");
    const auto meta_version = string_of(member(meta, "io.modelcontextprotocol/protocolVersion"));
    const auto header_version = header_text(request.header("MCP-Protocol-Version"));
    const auto& versions = supported_versions();
    const auto supported = [&](const std::string& v) { return std::find(versions.begin(), versions.end(), v) != versions.end(); };
    const auto unsupported = [&](const std::string& requested) {
        std::vector<json5::Value> list;
        for (const auto& v : versions) list.push_back(string_value(v));
        return json_response(400, error_body(*id, unsupported_version, "Unsupported protocol version: " + requested,
                                             object_value({{"supported", array_value(std::move(list))}, {"requested", string_value(requested)}})));
    };
    const bool modern = method != "initialize" && (!meta_version.empty() || header_version == modern_version);
    if (modern) {
        if (meta_version.empty() || header_version != meta_version)
            return json_response(400, error_body(*id, header_mismatch, "HeaderMismatch: MCP-Protocol-Version and _meta's protocolVersion differ"));
        if (!supported(meta_version)) return unsupported(meta_version);
        if (header_text(request.header("Mcp-Method")) != method)
            return json_response(400, error_body(*id, header_mismatch, "HeaderMismatch: Mcp-Method is not the request's method"));
        if (method == "tools/call" || method == "resources/read") {
            const auto name = string_of(member(params, method == "tools/call" ? "name" : "uri"));
            if (header_text(request.header("Mcp-Name")) != name)
                return json_response(400, error_body(*id, header_mismatch, "HeaderMismatch: Mcp-Name is not the request's name"));
        }
        if (const auto client_name = string_of(member(member(meta, "io.modelcontextprotocol/clientInfo"), "name")); !client_name.empty()) {
            const std::lock_guard lock(impl.mutex);
            impl.client = client_name + " " + string_of(member(member(meta, "io.modelcontextprotocol/clientInfo"), "version"));
        }
    } else if (!header_version.empty() && method != "initialize" && !supported(header_version)) {
        return unsupported(header_version);
    }

    const auto server_info = [&] {
        auto info = object_value({{"name", string_value(impl.info.name)}, {"version", string_value(impl.info.version)}});
        if (!impl.info.title.empty()) set_member(info, "title", string_value(impl.info.title));
        return info;
    };
    const auto capabilities = [&] {
        return object_value({{"tools", object_value({{"listChanged", boolean_value(false)}})},
                             {"resources", object_value({{"listChanged", boolean_value(false)}, {"subscribe", boolean_value(false)}})}});
    };
    // Every result marked complete; the newer era's carries the server's name.
    const auto answer = [&](json5::Value result) {
        set_member(result, "resultType", string_value("complete"));
        if (modern) set_member(result, "_meta", object_value({{"io.modelcontextprotocol/serverInfo", server_info()}}));
        return json_response(200, result_body(*id, std::move(result)));
    };
    const auto failed = [&](const int code, std::string text) { return json_response(modern && code == method_not_found ? 404 : 200, error_body(*id, code, std::move(text))); };

    // Runs a job on the main thread and waits for its answer.
    const auto on_main = [&](std::function<void(Reply)> job) -> std::optional<ToolResult> {
        struct Waiting {
            std::mutex mutex;
            std::condition_variable done;
            std::optional<ToolResult> result;
        };
        auto waiting = std::make_shared<Waiting>();
        Reply reply = [waiting](ToolResult result) {
            const std::lock_guard lock(waiting->mutex);
            if (!waiting->result) waiting->result = std::move(result);
            waiting->done.notify_all();
        };
        // What a tool throws is its answer: past here it would end the
        // program, and what is not saved with it.
        auto run = [job = std::move(job), reply, guard = guard_]() mutable {
            const auto cancel = guard ? guard() : std::function<void()>();
            try {
                job(reply);
            } catch (const std::exception& e) {
                std::string text = std::string("It failed: ") + e.what();
                try {
                    if (cancel) cancel();
                } catch (const std::exception& again) {
                    text += std::string("; what it began is not cancelled: ") + again.what();
                }
                reply(text_result(std::move(text), true));
            }
        };
        if (post_) {
            post_(std::move(run));
        } else {
            run();
        }
        std::unique_lock lock(waiting->mutex);
        waiting->done.wait_for(lock, timeout_, [&] { return waiting->result.has_value(); });
        return waiting->result;
    };

    if (method == "initialize") {
        const auto requested = string_of(member(params, "protocolVersion"));
        // The client's version when served (but the newer era's, which has
        // no initialize), else the newest of the older ones.
        const auto chosen = requested != modern_version && supported(requested) ? requested : versions[1];
        if (const auto* info = member(params, "clientInfo")) {
            const std::lock_guard lock(impl.mutex);
            impl.client = string_of(info->find("name")) + " " + string_of(info->find("version"));
        }
        auto result = object_value({{"protocolVersion", string_value(chosen)}, {"capabilities", capabilities()}, {"serverInfo", server_info()}});
        if (!impl.info.instructions.empty()) set_member(result, "instructions", string_value(impl.info.instructions));
        return answer(std::move(result));
    }
    if (method == "server/discover") {
        std::vector<json5::Value> list;
        for (const auto& v : versions) list.push_back(string_value(v));
        auto result = object_value({{"supportedVersions", array_value(std::move(list))}, {"capabilities", capabilities()}});
        if (!impl.info.instructions.empty()) set_member(result, "instructions", string_value(impl.info.instructions));
        set_member(result, "ttlMs", number_value(60000));
        set_member(result, "cacheScope", string_value("private"));
        if (!modern) set_member(result, "serverInfo", server_info());
        return answer(std::move(result));
    }
    if (method == "ping") return answer(object_value());
    if (method == "tools/list") {
        std::vector<json5::Value> tools;
        for (const auto& tool : impl.tools) {
            if (read_only_ && tool.changes) continue;
            auto entry = object_value({{"name", string_value(tool.name)}});
            if (!tool.title.empty()) set_member(entry, "title", string_value(tool.title));
            set_member(entry, "description", string_value(tool.description));
            set_member(entry, "inputSchema", tool.input_schema.is_object() ? tool.input_schema : object_schema({}));
            set_member(entry, "annotations", object_value({{"readOnlyHint", boolean_value(!tool.changes)}}));
            tools.push_back(std::move(entry));
        }
        auto result = object_value({{"tools", array_value(std::move(tools))}});
        if (modern) {
            set_member(result, "ttlMs", number_value(60000));
            set_member(result, "cacheScope", string_value("private"));
        }
        return answer(std::move(result));
    }
    if (method == "tools/call") {
        const auto name = string_of(member(params, "name"));
        const auto found = std::find_if(impl.tools.begin(), impl.tools.end(), [&](const Tool& t) { return t.name == name; });
        if (found == impl.tools.end()) return failed(invalid_params, "Unknown tool: " + name);
        ToolResult result;
        if (read_only_ && found->changes) {
            result = text_result("The editor's MCP server is read-only: this tool changes the map or the game.", true);
        } else if (const auto* given = member(params, "arguments"); given && !finite(*given)) {
            // (NaN and 1e999: every tool would put them where it puts numbers.)
            result = text_result("A number among the arguments is not finite.", true);
        } else {
            const json5::Value* arguments = member(params, "arguments");
            const json5::Value args = arguments && arguments->is_object() ? *arguments : object_value();
            const Tool& tool = *found;
            auto got = on_main([&tool, args](Reply reply) { tool.call(args, std::move(reply)); });
            if (!got) return failed(internal_error, "The editor did not answer in time (is its window busy or minimised?)");
            result = std::move(*got);
        }
        auto body = object_value({{"content", array_value(std::move(result.content))}, {"isError", boolean_value(result.error)}});
        return answer(std::move(body));
    }
    if (method == "resources/list") {
        std::vector<json5::Value> list;
        for (const auto& resource : impl.resources) {
            list.push_back(object_value({{"uri", string_value(resource.uri)},
                                         {"name", string_value(resource.name)},
                                         {"description", string_value(resource.description)},
                                         {"mimeType", string_value(resource.mime_type)}}));
        }
        auto result = object_value({{"resources", array_value(std::move(list))}});
        if (modern) {
            set_member(result, "ttlMs", number_value(60000));
            set_member(result, "cacheScope", string_value("private"));
        }
        return answer(std::move(result));
    }
    if (method == "resources/templates/list") {
        std::vector<json5::Value> list;
        for (const auto& t : impl.templates) {
            list.push_back(object_value({{"uriTemplate", string_value(t.uri_template)},
                                         {"name", string_value(t.name)},
                                         {"description", string_value(t.description)},
                                         {"mimeType", string_value(t.mime_type)}}));
        }
        return answer(object_value({{"resourceTemplates", array_value(std::move(list))}}));
    }
    if (method == "resources/read") {
        const auto uri = string_of(member(params, "uri"));
        const auto found = std::find_if(impl.resources.begin(), impl.resources.end(), [&](const Resource& r) { return r.uri == uri; });
        if (found == impl.resources.end()) {
            // A template's: the first whose fixed start the URI has.
            const auto t = std::find_if(impl.templates.begin(), impl.templates.end(), [&](const ResourceTemplate& r) {
                const auto fixed = r.uri_template.substr(0, r.uri_template.find('{'));
                return !fixed.empty() && uri.size() > fixed.size() && uri.compare(0, fixed.size(), fixed) == 0;
            });
            if (t == impl.templates.end()) return failed(invalid_params, "Resource not found: " + uri);
            const ResourceTemplate& resource = *t;
            const auto missing = std::make_shared<bool>(false); // the job may outlive a timed-out wait
            auto got = on_main([&resource, missing, uri](Reply reply) {
                auto text = resource.read ? resource.read(uri) : std::nullopt;
                *missing = !text;
                reply(text_result(text ? std::move(*text) : std::string{}));
            });
            if (!got || got->content.empty()) return failed(internal_error, "The editor did not answer in time");
            if (*missing) return failed(invalid_params, "Resource not found: " + uri);
            auto contents = object_value({{"uri", string_value(uri)},
                                          {"mimeType", string_value(resource.mime_type)},
                                          {"text", *got->content.front().find("text")}});
            auto result = object_value({{"contents", array_value({std::move(contents)})}});
            if (modern) {
                set_member(result, "ttlMs", number_value(0));
                set_member(result, "cacheScope", string_value("private"));
            }
            return answer(std::move(result));
        }
        const Resource& resource = *found;
        auto got = on_main([&resource](Reply reply) { reply(text_result(resource.read ? resource.read() : std::string{})); });
        if (!got || got->content.empty()) return failed(internal_error, "The editor did not answer in time");
        auto contents = object_value({{"uri", string_value(resource.uri)},
                                      {"mimeType", string_value(resource.mime_type)},
                                      {"text", *got->content.front().find("text")}});
        auto result = object_value({{"contents", array_value({std::move(contents)})}});
        if (modern) {
            set_member(result, "ttlMs", number_value(0));
            set_member(result, "cacheScope", string_value("private"));
        }
        return answer(std::move(result));
    }
    return failed(method_not_found, "Method not found: " + method);
}

} // namespace openrts::mcp
