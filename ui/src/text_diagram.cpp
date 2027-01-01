// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The station diagrams' builder's texts (diagram/, stage 1a): its report's
// remarks and the derivation's notes (signalling/src/derive_stations.cpp).
// Joined by dispatch_texts() (text_dispatch.cpp).

#include "text_dispatch_parts.hpp"

namespace openrts::ui {

std::span<const TextPair> diagram_texts() {
    static constexpr TextPair texts[] = {
        {"junction %u has %zu branches: the first two are drawn", "у стрелки %u веток: %zu, на схеме первые две"},
        {"the ends of «%s» are not joined by the track", "концы «%s» не соединены путём"},
        {"station «%s»: no track of it found", "станция «%s»: её путей не найдено"},
        {"«%s»: no switch, a stop or a mark on a stretch, not a station", "«%s»: стрелок нет — остановочный пункт или отметка на перегоне, не станция"},
        {"«%s»: a park of «%s», its tracks «%s 1», «%s 2»…", "«%s»: парк станции «%s», её пути «%s 1», «%s 2»…"},
        {"the marker «%s» is not taken: which side of it is the works' cannot be told", "метка «%s» не учтена: не понять, с какой стороны от неё предприятие"},
        {"the marker «%s» is not taken: a switch past it is not thrown on foot", "метка «%s» не учтена: за ней есть не ручная стрелка"},
        {"«%s»: access tracks of «%s», their switches (%zu) are thrown on foot", "«%s»: подъездные пути станции «%s», их стрелки (%zu) переводят пешком"},
        {"«%s» and «%s»: one station, its name written two ways", "«%s» и «%s»: одна станция, название написано по-разному"},
        {"the edit of «%s» is not applied: the station has no such object now", "правка «%s» не применена: такого объекта на станции больше нет"},
        {"track %s has no piece of its own on the diagram", "у пути %s нет своего отрезка на схеме"},
        {"the trap switch of «%s» (%s) is not on this map", "сбрасывающей стрелки станции «%s» (%s) на этой карте нет"},
        {"the group signals of «%s»: there is no such station on this map", "групповые светофоры «%s»: такой станции на этой карте нет"},
        {"the group signals of «%s»: there is no signal %s", "групповые светофоры «%s»: нет светофора %s"},
        {"the group signals of «%s»: no two tracks with no signal of their own lead to signal %s",
         "групповые светофоры «%s»: к светофору %s не сходятся два пути без своих светофоров"},
        {"the group signals of «%s»: track %s with no signal of its own does not lead to signal %s",
         "групповые светофоры «%s»: путь %s без своего светофора не ведёт к светофору %s"},
        {"the switch of «%s» (%s) that is no trap switch is not on this map", "стрелки станции «%s» (%s), которая не сбрасывающая, на этой карте нет"},
        {"the trap switch of «%s» (%s) has no short dead end on one of its sides here: it stays an ordinary one",
         "у сбрасывающей стрелки станции «%s» (%s) здесь нет короткого тупика с одной стороны: она остаётся обычной"},
    };
    return texts;
}

} // namespace openrts::ui
