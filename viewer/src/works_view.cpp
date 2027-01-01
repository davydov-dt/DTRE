// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "works_view.hpp"

#include <cstdio>
#include <iostream>

#include <imgui.h>

#include <openrts/ui/game_view.hpp>

#include "cargo_view.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {

void WorksView::set_up(const core::Vfs& vfs, const core::VirtualPath& route, const industry::RouteIndustries& industries) {
    std::vector<std::string> problems;
    const auto plan = industry::load_works(vfs, route, &problems);
    stocks_ = industry::WorksStocks(industry::set_up_works(plan, industries, &problems));
    set_up_ = true;
    if (!stocks_.empty()) std::cout << trf("cargo: works on the route: %zu", stocks_.works().size()) << std::endl;
    for (const auto& problem : problems) std::cout << trf("cargo: a works is left out: %s", problem.c_str()) << std::endl;
    if (!kept_.empty()) restore(std::exchange(kept_, {}));
}

void WorksView::step(const double elapsed) {
    since_run_ += elapsed;
    if (since_run_ < 1.0) return;
    stocks_.run(std::exchange(since_run_, 0.0));
}

std::string WorksView::save() const { return !kept_.empty() ? kept_ : stocks_.empty() ? std::string() : stocks_.text(); }

void WorksView::restore(const std::string& text) {
    if (!set_up_) {
        kept_ = text;
        return;
    }
    std::string error;
    if (!text.empty() && !stocks_.read(text, error)) std::cout << trf("saved game: the works: %s", error.c_str()) << std::endl;
}

void WorksView::tell(const net::v2::Works& told) {
    if (told.whole) {
        if (auto all = industry::WorksStocks::from_whole(*told.whole)) stocks_ = std::move(*all);
        else std::cout << tr("net: the server's works could not be read") << std::endl;
    }
    for (const auto& stock : told.stocks) stocks_.set(stock.works, stock.cargo, static_cast<double>(stock.mass));
}

void WorksView::draw_ui(const std::vector<std::size_t>& shown, const CargoCatalog& catalog) const {
    const auto& all = stocks_.works();
    if (shown.empty() || all.empty()) return;
    {
        const auto view = ui::game_view();
        ImGui::SetNextWindowPos(view.offset(view.size.x - 20.0f, 260.0f), ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
    }
    ImGui::SetNextWindowBgAlpha(0.8f);
    if (ImGui::Begin((std::string(tr("Works")) + "###works").c_str(), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoFocusOnAppearing)) {
        const auto name = [&](const industry::Works::Cargo& cargo) {
            if (!cargo.name.empty()) return cargo.name;
            const auto* kind = catalog.kinds.find(std::string_view(cargo.id));
            return kind ? catalog.name(*kind) : cargo.id;
        };
        for (const auto w : shown) {
            if (w >= all.size()) continue;
            const auto& works = all[w];
            ImGui::PushID(static_cast<int>(w));
            ImGui::SeparatorText(works.name.c_str());
            for (const auto& recipe : works.recipes) {
                const auto side = [&](const std::vector<industry::Works::Recipe::Part>& parts) {
                    std::string out;
                    for (const auto& part : parts) {
                        char mass[32];
                        std::snprintf(mass, sizeof mass, "%.4g", part.mass / 1000.0);
                        out += (out.empty() ? "" : ", ") + trf("%s %s t", name(works.cargoes[part.cargo]).c_str(), mass);
                    }
                    return out;
                };
                if (!recipe.takes.empty()) ImGui::TextUnformatted(trf("Raw material: %s", side(recipe.takes).c_str()).c_str());
                if (!recipe.gives.empty()) ImGui::TextUnformatted(trf("Products: %s", side(recipe.gives).c_str()).c_str());
                std::string missing;
                for (const auto& part : recipe.takes)
                    if (works.cargoes[part.cargo].mass <= 0.0) missing += (missing.empty() ? "" : ", ") + name(works.cargoes[part.cargo]);
                ImGui::TextUnformatted(missing.empty() ? trf("Working, %.0f min for all of it", recipe.seconds / 60.0).c_str() : trf("Waiting for: %s", missing.c_str()).c_str());
            }
            if (ImGui::BeginTable("stock", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders)) {
                ImGui::TableSetupColumn(tr("cargo"));
                ImGui::TableSetupColumn(tr("in stock, t"));
                ImGui::TableHeadersRow();
                for (const auto& cargo : works.cargoes) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(name(cargo).c_str());
                    ImGui::TableNextColumn();
                    ImGui::Text("%.1f", cargo.mass / 1000.0);
                }
                ImGui::EndTable();
            }
            ImGui::PopID();
        }
    }
    ImGui::End();
}

} // namespace openrts::viewer
