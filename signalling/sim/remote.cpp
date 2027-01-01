// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A console's end of a server's line (include/openrts/signalling/sim/remote.hpp).

#include <openrts/signalling/sim/remote.hpp>

#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/text.hpp>

#include <utility>
#include <variant>

namespace openrts::signalling::sim {

using ui::tr;
using ui::trf;

namespace {

constexpr Tick resync_again = 30; // a snapshot asked for and not come in 3 s is asked for once more

} // namespace

struct RemoteLink::Impl {
    std::unique_ptr<Wire> wire;
    bool join_sent = false;
    std::string error;
    std::shared_ptr<const Line> line;
    std::uint32_t me = 0;
    std::string my_name;
    bool trainer_open = false;
    std::vector<wire::Person> people;
    TrainerState trainer;
    std::vector<LineTrain> trains;
    diagram::CrossingStates crossings;
    CodedLine coding;
    std::optional<DestinationOffer> destinations;
    std::vector<TrainPapers> papers; // not yet taken
    std::vector<CaseAnswer> case_answers;
    std::optional<HumpView> hump; // the seat's, a ДСПГ's
    bool seat_pending = false;
    std::string seat_refusal;
    wire::Seated seat;
    std::uint64_t serial = 0;
    std::optional<Saved> saved;
    Counts counts;

    void send(const wire::Type type, std::string text) {
        if (!wire->up()) return;
        ++counts.out;
        counts.bytes_out += text.size();
        wire->send(type, std::move(text));
    }

    class Seat;
    std::unique_ptr<Seat> session;
};

// The seat's session: what the server sends for it, and the console's asks.
class RemoteLink::Impl::Seat final : public Session {
public:
    Seat(Impl& link, const wire::Seated& seated) : link_(link) {
        hello_.infra = link.line->infra;
        hello_.line = link.line->name;
        hello_.you = seated.you;
        hello_.your_name = seated.name;
        hello_.station = seated.station;
        hello_.settings = seated.settings;
        hello_.start_s = seated.start_s;
        hello_.simulator = seated.simulator;
        hello_.voice = seated.voice;
        hello_.people = true;
        hello_.level = seated.level;
        up_ = link.wire->up();
    }

    [[nodiscard]] const Hello& hello() const override { return hello_; }
    [[nodiscard]] bool connected() const override { return link_.wire->up(); }

    std::uint64_t send(CommandBody body, std::string reason, const std::uint64_t confirm) override {
        if (!link_.wire->up()) return 0;
        wire::CommandAsk ask;
        ask.id = next_command_++;
        ask.body = std::move(body);
        ask.reason = std::move(reason);
        ask.confirm = confirm;
        ask.seen = seen_;
        put(wire::Ask{std::move(ask)});
        return next_command_ - 1;
    }

    void preview(const std::uint64_t id, const SetRoute& request) override { put(wire::Ask{wire::PreviewAsk{id, request}}); }

    void resync() override {
        if (asked_ && tick_ < asked_at_ + resync_again) return;
        asked_ = true;
        asked_at_ = tick_;
        put(wire::Ask{wire::Resync{}});
    }

    void voice(const VoiceAction& action) override { put(wire::Ask{action}); }
    void send_document(Document document) override { put(wire::Ask{std::move(document)}); }
    void mark(GraphMark mark) override { put(wire::Ask{std::move(mark)}); }

    void poll(std::vector<Message>& out) override {
        if (const bool up = link_.wire->up(); up != up_) {
            up_ = up;
            out.push_back(Link{up});
        }
        for (auto& m : queue_) out.push_back(std::move(m));
        queue_.clear();
    }

    void deliver(Message message) {
        if (const auto* snapshot = std::get_if<Snapshot>(&message)) {
            asked_ = false;
            seen_ = snapshot->state.tick;
        } else if (const auto* changes = std::get_if<Changes>(&message)) {
            seen_ = changes->seq;
        } else if (const auto* clock = std::get_if<Clock>(&message)) {
            tick_ = clock->tick;
            if (clock->start_s >= 0) hello_.start_s = clock->start_s;
        }
        queue_.push_back(std::move(message));
    }

private:
    void put(const wire::Ask& ask) {
        wire::Type type{};
        std::string text;
        wire::encode(ask, *hello_.infra, type, text);
        link_.send(type, std::move(text));
    }

