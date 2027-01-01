// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The body of fn mod_shade(in: ModInput) -> vec4<f32> (docs/mods-api.md
// §1.17). in.params[0].x: the strength, 0..1 (the mod's setting).
// A soft blur across: 5 reads a pixel, 16 at most.
var c = vec3<f32>(0.0);
for (var i = 0; i < 5; i++) {
    let d = (f32(i) - 2.0) / in.size.x;
    c += picture(in.uv + vec2<f32>(d, 0.0)).rgb;
}
c = c / 5.0;
let grey = dot(c, vec3<f32>(0.299, 0.587, 0.114));
let sepia = vec3<f32>(grey * 1.07, grey * 0.74, grey * 0.43);
// Darker towards the corners.
let edge = 1.0 - 0.35 * smoothstep(0.4, 0.75, length(in.uv - vec2<f32>(0.5)));
return vec4<f32>(mix(c, sepia, in.params[0].x) * edge, 1.0);
