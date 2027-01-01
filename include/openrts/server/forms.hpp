// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The forms the server opens at its players (docs/mods-api.md §6.10,
// docs/net-protocol-v2.md "Mods and forms"): an RML document and its data
// model shown in a window of the player's openRTS, the player's clicks and
// fields coming back. A mod opens one with ui.ShowTo (mods::Forms); the
// server itself with open_own (a dispatcher's blank for a driver, a notice
// to confirm), its replies handed to the function it gives. Protocol v2
// revision 3: form_open, form_model, form_close out; form_event,
// form_closed in. The player's clicks are held to a rate and a size, his
// forms to a number.

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <openrts/mods/view.hpp>
#include <openrts/net/wire.hpp>

namespace openrts::server {

class FormService final : public mods::Forms {
public:
    // A message to a player (type, body): false when he cannot take it
    // (gone, an openRTS older than revision 3).
    using Send = std::function<bool(std::uint32_t user, std::uint32_t type, const net::Bytes& body)>;
    explicit FormService(Send send);

    // The most at once: forms open at a player, a document's and a model's
    // bytes, a reply's fields and each field's bytes, a player's replies a second.
    static constexpr std::size_t player_forms = 32;
    static constexpr std::size_t document_most = 256u << 10;
    static constexpr std::size_t model_most = 256u << 10;
    static constexpr std::size_t fields_most = 64;
    static constexpr std::size_t field_most = 4096;
    static constexpr double replies_per_s = 20.0;

    // mods::Forms: a mod's form (FormSpec::mod its id); its replies taken by take().
    std::uint64_t open(const mods::FormSpec& spec, std::string& error) override;
    void set_model(std::uint64_t form, const core::json5::Value& members) override;
    void close(std::uint64_t form) override;
    [[nodiscard]] std::vector<mods::FormReply> take() override;

    // The server's own form (FormSpec::mod empty): each reply handed to
    // `on_reply` as it comes (its last one has `closed`).
    std::uint64_t open_own(const mods::FormSpec& spec, std::function<void(const mods::FormReply&)> on_reply, std::string& error);

    // A message from a player: form_event or form_closed (true: it was one).
    bool received(std::uint32_t user, std::uint32_t type, net::ByteView body, double now);
    // A player gone: his forms closed (closed replies for their owners).
    void user_left(std::uint32_t user);
    [[nodiscard]] std::size_t open_count() const noexcept { return forms_.size(); }
    // The replies dropped: over the rate, too big, not his.
    [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }

private:
    struct Form {
        std::uint32_t player{};
        std::string mod;
        std::function<void(const mods::FormReply&)> on_reply; // the server's own
    };
    struct Bucket {
        double tokens = replies_per_s;
        double at = 0.0;
    };
    void reply(std::uint64_t number, const Form& form, mods::FormReply r);
    Send send_;
    std::map<std::uint64_t, Form> forms_;
    std::map<std::uint32_t, Bucket> buckets_;
    std::vector<mods::FormReply> replies_; // the mods' forms'
    std::uint64_t next_ = 0;
    std::uint64_t dropped_ = 0;
};

} // namespace openrts::server
