# Experimental path: shadows, every lamp, ambient occlusion, haze

RTS never had these. They belong to the experimental shading path
(`ShadingPath::experimental`); the RTS-compatible path does not use them and
draws as RTS does. The code is `renderer::SceneEffects`
(`include/openrts/renderer/scene_effects.hpp`, `renderer/src/scene_effects.cpp`),
read by the model and terrain shaders as bind group 2.

## The frame

1. The scene submits its models (`ModelRenderer::begin_frame`, `submit`),
   then `ModelRenderer::prepare` builds the draws and uploads the frame data
   once for every pass that follows.
2. `SceneEffects::begin_frame`: the cascades, the light lists and the
   effects uniform for this camera.
3. `SceneEffects::record`, before the main pass:
   - each shadow cascade: a depth pass of the terrain and every model that
     writes depth and is not blended, the cab included;
   - the camera's depth pre-pass (single-sampled), GTAO from it, a
     depth-aware blur;
   - the light clusters (a compute pass).
   Each depth pass culls what it draws by its own frustum: model instances
   by their bounding spheres (every slot has its own run of instance ids),
   terrain patches by theirs, neighbouring patches drawn in one call.
4. The main pass: the experimental shaders read the shadow map, the
   occlusion, the clusters and the haze parameters.

### The frame's encoding (2026-11-16, PBR stage 0)

With `--hdr` the scene is drawn into an RGBA16F frame and a tone curve
makes the screen's picture. Until 2026-11-16 that frame held display
colours (gamma 2.2) on both paths: the experimental shaders computed in
linear light and encoded their result, and the tone mapper decoded it again.
Now the experimental path's HDR frame holds linear light (the ground for
PBR: blending, MSAA's resolve, the bloom's filtering all in linear light);
the RTS path's frame, and any frame without `--hdr`, keeps RTS's display
colours, blended as RTS blends them. `renderer::frame_encoding()` says which
for the frame: the window sets it once a frame before anything writes its
uniforms (the HDR frame there, the experimental path, `linear_hdr()`), and
every pass that writes the frame or reads it takes it from there, so a
frame has one encoding throughout and the path can be switched at any frame.

| Pass | In a linear frame | Otherwise |
|---|---|---|
| Models, experimental shader | the light as computed (no shoulder); RTS's fog (aerial perspective off) mixed in linear light | display-encoded, the shoulder without HDR |
| Models, RTS shader | RTS's display colour decoded (`pow 2.2`) | as RTS |
| Terrain (both shaders), the openRTS water | as the models | as before |
| openRTS's sky, the frame's slot | its light as it is, over the moon by what the clouds let through | gamma 2.2; the water's probe faces always gamma |
| RTS's sky dome and satellites | per draw (the draw uniform's `padding`, slot 0): decoded | as RTS; the probe faces gamma |
| Light sprites (signals, headlights, rain, smoke) | added: `(texel x colour x alpha)^2.2`; laid over: `(texel x colour)^2.2 x alpha`, premultiplied (also a light whose texture gives none: a route board's black letters, reverse/signals.md) | as before |
| Track and signal lines, helper lines | the colour decoded (the line uniform; the wide lines on the CPU) | as before |
| Cab screens (straight and supersampled) | the display colour decoded | as before |
| Lightning | decoded | as before |
| The clear colour | decoded | as given |
| Bloom (reads the frame and its lights' source) | reads linear light; the night's "bright texture" test re-encodes | decodes `pow 2.2` |
| Light shafts | their own scene-linear image, unchanged | |
| Tone mapper | linear in; the curve "none" encodes again | decodes `pow 2.2` |

The occlusion probe writes no colour; the panels are drawn on the screen
after the tone curve; captures are taken of the screen. No pass keeps a
history in the frame's encoding (the clouds' history and the lightning's
glow hold their own light, the bloom and the light shafts are made anew
each frame), so a switch of path leaves nothing behind.

An opaque surface comes out the same in either encoding; what blends
changes: glass, blended foliage edges, rain and smoke laid over, overlapping
glows, the MSAA's edges, RTS's fog with the aerial perspective off.

The switch to compare: the viewer panel's «HDR-кадр в линейном свете»
beside the tone curve, or `--hdr-encoding linear|gamma` (linear by
default); it goes once the PBR stages have been checked against it.
`tools/render-check/render_check.py` runs the stage's eight scenes in each
encoding and on the RTS path and prints the HDR frame's light by region
(`--capture` with `--hdr` prints it: the luminance decoded to linear light
whatever the encoding, so the two compare), the GPU's time, the bindings and
the video memory; `--capture-switch-path` switches the path at a third of
the capture's time and back at two thirds.

Checked on 2026-11-16 (`render_check.py`, 1280 x 720, MSAA 4x): every
scene in both encodings and on the RTS path without a WebGPU error. Linear
against gamma 2.2, the mean linear luminance: the open stretch by day
+0.6 %, the shiny locomotive +1.0 %, the tunnel +4 % (a hundredth of the day's light), the works' lit
windows at night 0 %, the sky +0.3 %, the station at night +1.6 % (its
middle ninth +5 %: thin wires and lines resolved in linear light), the cab
by day +1.4 %, the cab's glass in rain at dusk +3.4 %; the 99th percentile
within 1 %, 3 % in the rain. Switched to the RTS path and back during a capture (day, cab,
night) the frame came out as without the switch, to four decimals. Against
v0.14.6 (the same scenes, the captured screens): the RTS path and the
experimental path in gamma 2.2 the same but for a few pixels of the moving
traffic and rain (the cab by day differs by the light in the cab, added the
same day). The bindings and the textures of each scene are the same in
either encoding; the GPU's time did not change beyond its run-to-run spread.

### HDR output (2026-11-26)

To a monitor with HDR on in Windows: the launcher's "HDR output" (with
HDR, DirectX 12 or Vulkan; `--hdr-output`). The swap chain is RGBA16Float,
which DirectX 12 presents as scRGB (linear Rec.709, 1 = 80 nits), and so
does Vulkan: wgpu makes its float swap chain EXTENDED_SRGB_LINEAR (scRGB),
the surface offering RGBA16Float only in that colour space (on Vulkan
since 2026-12-09: v0.49.0 to v0.66.0 took it to stay SDR). The tone curve
writes light there instead of an 8-bit picture: an ordinary white (the
SDR picture's 1) at the **paper white** (200 nits by default), the
highlights (the sun, lamps, the bloom) rolled off by Khronos PBR Neutral to
the **monitor's peak** (1000 nits by default) rather than cut at the white;
AgX and the night as the SDR picture at the paper white. ACES (and the
day of "ACES by day, AgX by night") has its own since 2026-12-10: Hill's
fit as in SDR up to 0.6, above it a shoulder from there to the peak
(`aces_hdr`); until then the HDR output drew Khronos in its place, the
two pictures alike to the code (testers 2026-12-10). The panels are
drawn into an 8-bit texture of their own and laid over at the paper white
(`renderer/hdr_output.hpp`, `UiCompositor`). Both brightnesses in the
launcher and live in the game's tone settings (`--hdr-paper-white`,
`--hdr-peak`). The "HDR calibration" button (by them in the game) shows
two patterns: the peak (a square at the peak set on a field at 10 000
nits: gone once it is the display's own) and the white (greys at the
paper white, a bar at the peak). Not on OpenGL (its float swap chain stays SDR),
in VR or in a capture.

### Physically based light (2026-11-16, PBR stage 1)

In the linear HDR frame the experimental path lights a surface by a
physically based BRDF instead of its Blinn-Phong: the sun, every lamp
(clustered or RTS's rings, as given by their shapes and the physical
falloff), and the cab's and salon's lamps. The reflection is GGX
(Trowbridge-Reitz) with the height-correlated Smith visibility and Schlick's
Fresnel; what is not reflected is Lambert. It is in the scene's light scale:
a white Lambert surface facing a light shows that light (RTS's sun is about
1 at noon), so Lambert is the albedo times the light and a reflection is the
specular BRDF times pi. The way to a lamp is taken from its light space (the
light at the origin, an orthogonal light along +z, an array's nearest
element). The sky light, the ground bounce and the light in the cab by day
stay Lambert on the albedo until the sky lights the scene itself (stage 2, below);
FullBright and the unlit shaders, HalfBright, DarkShade and the vertex
colour's emission keep their light as before.

A surface's parameters are glTF's, so openRTS's own materials (stage 4) set
the same fields and export as glTF would have them: roughness, metallic, a
dielectric's F0 (4 %: IOR 1.5) and KHR_materials_specular's specularFactor
(the Fresnel term times it, at grazing angles too; what is not reflected is
Lambert). Until then they come from RTS's data alone, the primitive's light
material (`include/openrts/renderer/pbr.hpp`, the per-draw `surface` of the
models' draws and the terrain's frame):

| RTS light material | Roughness | Specular | Why |
|---|---|---|---|
| HiShine (-7) | 0.35 | 1 | the highlight's peak as the old Blinn-Phong's (0.6): x1.1 |
| LoShine (-6) | 0.5 | 1 | as its old one (0.25): x0.64, its width alike |
| Normal (-5) and any other | 1 | 0.1 | matte; see below |
| Circumference (-9), DarkShade (-12) | - | 0 | Lambert alone |
| The ground (terrain) | 1 | 0 | Lambert alone; see below |

Everything is a dielectric: nothing in RTS's data says metal. The first try
gave every surface a full dielectric reflection, and the captures showed why
that is wrong for RTS's content: the open stretch by day came out 23 %
brighter (median), its trees and bushes white, and towards a low sun the
ballast of the tracks a silver sheet. Trees, bushes and grass tufts are
Circumference, their normals made to point up so they light evenly: a
reflection on them is of a surface that is not there. The ground's and the
ballast's textures show grass, earth and stones drawn on a flat face; their
blades and stones hide most of their own reflection, while the flat face
gives a smooth plane's sheen, which at grazing angles is many times the
Lambert light (Fresnel and Smith grow there). Normal stands as much for such
faces as for paint, so it is fully rough with a tenth of the reflection;
the ground none, until a route's materials say more. The author chose the
shine by the light material, so LoShine and HiShine reflect fully.

Normal's values were first roughness 0.7 and a quarter of the reflection
(the sun still showing on a painted side). At night under a lamp ahead the
track's sleepers and ballast (Normal in MSTS's track shapes) then looked
glossy and flat, their texture lost in an even sheen: at the lamp's grazing
mirror angle the reflection came to about 1.2 of the lamp's light, against
the ballast's own tenth or so. Fully rough with a tenth it is 0.06 there
(`tests/pbr_material_test`), about the old faint highlight's, and the
highlight at normal incidence is 2.5 % of the old Blinn-Phong one. Checked
(2026-11-16, PBR on against off): the station at night +1.6 % (was +5.7 %),
the cab's glass in rain at dusk +1 % (was +12 %), the ballast's spread of
light as without PBR (its darkest 5 % no longer lifted).

The switch: the panel's «Физически корректный свет (PBR: отражения GGX;
выкл.: как раньше)» at the top of the new renderer's settings, kept as
`pbr` (on by default); `--pbr on|off` for a run. It needs the HDR frame in
linear light: without HDR, or with the frame in gamma 2.2, it is greyed and
the reason shown beside it, and the path lights as before. Off, the light is
computed exactly as before stage 1 (the old formula is kept apart, not
rewritten).

Checked on 2026-11-16 (`render_check.py --variants=linear,pbr`, with two
scenes of a low sun added): every scene without a WebGPU error. The mean
linear luminance with PBR against without: the open stretch by day -0.1 %,
at a low sun +0.6 % (its middle third +3.7 %: the far tracks' ballast and
the wires towards the sun), the shiny locomotive +0.3 %, at a low sun 0 %,
the cab by day +0.5 %, the station at night +5 % (its middle ninth +11 %:
the lamps' reflections on the locomotive and the rails), the cab's glass in
rain at dusk +12 % (the station's lamps ahead on the wet-looking ballast),
the tunnel and the works' windows at night 0 %, the sky's view -0.4 % (the
ground -4 %: what is reflected away from the eye is taken from the Lambert
part). Switched to the RTS path and back during a capture, the frame came
out as without the switch. The RTS path, the experimental path in gamma
2.2 and the linear one with PBR off against stage 0's captures: the same
within two runs' own spread (93-99.98 % of the pixels identical, at most a
few levels: the clouds and the traffic move between runs).

### The sky's light (2026-11-16, PBR stage 2)

With the physically based light the sky lights the scene itself, image
based: what a surface takes from the sky and the ground under it is what
the sky's probe shows (`include/openrts/renderer/sky_light.hpp`,
`renderer::SkyLight`), no longer the environment's ambient colour with its
corrections. After the main pass (the probe each frame, the light from it
over a round of six frames, below):

