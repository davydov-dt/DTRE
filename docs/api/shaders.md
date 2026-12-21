# Shaders: passes over the picture

A mod can draw its own **WGSL** pass over the whole picture: a full-screen
pass after the tone curve and before the game's panels. **Built**.
Materials' shaders (a mod's shader for a model's surface) are *planned*;
see the end of the page.

```luau
local render = require("@openrts/render")

local pass = render.PostEffect("Shader", {
    Shader = "shaders/sepia.wgsl",
    Params = { MOD.Settings.Strength },
})
if pass.Error then
    util.Log.Warn(pass.Error)
end
```

## The file

The file (in the mod's `client/` or `shared/`) is only the **body** of

```wgsl
fn mod_shade(in: ModInput) -> vec4<f32>
```

The game writes the rest: the bindings, the inputs, the vertex shader.

| Input | What |
|---|---|
| `in.uv` | 0..1, (0, 0) the top left |
| `in.pixel` | the pixel's centre |
| `in.size` | the picture's size in pixels |
| `in.time` | seconds |
| `in.params[0..3]` | the `Params`, each a `vec4<f32>` (a number is its `x`) |
| `picture(uv)` | the picture so far: after the tone curve and the passes before |

The body returns the colour, 0..1; its alpha is ignored.

```wgsl
// shaders/sepia.wgsl, Params = { 0.9 }
let c = picture(in.uv).rgb;
let g = dot(c, vec3<f32>(0.299, 0.587, 0.114));
return vec4<f32>(mix(c, vec3<f32>(g * 1.07, g * 0.74, g * 0.43), in.params[0].x), 1.0);
```

The handle: `Kind` (`"Shader"`), `Shader`, `Params` (set them any time:
`pass.Params = { 0.5 }`), `Enabled`, `Error`, `Destroy()`.

## Checked when loaded

Before anything reaches the video card:

- 64 KB at most.
- No `@` (the bindings and attributes are the game's) and no `var<…>`
  (only the function's own variables).
- No `struct`, `fn`, `ptr`, `override`, `enable`, `requires`,
  `diagnostic`, `alias`; no storage, atomics, workgroup memory, barriers,
  `textureStore` or `discard`.
- Loops only as `for (var i = A; i < B; i++)` (also `<=`, `i += 1`,
  `i = i + 1`): whole numbers, at most 64 times, the counter not changed
  inside. `loop` and `while` are refused.
- At most 16 texture reads and 4096 expressions a pixel, the loops' times
  counted.
- Then the video card's own check, off the frame's thread.

A failure gives its line and reason in the mod's journal (the "Scripts"
window), in the log and in the handle's `Error`. The mod runs on; the
picture is drawn without that pass.

## The player decides

The player's settings (General):

- «Шейдеры модов: свои проходы по картинке»: his own mods' shaders, **off
  by default**;
- «Шейдеры из модов сервера»: a server's mods' shaders, **off by
  default**; while it is off they are not even loaded.

A server's shader keeps its first hash for the session: a changed text
under the same path is refused.

## Against a hung video card

- Before a new shader's first frame its hash and its mod are written to
  `<user data>/mods/shader_marker.txt`; after 300 frames, or at a normal
  end, the line is taken out.
- A crash or a lost video card leaves the line. At the next start the hash
  goes into `shader_blocklist.txt` beside it: that shader is not drawn, and
  a box names the mod to the player. Taking its line out of the blocklist
  turns it on again.
- Each pass is timed on the video card. Over 2 ms for 30 frames in a row,
  it is off until the game starts again.

## Limits

4 passes a mod at once (a server's mod too), 16 shader files a mod, 16
passes a frame in all. The player's mods' passes come first, in their
order, then the server's.

## Not yet, and what is planned

- **Not drawn with HDR output.** A mod's pass takes the picture after the
  tone mapping, as it goes to an ordinary display, so with HDR output the
  mods' passes are not drawn for now. Planned: two kinds of passes,
  **before the tone mapping** (linear HDR, the scene's colour space and
  format stated) and **after it** (the display's picture), each with its
  input's colour space and format named in the API.
- **Not drawn** in a VR headset or in the editor's material view.
- **Materials' shaders** (a mod's shader for a model's material) wait
  until the reflection (the description of types) is finished: its
  methods, events and versions. They will come as **an API of their own
  for materials**, not as a pass over the picture: one that fits openRTS's
  PBR materials, the shadows and the renderers' variants, made so that
  later changes of the renderer do not break mods' shaders.

The example `sepia_pass` is a whole mod with a shader and a setting for
its strength ([examples](examples.md)).
