#pragma once

// Trainz KUIDs: the packed 64-bit form a CDP's KUID tag and an .obs record
// carry, and the textual form ("kuid:user:content", "kuid2:user:content:version").

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace openrts::trainz {

struct Kuid {
    std::int32_t user = 0;
    std::int32_t content = 0;
    std::int32_t version = 0;
    bool operator==(const Kuid&) const = default;
    auto operator<=>(const Kuid&) const = default;
};

// A packed KUID: the first word holds the user id in its low 25 bits
// (sign-extended from bit 24) and the version in bits 25..31; the second
// holds the content id (sign-extended from bit 31).
[[nodiscard]] Kuid kuid_from_packed(std::uint32_t user_version, std::uint32_t content);
[[nodiscard]] std::string kuid_text(const Kuid& kuid);
[[nodiscard]] std::optional<Kuid> parse_kuid(std::string_view text);
// The identity without the version (user + content).
[[nodiscard]] std::string kuid_key(const Kuid& kuid);

} // namespace openrts::trainz
