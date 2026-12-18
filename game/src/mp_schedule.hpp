#pragma once

#include <string>
#include <vector>

namespace openrts::game::mp {

// The multiplayer event the site announces (dark-team.ru/multiplayer).
struct Event {
    std::string id;
    std::string date;
    std::string route;
    std::string type;
    std::string power;
    std::string outfits_open;
    std::string outfits_close;
    std::string schedule_link;
    std::string profile_link;
    std::string savpe_link;
    std::string ps_link;
    std::vector<std::string> taken_outfits;
    bool allow_multi_outfit = false;
    bool extra_freight = false;
    bool extra_maintenance = false;
    bool extra_maneuver = false;
    bool extra_postal = false;
};

struct Result {
    // The request itself went through (200 with an event, or 404: no event).
    bool ok = false;
    bool no_event = false;
    int status = 0;
    Event event;
    std::string error;
};

// Blocking: asks the site for the current event. The token (may be empty)
// is the dark-team.ru account's, the site then also tells the application.
[[nodiscard]] Result fetch_current(const std::string& token);

} // namespace openrts::game::mp
