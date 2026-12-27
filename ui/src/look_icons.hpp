#pragma once

// The editor's icons as pixels (look_icons.cpp), for look.cpp to put into
// the font atlas.

#include <openrts/ui/look.hpp>

#include <vector>

namespace openrts::ui::look {

// The icon's coverage (0 .. 255), `size` x `size` pixels, rows from the top.
[[nodiscard]] std::vector<unsigned char> icon_coverage(Icon icon, int size);

} // namespace openrts::ui::look
