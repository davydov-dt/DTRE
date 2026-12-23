#include <openrts/trainz/kuid.hpp>

#include <charconv>
#include <cstdlib>

namespace openrts::trainz {

Kuid kuid_from_packed(const std::uint32_t user_version, const std::uint32_t content) {
    Kuid kuid;
    std::int64_t user = static_cast<std::int64_t>(user_version & 0x01ffffffu);
    if ((user & 0x01000000) != 0) user -= 0x02000000;
    kuid.user = static_cast<std::int32_t>(user);
    kuid.version = static_cast<std::int32_t>((user_version >> 25) & 0x7fu);
    std::int64_t id = static_cast<std::int64_t>(content & 0x7fffffffu);
    if ((content & 0x80000000u) != 0) id -= 0x100000000LL;
    kuid.content = static_cast<std::int32_t>(id);
    return kuid;
}

std::string kuid_text(const Kuid& kuid) {
    std::string out = kuid.version != 0 ? "kuid2:" : "kuid:";
    out += std::to_string(kuid.user);
    out += ':';
    out += std::to_string(kuid.content);
    if (kuid.version != 0) {
        out += ':';
        out += std::to_string(kuid.version);
    }
    return out;
}

std::string kuid_key(const Kuid& kuid) {
    std::string out = std::to_string(kuid.user);
    out += ':';
    out += std::to_string(kuid.content);
    return out;
}

namespace {

std::optional<std::int32_t> parse_int(const std::string_view text) {
    if (text.empty()) return std::nullopt;
    std::int32_t value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

} // namespace

std::optional<Kuid> parse_kuid(std::string_view text) {
    while (!text.empty() && (text.front() == '<' || text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == '>' || text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n'))
        text.remove_suffix(1);
    const bool two = text.starts_with("kuid2:");
    if (!two && !text.starts_with("kuid:")) return std::nullopt;
    text.remove_prefix(two ? 6 : 5);
    std::string_view parts[3];
    std::size_t count = 0;
    while (count < 3) {
        const auto colon = text.find(':');
        parts[count++] = text.substr(0, colon);
        if (colon == std::string_view::npos) break;
        text.remove_prefix(colon + 1);
    }
    if (count < 2 || count > 3) return std::nullopt;
    const auto user = parse_int(parts[0]);
    const auto content = parse_int(parts[1]);
    if (!user || !content) return std::nullopt;
    Kuid kuid{*user, *content, 0};
    if (count == 3) {
        const auto version = parse_int(parts[2]);
        if (!version || *version < 0) return std::nullopt;
        kuid.version = *version;
    }
    return kuid;
}

} // namespace openrts::trainz