    Impl& link_;
    Hello hello_;
    std::vector<Message> queue_;
    bool up_ = true;
    std::uint64_t next_command_ = 1;
    Tick seen_ = 0; // the state the console has
    Tick tick_ = 0; // the line's time as the last clock told it
    bool asked_ = false;
    Tick asked_at_ = 0;
};

RemoteLink::RemoteLink(std::unique_ptr<Wire> wire) : impl_(std::make_unique<Impl>()) {
    impl_->wire = std::move(wire);
}

RemoteLink::~RemoteLink() = default;

void RemoteLink::pump() {
    auto& m = *impl_;
    using T = wire::Type;
    if (!m.join_sent && m.wire->up()) {
        m.join_sent = true;
        m.send(T::join, wire::join_text());
    }
    std::uint32_t number = 0;
    std::string text;
    while (m.wire->receive(number, text)) {
        ++m.counts.in;
        m.counts.bytes_in += text.size();
        const auto type = static_cast<T>(number);
        if (type == T::line) {
            LineOffer offer;
            if (auto error = line_from(text, offer); !error.empty()) {
                m.error = std::move(error);
                continue;
            }
            auto loaded = load_line(std::move(offer.files));
            if (!loaded.ok()) {
                m.error = trf("the server's line does not read here: %s", loaded.error.c_str());
                continue;
            }
            if (loaded.line->infra->hash != offer.infra) {
                m.error = tr("the server's line is built by another version of the program: its objects are not the same here");
                continue;
            }
            m.error.clear();
            m.line = std::move(loaded.line);
            m.coding = {};
            m.me = offer.you;
            m.my_name = std::move(offer.your_name);
            m.trainer_open = offer.trainer;
            continue;
        }
        if (!m.line) continue;
        const auto& in = *m.line->infra;
        switch (type) {
        case T::people:
            if (!wire::people_from(text, in, m.people).empty()) ++m.counts.broken;
            break;
        case T::trainer:
            if (!trainer_from(text, in, m.trainer).empty()) ++m.counts.broken;
            break;
        case T::trains:
            if (!trains_from(text, in, m.trains, &m.crossings, &m.coding).empty()) ++m.counts.broken;
            break;
        case T::destinations: {
            DestinationOffer offer;
            if (destination_offer_from(text, offer).empty()) m.destinations = std::move(offer);
            else ++m.counts.broken;
            break;
        }
        case T::papers: {
            if (is_case_message(text)) {
                CaseAnswer answer;
                if (case_answer_from(text, answer).empty()) m.case_answers.push_back(std::move(answer));
                else ++m.counts.broken;
                break;
            }
            if (is_hump_message(text)) {
                // The sorting list is left out while it is the one this console has.
                auto view = m.hump.value_or(HumpView{});
                if (hump_view_from(text, in, view).empty()) m.hump = std::move(view);
                else ++m.counts.broken;
                break;
            }
            TrainPapers papers;
            if (papers_from(text, papers).empty()) m.papers.push_back(std::move(papers));
            else ++m.counts.broken;
            break;
        }
        case T::saved: {
            Saved saved;
            if (saved_from(text, saved).empty()) m.saved = std::move(saved);
            else ++m.counts.broken;
            break;
        }
        case T::seated: {
            wire::Seated seated;
            if (!wire::seated_from(text, in, seated).empty()) {
                ++m.counts.broken;
                break;
            }
            m.seat_pending = false;
            if (seated.ok || seated.why.empty()) m.hump.reset();
            if (seated.ok) {
                m.seat_refusal.clear();
                m.seat = seated;
                m.session = std::make_unique<Impl::Seat>(m, seated);
                ++m.serial;
            } else if (seated.why.empty()) {
                // The seat is given up.
                m.seat_refusal.clear();
                m.seat = {};
                m.session.reset();
                ++m.serial;
            } else {
                m.seat_refusal = std::move(seated.why);
            }
            break;
        }
        default: {
            if (!m.session) break;
            Message message;
            if (!wire::decode(type, text, in, message).empty()) {
                ++m.counts.broken;
                // A state that did not read is a gap: the mirror is asked anew.
                if (type == T::snapshot || type == T::changes) m.session->resync();
                break;
            }
            m.session->deliver(std::move(message));
            break;
        }
        }
    }
}

bool RemoteLink::up() const {
    return impl_->wire->up();
}

const std::string& RemoteLink::error() const {
    return impl_->error;
}

std::shared_ptr<const Line> RemoteLink::line() const {
    return impl_->line;
}

std::uint32_t RemoteLink::me() const {
    return impl_->me;
}

const std::string& RemoteLink::my_name() const {
    return impl_->my_name;
}

bool RemoteLink::trainer_open() const {
    return impl_->trainer_open;
}

const std::vector<wire::Person>& RemoteLink::people() const {
    return impl_->people;
}

const TrainerState& RemoteLink::trainer() const {
    return impl_->trainer;
}

const std::vector<LineTrain>& RemoteLink::trains() const {
    return impl_->trains;
}

const diagram::CrossingStates& RemoteLink::crossings() const {
    return impl_->crossings;
}

const CodedLine& RemoteLink::coding() const {
    return impl_->coding;
}

void RemoteLink::give_number(const NumberAsk& ask) {
    impl_->send(wire::Type::train_number, number_ask_text(ask));
}

void RemoteLink::ask_destinations(const DestinationAsk& ask) {
    impl_->send(wire::Type::destinations, destination_ask_text(ask));
}

const std::optional<DestinationOffer>& RemoteLink::destinations() const {
    return impl_->destinations;
}

void RemoteLink::ask_papers(const PapersAsk& ask) {
    impl_->send(wire::Type::papers, papers_ask_text(ask));
}

std::vector<TrainPapers> RemoteLink::take_papers() {
    return std::exchange(impl_->papers, {});
}

void RemoteLink::ask_hump(const HumpAsk& ask) {
    impl_->send(wire::Type::papers, hump_ask_text(ask));
}

const std::optional<HumpView>& RemoteLink::hump() const {
    return impl_->hump;
}

void RemoteLink::ask_case(const CaseAsk& ask) {
    impl_->send(wire::Type::papers, case_ask_text(ask));
}

std::vector<CaseAnswer> RemoteLink::take_cases() {
    return std::exchange(impl_->case_answers, {});
}

void RemoteLink::ask_seat(const wire::SeatAsk& ask) {
    if (!impl_->line) return;
    impl_->seat_pending = true;
    impl_->seat_refusal.clear();
    impl_->send(wire::Type::seat, wire::seat_text(ask, *impl_->line->infra));
}

bool RemoteLink::seat_pending() const {
    return impl_->seat_pending;
}

const std::string& RemoteLink::seat_refusal() const {
    return impl_->seat_refusal;
}

Session* RemoteLink::session() {
    return impl_->session.get();
}

std::uint64_t RemoteLink::serial() const {
    return impl_->serial;
}

const wire::Seated& RemoteLink::seat() const {
    return impl_->seat;
}

void RemoteLink::act(const SimAction& action) {
    impl_->send(wire::Type::act, core::json5::write(action_value(action)));
}

void RemoteLink::set_clock(const wire::ClockAsk& ask) {
    impl_->send(wire::Type::set_clock, wire::clock_ask_text(ask));
}

void RemoteLink::save(const SaveAsk& ask) {
    impl_->send(wire::Type::save, save_text(ask));
}

std::optional<Saved> RemoteLink::take_saved() {
    return std::exchange(impl_->saved, std::nullopt);
}

const RemoteLink::Counts& RemoteLink::counts() const {
    return impl_->counts;
}

} // namespace openrts::signalling::sim
