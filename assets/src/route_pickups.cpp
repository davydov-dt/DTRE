#include <openrts/assets/route_pickups.hpp>

#include <algorithm>
#include <memory>
#include <tuple>
#include <utility>

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/shape_override.hpp>

namespace openrts::assets {

namespace {

// Kinds whose object is no pickup whatever model it has (as the game's
// loading leaves them out, viewer/src/cargo_view.cpp, CargoView::scan).
[[nodiscard]] bool may_be_pickup(const formats::WorldObjectKind kind) noexcept {
    using Kind = formats::WorldObjectKind;
    return kind != Kind::signal && kind != Kind::forest && kind != Kind::transfer && kind != Kind::car_spawner && kind != Kind::level_crossing
           && kind != Kind::speed_post && kind != Kind::dynamic_track;
}

} // namespace

formats::RoutePosition RoutePickup::place(const std::array<float, 3>& point) const {
    // The quaternion's conjugate, as renderer::placement_transform turns it.
    const double u[3] = {-rotation[0], -rotation[1], -rotation[2]};
    const double w = rotation[3];
    const double v[3] = {static_cast<double>(point[0]) * scale[0], static_cast<double>(point[1]) * scale[1], static_cast<double>(point[2]) * scale[2]};
    // v + 2w (u × v) + 2 u × (u × v)
    const double c[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
    const double d[3] = {u[1] * c[2] - u[2] * c[1], u[2] * c[0] - u[0] * c[2], u[0] * c[1] - u[1] * c[0]};
    auto at = position;
    at.x += v[0] + 2.0 * (w * c[0] + d[0]);
    at.y += v[1] + 2.0 * (w * c[1] + d[1]);
    at.z += v[2] + 2.0 * (w * c[2] + d[2]);
    return at;
}

PickupWalk::PickupWalk(const core::Vfs& vfs, const core::VirtualPath& route) : vfs_(vfs), route_name_(route.filename()) {}

const PickupWalk::Shape& PickupWalk::shape(const std::string& name) {
    const auto [at, fresh] = shapes_.try_emplace(core::fold_case(name));
    if (!fresh) return at->second;
    auto& shape = at->second;
    const ContentResolver resolver(std::shared_ptr<const core::Vfs>(std::shared_ptr<const core::Vfs>{}, &vfs_));
    const auto resolved = resolver.resolve(AssetKind::shape, name, {.route_name = route_name_});
    if (!resolved.found()) return shape;
    shape.path = *resolved.resolved_path;
    auto description = formats::load_shape_description(vfs_, shape.path.with_extension(".sd"));
    if (!description.ok() || !description.value->pickup) return shape;
    shape.pickup = std::move(description.value->pickup);
    // openRTS's own rates over it (docs/cargo.md, "Several points").
    if (const auto side = core::VirtualPath::parse(shape.path.str() + ".openrts"); side && vfs_.exists(*side)) {
        if (const auto text = vfs_.read(*side)) {
            if (const auto own = formats::parse_shape_override(*text); own.pickup) {
                if (own.pickup->total_speed) shape.pickup->total_speed = *own.pickup->total_speed;
                if (!own.pickup->point_speeds.empty()) shape.pickup->point_speeds = own.pickup->point_speeds;
            }
        }
    }
    return shape;
}

void PickupWalk::add(const formats::WorldTile& tile) {
    for (const auto& object : tile.objects) {
        if (!may_be_pickup(object.kind)) continue;
        const bool of_world = object.kind == formats::WorldObjectKind::pickup && object.pickup_type != 0;
        const Shape* model = object.shape_file.empty() ? nullptr : &shape(core::path_text(object.shape_file));
        if (!of_world && (!model || !model->pickup)) continue;
        RoutePickup pickup{.tile_x = tile.tile_x, .tile_z = tile.tile_z, .uid = object.uid, .position = object.position, .rotation = object.rotation, .scale = object.scale};
        if (model) pickup.shape = model->path;
        if (of_world) {
            auto& d = pickup.description;
            d.type = object.pickup_type;
            d.type_value = object.pickup_type_value;
            d.speed_min = object.pickup_speed_range[0];
            d.speed_max = object.pickup_speed_range[1];
            d.capacity = object.pickup_capacity[0];
            d.speed = object.pickup_capacity[1];
            d.from_world = true;
        } else {
            pickup.description = *model->pickup;
        }
        found_.push_back(std::move(pickup));
    }
}

std::vector<RoutePickup> PickupWalk::take() {
    std::stable_sort(found_.begin(), found_.end(), [](const RoutePickup& a, const RoutePickup& b) {
        return std::tie(a.tile_x, a.tile_z, a.uid) < std::tie(b.tile_x, b.tile_z, b.uid);
    });
    return std::exchange(found_, {});
}

std::vector<RoutePickup> route_pickups(const core::Vfs& vfs, const core::VirtualPath& route) {
    PickupWalk walk(vfs, route);
    // Through the route's content: a built route's tiles are scenes.
    const auto content = RouteContent::open(vfs, route);
    for (const auto& [_, file] : content->world_tiles()) walk.add(content->read_world_tile(file));
    return walk.take();
}

} // namespace openrts::assets
