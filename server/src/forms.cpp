// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The forms the server opens at its players (forms.hpp).

#include <openrts/server/forms.hpp>

#include <algorithm>

#include <openrts/net/v2/messages.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

using ui::tr;
using ui::trf;
using net::v2::MessageType;

FormService::FormService(Send send) : send_(std::move(send)) {}

std::uint64_t FormService::open_own(const mods::FormSpec& spec, std::function<void(const mods::FormReply&)> on_reply, std::string& error) {
    if (spec.document.size() > document_most) {
        error = trf("the form's document is over %zu KB", document_most >> 10);
        return 0;
    }
    const auto model = core::json5::write(spec.model);
    if (model.size() > model_most) {
        error = trf("the form's model is over %zu KB", model_most >> 10);
        return 0;
    }
    const auto at_player = std::count_if(forms_.begin(), forms_.end(), [&](const auto& f) { return f.second.player == spec.player; });
    if (static_cast<std::size_t>(at_player) >= player_forms) {
        error = trf("the player has %zu forms open (the most)", player_forms);
        return 0;
    }
    const auto number = ++next_;
    const net::v2::FormOpen out{.form = number,
                                .mod = spec.mod,
                                .source = spec.source,
                                .title = spec.title,
                                .document = spec.document,
                                .model = model,
                                .closable = spec.closable,
                                .width = spec.width,
                                .height = spec.height};
    if (!send_(static_cast<std::uint32_t>(spec.player), static_cast<std::uint32_t>(MessageType::form_open), net::v2::encode(out))) {
        error = tr("the player is not connected, or his openRTS shows no forms (older than protocol 2 revision 3)");
        return 0;
    }
    forms_[number] = {.player = static_cast<std::uint32_t>(spec.player), .mod = spec.mod, .on_reply = std::move(on_reply)};
    return number;
}

std::uint64_t FormService::open(const mods::FormSpec& spec, std::string& error) {
    return open_own(spec, {}, error);
}

void FormService::set_model(const std::uint64_t form, const core::json5::Value& members) {
    const auto it = forms_.find(form);
    if (it == forms_.end()) return;
    (void)send_(it->second.player, static_cast<std::uint32_t>(MessageType::form_model),
                net::v2::encode(net::v2::FormModel{.form = form, .model = core::json5::write(members)}));
}

void FormService::close(const std::uint64_t form) {
    const auto it = forms_.find(form);
    if (it == forms_.end()) return;
    (void)send_(it->second.player, static_cast<std::uint32_t>(MessageType::form_close), net::v2::encode(net::v2::FormClose{.form = form}));
    forms_.erase(it);
}

std::vector<mods::FormReply> FormService::take() {
    return std::exchange(replies_, {});
}

void FormService::reply(const std::uint64_t number, const Form& form, mods::FormReply r) {
    r.form = number;
    r.player = form.player;
    if (form.on_reply) form.on_reply(r);
    else replies_.push_back(std::move(r));
}

bool FormService::received(const std::uint32_t user, const std::uint32_t type, const net::ByteView body, const double now) {
    if (type == static_cast<std::uint32_t>(MessageType::form_closed)) {
        const auto closed = net::v2::decode_form_closed(body);
        if (!closed) return true;
        const auto it = forms_.find(closed->form);
        if (it == forms_.end() || it->second.player != user) {
            ++dropped_;
            return true;
        }
        const auto form = std::move(it->second);
        forms_.erase(it);
        reply(closed->form, form, {.closed = true});
        return true;
    }
    if (type != static_cast<std::uint32_t>(MessageType::form_event)) return false;
    const auto event = net::v2::decode_form_event(body);
    if (!event) return true;
    const auto it = forms_.find(event->form);
    // His own forms only; a click within the rate (20 a second, at once as many).
    if (it == forms_.end() || it->second.player != user) {
        ++dropped_;
        return true;
    }
    auto& bucket = buckets_[user];
    bucket.tokens = std::min(replies_per_s, bucket.tokens + std::max(0.0, now - bucket.at) * replies_per_s);
    bucket.at = now;
    if (bucket.tokens < 1.0) {
        ++dropped_;
        return true;
    }
    bucket.tokens -= 1.0;
    const auto too_big = [](const std::string& s) { return s.size() > field_most; };
    if (event->name.size() > 64 || too_big(event->value) || event->values.size() > fields_most ||
        std::any_of(event->values.begin(), event->values.end(), [&](const auto& v) { return v.first.size() > 64 || too_big(v.second); })) {
        ++dropped_;
        return true;
    }
    reply(event->form, it->second, {.name = event->name, .value = event->value, .values = event->values});
    return true;
}

void FormService::user_left(const std::uint32_t user) {
    buckets_.erase(user);
    std::vector<std::pair<std::uint64_t, Form>> gone;
    for (auto it = forms_.begin(); it != forms_.end();) {
        if (it->second.player == user) {
            gone.emplace_back(it->first, std::move(it->second));
            it = forms_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [number, form] : gone) reply(number, form, {.closed = true});
}

} // namespace openrts::server