- **The probe** (`SkyRenderer::render_reflection_probe`, 128 x 128 a face,
  one face a frame) is drawn while this light is on, not only for the
  openRTS water: openRTS's sky (atmosphere, clouds, the moon) or RTS's
  dome. It keeps the frame's encoding of the water's (gamma 2.2 in the HDR
  format); the light is made from it decoded to linear light, every part
  not a finite number dropped, each texel at most 16 (the sun's disc,
  thousands of times the sky round it, is the direct light's).
- **The ground** under the horizon: the probe holds the horizon's haze or
  RTS's clear colour there, not the land. It is replaced by a Lambert plane
  of the ground's reflectance (`ground_bounce`, 0.2 by default) lit by the
  sun and by the sky over it, `ground_bounce * (sun * sun.y + sky up)`: the
  ground's bounce as the lower hemisphere; the separate bounce term is off.
- **SH9** (a compute pass, 64 x 64 ways a face, each by its solid angle):
  the sky over the horizon as spherical harmonics of the 3rd order, the
  ground added as its hemisphere's closed form. A surface's Lambert light
  is their irradiance over pi (Ramamoorthi and Hanrahan).
- **The prefiltered cube** (compute): the source (the probe linear with the
  ground, 128 .. 1 in mips) prefiltered by GGX into five mips, roughness
  0, 1/4, 1/2, 3/4, 1 (128 .. 8 a face), 48 samples a texel, each from the
  source's mip its solid angle fits (filtered importance sampling).
- **The split sum's table** (64 x 64, made once on the CPU): F0's scale and
  bias at n.v and roughness, GGX with the height-correlated Smith
  visibility as the direct light's.

**A round of six frames** (2026-12-25, `SkyLight::update`). The probe takes
a face a frame, and the light is made as it is: a round's first frame makes
the SH9 and the source from the probe as it is then and prefilters the
cube's first face from it, each of the next five frames a face more. Until
then all of it was made each frame for one new face of the probe's six: 48
samples for each of the cube's 32 000 texels whatever the frame's size, the
same on a weak card's small frame. A change within a round of the sun's
direction (0.002 of its unit vector) or light (2 %), of the ground's
reflectance, and a lightning's flash on the clouds are followed whole, at
once and for the six frames the probe takes to show them, as before.
`OPENRTS_SKY_LIGHT_ROUNDS=off` makes it whole each frame for a run (a
check). On an RTX 4070 Ti SUPER, at any frame size: 0.12 ms every frame
before; now 0.12 in a round's first frame and 0.013 in the other five, 0.03
a frame on average; the test
`openrts.sky_light_round` compares a round's light with a whole one's to the
bit.

A surface then takes, in the model and terrain shaders:

- Lambert: the SH9's light at its normal, times the ambient occlusion,
  less the share its reflection takes;
- its reflection: the prefiltered cube the way it reflects most (Lagarde's
  dominant direction), times `specular * (F0 * A + B)` (the specular factor
  of stage 1: Normal a tenth, Circumference and the ground none), less
  what the occlusion hides of it (Lagarde's specular occlusion).

**RTS's environment at night.** openRTS's sky gives almost nothing at night
(the night's glow; the moon is a small disc in the probe), where RTS's
environments give the night's sky light (Kuban: its moon's ambient), which
the night sky light factor scales. That light, where the environment's sun
is gone (`sky colour * night factor * (1 - the sun's strength)`), is the
least the sky gives, Lambert and reflection: taken where it is more than the
sky's own, never added to it. Nights look as before (the station at night
and the works' windows: 0 %).

**Units, checked by numbers** (`tests/sky_light_test`, R11). openRTS's sky
is scaled so a white surface in the sun shows about 1 (`native_sky_sun`).
Its light on a white surface facing up, clear sky, 300 m above the sea:

| sun | light facing up (rgb) |
|---|---|
| 60 deg | 0.150 0.280 0.521 |
| 30 deg | 0.145 0.258 0.452 |
| 10 deg | 0.130 0.195 0.288 |
| 2 deg | 0.087 0.084 0.092 |

About a quarter of the sun's light, and blue: a hazy clear summer sky
gives 0.1 .. 0.3 of the direct sun on a level surface. Kuban's summer
environment (`Badlands_SummerClear.env`) has the sun ffffffff (1.0 linear)
and the ambient 808080 (0.218); the experimental path's old sky light took
35 % of it by full sun, 0.076 facing up: shadows a third as bright as the
sky makes them. So by day the scene is brighter where the sky lights it:
the open stretch's median +44 %, the cab's +34 %.

**The sky round the eye.** The probe sees the sky from above the land; in a
tunnel there is none of it. Ways of the view above the horizon (8 x 6 over
the view) are tested by the occlusion probe twice each: 6 m out (past the
cab or salon round the eye: a way out through a window) and on the far plane
(the sky itself). Each way out counts for its bin round the eye in the
world (12 azimuths by 3 heights above the horizon): the bin keeps the share
of its ways that reached the sky and where the eye was. The openness is the
bins' mean, those seen 30 m and more away weighing less (e^-d/30 m),
`clamp(2 * mean - 0.1, 0.1, 1)`, eased (opening in about half a second,
closing in one). Turning the head leaves it as it is; until 2026-11-17 it
took the view's ways alone, and in a cab the sky's light dimmed looking at a
dark corner and rose at the windows, an auto exposure the wrong way round
(testers). The sky's light is taken by it within 150 m of the eye,
fading out to 400 m (the land beyond a tunnel's mouth keeps its light). A
tenth at least: what a tunnel's mouths let in, thrown about; deep in it the
train's lamps light it. In the cab or salon (its box, `ModelRoom`) the light
thrown about the room (`indoor_light`) takes the sky's light facing up
instead of the environment's ambient, and a surface's reflection of the sky
is a third (it reflects mostly the room; about the windows' share).

**The switch.** Under «Физически корректный свет»: «Свет неба от самого
неба (IBL; выкл.: старый свет неба, для проверки)», not kept; `--sky-light
on|off` for a run. Off, the light is stage 1's. `--native-sky on|off`
chooses openRTS's sky or RTS's dome for a run.

**Checked** on 2026-11-16 (`render_check.py`, variants `pbr1` the old sky
light, `pbr` the sky's own, and `pbr1_dome` / `pbr_dome` under RTS's dome;
1280 x 720, 4x MSAA): every scene without a WebGPU error. The median of the
linear luminance, the sky's own against the old:

| scene | openRTS's sky | RTS's dome |
|---|---|---|
| open stretch by day | 0.103 -> 0.148 (+44 %) | 0.101 -> 0.140 (+40 %) |
| shiny locomotive by day | 0.108 -> 0.138 (+28 %) | 0.106 -> 0.132 (+25 %) |
| cab by day | 0.049 -> 0.066 (+34 %) | 0.048 -> 0.064 (+33 %) |
| open stretch, low sun | 0.076 -> 0.108 (+43 %) | |
| locomotive, low sun | 0.065 -> 0.086 (+32 %) | |
| station at night (mean) | 0.0203 -> 0.0204 | 0.0187 -> 0.0187 |
| works' windows at night | 0 % | |
| tunnel (mean) | 0.0027 -> 0.0027 | |
| the sky's view (mean) | -0.3 % | |

The openness measured: the open stretch, the cab by day and the cab in rain
at dusk 1, the tunnel 0.1 (without the floor its walls went black). The
probe costs 0.04 .. 0.11 ms of the GPU, the sky's light 0.16 .. 0.27 ms
(RTX 4070 Ti SUPER; since 2026-12-25 a sixth of it a frame, above). The
shadows turn bluish and lighter, as under a real
sky; the dome's probe gives about the same light as openRTS's sky.

What it does not do yet: the openness is the eye's, so a tunnel's far walls
past 400 m take the full sky; a cab reflects a fixed third of the sky, not
what its windows show; the probe is a face a frame behind (six frames for a
turn of the sun). Local probes (stations, tunnels) and screen-space
reflections are later.

**Tuning it** (2026-11-17; under the switch, kept with the other effects,
`SceneEffectSettings::sky_light_*`; for one run the flags):

| Setting | Default | Flag | What |
|---|---|---|---|
| Sky light strength | 1 (0..2) | `--sky-light-strength` | the diffuse part, a factor |
| Sky reflections strength | 1 (0..2) | `--sky-reflections` | the reflections, a factor |
| Sky reflections in the cab and salon | 0.35 (0..1) | `--sky-reflections-indoors` | their share indoors (the third above) |
| Sky light in a tunnel, at least | 0.1 (0..0.5) | `--sky-light-tunnel` | the least of it near the eye (the floor above) |

"Sky light: defaults" puts all four back. The probe's openness is taken
from 0 now; the floor is the setting's. Checked (`render_check.py`, the
variants `pbr_sky_dim` 0.5 / 0.5 and `pbr_sky_bright` 1.5 / 1.5): the open
stretch by day, the frame's median 0.077 / 0.105 / 0.134, the bottom
0.058 / 0.079 / 0.101, the sky itself unchanged.

### Auto exposure (2026-11-17, PBR stage 3)

The eye getting used to the light: out of a tunnel the picture is too bright
for a moment, in a cab by day the dashboard is seen without turning the
exposure up by hand. On by default since 2026-11-17, gently (strength 0.21,
at most 3 stops either way: the user's own tuning after a drive, 0.15, 1.5
and 1 stops before; with the sky's openness held by direction, below); it works with the experimental
renderer, HDR and a tone curve only, the RTS path is drawn as before
(«Автоэкспозиция» under the exposure in the HDR panel and in the start
menu's Graphics; `--auto-exposure on|off` for one run). With it the night
exposure's default went from 2 to 1.5: the auto exposure brightens a night
by itself (a night by the station's lamps x 1.53, x 2.3 with the night
exposure). All of it on the GPU, nothing waits for the frame to come back
(`renderer::AutoExposure`, `renderer/src/auto_exposure.cpp`):

- **Measuring.** A compute pass reads every few pixels of the HDR frame
  (about 640 a row) and counts the log2 of their luminance in a histogram of
  128 bins from 2^-14 to 2^6, black in a bin of its own; the middle of the
  picture weighs three times its edges.
- **The level.** A second pass takes the histogram's mean without the
  darkest and the brightest tenth (a lamp or the sun in view does not
  darken the whole picture, a black corner does not brighten it) and the
  adapted level follows it, `adapted += (measured − adapted)(1 − e^(−dt·rate))`,
  rate 3/s towards light and 1/s towards the dark (times the speed setting):
  the eye is dazzled briefly and gets used to the dark slowly.
- **The factor.** `2 ^ clamp(strength · (key − adapted), −down, up)`, key
  −3.0, the log2 luminance the open stretch at noon measures: there the
  exposure stays as set. The tone curve multiplies the set exposure (the
  night's too) by it, read straight from the GPU's buffer; the Exposure
  slider becomes a correction on top («Поправка экспозиции»).

A strength under 1 keeps the scenes' own character: a tunnel or a night
stays darker than a sunny field, only less so. While a route is loading the
level starts from the frame at once (no bright flash after the loading
screen's dark), and again each time it is turned on.

| Setting | Default | Key in `viewer_state.ini` | What |
|---|---|---|---|
| Auto exposure | on | `auto_exposure` | on or off (`--auto-exposure on\|off`) |
| How far it follows the light | 0.21 (0..1) | `auto_exposure_strength` | 1: every scene to the key (`--auto-exposure-strength`) |
| Darkens a bright scene by at most | 3 stops (0..3) | `auto_exposure_down` | |
| Brightens a dark scene by at most | 3 stops (0..3) | `auto_exposure_up` | the night curve already brightens a night twice |
| How fast it gets used to the light | 1 (0.1..5) | `auto_exposure_speed` | a factor on both rates |

The panel shows the factor now («сейчас: x 1.76 (+0.8 ступени)»), read a
frame or two late without waiting; a capture's log has the measured and
adapted levels and the factor (`auto exposure: ...`). Measured
(`render_check.py`, the variant `pbr_ae` against `pbr`, the picture's mean
on the screen, 0..255; the factor at the first tuning's strength 0.7 and at
the default 0.15; the render check turns it off but in `pbr_ae`):

| scene | measured log2 | factor, 0.7 | factor, 0.15 | the picture's mean, 0.7 |
|---|---|---|---|---|
| the open stretch at noon | −2.92 | 0.96 | 0.99 | 99.0 -> 97.1 |
| shiny day | −3.18 | 1.09 | 1.02 | |
| low sun | −3.62 | 1.35 | 1.07 | |
| the cab by day | −4.16 | 1.76 | 1.13 | 57.9 -> 82.4 |
| night, the station's lamps | −7.11 | 2 (the limit) | 1.53 | 16.2 -> 27.1 |
| night, textures | −8.31 | 2 (the limit) | 1.74 | |
| the cab in rain at dusk | −9.46 | 2 (the limit) | 1.96 | |

At a strength this low the limits are not reached (the brightening's 1 stop
takes a scene 6.7 stops under the key); they matter from about 0.5 up.

It costs 0.033 .. 0.035 ms of the GPU (RTX 4070 Ti SUPER, 1920 x 1080; the
pass «auto exposure» in the panel's Performance). `tests/auto_exposure_test.cpp`
checks it on a headless device: a grey frame measures as its log2, the
factor is 1 at the key, the limits hold, and the adaptation takes 95 % of
the way towards light and 63 % towards the dark in a second.

What it does not do yet: the factor is the frame's, not the eye's spot (a
bright window in a dark cab is the frame's mean), and the dazzle out of a
tunnel is the tone curve's, not a glare of its own.

### openRTS materials (2026-11-17, PBR stage 4)

Beyond RTS's light materials a surface's roughness, metallic, occlusion,
normal map and emission come from openRTS's material files, JSON5 in the
VFS: `body.material.json5` beside `body.ace` for every model drawing it,
`loco.s.material.json5` beside a shape for some of its parts, merged field
by field over RTS's. Without them nothing changes (checked: the eight
scenes' captures before and after match to the frame's noise). The whole
of it, the format, the tools (`openrts-shape export` to glTF, the
inspector's "PBR material", the debug views `--material-view`) and how to
make one: [pbr-materials.md](pbr-materials.md).

## Sun shadows

By default three cascades of a 2048 x 2048 depth array up to 250 m from the
camera (practical split, lambda 0.8: about 0-17 m, 17-45 m and 45-250 m; a
shadow map texel of about 1-2 cm, 3-4 cm and 15-20 cm). Each cascade is the bounding sphere of its
slice of the view seen orthographically from the sun, its origin snapped to
whole texels so the shadows do not swim as the camera moves, and 300 m more
towards the sun for casters out of view. Objects out of view within the
shadow distance are submitted as shadow casters only
(`ModelRenderer::submit_shadow_caster`). The depth passes are biased by the
slope; the lookup pushes the point off its surface by a texel (more on
slopes and with the softness) and filters 16 compares on a disc (a Vogel
disc turned per pixel), its radius the softness in texels.

The map sees the sun as a point, so a slit of some centimetres between two
sections of a building threw a sharp bright line over a hundred metres of
snow (a tester, 2026-12-30). The sun is half a degree wide: at that distance
it is seen through such a slit only in part. A lit point is therefore looked
at once more (`effects_shadow_chink`): nine compares on a ring of 0.2 m (1.5
texels at least), only with casters so far off that the sun is as wide there
as the ring, 21-43 m by the pixel's noise. Closed on nearly the whole ring,
it is a slit and stays in the shadow; the shadows of trees and of buildings'
edges, open on a third of the ring or more, are as before. Within some 21 m
of the wall the line stays, as it does in life. Four runs each, 2560 x 1440,
RTX 4070 Ti SUPER, a yard of Novokuznetsk: the main pass 6.53 ms without it,
6.63 ms with it, the runs themselves 0.2 ms apart.

Shadows go with
the sun's strength, out over its last degree above the horizon (until
2026-11-21 from 8 degrees down to 1 while its light stayed: a rising sun
shone through walls, a cab's back wall cast nothing on the desk, testers),
and out over the last tenth of the distance; at night there are none. A low
sun's light is the clouds' too: where their shadow map does not reach (it
fades out below some 7 degrees), the cover takes it (CloudShadow::low_sun).

Settings (panel, under «Тени от солнца»; `--shadow-settings
distance,size,cascades,softness` for one run):
- «Дальность теней» 100-1000 m (`shadow_distance`);
- «Качество теней»: each cascade's map 1024, 2048 or 4096 texels a side
  (`shadow_quality`; 4096 is 64 MB a cascade);
- «Каскады теней» 2-4 (`shadow_cascades`);
- «Мягкость теней» 0.5-4 texels (`shadow_softness`).

Measured as below: off 2.57 ms, 250 m / 2048 / 3 / 1.0 3.83 ms, 100 m /
1024 / 2 2.99 ms, 1000 m / 4096 / 4 4.28 ms; the softness costs nothing.

Where the time goes (2026-11-17, Ultra 453 m / 4096 / 4, the 2ЭС6's cab by
day, RTX 4070 Ti SUPER; the cascades' GPU pass 1.88 ms, the cab's map
0.51): the terrain 0.17 ms of it, the models the rest, the alpha-tested
ones (trees, fences: a texture read and a discard per fragment, layer over
layer) 1.2 ms. The pass scales with the maps' texels (2048: 0.83 ms; three
cascades: 1.18), not with the bytes: a 16-bit map gained nothing and was
left. In each shadow pass the opaque casters go first, then the
alpha-tested ones, each batch's instances nearest to the light first, so
the depth already there turns fragments away before their shader runs
(1.88 to 1.76 ms; the maps hold the same depths).

**The shadow cache** (2026-11-17; «Кэш теней (неподвижное)», `shadow_cache`,
`--shadow-cache on|off`, on): what does not move, the terrain and the
world's objects, is drawn into a layer of its own a cascade and kept there
toroidally, each texel of the light's plane at its place modulo the map's
size. As the window moves (the camera, the view turning) only the strips it
enters are drawn, each piece through a viewport and scissor of its own;
every frame the working map is that layer read at the window's offset (a
full-screen pass writing the depth), then what moves over it: trains, road
traffic, crossing gates and switch blades (`ModelRenderer::set_moving`).
Drawn whole again when the sun has turned (0.57 degrees: the cache keeps
the basis it was drawn in until then), when the depth's anchor no longer
holds the slice (150 m of room each way), when the window jumped a map or
more, when the map is new, and every 30 frames or so a cascade (each its
own period): objects whose model came in after their strip, a model at
another distance level, signal arms. A cascade's map is no longer drawn
with a tenth more room. Video memory: a map more a cascade (Ultra: 64 MB
each, 256 in all; High: 16 each).

Ultra (453 m / 4096 / 4), RTX 4070 Ti SUPER: the 2ЭС6's cab standing, the
cascades 2.26 ms whole every frame against 1.17 + 0.05 (the cache's pieces)
with the cache, 123 to 143 fps; flying at 28 m/s over the station
(`--fly-test 28`), 2.06 against 0.76 + 0.17, 148 to 182 fps. Standing, what
is left is the unwrap of four maps and the locomotive itself (it moves, so
it is drawn every frame).

`--shadow-cache-check` draws every cascade whole as well into a scratch
array and counts the texels that differ, every 120 frames: standing 0; on
the move and turning 0.0004-0.02 %, in bursts up to 0.15 % as models load
(drawn whole again within half a second).

**Maps kept while nothing moves** (2026-11-17): the renderer hashes what
moves (`ModelRenderer::moving_signature`: each moving instance's model,
distance level, place and node poses, to a millimetre and a ten-thousandth).
A cascade whose cache drew nothing this frame, whose window stayed and whose
moving casters hashed the same keeps last frame's working map: no pass at
all. The cab's interior (RTS pass 3: its needles and displays live every
frame) is left out of that hash while the cab's map is on, which covers the
cab and is looked up first there; the cab's map itself takes the full hash
and is drawn again at least every 30 frames. The 2ЭС6's cab standing
(Ultra): the cascades 1.22 ms to nothing, 143 to 158 fps; the cab's map
(0.46 ms) is still drawn, its needles moving. Pictures as before.

The sky's light and the light shafts measured for cheaper ways (the open
stretch by day): without the sky's reflection the main pass is 0.16 ms
shorter, with one SH coefficient instead of nine 0.14 ms, the shafts at
24 steps instead of 32 0.08 ms; each changes the picture, none was taken.

## Every lamp (clustered lights)

RTS keeps nine further lights a ring (shape-rendering.md, Light rings). Here
every light the scene adds (`LightRings::all`: the trains' lights and the
burning scenery lamps the RTS selection keeps) is clustered: a 16 x 9 grid
of screen tiles by 24 slices of log depth (0.1 m to the far plane), each
cluster holding the lights whose sphere (the light's own reach and spread)
reaches it, the brightest there first, at most «Фонарей на точку» of them
(below); at most 512 lights. A fragment loops over
its cluster's lights with the same light shapes as the rings (lights.glsl,
or the physical falloff). The cab's own lamps stay as they are.

A cone light (headlights, searchlights, lamps shining down; one lamp, not
an array) is kept out of the clusters its cone misses (2026-11-17): the
cluster's bounding sphere against the cone from its apex (a spotlight's
source radius moves the apex back to where its sides meet), its reach and
the tangent of its half angle (Wronski, "Cull that cone!"). Before, its
sphere was its whole reach round the lamp, so a headlight came into every
cluster near the train and every pixel there tried it. At a night station
with eight trains (56 lights) the main pass went from 5.8 to 3.6 ms
(RTX 4070 Ti SUPER, 1440p, MSAA 4x), 110 to 159 fps; Novokuznetsk's works
at night 7.9 to 4.9 ms. The pictures are the same (at most 1/255 apart).

Of the lamps a cluster keeps most still miss a given point: at night at
Novokuznetsk a pixel tried 16 lamps and 3 lit it. Since 2026-12-25 a lamp
whose cone misses the point is left out before the rest of its record (192
bytes) is read (`light_misses`, common/light_shapes.wgsl): the point's place
along the lamp's axis and off it against the cone's opening and reach, two
numbers `light_cone_test` (renderer/src/rts_light_shapes.hpp) puts into the
record's padding. It is a little wider than the cone, so no lit point is
lost (the test `openrts.light_cone` tries points all round lamps of every
shape). A lamp the two numbers do not tell of (a sphere, a box, a row of
lamps, a cone starting as a disc, a scaled one, one 8 km from the scene's
origin) goes without the test. The main pass (RTX 4070 Ti
SUPER, MSAA 4x; both ways in turn, a second each, 13 to 23 turns a run):
at night at Novokuznetsk 3.6 to 2.6 ms (1440p, high) and 1.3 to 1.1 ms
(1080p, low), at Kievskij_hod's Москва-Пасс. 4.1 to 3.3 ms (1440p, high),
at noon the same. The pictures are the same (at night at most 2/255 apart,
as two frames of one run are).

«Фонарей на точку, самые яркие» (`lamps_per_cluster`, 4..64; `--effects
...,lamps<n>`): the lights a cluster keeps (2026-12-04). Until then it kept
the 64 nearest to the eye, and Kievskij_hod's Москва-Пасс., lit by 125
station floodlights shining down with a reach of 150-390 m, put every one of
them into every cluster: each pixel tried 64 lamps (testers: the main pass
101 ms on an RX 580). Now each light is weighed by its light at the
cluster's nearest point (its fall-off as the shaders give it: RTS's linear
one, the physical or the photometric inverse square) and the brightest
stay; the rest light that cluster too little to see, unless more lamps reach
it than it may hold. Then a lamp that misses the cluster but not the box round
it must not take a place: since 2026-12-25 a cluster is tried in four parts by
depth, each in its own box (`light_clusters.wgsl`; off the middle of the view
one box round the whole cluster is several times as wide as its tile). Under
the 125 floodlights of Kievskij_hod at night the points darker than with the
whole list of 64 by more than 8 of 255 went from 0.10 % to 0.005 % at high and
from 1.2 % to 0.44 % at low; the pass costs 0.01 ms more. The presets: low 8,
medium 16, high 24 (the default), ultra 32, «жжём ватты» 64. There, from
above at night (720p, RTX 4070 Ti SUPER at 30 fps; the GPU's frame, the
median of 540 frames, two runs each): 10.6 ms with 64, 8.3 with 24, 6.7
with 8, 9.3 with RTS's rings (the clusters off), 7.5 at noon (no lamps);
the platforms lit as with 64, the far ends of the station a little darker
with 8.

Deferred shading would not help here: the depth pre-pass already shades
each pixel once, and the cost is how many lamps a pixel weighs, the same
for a G-buffer's lighting pass.

Two settings widen what lights the scene:
- «Фонари светят в пределах» (`light_range`, `--light-range <m>`; was
  «Дальность света»): which scenery lamps light the scene, by how far their
  object is from the camera, instead of RTS's `MaxLightDistance` (400 m
  installed); 0 keeps RTS's. Each lamp keeps its own reach and its own
  `Distance` (lit while the camera is that near): the setting only lets
  objects farther than RTS's limit take part. Until 2026-12-21 it also
  stretched every lamp's `Distance` by the range over RTS's limit (3000 m
  over 400 m: every lamp lit 7.5 times as far), and a far train's or
  station's lamps lit the scene from far beyond where their authors meant
  them to. Only lamps defined as light sources
  (`ESD_LightSources`) count: the installed routes have 194; most station
  floodlight masts are shapes with a lit night texture and light nothing,
  in RTS too.
- «Дальность прожекторов поезда» (`headlight_reach`, `--headlight-reach
  <factor>`, x1..x5): the trains' headlights and searchlights reach that
  many times their `.eng` `Radius` (the ED9M's 100 m), the beam's shape and
  fall-off stretched with it.

## Ambient occlusion (GTAO)

Ground-truth ambient occlusion (Jimenez et al. 2016, laid out as XeGTAO):
from the depth pre-pass, normals from the depth, two slices a pixel with six
steps each way within 1.2 m, interleaved-gradient noise, then a 5 x 5 blur
that keeps to surfaces of about the same depth. A slice of a tilted surface
can see more than 1; the value is clamped only after the blur, where the
slices average out (clamping before darkened flat ground by several
percent). It darkens the sky (ambient) light only, not the sun or the lamps.
Blended surfaces (glass) take none (2026-11-11): they are not in the
pre-pass, so the occlusion at their pixels is that of what lies behind (a
yellow sticker on an ED9M door's glass showed the seats' shading). The
pre-pass keeps the portals into the next car (`docs/reverse/rolling-stock.md`).

Two qualities (2026-11-09), the panel's «Качество затенения: низкое /
высокое», remembered as `effect_ao_quality` (`low` / `high`, high by
default):

- high: the above, at the frame's size;
- low: a texel for each 2 x 2 pixels (a quarter of them, the depth pixel
  at twice its place), one slice of four steps each way, the reach capped
  at 64 pixels instead of 96; the blur becomes the way back to the frame's
  size: 3 x 3 of those texels round each pixel (as far as high's 5 x 5),
  each weighed by its depth against the pixel's, a floor of 0.001 so a
  pixel no texel's surface covers (a thin pole) takes their mean.

The cost is the pre-pass (the scene drawn once more), then about 29 depth
reads a pixel scattered up to 96 pixels away and the blur's 50 reads, all
at the frame's size: a GTX 1650 in a cab at Kuban ran 60 fps without GTAO
and 10 with it (a player's report). Low reads about a ninth of that in the
occlusion and a third in the blur; the pre-pass stays.

## Aerial perspective

Instead of RTS's linear fog: extinction by distance through a haze thinning
with height (scale height 1.5 km), a third of the light left at RTS's fog
end (the sky dome's edge); the sky's light (the environment's ambient
colour) scattered in, a Henyey-Greenstein (g 0.76) glow towards the sun;
over the last quarter of that distance it turns into RTS's fog colour so the
end of the land stays hidden, as strongly as RTS fogs: by the alpha of its
fog colour (`Effects.haze.w`). The sky makes that alpha 0 once the sun is
2 degrees below the horizon, and the colour black. Until 2026-11-09 the
alpha was left out, and after sunset the far land turned black behind a
light haze (Novokuznetsk at Luzhba, 22:38 in summer).

Under the openRTS sky (below) the haze is clearer and has no single
colour: its distance is the land's end (4096 m, see Fog there), 0.6 of
the light lost there before the edge; what it scatters in, and the land's
end turns into, is that sky's horizon behind the point (`Effects.fog_ring`).

## Signals, lamps and mist (2026-12-31)

openRTS's own, the new renderer only: with RTS's renderer (F10) nothing of
this is drawn. The aim: a damp night at a station and a morning over the
grass, as one remembers them.

### Signals light the track

A signal's burning lens is a light source (`renderer/signal_lamp.hpp`,
`SignalView::collect_lamps`); before, it was a glowing spot and the track
before it stayed dark. GOST 11947-90 gives the least light of a lens set
over a 10 cd lamp (at a mast red 1560 cd, yellow 3100, green 1950, blue 130,
lunar white 2500): counted by a screen's red, green and blue that is one
number for every colour within a factor of 1.4, so there is no table of
colours. Two soft cones stand for a lens:

- the beam, 600 cd on its axis, half at 4 degrees, nothing at 8, at most
  150 m: it lights what stands far before the lens and glints on the rails;
- the spill, 12 cd, half at 40 degrees, nothing at 60: a faint colour on the
  ground at the mast's foot, seen from 120 m at most.

A tenth of the light is white (a lens passes a broad band, the ballast keeps
its own colour). The lenses join the clustered lights (above), throw no
shadows, and fade out between 200 and 300 m from the eye. A route
indicator's dots are one light. As the sky lights up they go out on the
ground (`signal_lamps_at_dawn`): by day a lens lights nothing.

Its own hood (2026-12-31): within 80 m of the eye, from 50 m on ever less, a
third light, a small ball before the glass. The spill widens from the glass
and leaves the hood's root dark, where a lens lights most. The hood is
measured in the signal's shape (`lens_hood`: the nearest surface over the
lens, once a light), and the ball ends just past it: the hoods of the dark
lenses next to it stay dark; a lens without a hood and a route indicator's
dots get none. It has no white in it, else the glints on a red lens's rim
are white. Towards the day it goes with the square root of the light
(`signal_hoods_by_day`): seen at dusk, hardly in the sun.

### The lamps warm up and cool down

What a signal shows changes at once in the signalling, and in the picture
too with RTS's renderer. With the new one the picture follows as a filament
does (`renderer/signal_filament.hpp`): the current warms it, it cools by what
it radiates, `dx/dt = (current x^-1.2 - x^5) / 0.2 s`, x its temperature over
the burning one's (2600 K). The light in red, green and blue by Wien's law,
so a lamp going out turns yellow and red by itself. Lit, it is first seen
after some 45 ms and is nine tenths there after 160; put out, a tenth of its
red is left after 75 ms, a hundredth after 210, a thousandth after 430. The
0.2 s is the heat a filament holds over the power it takes, worked out for
the 12 V 15 and 25 W lamps of signals (0.17 and 0.23 s); no measured curve of
theirs was found. A car's stop lamp, near in power, is seen after some 50 ms
and nine tenths there after some 250
([arXiv 2010.10584](https://arxiv.org/abs/2010.10584)).

The lens, its far glint, its light on the track, in the mist and on its hood
all take the same number. A flashing lamp keeps its signal's phase and turns
both ways to the end in half a second.

A lamp is a place on the mast and a colour, not a light's number in
`sigcfg.dat`: one lens that two lights burn in turn does not blink. A mast
that was not there a frame before (a tile just loaded, the camera moved
elsewhere) shows its lamps as they burn; so do all of them for a second of
the game after a save or a server's state is loaded. Paused, they stand
still. A route has no word for a lamp of light diodes: all are taken for
filaments.

### The lamps' light in the air

What the damp, the rain, the snow and the mist scatter of the lamps' and the
signals' light towards the eye: a glow round a lamp, the cone of its beam
(`renderer/lamp_air.hpp`, `effects/light_shafts_lamps.wgsl`). In dry clear
air it is hardly seen. It takes the place of the headlights' four cones in
rain and snow ([weather.md](weather.md)).

Each lamp is a rectangle of the light shafts' half-size image, the screen
bounds of the sphere its glow is seen in ([Mara and McGuire
2013](https://jcgt.org/published/0002/02/05/)); in it the light along the
pixel's view ray is summed at a few points spread evenly by the angle they
are seen at from the lamp, so a near lamp has no steps and no noise
([Kulla and Fajardo
2012](https://fpsunflower.github.io/ckulla/data/egsr_2012_volume_paper.pdf);
the idea of an analytic glow: Sun, Ramamoorthi, Narasimhan and Nayar, "A
Practical Analytic Single Scattering Model for Real Time Rendering", 2005).
At most 256 lamps, covering the image at most 24 times over: past that each
glow is cut off nearer to its lamp. A lamp with a shadow map («Тени от
фонарей») has its shadows in the air too. Every other texel of the small image
keeps the nearest distance of its four pixels, the others the farthest, so a
wire before a glow stays a thin dark line. Rain scatters less than its fog
would: big drops let most of the light go on.

### The mist

A damp haze in all the air and a layer on the ground (`renderer/mist.hpp`,
`common/mist.wgsl`). How thick: extinction = 3 / visibility, as the WMO's
meteorological optical range (Guide to Instruments and Methods of
Observation, WMO-No. 8, chapter 9). `mist_of` takes the season, the hour,
the route's own sunrise and sunset (its environment file), the clouds, the
rain, and what the rain of the last two hours left: it grows from the sunset
on, is thickest at the sunrise and gone some three hours later; an autumn's
is the thickest. While it rains the drops wash the air, and it is thinner. On a
clear or fairly cloudy day there is none, and the picture is as before.

The layer thins with height (14 to 26 m to a third) over the ground smoothed
on some 500 m, so hills stand out of it; three slow waves 90 to 310 m long
make it uneven. Along a ray it is summed in closed form: no steps, no noise,
nothing to flicker. Two limits came from looking at it:

- it gathers from some 90 m on (`mist_near`): as thick at 30 m as at 300 it
  only soiled what stands near;
- its optical depth never passes `Mist::most` (2.5; a morning's 0.6): the
  land far off grows softer and lighter, never a wall.

A thin mist is cold, as bright as the horizon opposite the sun; the thicker,
the more of the horizon's own colour, warm towards a sun that is up.

### The morning's mist and dew

From some two hours before the sunrise to two and a half after it, after a
clear night or a rain, and thinner at any hour for two hours after a rain
(`Mist::patches`, `Mist::dew`;
`renderer/ground_mist.hpp`, `effects/ground_mist.wgsl`): thin patches a metre
or two high over the grass, the ditches and the hollows.

- **Where.** A map of the ground round the eye, 256 x 256 cells of 3 m, made
  anew every 48 m: more in a hollow, less on a rise, a third of it over the
  tracks' beds, some places more than others. Its heights are read some a
  frame and the rest is done on another thread, so no frame waits for it. The
  patches are a picture made in the code; they stand on the route's ground and drift by the game's clock.
- **How.** At half the frame's size each pixel's ray is marched in 20 steps
  out to 320 m, each step summed exactly over the layer's height and the
  picture read as coarse as the step's way through the layer and weighed to
  its low end: no bands, no noise, no rings when looked at from above, soft
  where it meets the ground or a thing. The sky's light and the sun's, with its
  shadows (asked twice a step, at the same places for every pixel), light it.
  The damp air shines towards the low sun with the horizon's colour, over what
  stands behind it by two fifths at most: the clouds and the houses there stay
  seen. It is laid over the frame before the anti-aliasing. Inside the cab there is none.
- **Dew.** Over what lies on the ground within 60 m, before the mist: on a
  track's bed a film (the ballast and the sleepers a little darker from above,
  shining towards the horizon by Fresnel's law; Lagarde, [Water drop 3b:
  Physically based wet
  surfaces](https://seblagarde.wordpress.com/2013/04/14/water-drop-3b-physically-based-wet-surfaces/)),
  on the grass a bright rim against the sun and, near by, fine points. It is a
  pass of its own: in the scene's shader it took a pixel past 128 registers
  ([shaders.md](shaders.md)), for every card and all day.

All of it goes by the server's clock, season and weather alone, so all
players of a network game see the same mist.

**The exposure.** The auto exposure measures the frame without the mist
(`GroundMistRenderer::bare`, some 640 pixels wide): the eye gets used to the
land, not to the veil before it. Measured with it, the ground near by came
out up to a fifth darker than without a mist.

**What it costs** (RTX 4070 Ti SUPER, 2560 x 1440, uncapped, a new player's
settings, the whole frame on the card in ms, two runs each):

| | a station by night, 45 lamps in view | a morning at a throat |
|---|---|---|
| before | 2.85 | 3.04 |
| the mist alone | 2.91 | 3.05 |
| and the morning's mist with the dew | | 3.41 |
| as a new player has it (and the signals' light) | 3.42 | 3.36 |
| and the lamps' light in the air | 4.38 | |

Two runs of the same settings differ by up to 0.09.

By passes: the patches' march 0.06 to 0.12, laying them and the dew over the
frame 0.09 to 0.11, the frame for the exposure 0.02, the lamps' light in the
air 0.71. By day none of them runs.

## Wet surfaces

2026-12-31. After a rain and in it the ballast, the sleepers, concrete,
asphalt, boards, roofs, rails and trains are wet: darker, smoother, with the
sky and the lamps in them; puddles stand on the platforms and in the hollows.
Two parts, so that the light is not counted twice:

- **Where it is wet** (`renderer/wet_places.hpp`, `effects/wet_mask.wgsl`): a
  compute pass after the depth pre-pass, before the scene, at the frame's
  size. For each pixel: how wet, how full a puddle, the tilt of the drops'
  rings.
- **What the water does** (`common/wet.wgsl`): the scene's shader reads that
  pixel and changes the surface before it is lit, so the sun, the sky's
  reflection, every lamp and signal with its shadow shine in the wet as in any
  smooth surface. The same rule for all, by what the surface is (after Lagarde,
  [Water drop 3b: Physically based wet
  surfaces](https://seblagarde.wordpress.com/2013/04/14/water-drop-3b-physically-based-wet-surfaces/)):
  the rougher, the more porous and the darker; a metal does not darken; on a
  wall under half of what is on the flat. The film's roughness is 0.34 (a
  ballast is still stones), a puddle's 0.11, its reflectance water's (0.02). A
  RTS texture has no heights, so the stones' tops are taken by its brightness
  against the mean round it: they shine and stand out of a puddle, the gaps do
  not. On a track's bed the stones hide most of the sky from each other (a
  fifth of its reflection is left: with all of it the ballast came out grey and
  grainy, lighter than dry), so it is dark. The bare ground soaks the water in:
  a tenth of the gloss. Leaves and grass (a flat green face too, by the mean
  colour of its texture round the place) darken a little and shine no more than
  dry. Wires and what is one pixel wide stay dry: under the lamps they were
  strings of sparks.

How wet the scene is goes by the weather and the hour alone
([weather.md](weather.md)); a clear night's damp and dew give up to 0.3
(`scene_wet`). In winter and while it snows there is none: the ground is under
snow (the rails and swept platforms too; a thaw is not told apart).

**Dry beneath a roof.** What the sky does not see stays dry: a height map from
straight above, 256 m round the eye in 1024 x 1024 texels, with the shapes'
near pieces; what is thinner than 0.7 m (a wire, a mast, a branch) does not
shelter. It is the pass of the snow's shelters, drawn anew 16 m on or after
3 s (cars roll in under a canopy and out). In the eye's own room (a cab) all
is dry.

**Puddles** follow a picture made in the code that stands on the route's
ground, on flat places only: on what is built (a platform, a bridge) as on a
table, on the ground more in a hollow and less on a rise, on a track's bed
about a third (the ballast lets the water through). The hollows, and how high
the tracks lie (what stands above a track's bed is a platform, not ballast),
are from the morning mist's map (`GroundMistMap::wet_halves`). None on a train. The drops' rings
are drawn within 30 m while it rains.

On the ground (not on what is built) a puddle's edge is ragged and soft, by the
same picture nine times as fine, as tufts stand out of it; it is a little
smaller. Seen at a low angle it mirrors what stands round it, grass, a bank,
trees, not the sky: without tracing anything its gloss fades with the angle
(from 17 degrees down to none level with it). Until then a field's puddles were
light grey sheets, like snow. A platform stands clear: its puddles keep all the
sky.

**Lamps in the water.** A lamp in a puddle is far brighter than the picture can
show: its middle burnt white and its glow lay on the walls beside. While it is
wet all the lamps' light a surface sends to the eye is held back by one curve
with its colour kept (`SceneWet::held`: 1 comes out 0.8, 10 1.35, 100 2.1; the
cab's and salons' own lamps are not touched), more the wetter it is. By night a
puddle's water leans a little to the eye and from it, so a lamp in it is a
broken streak towards the eye, not a round spot; by day it lies level.

**Not on OpenGL**, as all the experimental renderer
([renderer-capabilities.md](renderer-capabilities.md)): its settings are greyed
there, the viewer's panel and the start menu say why.

What it does not do: a tree's crown that is one solid model shelters like a
roof; the inside of another car seen through its window from outside is wet if
its model has no roof; reflections by rays go by the dry surface; a road's
wheels leave no tracks. A material file can switch it (`wet`,
[pbr-materials.md](pbr-materials.md)).

**What it costs** (RTX 4070 Ti SUPER, 2560 x 1440, uncapped, a new player's
settings, wet and dry in turn every 8 s in one run, the whole frame on the card
in ms, five or six turns each):

| | dry | wet |
|---|---|---|
| a station by night, all of it wet, 45 lamps in view | 4.15 | 4.33 |
| rain by day at a throat (three runs) | 3.54, 3.54, 3.51 | 3.78, 3.77, 3.73 |
| a morning's dew there (before the puddles' edges and the lamps' curve) | 3.96 | 4.15 |

The pass takes 0.11, the scene's shader 0.07 to 0.11; the shelters' map 0.02
once in 3 s. In dry weather nothing runs. Measured in separate runs
the figures say little: the main pass alone differs by up to 0.65 from one
start to the next, with the wet and without.

## Side mirrors (2026-12-31)

A train's side mirror reflects what a real one does: the train behind, the
track, the ground, the objects beside it, a train going by, the sky, the
lamps by night. From the cab, where they are for, and from outside. Which
faces are mirrors is found in the model, or said by hand
([car-editor.md](car-editor.md), "Side mirrors").

**The view.** The eye is mirrored in the glass's plane; its picture is a
window as large as the glass, and the nearest depth is the glass itself, so
nothing behind the mirror gets into it (`renderer/side_mirrors.hpp`,
`mirror_view`). The window is narrow: few objects are in it. The driver's own
mirrors are turned for the chair they sit in, on foot for the place by it, 35
degrees at most: many models have them straight, and from the seat such a one
shows the cab's own wall. From there the train runs off to a point a third of
the glass from its inner edge. The model's glass stays where it is, only what
it reflects by is turned.
Every other mirror reflects by its own glass.

**Before the frame.** Each mirror is drawn into its own image and submitted
before anything of the frame is (`viewer/side_mirror_views`), with the
frame's own pipelines: the frame then writes all its numbers after them. So
the temporal AA, DLSS, the motion vectors, the exposure, the light in the
air and the rays never see that view. In it there is no ambient occlusion,
no shadow cascade of its own, no light by rays, no wet or fogged glass, no
grass, smoke or rain; the shadows are the last frame's where they reach, the
lamps are RTS's own rings. Then the image is laid on the glass in the main
pass, after what is solid, and marked for the temporal AA as the rain is:
what is in a mirror has no motion of its own.

**In the cab** the car's outside is not drawn; its mirrors with their arms
now are. A mirror whose glass is one part with half of the car's body gives
its glass alone.

**Which.** Those near, seen from their front, in view and large enough on the
screen; at most two are drawn in a frame, up to four take turns, the others
keep the material of the model. One behind the body of its own car is not
drawn. Towards the limits the reflection fades into that material. Objects
smaller than four pixels of the image are left out.

| | Ordinary | Detailed |
|---|---|---|
| how near | 25 m | 45 m |
| the glass on the screen, at least | 14 pixels | 10 pixels |
| the image, for a pixel of the screen | 1.25 | 2 |
| its side, at most | 512 | 1024 |
| the world's objects in it | 600 m | 1500 m |

"Side mirrors" in the graphics settings (`side_mirrors` in
`viewer_state.ini`: -1 as the renderer has it, 0 off, 1 ordinary, 2
detailed); ordinary by default in openRTS's renderer, off in RTS's, which
draws them as well when they are switched on. For one run the `--effects`
words `mirrors0`, `mirrors1`, `mirrors2`. `OPENRTS_TEST_MIRROR_TURNS=<s>`
(timings): the mirrors on and off in turn within one run, so many seconds
each, the frame's times written at each turn's end.

What it does not do: a mirror in a mirror; other players' figures and the
mods' objects are not in it; the ground behind the eye has the shadows of the
last frame's cascades only where they reach.

**What it costs** (2026-12-31; RTX 4070 Ti SUPER, Ryzen 7 9800X3D, 2560x1440,
MSAA 4x, openRTS's renderer, one mirror in view from the driver's seat, on and
off in turn every 3 s; two runs, the second on a busier computer):

| | CPU | GPU, its pass | the whole frame longer by |
|---|---|---|---|
| ordinary, a curve on the line | 0.34-0.36 ms | 0.30-0.33 ms | 0.30-0.31 ms |
| ordinary, a station with people | 0.50-0.51 ms | 0.35-0.39 ms | 0.33-0.37 ms |
| detailed, the same station | 0.60-0.62 ms | 0.45-0.50 ms | 0.41-0.45 ms |

Switched on with no mirror in view: 0.006 ms of the CPU, no pass. Half of the
CPU's time is wgpu's, closing and submitting the pass, for each mirror: two in
a frame are to cost about twice as much (not measured).

## Settings

The viewer panel (experimental renderer): «Тени от солнца», «Все источники
света, кластеры», «Затенение углов, GTAO», «Атмосферная перспектива»,
remembered in `viewer_state.ini` (`effect_shadows`, `effect_clusters`,
`effect_ao`, `effect_aerial`; the occlusion's quality `effect_ao_quality`), the two ranges above (`light_range`,
`headlight_reach`), the ground bounce (`ground_bounce`, see below) and the light in the cab by day (`indoor_light`, below).
`--effects shadows,clusters,ao,aerial,shafts | none` sets them for one run; `show-ao` shows the occlusion itself as the colour.

The signals, the lamps and the mist: «Светофоры светят на путь и на свои
козырьки» (`signal_lamps`), «Плавные огни светофоров» (`gradual_signals`),
«Свет фонарей в воздухе» (`lamp_air`, off;
`lamp_air_strength` 0..4), «Дымка» (`mist`, 0..3, 1; 0: none), «Утренний
туман и роса» (`ground_mist`). For one run `--effects` words: `lampair` turns
the light in the air on, `nosignals`, `atonce` (the signals' lamps),
`nomist` and `nolowmist` turn the rest off. `OPENRTS_TEST_SIGNAL_TURNS=<s>`
(automated captures): every signal dark and as it is in turn, so many seconds
of the game each.

The wet: «Мокрые поверхности» (`wet_surfaces`) and «Лужи» (`puddles`); words
`nowet`, `nopuddles`. `OPENRTS_TEST_WET=<0..1>` (automated checks): so much of
a rain gone by, with a weather that stands still (`--weather`).
`OPENRTS_TEST_WET_TURNS=<s>` (timings): the wet on and off in turn within one
run, so many seconds each, the frame's times written at each turn's end.

The start menu's Graphics tab shows every one of them too, grouped, with
its load on the CPU and the GPU, and five presets (2026-11-09,
`viewer/src/graphics_settings`; the game reads the same keys through it).
A preset sets the sun shadows (on; distance, map size, cascades, the cab's
map), the ambient occlusion and its quality, the lamp shadows and the cloud
shadows; the rest is left, anti-aliasing too (since 2026-11-14 a choice of
its own: off, 2x, 4x, 8x; 2x and 8x where the video card takes them, else
4x, `renderer::supported_sample_count`):

| | Low | Medium | High (the defaults) | Ultra | Watt-burning |
|---|---|---|---|---|---|
| shadow distance | 150 m | 250 m | 250 m | 500 m | 1000 m |
| shadow map | 1024 | 2048 | 2048 | 4096 | 4096 |
| cascades | 2 | 3 | 3 | 4 | 4 |
| cab shadow map | off | on | on | on | on |
| ambient occlusion | off | low | high | high | high |
| lamp shadows | 0 | 1 | 3 | 8 | 8 |
| cloud shadows | off | on | on | on | on |
| signals light the track, the mist | off | on | on | on | on |
| the morning's mist and dew | off | off | on | on | on |
| wet surfaces, puddles | off | off | on | on | on |
| the lamps' light in the air | off | off | as chosen | as chosen | as chosen |
| shadows by rays | as chosen | as chosen | as chosen | as chosen | on |
| the sky's light by rays | off | off | off | off | 2 rays a pixel, 100 m |
| the light thrown back by rays | off | off | off | off | on |
| its light kept in the world (off the screen, hidden) | on | on | on | on | on |
| side mirrors | off | the default | the default | the default | detailed |

"Watt-burning" (2026-12-02, its name bold and red in the menu and the
panel): everything at its most, for the strongest video cards; the rays
where the card has ray tracing (docs/ray-tracing.md).

A setting is saved only when it changes (a default not touched stays a
default, and follows a later version's).

### Presets of one's own, to share (2026-11-16)

"Your presets (to share with other players)", in the start menu's Graphics
tab and the game's panel (`viewer/src/graphics_presets_ui`):

- **Save the current settings as a preset** writes every graphics setting
  above (anti-aliasing, the renderer, HDR and the tone curve, shadows,
  lamps, sky, water, the world, BC7 smoothing) to `graphics_presets/<name>.ini`
  in the settings folder: viewer_state.ini's keys, one `key=value` a line,
  `name=` first. A name's characters a file name may not have become `_`.
- **Copy the code of the current settings** puts a line in the clipboard:
  `openRTS-graphics:1:` and that text deflated, in base64url (about 650
  characters: a Discord message holds it).
- **Paste a preset from the clipboard** finds the code anywhere in the text
  (a message copied whole), applies it and saves it among the presets (a
  name taken by other settings gets " (2)"). Keys a code does not have
  (an older version's) stay as the player has them. A code of a later
  version (`:2:`) or a damaged one is refused.
- A file put in the presets folder (sent as a file) shows in the list
  after "Refresh"; "Open the presets folder" opens it.
- In the game a preset's renderer is switched at once (as F10);
  anti-aliasing and HDR are the start's and take effect from the next one.

## Cost

ED9M on Kuban, the camera outside, 1280 x 720, 4x MSAA, RTX 4070 Ti SUPER,
`--no-vsync` (frame times from `--capture`, which now prints them):

| | ms a frame |
|---|---|
| RTS path | 2.17 |
| experimental, no effects | 2.48 |
| + shadows | 3.21 |
| + GTAO | 3.00 |
| all four | 3.74 |

The clusters and the haze cost next to nothing. GTAO scales with the
resolution (four times the pixels at 2560 x 1440).

### Each pass's GPU time

The panel's Performance shows each pass's GPU time and its share of the
GPU's frame (the first pass's start to the last one's end), coloured from
10 % on; the log's `perf gpu:` line every 10 s has the same
(`renderer::GpuPassTimer`, 2026-11-09). Every pass asks the timer for its
timestamps as it begins, on whatever thread records it; a command buffer of
the timer's own resolves them after the frame's others. A pass not drawn
every frame (the far cascades, the cloud shadows) counts at its share of a
frame. Before, only the main pass was timed, and the passes before it (the
shadows, the pre-pass, GTAO, the clouds) were not seen at all.

Kuban, the camera at the start, 1920 x 1080, 4x MSAA, defaults (High),
RTX 4070 Ti SUPER held at 30 frames/s (its clocks low: the shares count,
not the milliseconds), four 10 s averages:

| pass | occlusion high, ms | occlusion low, ms |
|---|---|---|
| depth pre-pass | 0.47 .. 0.81 | 0.50 .. 0.70 |
| GTAO | 0.89 .. 1.24 | 0.08 .. 0.14 |
| GTAO blur | 0.68 .. 1.49 | 0.28 .. 0.51 |
| main pass | 1.71 .. 2.69 | 1.96 .. 3.30 |
| clouds | 0.31 .. 0.57 | 0.34 .. 0.57 |
| cloud shadows | 0.15 .. 0.26 | 0.17 .. 0.27 |
| sun shadows | 0.08 .. 0.14 | 0.09 .. 0.14 |
| the GPU's frame | 5.3 .. 8.2 | 4.2 .. 7.5 |

At high the occlusion with its pre-pass is about half of the GPU's frame,
and the 5 x 5 blur costs as much as GTAO itself; low takes GTAO down about
ten times and the blur three, and leaves the pre-pass.

## Threads

The frame is limited by the CPU, not the GPU (the main pass takes about
0.6 ms of GPU time at 1280 x 720). Most of the effects' CPU cost was wgpu's
work when the command buffer is finished (tracking and translating every
pass): about 0.3-0.4 ms a cascade, all on one thread.

With «Многопоточная запись» (`parallel_recording`, `--parallel-recording
on|off`, on by default) each shadow cascade, and the depth pre-pass with GTAO
and the clusters, is recorded and finished in a command buffer of its own on
a worker thread (`renderer::TaskPool`, up to five threads that live as long
as the window), while the main thread records the main pass; the buffers go
in one `QueueSubmit`, the workers' first. What the depth passes use is made
before they start (`ModelRenderer::prepare`, `TerrainRenderer::prepare_depth`);
during them each writes only its own slot's data.

| | one thread | parallel |
|---|---|---|
| 250 m, 2048, 3 cascades | 3.88 ms | 2.87 ms |
| 1000 m, 4096, 4 cascades | 4.93 ms | 3.09 ms |

The frames are the same. The GPU still runs the passes one after another
(WebGPU has one queue): only the CPU side is shortened.

Then (2026-11-02):
- **Far cascades kept** (until 2026-11-17, now the shadow cache above;
  `shadow_cache`, `--shadow-cache on|off`): the last two cascades of 3 or 4 (the last of
  2) are drawn with a tenth more room and kept; each is drawn again every
  other frame (the two alternating), and at once when its map no longer
  covers this frame's slice, the sun moved or the map was made again.
  250 m / 2048 / 3: 2.78 -> 2.69 ms; 1000 m / 4096 / 4: 3.30 -> 2.97 ms.
- **Scene culling on the workers**: which instances are drawn or only cast
  a shadow is decided in chunks of 512 on the pool, each instance's model
  found once a set of tiles (`RouteStreamer::visible_generation`); switches,
  signal parts and the submission stay in order on the render thread.
  0.44 -> 0.37 ms.
- **Batching (`prepare`)**: the depth passes' draws only when there are
  depth passes, grouped by a hash map on a worker while the main draws are
  batched (each draw's own binding: a texture override does not reach a
  cut-out's shadow); the per-instance data in chunks on the pool, the normal
  matrix from the 3 x 3 part. Without effects 0.85 -> 0.45 ms, with them
  0.86 -> about 0.6 ms.
- **All cascades in one pass: not done.** Measured, an empty pass costs wgpu
  about 5 microseconds (40 of them added 0.19 ms): one pass instead of
  three or four would save some 20 microseconds and lose the parallel
  recording.

- **Trains culled** (`TrainView::submit`, both paths): a car out of the
  frustum is not drawn, only given as a shadow caster within the shadow
  range; one beyond the draw distance is left out; the engineer's car is
  always drawn. 2TE10M with 300 gondolas, 133 cars in view: the simulation
  0.11 ms, posing and submitting 0.16 ms; the gondolas drawn as instances
  (120 cars, 56 draw calls). Frames unchanged.

- **Many kinds of cars** (2026-11-07, a player's station on a server: 8
  trains, about 500 cars, 1550 instances in view; `perf:` lines, the capture's
  draw report, the same view and server snapshot opened offline):
  - The frame was CPU-bound: 6.5 ms of work, the GPU pass 2.6 ms. Most of
    it: `finish` (wgpu closing the pass) 2.24 ms, `prepare` 1.58, `cull`
    1.0, `models` 0.52.
  - **Not a matter of instancing.** Cars of a kind were already one call per
    part. The 4400 calls came from 200 to 290 kinds of models of some 20
    parts each, nearly every part with a material of its own (3211 parts,
    3001 materials at the nearest level): no merging by material is left.
  - **The cost was a bind group per part.** Each part had its own group (its
    texture and a uniform slice of its constants), set before every call.
    Now a model's part constants are a storage buffer (`array<Draw>`, 144
    bytes a part) and a group is per model, texture, filter and unlit
    (`RenderModel::Impl::bindings`). Each instance id is a pair (instance,
    part slot): the vertex shader reads the part, the fragment shader gets
    its slot as a flat input.
  - **Multi-draw indirect** («Multi-draw indirect» in Performance,
    `--multi-draw on|off`, the remembered `multi_draw`; needs the device's
    `IndirectFirstInstance`, asked for at start): a model's consecutive
    parts with one group are one `MultiDrawIndexedIndirect`, in their order
    (an opaque decal after its body). The main pass's arguments are written
    in `prepare`, each depth slot's in its own region in `render_depth`.
    4419 calls become 1793 commands.
  - Measured: `finish` 2.24 -> 1.2 ms, `models` 0.52 -> 0.34, the node
    matrices of animated instances (8950 a frame) once per node from the
    parent's and the normal matrix from the 3 x 3 part: `cull` 1.0 -> 0.85.
    About 1.5 ms less a frame. Multi-draw on or off made no difference
    there: the calls are cheap, the groups were not.
  - Frames unchanged: pixel for pixel within the run-to-run noise (Vulkan,
    both paths, day and night; DirectX 12 identical byte for byte, OpenGL
    4 pixels).
  - **Shared buffers** (2026-11-20): a group was a model's, as were its
    buffers and bindings, so a station's track pieces, fences and houses
    were a command each however many shared a texture (Kuban, a station:
    585 calls, 541 commands, the CPU's `encode` 1 ms of a 2.2 ms frame;
    each command some 1.2 us in wgpu). Now the models' vertices and
    indices are ranges of shared pages (`ModelPools`: 1 M vertices and 4 M
    indices a page; a normal-mapped model keeps its own buffers beside its
    tangents) and their MaterialUniforms ranges of shared storage pages
    (65536 slots of 224 bytes; a draw's slot is its place there), so a
    binding is a material page and textures, shared by every model with
    them; the draws take their offsets as `first_index` and `base_vertex`.
    The groups go by pipeline, buffers and binding (the blended ones and
    the cab's as before), so one multi-draw takes every model's parts with
    the same textures; an opaque depth pass's by the material page alone
    (it samples no texture). Measured (DirectX 12, 1280 x 720, MSAA 4x):
    the station at night 541 -> 221 commands, `encode` 0.99 -> 0.61 ms,
    the frame 2.22 -> 1.84 ms; by day with the sun's shadows 509 -> 221,
    2.68 -> 2.06 ms; the ВЛ80С's cab by day 785 -> 338, 3.42 -> 2.68 ms.
    Frames unchanged (within 5 of 255, the cars on the roads apart).
    `OPENRTS_SHARED_MODEL_BUFFERS=0` gives every model its own as before
    (a check).
  - **Models lost from a new page** (2026-12-26): wgpu clears what was never
    written of a buffer when it is first drawn from, in that frame's commands.
    What a loading thread wrote to the page while that frame was being sent
    ran before the clear, which wiped it: the models were there, drawn, and
    not seen till they were loaded again (an editor's picture of a consist
    without its tank wagons, once in ten starts; the game's own pages could
    lose theirs the same way). A page's buffers are now made mapped, so they
    are whole and zero from the start; the page is made with the others let
    go, so a frame does not wait for it. `openrts.model_pages` draws from new
    pages while four threads fill them: without this up to 1452 of 3218
    models were not seen, with it none of 15245. The rays' tables (UVs,
    normals, materials, cut-out masks) are filled the same way and are made
    whole when they are created (`openrts.ray_tables`).
- **What `finish` was** (2026-11-07): the stage is now four, `end` (the
  main pass ended), `post` (the depth copy for ReShade, the HDR tone pass
  and the panel), `encode` (`wgpuCommandEncoderFinish`) and `join` (waiting
  for the workers' passes); each worker's pass is timed too (`perf:`, the
  capture's effects line). On the station: `end` 0.001 ms, `post` 0.02,
  `encode` 1.2-1.5, `join` 0.001. The workers are done long before (the
  cascades 0.3-0.8 ms each, the camera's pre-pass 1.4-1.6): nothing waits
  for the shadows. wgpu takes the main pass's commands when the command
  buffer is finished, on the render thread: that is the cost, some 1800
  commands with their state changes.
- **Render bundles for the main pass: not done.** The opaque draws in four
  bundles (three on a pool of their own, one on the render thread): `encode`
  1.2 -> 1.0 ms but `models` 0.35 -> 0.65 (waiting for them), about 0.2 ms
  in all, and a run hung (wgpu: bundles finished beside the shadow passes
  and their buffer writes on other threads). Fewer state changes (models'
  geometry in shared buffers, textures in arrays) would be the way.

At 1280 x 720 the frame with four 4096 cascades is now near what the GPU
needs; the RTS path takes about 2.3 ms.

### The cab's own shadow map

The nearest cascade spans some 18 m of the view: 26 mm a texel at 2048,
37 mm with four 4096 cascades over 1000 m, a staircase on the desk. In the
cab (`SceneEffects::set_focus`, after the scene's submit) one more layer of
the shadow array is fitted to a 4.5 m sphere around the engineer's place,
seen from the sun with the cab's forward as its up and not snapped, so its
texels stay put on the cab while the train runs straight; the sphere sits
in cab coordinates and follows the eye only once he has moved a metre (the
body's sway does not shake it). It is drawn every frame in depth slot 5
with every caster in its box (300 m more towards the sun, as the
cascades). A point is looked up in it first while it lies inside with the
filter's reach to spare, otherwise in the cascades; the filter is at least
4 mm wide (the sun's penumbra about a metre behind a window frame).
Texels: 4.4 mm at 2048, 2.2 mm at 4096. Cost: within the noise at 2048,
+0.36 ms with four 4096 cascades. Setting «Чёткие тени в кабине»
(`shadow_cab`, `--cab-shadows on|off`, on).

The shadow passes already draw both faces of every triangle (no culling):
MSTS models are often one-sided, and a wall turned away from the sun must
still cast.

Checked on ED9M at 10:00 against the cascades alone: 1.25 % of the frame
darker in 147 coherent patches (99 % of those pixels in patches over
4 px), unchanged with a four times larger offset off the surface, so new
shadows of thin parts, not acne.

### Lamps by day

RTS lays a lamp over the vertex lighting with max() in display space
(shape.frag); by day the environments' ambient is full (SummerClear
ffffffff), so a cab lamp hardly shows. Here lamps add in linear light to
an ambient cut to 35 % in full sun, and the sun's shadows leave little
else: a cab lamp made for the night painted every shadow its colour. Now
the lamps (the clustered and ring lamps, the cab's, on models and terrain)
are scaled by `1 - Effects.lamps.x`: with the brighter of the sun's and
the sky's linear luma L, daylight = smoothstep over L 0.1..0.6, the
strength 1 - daylight * (1 - lamps_in_daylight). Setting «Лампы днём»
(`lamps_daylight`, `--lamps-daylight`, 0.25). ED9M at noon, cab lamps on:
mean change of the frame +14.4 -> +7.0; at night unchanged. Since
2026-11-15 the cab's and salon's lamps keep at least half of it by day
(`Effects.lamps.z`, `cab_lamps_in_daylight` 0.5): with the setting at 0 a
cab's lights did nothing in the day (testers, the VL80t's "bright cab
light"). Since 2026-12-09 the sun counts by what it gives the ground: its
luma times smoothstep over its height's sine 0..0.2 (some 11.5°). RTS's
summer rain gives a sun of 0.61 at 5:50, 2.8° under the horizon, its sky
0.007: by the sun's colour alone the headlights went out at dawn on a dark
track. Now they are whole until the sun is up and fade by 6:30 (8°). The
drops and flakes in a beam take the same strength (`SceneInput::
lamp_strength`, the last frame's): by day they are no longer lit where the
ground is not. Since 2026-12-12 each lamp takes its own strength
(`effects_lamp_by_day`): the player's flashlight (flag 128) keeps its
night strength (`reverse/shape-rendering.md`); 2ТЭ10Л's cab at noon, the
flashlight on against off: 47 pixels changed by 20 levels or more before,
3503 now.

### Lamp shadows

Up to eight lamps throw shadows (`lamp_shadows`,
«Тени от фонарей», `--lamp-shadows 0..8`, 3; four until 2026-11-07), chosen
in `SceneEffects::set_focus` after the scene's submit. The place they are
for:
- at the desk (in the chair, or risen at it): the cab sphere (4.5 m round
  the eye, moved on when he moves a metre away);
- on foot anywhere in a cab or salon shape (since 2026-11-08; a salon of
  another car, the ED9M head car's own salon, the cab away from the desk):
  the shape's box, at most 16 m, fixed while he walks. With the desk's
  sphere a 25 m car was shadowed 4.5 m round the eye only, the outside
  lamps lit the rest through its walls, and their shadows came in steps as
  he walked;
- in flight (`ViewerScene::lamp_shadow_focus`): along the view to the
  ground (the terrain, up to 200 m; looking up or level, 40 m), the sphere
  over that stretch from the camera: its middle at 0.6 of the reach, its
  radius half the reach + 15 m, at least 25 m. Low over a station it takes
  the near lamps and the far ones; from above it lies on the ground. Until
  2026-11-07 it was 20 m around a point 12 m ahead, so in flight the
  shadows ended in a ring just ahead;
- otherwise 20 m around a point 12 m ahead of the camera. Each lamp is
scored by its RTS light shape (lights.glsl: cone or box, spot exponent,
attenuation, no surface) at the focus's middle and 0.4 of its radius each
way, the best of the seven times its brightness: a weak lamp right above
the cab and a strong floodlight far away pointed at it both count, one
pointed elsewhere does not. Where its beam falls (half its reach, at most
40 m, along its axis) counts too when inside the sphere, less towards its
edge: in a big sphere the seven points may all miss a lamp lighting the
ground between them. A lamp kept from the last frame counts half as much
again, so two alike do not take turns. Its map (a layer of a
separate depth array, half the cascades' size, at least 1024):
- outside the sphere: a perspective from the lamp just around the sphere
  (near plane up to 1 m, past the lamp's own housing);
- inside it: along its own cone, at most 120 degrees (a sphere lamp there
  is left out, it would need six maps);
- a parallel (box) lamp: orthographic along its axis over the sphere.
Drawn in depth slots 6..13 (both renderers now have 14) with the shadow
casters, out of view ones within 80 m too. A map is drawn every other frame
(the slots alternating, 2026-11-17), at once for a lamp new in its slot or
when its lamp or the sphere moved a metre (a twentieth of the sphere) or
more; between, the shaders take the matrix it was drawn with, as the far
sun cascades do: a frame's lag of the shadows of things moving. At the
night station with five shadowed lamps: their passes 1.0 to 0.5 ms of the
GPU, their recording on the workers 2.6 to 0.8 ms; a standing picture is
the same. In the lamp loops of the model
and terrain shaders a lamp in that list is multiplied by
`effects_lamp_shadow` (8 filtered compares; outside its map: lit). The
shadow fades out over the last 6 % towards a map's edge and, in flight,
from 0.75 of the sphere's radius to its edge: no hard line where the
shadows end.

At Krasnodar-1 at night from above the train: five lamps light the 33 m
sphere, all five throw shadows (four before).

ED9M at night in the cab: a lamp 8 m above the cab shining down and a
floodlight 99 m away high up pointed at it were chosen; the cab no longer
lit through the roof (70 % of the frame darker, one patch, the same with a
four times larger offset off the surface). Two maps cost about 0.1 ms.

**Without the clustered lights (2026-11-03).**
- The lamps are still chosen the same way, from the scene's lamps nearest first.
- The RTS light rings the shaders then use number their lamps differently. So each shadow map also carries its lamp's key, the translation of its `to_light` matrix (`lamp_shadow_keys`).
- The ring loops of the model and terrain shaders find a lamp's map by that key (`effects_lamp_shadow_of`).
- ED9M at night in the cab with the clusters off: 2 lamps chosen, 74 % of the frame darker. The result is the same with the clusters on.

**Sphere lamps (2026-11-03, `openrts_asset_dump --lights all`).**
- The installed routes place about 10 600 lamps (`ESD_LightSources` of 115 `.sd` files), all `LIGHT_CONE`, with no sphere or box lamp.
- Sphere lamps occur only in rolling stock (166 in 33 cab and salon `.sd` files). Those light the inside through the interior loop, which takes no lamp shadows.
- So the six-map cube a sphere lamp inside the cab sphere would need is left out:
  - about 0.3 ms;
  - 24 MB at 1024².

**A lamp's own model (2026-11-08).** «Фонарь не отбрасывает тень от своей
модели» (`lamp_own_model`, on): a scenery lamp's shadow map leaves out the
instance the lamp belongs to; the lamp still lights it. Some shapes put the
light's place inside the lamp's body, which then threw its own shadow
over everything round. The scene tags each world instance
(`ModelRenderer::set_owner`, its place in the visible list + 1) and its
lamps with the same (`ModelExtraLight::owner`); `SceneEffects` keeps each
shadow's lamp's owner (`depth_slot_owner`), and `render_depth` skips the
instances so tagged in that slot.

**Rows of lamps.** A `LightArray` row (`reverse/shape-rendering.md`) is a
light per lamp on this path: each is clustered and chosen for shadows on
its own; before, the one row-light's map was taken from its first lamp for
every lamp of the row. A row is seen or not by its whole length (the RTS
path: one sphere over the row; here each lamp by its own place, and its
`Distance` too), and a shape's distance on this path is from its near
side: from the far end of `platf_fonar_9.s` (200 m) the row was dropped
with its first lamp out of view.

### Ground bounce

The sunlit ground throws light back up; without it the underframe and
bogies get only the sky's ambient, cut to 35 % in full sun, and look
black beside the lit sides. The model shader adds
`reflectance * (sun * max(to_sun.y, 0) + sky * (1 - 0.65 * sun_strength))
* (0.5 - 0.5 * n.y) * occlusion` to the lighting: the ground taken as a flat
plane lit by the sun and the (already cut) sky, all of it on a surface
turned down, half on one turned sideways, none on one turned up, darkened
by the GTAO term so gaps under the body stay dark. Not on DarkShade
materials (dark already by design). Reflectance `ground_bounce`
(«Отражённый свет земли», `--ground-bounce 0..0.5`, 0.2, about ballast
and grass; 0: off), sent as `Effects.lamps.y`, 0 on the RTS path. No
extra pass: a few instructions a pixel.

ED9M side on at the bogies, 12:00, mean luma 0..255: the band of the car
side and the bogies 73.0 -> 79.5 (0.2) -> 83.1 (0.35), the darkest tenth of
it (deep under the body) 14.9 -> 16.1 -> 17.0, the ground unchanged.

### Light in the cab by day (2026-11-16)

Testers: "кабина темновата из-за теней". By day the sky's ambient is cut to
35 % in full sun (so the sun's direction shows outside); a cab is almost
all in the shadow of its roof and walls, the GTAO darkens its corners, and
nothing throws the light that comes in through the windows about the room:
it was several times darker than outside (RTS, with no shadows, lights a
cab as if it had no roof). Now the surfaces of the room the eye is in (the
cab or salon shape's box, `ModelLighting::room`, the light shafts' room
too) take `indoor_light * (sun * max(to_sun.y, 0) * 0.25 + sky * 0.35) *
sqrt(occlusion)` more ambient: the sun come in and the sky's light,
thrown about the room, the occlusion's corners kept a little. «Свет в
кабине днём» (`indoor_light`, 0..1, 0.5; 0: as before), sent as
`Effects.lamps.w`; at night both lights are small, so it hardly shows. Only
the experimental path (the RTS path has no shadows).

### Bloom

openRTS's own (2026-11-15, testers: "а bloom можно сделать?"), the HDR
frame on the experimental path (`renderer::BloomRenderer`). What it takes:
- **The lights:** after the main pass the signals' and the train's glows
  are drawn once more into a single-sample source at the frame's size,
  depth-tested against the camera's depth pre-pass: a lamp behind a house
  does not bloom; the cab's glass is blended, not in the pre-pass, so the
  lights outside bloom through it. The pre-pass is drawn for the bloom
  without the ambient occlusion too. A light whose texture gives none (a
  route board's black letters) is left out.
- **The scene over 1** before the exposure (scene-linear, a soft threshold
  from 0.5): the sun, the sky's brightest, lights laid over lit surfaces.
- **At night, the textures' brightest** («Ночью и от самых ярких мест
  текстур», `bloom_textures`, on): what is drawn near white (its brightest
  channel 0.8 to 1 as displayed, smoothly), times the tone curve's night
  factor: a scenery lamp's bulb and a lit window painted into a night
  texture, a sign. A dark wall, or a lamp's pool painted onto a platform,
  stays below it. A scenery lamp blooms by its bulb's texture, not by its
  light: the first try put a glow at each burning lamp's `Position`, which
  is where it lights from (Kuban's platform lamps: metres off the bulb), and
  testers saw glows hanging in the sky.

Down a chain of half-size images to about 16 pixels (at most six; the first
step a 13-tap filter of Jimenez's with Karis's average against fireflies,
the others the plain 13 taps), back up through a 3 x 3 tent each, added
into the larger. The tone mapper adds the result times 0.15 x strength to
the scene before its exposure (`ToneSettings::bloom`; not with the curve
none). Settings: «Bloom» (`effect_bloom`, on), «Сила bloom»
(`bloom_strength`, 0..3, 1). Cost (the RTX 4070 Ti SUPER, a small window):
the lights' pass a few microseconds, the chain some 0.03 ms.

**From the AA's output** (2026-12-20). The scene the chain takes is the
TAA's or DLSS's output (sampled by uv, so its size may differ), not the
frame before it: that frame is drawn a sub-pixel apart each time, and
wires and railings against the sun made the bloom ripple with the TAA and
DLAA, the more the stronger the bloom (the developer: at 3.00 more, at 0
gone). The late cab screens are drawn into that output too, so they keep
their glow. The lights' source is still drawn against the jittered
pre-pass; its glows are soft enough not to show it.

### Light shafts (2026-11-16)

openRTS's own, the HDR frame with a tone curve (testers: "можно ли сделать
лучи бога?"); `renderer/light_shafts`. The shadows of trees, masts, bridges,
the cab's frame and the clouds stand in the air as beams of sunlight:

- **The march.** At half the frame's size each pixel's view ray runs from
  the eye to what the camera's depth pre-pass shows there (the nearest of
  its four texels, the farthest on every other texel in a checkerboard;
  the pre-pass is drawn for the shafts too), 32 steps at
  `end x ((i + jitter) / 32)^2`, closer together near the eye, the jitter
  interleaved gradient noise per pixel. The end is the last cascade's
  (the shadow distance). At each step the sun reaches the air or not by one
  filtered compare in the cab's map, else in the cascade of that depth, and
  by the clouds' shadow. Past the last cascade 8 more steps, with the
  clouds' shadow only, up to 1.5 km.
- **The air.** Dust of 1/1500 per metre outdoors and half of RTS's haze
  (`0.5 / fog end`: more in haze and fog), thinning above the eye over
  300 m; 0.3 per metre more inside the room the engineer is in (the cab's
  or salon's shape box), where a beam through a window shows over a metre.
  Each step adds `dust x e^(-optical depth so far) x sun x dt`.
- **The light.** The sun's colour x a Henyey-Greenstein phase (g 0.7, 15 %
  even) x pi: the scene lights a surface with its albedo x the sun (no
  1 / pi), so the air is weighed the same way. The sun shadows' strength
  (low sun, night) fades them; without sun shadows there are none.
- **To the frame.** A 9-tap Gaussian along x and y over texels at about
  the same distance (`e^(-|d - d0| / (0.1 d0 + 0.2))`), then up to the
  frame's size from the four half-size texels round each pixel, bilinearly,
  those at its distance (a tree's edge against the sky keeps its own). The
  tone mapper adds it to the scene before the exposure, as the bloom
  (`ToneSettings::shafts`).
- **Kept over frames** (2026-12-20, `light_shafts_up.wgsl`). With the TAA
  or DLSS on, the last frame's shafts are taken where the pixel was (the
  frame's motion vectors), held within the light of the four half-size
  texels round it, at 0.9 of the result. The developer's report: with
  «Объёмные лучи» on, wires and railings against the sun rippled under the
  TAA and DLAA, and between the bars of a footbridge's railing stood
  blocks of other light; with the shafts off both went. Why: every 2 × 2
  texels with a bar or a wire in them took the bar's short march (only
  the nearest), so the sky between the bars got the bars' dim light, and
  the TAA's jitter moved which texels caught a wire each frame, while the
  shafts are added after the AA, which never smoothed them. Now the
  checkerboard gives the sky between the bars texels of its own, and the
  history averages the jitter away.
- **Settings.** «Объёмные лучи» (`effect_shafts`, off), «Сила лучей»
  (`shafts_strength`, 0..4, 1): the panel's Graphics tab and the start
  menu's Bloom group; `--effects ...,shafts` for one run.
- **Measured** (Kuban, VL80s, 08:30 and 17:30, the RTX 4070 Ti SUPER, a
  small window; the capture's report of the shafts' image, scene-linear):
  outside by the car a mean of 0.019, at most 0.23, 14 % of the pixels
  over 0.05 (the sky's third 0.043); in the cab a mean of 0.006 to 0.013,
  at most 0.10 to 0.20. The march 0.08 to 0.1 ms.

### Temporal anti-aliasing (TAA, 2026-11-25)

Graphics panel, "Temporal anti-aliasing (TAA)"; `--effects ...,taa`. Off
by default. The experimental path's HDR frame, not in VR.

- Over the MSAA, not instead of it: alpha to coverage (foliage, fences)
  stays as it is; TAA smooths the resolved frame. With TAA a weak video
  card may take MSAA 2x or 1x.
- Each frame is drawn a sub-pixel apart (Halton 2 / 3, 8 frames) and
  blended with the frames before (a tenth of the new one), found where
  they were: the point from the camera's depth pre-pass (drawn for TAA too)
  through the last frame's view, both without the jitter.
- The trains (ModelRenderer::set_train; not switch blades or crossing
  gates) get a depth of their own, in a depth slot of their own; a
  train's point moves as its car did (2026-12-05, `renderer/moving_cars.hpp`:
  each car drawn is a box with its place this frame and the last, by its
  key; the 256 nearest within 2 km, 0.3 m round each). A point in no box
  moves by the player's train's move (in the cab as the eye; round a
  standing train with F3, not at all). Before, another train passing was
  not followed: under the TAA its history was let go on its whole body,
  and under the light thrown back by rays it was the rays' grain (the
  developer's network game, a ЭП20 running in at night). As everywhere,
  the history is clipped to the colours round the pixel (YCoCg, towards
  the box's centre), with more of the new frame on trains.
- The new frame's share: 5 % where the history and the frame agree (still
  things stay still, thin wires do not flicker), up to 15 % where they
  differ, more on fast motion and on trains.
- A still point (under a tenth of a pixel's motion, not a train's;
  2026-12-20): its history clipped to the whole range of the colours round
  it, not the mean and 1.25 of their spread, at 6 % of the new frame
  whether they agree or not. The developer saw wires and railings ripple
  under the TAA wherever he looked (not under DLSS or DLAA): a wire thinner
  than a pixel is caught by the jitter in some frames only, and in the
  frames it was not the tight box let its history go, to be gathered again.
- Labels on the screen and the mouse's picking take the projection without
  the jitter.
- "TAA shows" (the panel): the result, the motion, the depth it reads,
  the history alone, the history let go; never written into the history.
- The history is read by Catmull-Rom (it does not soften frame by frame).
  A jump of the camera over 50 m drops it.
- Cost: one full-screen pass (9 reads and the history) and the moving
  models' depth, some 0.2..0.5 ms on a GTX 10xx at 1080p; the depth
  pre-pass is shared with GTAO and the bloom.
- Motion vectors of every model (their last frame's matrices) are not made
  yet: the base for DLSS / FSR later.

### Motion vectors and the alpha by noise (2026-11-25)

- The screen's motion is a pass of its own (renderer/motion_vectors.hpp):
  an rgba16f texture, xy the motion to where the pixel was (texture
  coordinates), z 1 a train's, w 1 where there is a last frame. The
  temporal AA and DLSS read it; the jitter lives there too.
- Without MSAA (1x) under TAA or DLAA an alpha test's edge is drawn by
  noise moved every frame (ModelRenderer::set_stochastic_alpha), which
  they blend into a soft edge as alpha to coverage gives under MSAA.
  MSAA 2x and up keep alpha to coverage; 1x without them the test at its
  cut, as before.
- Under DLSS the trains' models keep the test at its cut (2026-11-30;
  instance flags bit 2, `set_stochastic_alpha(..., except_trains)`): their
  depth for the motion vectors has it so, and a lit cab glass, its dirt
  around the cut, gave the noise's pixels the cab's motion over the
  ground's or the other way round: DLSS trailed what lay behind the glass,
  the more the lower the frame rate. The TAA's clamp hides it, so it keeps
  the noise everywhere.
- Rain and snow (2026-11-30) have no motion of their own: the history
  smoothed them away. Under the TAA they are drawn again into an R8 mask
  over the camera's depth pre-pass (`WeatherParticleRenderer::render_mask`,
  `TemporalAA::reactive_target`), and there the pixel is taken from this
  frame. DLSS's own such mask (its bias-current-colour hint) is not taken
  by its current models (its programming guide, 3.15): under DLSS the rain
  and snow are left out of the main pass and drawn over DLSS's output at
  the window's size, one sample, without the jitter
  (`ViewerScene::draw_precipitation_late`): under DLAA against the
  camera's pre-pass, under the upscaling modes (since 2026-12-05; until
  then they stayed in the main pass, and the fine flakes were smeared and
  fewer) against the pre-pass taken to the window's size, each pixel the
  depth of the pre-pass's pixel it lies in (`SceneEffects::
  camera_depth_at`). The snow and the drops on the cab's glass are the
  glass's own shading and still go through DLSS.
- The cab screens (КЛУБ, САУТ, МСУД ...; 2026-12-02): their text was
  smeared by the jitter and the history. Under DLAA, and under the TAA at
  the window's size (not TAAU), they are left out of the main pass and
  drawn over the output in the same way, one sample, against the camera's
  pre-pass, without the jitter (`ViewerScene::draw_screens_late`,
  `ScreenQuadRenderer::render(..., single_sample)`). Then once more into
  the frame the AA has read, so the bloom, the auto exposure and the light
  kept for the rays' light thrown back see their glow: drawn over the
  output alone, the screens had lost their bloom, and the cab its green
  light from them (testers 2026-12-02). The bloom, the light shafts, the
  auto exposure and the kept light come after the AA for it (DLSS: in the
  encoder after it, the queue waiting for it on the GPU). Where the AA did
  not run that frame, the screens are seen from that second draw. DLSS's
  upscaling modes and TAAU keep them in the main pass.

### Thin wires no thinner than a pixel (2026-12-21)

Graphics panel, "Thin wires without ripple: no thinner than a pixel, as
faint as they are thin (not as in RTS)" (`thin_wires` in viewer_state.ini;
`--effects ...,nowires` off for one run). On by default. The experimental
path, any AA (TAA, DLSS, MSAA or none), not in VR.

Why (testers 2026-12-20): the catenary, the droppers, power lines and thin
railings rippled under the TAA and DLAA, with the bloom and the light shafts
off too. A wire thinner than a pixel is hit by the pixel's samples in some
frames only (the jitter moves them), so it came and went along its length.

- Found when a model is made (renderer/thin_wires.hpp, `find_thin_wires`):
  per part (level, node), triangles long and narrow (the shortest edge
  12 cm at most, the others 8 times it and 25 cm at least) joined by their
  short edges into rings of 2 to 16 points with a radius up to 5 cm, none of
  their points on a broad triangle (a pole's bevel is not a wire). Each
  vertex keeps its way out from its ring's centre and the ring's radius in
  its two vertex colours (half floats): only in a part whose light material
  does not read them (not HalfBright -11, vertex colour -1, FullBright -8)
  and whose vertices no such part shares; only opaque materials (not glass,
  not cut-outs). The draw's flag: MaterialUniform `layer_data.w` bit 16.
- Drawn (model/experimental.wgsl, model/interface.wgsl): the ring pushed out
  from its centre so the wire is a pixel wide at least at its depth
  (`ModelRenderer::set_thin_wires`, the half width per metre of depth,
  `thin_wire_half_width`; `frame.temporal.w`), and the fragment's alpha its
  real width's share of the drawn one. In pipelines of their own
  (`PipelineKey::thin_wire`): blended, without alpha to coverage, shaded as
  opaque; after the opaque and masked models, the sky and the water
  (`before_translucent`), before the glass, grouped and instanced as the
  opaque ones (thin lines over one another look alike in any order).
- The camera's depth pre-pass (model/depth.wgsl) widens them too, solid:
  the TAA's and DLSS's depth and motion along a wire are the wire's, not
  the sky's behind it. The shadows, the rays' geometry and the RTS path are
  as they were. Near wires (a pixel wide or more) are not changed at all.
- Why blended, not by the samples kept: first the share was given by the
  samples kept (the sample mask, their count dithered by noise). At MSAA 4x
  it came in quarters, without MSAA as noise, and the noise is the
  screen's: with the view moving it was new to the wire every frame. Under
  a slowly turning view the wires against the sky flickered about four
  times as much as without it (the mean difference below 7.6 against
  1.96). Blending gives the share as it is.
- `--effects ...,nowires`: as they are for one run (with `--effects` the
  setting is on unless `nowires` is listed). `OPENRTS_THIN_WIRE_PIXELS`
  (0.25..4, default 1): another least width, for checks; 2 smoothed a
  little more (TAA without MSAA 2.25 against 2.52 below) and looks heavier.

Measured (2026-12-21; Kuban, the catenary going away down the line,
960 x 540, HDR, a still noon): the view turning 0.25 px a frame (`--fly-test
0.0001 1.008`, the camera free under `--capture-camera`), frame t against
frame t+4 moved back a whole pixel, in the middle fifth of the width (the
turn's shift the same there); the pixels of thin dark things against the
sky (wires, the gantries' trusses, the arms), their mean difference in
levels of 255, and the share over 8. Still: each pixel's standard
deviation over 16 frames.

| AA | turning, before | after | over 8, before | after |
|---|---|---|---|---|
| MSAA 4x, no TAA | 1.96 | 1.61 | 3.7 % | 3.2 % |
| MSAA 1x, no TAA | 1.95 | 1.53 | 1.8 % | 1.6 % |
| TAA, MSAA 4x | 2.19 | 2.01 | 6.3 % | 5.8 % |
| TAA, MSAA 1x | 3.39 | 2.58 | 13.1 % | 8.7 % |
| DLAA, MSAA 4x | 1.05 | 1.01 | 0.66 % | 0.65 % |
| DLAA, MSAA 1x | 1.26 | 1.10 | 1.1 % | 0.85 % |
| DLSS Quality, MSAA 4x | 1.45 | 1.35 | 2.1 % | 2.1 % |
| TAA, MSAA 1x, still (deviation) | 1.15 | 0.92 | 7.6 % over 4 | 4.1 % |
| DLSS Quality, MSAA 4x, still | 0.64 | 0.55 | 2.0 % over 4 | 2.0 % |

The most where the samples are fewest (no MSAA, DLSS's smaller frame);
under MSAA 4x the samples already carry a quarter-pixel's share, and what
is left of the flicker there is mostly not wires: the gantries' trusses and
railings drawn as cut-out cards (the footbridges'), insulators, arms thicker
than 5 cm. Rails are found as wires too (their profile within 5 cm): far
off they are drawn faint by their width as well.

Cost (2026-12-21; RTX 4070 Ti SUPER, 1920 x 1080, MSAA 4x, TAA and DLSS
off, the frame rate not capped, nothing else on the video card; two views
full of wires, each run twice): the main pass 11.43 and 10.94 ms before
against 11.08 and 11.12 ms after, and 11.83 and 11.89 against 11.68 and
11.70; the depth pre-pass within 0.03 ms; the same draw calls (131, 584).
Within the runs' own spread: none to measure.

### NVIDIA DLSS: DLAA and upscaling (2026-11-25)

Graphics panel, "NVIDIA DLSS" (`--effects ...,dlaa` or `dlss1`..`dlss5`):
off, DLAA (the frame's own size), Quality (67 % a side), Balanced (58 %),
Performance (50 %), Ultra Performance (33 %), instead of the temporal AA.
An RTX video card, wgpu on Vulkan or Direct3D 12, openRTS's wgpu-native
(v27.0.4.0-openrts.4 or later) and the Streamline SDK's DLLs beside the
game (LICENSE-EXCEPTIONS.md); without them the panel says why and TAA stays.

- Build: `-DOPENRTS_STREAMLINE_ROOT=<the Streamline SDK release unpacked>`
  on the build with openRTS's wgpu-native; the four DLLs are copied beside
  the executables. sl.interposer.dll is checked for NVIDIA's signature,
  loaded at run time; no updates over the network.
- The scene is drawn at DLSS's internal size (slDLSSGetOptimalSettings;
  DLAA the window's): its own depth and MSAA targets, the HDR frame
  resolved straight into a texture shared with a D3D11 device of its own
  (as VR's), MotionVectors drawn straight into another, the depth turned
  into R32_FLOAT (D3D11 reads no wgpu depth); no other copies. Every pass
  before DLSS (shadows, GTAO, bloom, shafts, auto exposure) at the
  internal size; the tone curve, the panels and the captures at the
  window's (the bloom and the shafts are read by the screen's fraction).
- DLSS on the D3D11 device (Streamline, manual hooking, the engine
  "custom" with openRTS's project id); a hidden 1 x 1 swapchain presents
  once a frame for Streamline's bookkeeping.
- Matrices without the jitter, the jitter apart: the picture's shift in
  the motion vectors' axes (x right, y down; OPENRTS_DLSS_JITTER_FLIP the
  opposite, to check); its phases 8 times the ratio squared (DLSS's guide);
  depth reversed, motion in texture coordinates; DLSS's own auto exposure.
- Upscaling: every model texture's LOD bias log2(internal / window)
  (ModelRenderer::set_texture_lod_bias), as sharp as at the window's size.
  The ground's textures keep theirs (their sampler's anisotropy).
- In step: one fence shared by wgpu's queue and D3D11 (the fork's
  wgpuQueueSignal/WaitSharedFence: D3D12's fence, or on Vulkan a timeline
  semaphore importing it through VK_KHR_external_semaphore_win32); nobody
  waits on the CPU (without the extension the CPU waits for wgpu, then for
  D3D11). 1280 x 720, RTX 4070 Ti SUPER: DX12 TAA 2.55 ms, DLAA 2.92,
  Quality 2.87, Performance 2.93 (there bound by the CPU); Vulkan TAA 2.43,
  DLAA 3.04 (4.95 with the CPU waiting), Quality 2.78.
- TAAU (2026-11-25, any video card): under TAA, "Render resolution" 100 /
  77 / 67 / 58 / 50 % (`--effects ...,taa,taauN`). The scene in a frame
  of its own at that size (its depth and MSAA too), the TAA's history at
  the window's: each output pixel reads the scene where it lies without
  the jitter (Catmull-Rom), its neighbours, depth and motion from the
  scene's pixels round it, the new frame's share smaller the fewer and
  farther the samples. Jitter phases and the textures' LOD bias as for
  DLSS. 1280 x 720, MSAA 4x, RTX 4070 Ti SUPER, GPU: 100 % 1.98 ms, 67 %
  1.55, 50 % 1.37; 67 % looks close to the full size, 50 % softer.

### Trains' textures without DXT1's blocks (BC7, 2026-11-16)

- **What was seen.** Close to a dark body or in a cab, squares in the
  shade under the Khronos PBR Neutral tone curve, not under AgX or ACES
  (testers: "Minecraft pixels").
- **Why.** The content's textures are DXT1 (the 2ES6's body and cab:
  2048 x 2048). Each 4 x 4 texels have two colours of 5:6:5 and two
  between them, so a dark, flat shade comes out as a quilt of blocks one
  level apart.
  - Khronos shows the shade as drawn, as RTS does. Measured on a dark red
    body: mean 0.095, a step of 0.014 between blocks; RTS's plain mapping
    0.098 and 0.016.
  - AgX and ACES darken saturated shade three to five times (0.037 and
    0.020), and the blocks sink in it. That is also why ACES looked dark.
- **The option.** «Сглаживать блоки сжатия текстур поездов (BC7, не как
  в RTS)», off by default, remembered as `smooth_train_textures`. It applies
  to DXT1 textures under `TRAINS/TRAINSET` (cars, cabs, salons) loaded after
  it is turned on (`renderer/bc7.hpp`):
  - A block whose texels lie within 14 levels is "flat". Its texels take
    the means of the flat blocks about it, bilinearly between their
    centres, keeping their own grain. A neighbour more than 32 levels off
    (a real edge, the lettering) is not drawn from.
  - Any step left across a block edge between nearly flat sides is laid on
    a ramp of four texels.
  - The result goes to the GPU as BC7 (mode 6: two RGBA colours of 7 bits
    and a shared low bit, 16 levels; an encoder of openRTS's own). That is
    1 byte a texel: twice DXT1, an eighth of RGBA8. The mipmaps are made
    from the smoothed level 0.
  - Encoded once, about 0.5-0.6 s for a 2048 x 2048 texture on several
    threads, and kept in `texture_cache/bc7` in the user data folder,
    keyed by a hash of the DXT1 blocks. Next time it is read in 6-7 ms.
  - Without BC on the device: the texture stays as it was.
- **Measured** on the 2ES6's `kuz1a.ace`, dark texels: the hard steps of 3
  levels and more where blocks meet go from 20 441 to 3 882 smoothed and
  5 410 in BC7. The smoothing changes the texture by 45.3 dB PSNR; BC7
  keeps the smoothed one at 52.2 dB (`openrts.content.bc7`).
- **The tone curves (2026-11-16).** ACES got an exposure of x 1.3, its mid
  grey now as bright as Khronos's (Hill's fit put it 12 % darker). AgX's
  "punchy" saturation went from x 1.4 to x 1.2: it read oversaturated by
  day. A grey sky stays AgX's own: it takes bright colours to white.
- **"Auto: ACES by day, AgX by night"** (`tone_mode` 5) crossfades the two
  with the sun as "Khronos by day, AgX by night" does (`tone_mode` 4), the
  night exposure as there: ACES's contrast and deep shade by day, AgX's
  holding of the dark tones at night.
- **Dithered output (2026-12-09).** Under AgX and ACES a dark place lies
  in the first 8-bit codes (a dark brown at 0.01: Khronos codes 26 21 16,
  AgX 12 6 3, ACES 13 9 6; Khronos's toe follows the darkest channel, the
  others the luminance). A display in Windows's HDR mode shows an SDR
  picture by the piecewise sRGB curve, which lifts those codes (code 1:
  60 times gamma 2.2's light): each a visible step there, the same place
  plain dark on an SDR display or a phone. The tone curve's SDR output
  (`tone_map.wgsl`, `dithered`) now adds a triangular noise of up to one
  code either way per pixel (pcg2d, the same in each channel, fixed on the
  screen), fading out below one code so black stays black: an 8-bit target
  1/255, a 10-bit one 1/1023, none on the HDR output (float) or under the
  curve none (the RTS look as drawn).

### Uncompressed textures and PBR maps compressed (BC7 / BC5, 2026-11-17)

- **What was seen.** Testers' RTX 4060 (8 GB) at Kuban with a train of PBR
  passenger cars: 14 fps, the GPU frame 69 ms; without the PBR maps 150 fps.
  The passes slowed unevenly: those over big targets and the shadow maps
  20-75 times (the tone curve 6 ms instead of 0.1), the fixed-size compute
  barely. The Task Manager showed the card's 8.0 GB full and the 3D engine
  at 17 %: the allocations past Windows's budget had been moved to system
  memory and were read over PCIe 4.0 x8.
- **Textures' largest side** (2026-11-18, the Graphics tab, `texture_size`,
  `--texture-size full|1024|512|256`; openRTS's own): a model's texture
  (the world's, the trains', the cabs') goes to the card from its first
  level that fits, the levels above it left out: a quarter of the memory
  for each, no resampling (an ACE has its levels; an image without them is
  halved first). The files' DXT1 and block levels are cut the same way.
  Changed in a run, the loaded models load again (`ModelLibrary::
  reload_textures`). For a card short of video memory before a network
  event. Checked: the fly along Kuban's line north (150 m/s), textures on
  the card 128-211 MB in full, 63-97 MB at 512.
- **Why.** RTS's raw ACE are RGBA8, 4 bytes a texel, and so were the
  materials' PNG maps. Measured in the cab at Kuban with the testers' 14
  cars: 2391 MB of textures, 2284 MB of them uncompressed. The cars' maps
  alone (63 of 2048 x 2048, 22 of 1024 x 1024) are about 1.5 GB.
- **The option.** «Несжатые текстуры и карты PBR (BC7, нормали BC5)» in
  the Graphics tab and the launcher's Graphics (`compress_textures`):
  «Не сжимать (как в RTS)» (0), «Сжимать, не сохраняя на диск» (1),
  «Сжимать и сохранять на диск» (2, the default); `--compress-textures
  off|memory|on` for a run. Applies to the textures loaded after it is
  changed (`renderer/bc7.hpp`):
  - An uncompressed texture with sides of whole 4 x 4 blocks, 8 x 8 and up,
    goes to the GPU as BC7: 1 byte a texel, a quarter of RGBA8. DXT1 ACE
    stay BC1 as before.
  - Mode 6 (two RGBA colours on a line, 16 levels), or mode 5 for a block
    whose alpha varies, whichever comes nearer: colour and alpha on lines of
    their own, the alpha's ends in 8 bits, so a leaf's edge keeps its alpha
    test exactly. A clear texel's colour counts by how opaque it is.
  - A normal map goes as BC5: its x and y each between their own ends in 8
    levels; the shader already makes z. 46 dB on a test bump map, against
    BC7's single line.
  - The file's own mipmaps are encoded as they are (none: built as RTS
    builds them).
  - Encoded at about 3 us a block on one thread (5 with alpha), several
    threads a texture. Kept on disk: in `texture_cache/bc7` in the user
    data folder (`.r7`, `.n5`), keyed by a hash of the texels; the first
    load of a route or a train is longer, then it is read in milliseconds.
    Not kept: encoded on every load, nothing written. Cold, the 14 PBR
    cars at Kuban: textures loaded in about 52 s against 43 s
    uncompressed.
  - The cache's size is shown under the choice, in the Graphics tab and
    the launcher («Кэш сжатых текстур на диске: N МБ, файлов: M»), with
    «Очистить кэш»: it removes the cache's own files (`.bc7` of the
    smoothing, `.r7`, `.n5`); the textures already loaded stay.
  - Without BC on the device: RGBA8 as before.
- **Measured** in the cab at Kuban, the 14 PBR cars behind a ChS2, at noon:
  textures 2391 MB → 735 MB; the process's video memory 4018 → 2482 MB.
  Tests: the leaves' alpha test keeps every texel, their colour 31 dB, a
  normal map 46 dB (`openrts_bc7_test`).
- **The video memory in the Performance tab.** «Видеопамять: X МБ из Y МБ,
  что Windows даёт игре» (DXGI's `QueryVideoMemoryInfo` for the adapter
  wgpu took: what is on the card, the budget, what spilled to shared
  memory), with a warning in red past the budget, and how much of the
  textures is uncompressed. The log has it every 10 s (`perf memory:`).
- **The video memory short** (2026-12-08; testers: an Intel HD 620 with
  8 GB of memory, a share of it the card's, crashed loading a cab's
  textures at Chernyshevsk). wgpu-native gives back an invalid handle for
  a texture it could not make and reports the error at once on the calling
  thread; a frame using it then aborts the game at its submit. Now:
  - the errors are counted a thread (`renderer::GpuErrorCheck`); a texture
    refused is released, nothing written to it (`wgpu_texture.cpp`);
  - a model's texture refused for want of memory is not tried in RGBA8
    (larger) but at half its size, twice at most and not under 256, else
    left out (drawn as a missing texture); a bind group that failed is
    not kept;
  - commands that failed to finish are not submitted
    (`renderer::finish_commands`; the frame left out, said in the log);
  - the viewer takes the models' textures a size down (the Graphics
    choice «Наибольшая сторона текстур»: 1024, 512, 256) for the run, every 10 s
    at most, when one was refused or the process uses over 95 % of the
    budget Windows gives it (not remembered);
  - (2026-12-21; testers: a 4 GB laptop card went from 0.9 to 3.2 GB in
    ten seconds of loading at Novokuznetsk, then some 900 out-of-memory
    errors and 300 lines of models and textures not made) a budget of
    4.5 GB or less steps at 88 % of it, or past 70 % when the last
    second's rise would take it there within 3 s, before the errors; over the budget
    steps too (`renderer::texture_step`, `texture_step_fill`; still not
    while the last step's models reload, and only while the models'
    textures are a quarter of the use, unless one was refused). The player
    is told on the screen for 12 s: «Не хватает видеопамяти: текстуры
    уменьшены (не больше 1024 точек по стороне), чтобы игра шла без
    ошибок. Сохранить их чёткими помогут настройки графики пониже или
    сжатие текстур.», and the log says why («она быстро заполняется при
    загрузке», «занято больше её бюджета» ...);
  - once the memory ran short in a run, the lines it brings by the hundred
    (an out-of-memory error, a model or a texture not made, a model kept at
    its old version, a model's "bad allocation") are printed the first 3
    of each kind, then counted every 200 («не хватает видеопамяти: не
    создано моделей уже 200»; `renderer::memory_line_wanted`); before it
    every line is printed as before. The GPU line at the start says
    whether it takes BC textures (`BC textures: yes/no`).
  `OPENRTS_TEST_VIDEO_MEMORY_MB=<n>` (automated runs): past n MB of
  textures, each is asked at a size the device refuses, as if the memory
  ran out (at 150 MB the moving ЭД9М at Kuban runs on, its textures
  smaller).

## openRTS sky (atmosphere, volumetric clouds)

Not RTS: a Graphics setting, «Небо openRTS: атмосфера, объёмные облака
(не как в RTS)», on by default (`native_sky`). When on it replaces RTS's
dome of textured layers and its sun sprite. The other satellites of the
environment (the moon) are drawn first, on the far plane, and the sky over
them keeps of them what its clouds let through (until 2026-11-09 they
were drawn over the clouds: Novokuznetsk's moon, up from 20:15 in summer,
shone white on them at sunset). Works on both paths
(`renderer/src/native_sky.cpp`).

- **Atmosphere:** single scattering, Rayleigh (5.8, 13.6, 33.1 per
  10^6 m, scale height 8 km) and Mie (4.0 / 4.4, 1.2 km, g 0.8), ozone, a
  round planet (6360 km, air to 100 km). The sun's light is 20 in the scene's
  units, so a sunlit white surface is about 1; noon zenith (0.08, 0.17,
  0.36) linear. 16 samples a view (crowded near the eye), 8 towards the sun.
  It is drawn into a 256 x 128 table round the sky after each frame's main
  pass (`render_table`, rows crowded at the horizon), and read the next
  frame. The sun is RTS's lighting satellite: the same direction lights the
  scene; while RTS hides it, it is 30 degrees down.
- **Night:** a faint glow (0.004, 0.006, 0.012) and stars, fading in
  between the sun 7 and 1 degrees below the horizon.
- **Clouds:** cumulus in a layer from 1.5 km above sea, or 600 m over the
  eye where the route lies high, 2.2 km thick, on the round planet, out to
  60 km and fading into the haze past 40 km. Their shapes come from 3D noise
  made at start: gradient and cellular noise, 64^3 tiling every 16 km. Their
  edges are eaten by a finer cellular 32^3 every 2 km. A 2D map every 65 km
  varies where they gather, 0.3 either way round the cover, so the sky
  over one place differs from another's tens of kilometres off. Cover by
  the weather: clear 0.42, snow 0.95, rain 0.92; or the player's, «Облачность»
  0..100 % with «Облачность по погоде» off (`cloud_cover()`, 2026-11-09).
  Snow was 0.85 until 2026-12-05: the overcast's dimming of the sun begins
  over 0.85 (`overcast_share`, full at 0.95), so a snowy sky had the sun,
  its light shafts and its glow as a clear one (testers). Overcast, the
  haze round the horizon (the fog ring), RTS's fog colour and the air past
  the clouds' fade take the light under the deck as far as it is overcast
  (see «Overcast light» below): no low sun's glow on the trees under the
  layer.
  The time of day does not change it, only their light. They drift with the
  time of day (2026-11-09; until then with the frame's time, on through the
  time panel's «пауза» and as slow at x3600 as at x1): still while it is
  stopped, faster as it runs faster, up to 60 times. They drift with the
  environment's lowest wind times 3, at
  least 4 m/s. Light: the sun through the air (its colour at sunset), six
  steps towards it, multiple scattering as three octaves (Wrenninge); the
  sky's average from above, a little from the ground below.
- **The clouds' march:** before the main pass, into a texture half the
  view's size each way (`render_clouds`, RGBA16F: their light, and the
  light they let through), 12 to 32 steps along each view, the start and
  the first step towards the sun jittered per pixel and moved on each frame
  (the golden ratio). Each frame is blended into the last frames' at 0.12,
  found again by direction (the clouds are far, so the view's rotation
  alone moves them); history is dropped when the view's size changes, the
  sun turns more than half a degree or the eye jumps 300 m. One frame's
  march leaves bands where its steps fall; the frames together do not.
  Only finite light is kept (2026-11-16): a part of this frame's march or
  of the history that is not a finite number (NaN, infinity) is replaced,
  the rest held within a half float's range. On a GTX 1050 under Vulkan
  the sky died after a flight of two tiles, black with green blocks
  flickering: once such a value was in the texture, every later frame's
  blend kept it and the reprojection's filtering spread it (DirectX 12 on
  the same card was fine; the value's origin is not known).
  Until 2026-11-09 the clouds were marched in the sky's own pass for every
  sky pixel at full size, 24 to 64 steps with a fixed jitter, and their
  steps showed as bands at the edges; the pass now costs about a fifth.
- **The clouds' shadows on the ground** (2026-11-09; the experimental
  path, «Тени облаков на земле», on by default, `cloud_shadows()`): before
  the main pass, every fourth frame (at once when the sun turns or the eye
  jumps), a 1024 x 1024 map (R8, 16 m a texel) over 16 km at the layer's
  middle height, round the point where the sun's way from the eye meets it;
  in between it is read where it was drawn, the eye and the clouds' drift
  since taken off. At each texel the light the whole layer lets through
  along the sun's way, from its base to its top in steps of about 100 m (16
  to 40), the clouds as the sky shows them (their fine noise too),
  `exp(-0.03 x sharpness x density x m)`. Read, after the filtering, through
  `smoothstep(0.5 - b, 0.5 + b)`, b = 0.5 / sqrt(sharpness): a shadow dark
  through with its edge a narrow band, finer than the map's texels, as a
  cumulus's shadow on the fields seen from a plane. Two settings: «Чёткость
  тени облаков» (1..10, 3 by default) multiplies the density and narrows
  that band (1 is as the clouds themselves: soft, hardly seen);
  «Темнота тени облаков» (0..100 %, 85 by default) is how much of the sun a
  thick cloud takes, the rest what it scatters forwards (the ground under
  an overcast sky). Until the second version of 2026-11-09 it was 512 x 512
  drawn every frame, sharpness 1 and 80 %, and the shadows were soft and
  faint; the first had the coarse noise only, at a third of the density,
  several clouds making one patch. `effects_shadow` multiplies the cascades' shadow by it:
  a point is taken along the sun's way up to that height and read there,
  so the land, the objects, the trains and the water's sun glint darken
  where a cloud stands between them and the sun, the shadows long at low
  sun and true to the land's height. The sky light stays. Faded in as the
  sun rises from 1 to 7 degrees. 6 to 10 million density samples a frame
  on average (25 to 40 every fourth frame, noon to low sun), most of them
  outside the clouds and cheap.
- **The sun behind the clouds:** its disc is thousands of times the sky's
  light; it is kept by the cube of what the clouds let through, not
  faded into the haze (a far cloud still hides it).
- **Where it is drawn:** after the opaque objects, where the depth is still
  the far plane's (depth test equal), reading the clouds' texture; before
  the translucent ones and the openRTS water. The sky's probe (the water's
  reflection, and with the physically based light the sky's light) draws
  this sky too, its clouds marched there, one face of the six a frame.
- **Fog:** RTS fogs from 300 m to its dome's edge less 100 m (2000 m on
  Novokuznetsk), in one colour made for the dome's lowest layer behind the
  land. Under this sky that hid everything past 2 km in a flat orange or
  yellow-green. So while it is on, the fog ends at the land's end, the
  terrain's loaded tiles (2 round the eye's: 4096 m), from 40 % of that;
  and its colour is the horizon behind each point (`FogRing`: the horizon
  half a degree up at 12 angles from the sun's way, crowded towards it, as
  the sky's own atmosphere), on both paths. Below half a degree the sky
  shows that horizon too: where the land has ended (past the loaded tiles,
  the eye high above them) the air towards the ground, a short way with no
  ground lit, had shown as a dark blue band under the horizon (until
  2026-11-09, a station seen from above). RTS's fog strength (its colour's
  alpha) is kept. RTS's fog colour itself becomes the horizon's average
  (what has no direction).

### The sky's air: atmosphere settings (2026-12-20)

A block «Атмосфера: цвет неба и закатов» under the openRTS sky in the
Graphics tab, and in the start menu under «Небо и вода» (greyed while the
openRTS sky is off): a preset, then the sliders it fills. Moving a slider
shows «своя». Each change is seen at once and kept in `viewer_state.ini`
with the other graphics settings (`atmosphere_*`, written only when not the
Earth's, each number as the exact float). The sky's table, the clouds'
light, the haze round the horizon (`FogRing`), RTS's fog colour and the
sky light all come from the same air (`renderer::atmosphere()`,
`include/openrts/renderer/atmosphere.hpp`).

**What colours a sunset.** Sunlight crosses the air to us; at noon about
one air's thickness, at the horizon some 38 times more. The air's
molecules scatter blue light about five times as much as red (Rayleigh:
1 / wavelength^4): scattered out of the sun's way it is the day's blue sky,
and what is left of a low sun's light after that long way is yellow,
orange, red. The rest is what else the air holds:

- **Haze, dust, smoke** (aerosol, Mie) scatter all colours nearly alike and
  mostly forwards: a paler, whiter sky, a bright glow round the sun, a
  dimmer sun, the distance hazy. The smaller the particles, the more they
  take blue rather than red (the Ångström exponent): the smoke of forest
  fires makes the sun red even high up and the sky brown. Soot takes light
  in instead of scattering it: darker and duller.
- **Ozone**, 15 to 35 km up, takes orange and yellow-green light (the
  Chappuis band). On the short way by day it does little; on the long ways
  at twilight it keeps the sky above blue and turns it purple: without it
  the twilight sky would be grey-yellow.
- **A volcanic layer** of sulphuric acid droplets in the stratosphere (some
  20 km up after a big eruption: Krakatoa 1883, Pinatubo 1991) is still in
  the sun 20 to 40 minutes after it has set below: it scatters the reddened
  light down, and with the blue above it the twilight glows crimson and
  lilac (the "purple light").
- **Clouds** lit from below by a low sun take its colour (the clouds' march
  lights them with the sun's light through the air at their height): pink
  and orange undersides. Under a thick overcast the sun's light does not
  reach the ground; the light is diffuse and grey (see «Overcast light»).

**The settings** (key, range, the Earth's value):

| Slider | Key | Range | Earth | What it is |
|---|---|---|---|---|
| Воздух: синева неба | `atmosphere_air` | 0.25..4 | 1 | the molecules' scattering, times (0.75: the air at some 2.5 km) |
| Дымка и пыль у земли | `atmosphere_haze` | 0..300 | 1 | the aerosol, times the clear day's (vertical optical depth 0.005 at 550 nm) |
| До какой высоты поднимается дымка | `atmosphere_haze_height` | 0.3..6 km | 1.2 km | its scale height |
| Частицы дымки | `atmosphere_particles` | -1..3 | 0 | Ångström exponent: extinction ∝ (wavelength / 550 nm)^-a |
| Сажа в дымке | `atmosphere_soot` | 0..80 % | 9.2 % | the share of the aerosol's extinction absorbed (1 - single scattering albedo) |
| Озон | `atmosphere_ozone` | 0..8 | 1 | ozone, times |
| Вулканический слой в стратосфере | `atmosphere_volcanic` | 0..0.5 | 0 | its vertical optical depth at 550 nm, Ångström 1, phase as the haze's |
| Высота вулканического слоя | `atmosphere_volcanic_height` | 12..32 km | 20 km | its middle; the profile (1 - x²)², 7 km either way |

Under them the visibility near the ground the settings give (3.912 / the
extinction at 550 nm, the Koschmieder distance), and a short text of what
colours a sunset.

**The presets:**

| Preset | Values (the rest the Earth's) | Looks |
|---|---|---|
| Как на Земле | all the Earth's | as the sky always was |
| Дымка | haze 25, 1.5 km, particles 1, soot 12 % | optical depth about 0.17: paler sky, dull orange low sun, distance hazy |
| Дым пожаров | haze 120, 2.5 km, particles 1.8, soot 25 % | optical depth about 1.3: red sun high up, brown sky |
| После извержения вулкана | volcanic 0.1 at 20 km | as Pinatubo's layer in 1991-92: whiter day sky, pink and lilac glow after sunset |
| Чистый горный воздух | air 0.75, haze 0.2 | deep blue sky, white sun, yellower sunset |
| Малиновый закат | haze 2, particles 1.5, ozone 7, volcanic 0.18 at 24 km | not the Earth's: lilac-blue day sky, raspberry twilight over a red horizon |

**The march.** The Earth's air is drawn exactly as before (the same
coefficients, 16 steps a view out to 300 km, 8 even steps towards the sun):
the default changes nothing. Any other air takes 32 steps a view out to
600 km (a layer 20 km up is lit far past the horizon) and 16 steps towards
the sun crowded towards their start (8 even steps miss most of a thick
haze 1.5 km deep: at the sun 6 degrees up its light through 25 times the
haze came out 0.46 instead of 0.23). So the first slider moved off the
Earth's changes a low sun's colours by some 10 % at once. The two are
separate pipelines (the shader's `fine_air` override), so the Earth's air
costs what it did. Another air's table costs about four times the Earth's
(some 0.09 ms against 0.025 on an RTX 4070 Ti SUPER); on the CPU its clouds' light,
horizon, fog ring and scene tints (about 50 directions of 32 x 16 steps,
half a millisecond) are measured again only when the sun has turned a
tenth of a degree, the eye or the clouds' middle moved 20 m, or the air
changed.

**The scene follows the sky.** The sun's light and the ambient come from
RTS's environment; with another air they are tinted by the ratio of the
sun's light through it to that through the Earth's air, and of the sky's
light from above likewise (the sun taken at least 2 degrees up, the tint
held within 0..2, faded out by night). The sky light (the probe), the haze
round the horizon and RTS's fog colour are this sky's own; extinction
beyond the Earth's adds to the aerial perspective's (the distance hazier
in haze and smoke).

**Tone curves.** ACES (its fitted curve, per channel) turns bright
saturated reds orange and yellow and the brightest parts white; Khronos
PBR Neutral keeps their hue better; «нет (как RTS)» keeps it until a
channel is cut at white. The
raspberry preset was chosen under ACES: its red comes with blue and little
green, and it shows best once the sun has set (while it is up the glow
round it is white under any curve).

**Overcast light** (2026-12-20, testers: a snowy winter sunrise all orange,
the snow, the trees, the wires and the falling snow's haze). Under a full
overcast the haze round the horizon and RTS's fog colour still came from
the clear sky's horizon: towards a sun 2 degrees up its average is (0.54,
0.29, 0.05) in linear light, orange and some 30 times the light under the
cloud deck; past the clouds' fade (40 km) the sky drew the clear sky's
glow; and the clouds' base, its first 2.6 km marched towards the sun, was
lit red from the side. The fog, the aerial perspective and the
precipitation's haze took that colour over everything, ACES and a
saturation of 1.2 made it brighter still. Now the light under an overcast
is about a third of the light on the deck's top, diffuse:
0.35 x (the sun's light at the deck x sin(its height) / π + the sky's
light from above) x (1 - 0.65 x storm): grey-blue and dim at sunrise, grey
and bright at noon. The horizon ring, RTS's fog
colour and the air past the clouds' fade take it as far as it is overcast
(`overcast_share`: the cover 0.85..0.95); the ground's light thrown up at
the clouds' base is a fifth of it; the sun's light on the clouds fades with
its height below 15 degrees as far as it is overcast. The direct sun was
dimmed by the clouds already (`low_sun`: darkness x cover), the sky light
is this sky's. A clear sky's sunsets are as before. Left as it was: the
falling snowflakes are lit by RTS's ambient and sun colours, not dimmed by
the clouds.
