// Every group's block kinds, registered once (include/openrts/dispatch/blocks.hpp).

#include "sheets.hpp"

namespace openrts::dispatch {

void register_sheet_blocks() {
    static bool done = false;
    if (done) return;
    done = true;
    register_dsp_blocks();
    register_queue_blocks();
    register_auto_blocks();
    register_author_blocks();
    register_line_blocks();
    register_graph_blocks();
}

} // namespace openrts::dispatch
