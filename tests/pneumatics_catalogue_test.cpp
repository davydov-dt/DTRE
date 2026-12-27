// The catalogue of references of the component pneumatics (docs/pneumatics.md,
// "The catalogue of references"): the norms', the books' and the testers'
// figures, each within its tolerance or on the list of known differences
// (tools/pneumatics/src/catalogue.cpp), which may only shrink. The whole
// table is printed: what does not come out yet is seen in it.

#include <algorithm>
#include <iostream>

#include "catalogue.hpp"

int main() {
    using Status = openrts::tool::CatalogueRow::Status;
    const auto rows = openrts::tool::run_catalogue({});
    std::cerr << openrts::tool::catalogue_text(rows);
    int failures = 0;
    for (const auto& r : rows) {
        // Every reference is run: none left out by a job's slip.
        if (r.good() && r.status != Status::not_run) continue;
        ++failures;
        std::cerr << "FAIL: " << r.id << ": "
                  << (r.status == Status::gone     ? "within its tolerance now: take it off the list of known differences"
                      : r.status == Status::worse  ? "further out than the list of known differences allows"
                      : r.status == Status::failed ? "outside its tolerance"
                                                   : "not run")
                  << std::endl;
    }
    if (failures > 0) {
        std::cerr << failures << " references of the pneumatics failed" << std::endl;
        return 1;
    }
    std::cerr << "pneumatics catalogue passed" << std::endl;
    return 0;
}
