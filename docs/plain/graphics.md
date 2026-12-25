# Graphics

## Two renderers: as in RTS and openRTS

openRTS has two ways of drawing the world. **F10** switches between
them, or Esc → "Settings" → "Graphics", the row "Renderer".

- **As in RTS:** the picture as RTS draws it. The fastest.
  openRTS's sun shadows, soft shade in corners and lamps do not work.
- **openRTS** (the default, with HDR; since 2026-12-21): openRTS's light.
  The sun's shadows, soft shade in corners and gaps, every lamp's light,
  haze, materials with physically based light (PBR), ray tracing if you
  like.

On graphics built into the processor (Intel HD/UHD, AMD Radeon Graphics)
the game draws as in RTS until you switch openRTS's renderer on yourself in
the start menu ("Графика" → "Новый рендер"): there it draws
about twice as slowly. The log says so at the start.

The rows that need openRTS's renderer are greyed out with "As in RTS".

## Presets

A preset sets every graphics row at once: "Low", "Medium", "High",
"Ultra", "Watt-burning" (the heaviest, with ray tracing). Change a row
by hand, and "Custom" becomes chosen.

- "Low" is meant for video cards like a GTX 1050 / 1650.
- In the start menu's "Graphics" tab the settings can be copied as a code
  ("Copy the code of the current settings") and given to another player.
  He pastes it with "Paste a preset from the clipboard".

## What the rows mean

| Row | What it changes |
|---|---|
| Texture quality | how sharp the textures are; the higher, the more video memory |
| Shadow quality | how far the sun's shadows are seen, and whether the cab has them |
| Shader quality | how far off brick, stone and sleepers look in relief |
| Ambient occlusion (AO) | soft shade in corners and gaps |
| Lamps | how many lamps light one place, and how many of them cast shadows |
| Effects | cloud shadows on the ground, the sun's rays through the clouds |
| Draw distance | from 1200 to 4000 m; farther is heavier for the processor |
| Grass | how much grass, and how far |
| Ray tracing | see below |

Under each row the menu itself says what it does.

## Anti-aliasing, DLSS and the render resolution

Anti-aliasing removes the steps on edges. The settings are in Esc →
"Settings" → "Screen".

- **"Anti-aliasing (MSAA)":** off, 2x, 4x (as in RTS), 8x. Without MSAA
  RTS's glass and thin wires lose their transparency: that is expected.
- **"Smoothing over it":**
  - "Nothing over it": MSAA alone;
  - **TAA:** wires and leaves do not flicker, the picture a little
    softer; any video card;
  - **NVIDIA DLSS:** no flicker, and sharp. Needs an NVIDIA RTX.
- **"Render resolution":** the game draws a frame smaller than the window
  and fills the window with it. With DLSS: 67 %, 58 %, 50 % (for 4K) or
  33 %; with TAA: 77 %, 67 %, 58 % or 50 %. The smaller, the more frames
  a second and the softer the picture. DLSS at 67 % looks nearly like the
  full frame.

## Ray tracing

Ray tracing computes light the way it really travels. It needs an NVIDIA
RTX or a Radeon RX 6000 or newer. The levels of the "Ray tracing" row:

- **"Off":** no rays;
- **"Shadows":** exact sun shadows by rays;
- **"Shadows and light":** and the sky's light and the light thrown back
  by the ground and the walls;
- **"Everything":** and reflections in shiny things. Very heavy.

It is the heaviest part of the graphics. With too few frames, switch it
off first.

## PBR: materials

PBR is a way to describe a surface so that it looks real: metal shines,
paint is matte, wet asphalt reflects light. RTS's models do not know
this: they have only a picture, the texture. openRTS lets a material file
(`name.material.json5`) lie beside the texture: it says where the metal
is, how rough the surface is, where the relief is. That is work for
content authors; a player needs to switch nothing on. Materials are seen
with openRTS's renderer.

## HDR

**HDR** is a picture with a wide range of brightness: the sun and lamps
brighter, shadows deeper. The start menu's "Graphics" tab has two rows:

- **"HDR":** the frame is computed in a wide range and squeezed by a tone
  curve. Works on any monitor.
- **"HDR output":** for an HDR monitor: DirectX 12 or Vulkan is needed,
  and HDR switched on in Windows. The white's brightness and the
  monitor's peak are set there too.

## Graphics API

In the start menu, "Graphics" → "Graphics API": "Automatic" (Vulkan,
else DirectX 12, else OpenGL), Vulkan, DirectX 12 (if the game does not
start or the screen stays black), OpenGL (for old video cards;
openRTS's renderer may not work there).

If the game is slow, see [problems and questions](../players/problems.md).

## More

- [Ray tracing](../ray-tracing.md): how the ray shadows, light and
  reflections work.
- [openRTS materials (PBR)](../pbr-materials.md): the material files,
  step by step.
- [Experimental effects](../experimental-effects.md).
- [Shaders](../shaders.md).
- [The video card's capabilities](../renderer-capabilities.md).
- [The benchmark](../benchmark.md).
