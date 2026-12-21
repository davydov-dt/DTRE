#pragma once

#include <filesystem>
#include <string>

#ifdef OPENRTS_HAS_IMGUI
#include <openrts/tape/view.hpp>
#endif

namespace openrts::viewer {

// The tape window (Ctrl+F9, docs/tape.md "The tape window"), openRTS's own
// (RTS has none; its tapes are read in lenta.xls): a tape file drawn as a
// speed recorder's paper, in the manner of the 3СЛ-2М, with the analysis,
// the table and the rules under it. The drawing is openrts_tape_ui's
// (tape::TapeViewer), the same as openrts-tape.exe's; this is its window in
// the game: it lists the tapes of RTS_TAPES (openRTS's folder and the RTS
// installation's) and reads the one rolling as it grows.
class TapeView {
public:
    void toggle() noexcept { open_ = !open_; }
    void open() noexcept { open_ = true; }
    [[nodiscard]] bool is_open() const noexcept { return open_; }
    // `rolling`: the file the tape writes now (empty: none); `rts_root`:
    // the RTS installation, whose RTS_TAPES is listed too. Draws the window
    // (ImGui builds); follows a new tape when it was on the one rolling.
    void draw(const std::filesystem::path& rolling, const std::filesystem::path& rts_root);
    // The tape shown, as text (--capture-tape).
    [[nodiscard]] std::string report() const;

private:
    bool open_ = false;
    std::filesystem::path rolling_; // the last frame's
#ifdef OPENRTS_HAS_IMGUI
    tape::TapeViewer viewer_;
#endif
};

} // namespace openrts::viewer
