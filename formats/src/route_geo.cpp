// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/route_geo.hpp>

#include <cmath>
#include <numbers>

namespace openrts::formats {
namespace {

constexpr double degrees = std::numbers::pi / 180.0;

} // namespace

bool GeoAnchor::valid() const noexcept {
    // Past 85 degrees the web maps end (Mercator's edge); tiles past a
    // million are no route's.
    constexpr std::int32_t most_tile = 1'000'000;
    return std::abs(latitude) <= most_latitude && std::abs(longitude) <= 180.0 && std::abs(x) <= route_tile_size && std::abs(z) <= route_tile_size
           && tile_x >= -most_tile && tile_x <= most_tile && tile_z >= -most_tile && tile_z <= most_tile;
}

// EPSG's formulas in logarithms: with psi(phi) = asinh(tan phi) - e atanh(e
// sin phi) (half the logarithm of its Sa Sb^e), its w is exp(2 (n psi +
// shift)), and the sphere's latitude chi has sin chi = tanh of that and cos
// chi = 1 / cosh of it.

ObliqueStereographic::ObliqueStereographic(const GeoPoint& origin, const Ellipsoid& ellipsoid, const double scale) {
    const double f = 1.0 / ellipsoid.inverse_flattening;
    const double e2 = 2.0 * f - f * f;
    e_ = std::sqrt(e2);
    const double phi = origin.latitude * degrees;
    const double sine = std::sin(phi), cosine = std::cos(phi);
    // The sphere touching the ellipsoid at the origin: its radius the mean
    // of the ellipsoid's there (meridian and prime vertical).
    const double w = 1.0 - e2 * sine * sine;
    const double meridian = ellipsoid.semi_major * (1.0 - e2) / std::pow(w, 1.5), vertical = ellipsoid.semi_major / std::sqrt(w);
    n_ = std::sqrt(1.0 + e2 * std::pow(cosine, 4.0) / (1.0 - e2));
    // The origin's latitude on the sphere: sin chi0 = sin phi0 / n.
    sine_ = sine / n_;
    cosine_ = std::sqrt(1.0 - sine_ * sine_);
    shift_ = 0.0;
    shift_ = std::atanh(sine_) - conformal(phi);
    longitude_ = origin.longitude;
    twice_ = 2.0 * std::sqrt(meridian * vertical) * scale;
}

double ObliqueStereographic::conformal(const double latitude) const {
    return n_ * (std::asinh(std::tan(latitude)) - e_ * std::atanh(e_ * std::sin(latitude))) + shift_;
}

ObliqueStereographic::Point ObliqueStereographic::forward(const GeoPoint& at) const {
    const double q = conformal(at.latitude * degrees);
    const double sine = std::tanh(q), cosine = 1.0 / std::cosh(q);
    const double turn = n_ * std::remainder(at.longitude - longitude_, 360.0) * degrees;
    const double along = cosine * std::cos(turn);
    const double k = twice_ / (1.0 + sine * sine_ + along * cosine_);
    return {k * cosine * std::sin(turn), k * (sine * cosine_ - along * sine_)};
}

GeoPoint ObliqueStereographic::inverse(const Point& at) const {
    // The point's direction from the sphere's middle, by the half angle: no
    // place where a tangent or an arcsine loses its figures.
    const double u = at.east / twice_, v = at.north / twice_;
    const double r = u * u + v * v;
    const double cosine_c = (1.0 - r) / (1.0 + r), k = 2.0 / (1.0 + r); // k u, k v: sin c along each axis
    const double up = cosine_c * sine_ + k * v * cosine_;
    const double along = cosine_c * cosine_ - k * v * sine_;
    const double across = k * u;
    const double turn = std::atan2(across, along);
    // The isometric latitude on the ellipsoid, then the latitude by steps.
    const double psi = (std::asinh(up / std::hypot(along, across)) - shift_) / n_;
    double phi = std::atan(std::sinh(psi));
    for (int i = 0; i < 20; ++i) {
        const double next = std::atan(std::sinh(psi + e_ * std::atanh(e_ * std::sin(phi))));
        const double step = std::abs(next - phi);
        phi = next;
        if (step < 1e-15) break;
    }
    return {.latitude = phi / degrees, .longitude = std::remainder(longitude_ + turn / n_ / degrees, 360.0)};
}

RouteGeo::RouteGeo(const std::optional<GeoAnchor>& anchor) {
    if (!anchor || !anchor->valid()) return;
    anchor_ = anchor;
    projection_ = ObliqueStereographic({anchor->latitude, anchor->longitude}, wgs84, 1.0);
}

std::optional<RoutePosition> RouteGeo::route_position(const double latitude, const double longitude) const {
    if (!anchor_) return msts_route_position(latitude, longitude);
    if (!(std::abs(latitude) < 90.0) || !(std::abs(longitude) <= 180.0)) return std::nullopt;
    const auto at = projection_.forward({latitude, longitude});
    if (!(std::hypot(at.east, at.north) <= farthest)) return std::nullopt;
    // From the anchor's tile: the metres keep their figures whatever its number.
    const double x = anchor_->x + at.east, z = anchor_->z + at.north;
    const double tiles_x = std::floor(x / route_tile_size + 0.5), tiles_z = std::floor(z / route_tile_size + 0.5);
    return RoutePosition{.tile_x = anchor_->tile_x + static_cast<std::int32_t>(tiles_x),
                         .tile_z = anchor_->tile_z + static_cast<std::int32_t>(tiles_z),
                         .x = x - tiles_x * route_tile_size,
                         .y = 0.0,
                         .z = z - tiles_z * route_tile_size};
}

std::optional<GeoPoint> RouteGeo::geo_point(const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double z) const {
    if (!anchor_) return msts_geo_point(tile_x, tile_z, x, z);
    const ObliqueStereographic::Point at{(static_cast<double>(tile_x) - anchor_->tile_x) * route_tile_size + x - anchor_->x,
                                         (static_cast<double>(tile_z) - anchor_->tile_z) * route_tile_size + z - anchor_->z};
    if (!(std::hypot(at.east, at.north) <= farthest)) return std::nullopt;
    return projection_.inverse(at);
}

} // namespace openrts::formats
