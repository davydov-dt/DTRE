# Cab screens (SCREEN displays)

КЛУБ, САВПЭ, ИТП and similar displays of 3-D cabs are `Display` blocks with
`DisplayType ( SCREEN )`: a flat quad in the cab with sub-objects (pictures,
text, bars, sectors) that a DLL switches and fills. All addresses are
rts1.exe; findings from the decompiled code, on a copy of the database.

## Loading

- **CONFIRMED** `0x51CD88` (cab loader): a display's `InitialState` goes to
  `ActivatorObject::State` (+44). Lamp and screen displays (`Flags` bits
  0x200 / 0x800) take `Colour ( AARRGGBB )` into `ValuesRange` as RGBA
  (white without it). For a screen it allocates an `ActScreen` (76 bytes),
  keeps the pointer in the display's `Granularity` slot (+68) and sets bit 0
  of the cab's flags.
- **CONFIRMED** `0x529F00` (`DisplayScreen`): `TopLeft`, `TopRight`,
  `BottomRight` with x negated (RTS model axes); `Pos` = centre and radius,
  `Pivot` = top left, `Width` = |TL − TR|, `Height` = |TR − BR|, `Up` from
  bottom right to top right, `Norm` = right × up. `ReferenceScreen ( id )`
  (or `ReferenceCloseup`) shows another screen's objects instead of its own.
  `SubObjects ( n` allocates n objects of 204 bytes (ts.h
  `CloseUpSubObject`); `CopySubObjects ( ScreenID | SceneID StartFrom
  NumObjects InsertBefore IncrementID )` copies others. openRTS (2026-11-13,
  `formats/src/cab_description.cpp`): ScreenID copies, NumObjects 0 as all
  from StartFrom, InsertBefore (< 0 or none: at the end), parents and links
  moved with the objects; IncrementID (2026-12-28) is added to each copied
  object's `ID`; SceneID is not taken yet. `CopySubObjectFromScreen` (2026-12-28)
  copies the named object of another display first and then applies the
  fields written in this block over it (TEP70BC's SPEED2, StationName 2 and
  PC2/SCR_BIL2 copies). The
  ЭП20's second cab copies all eight of the first cab's screens so (its
  screens were dark in openRTS before).
- **CONFIRMED** RTS has no `SubID` token (its list of sub-object tokens
  in rts1.exe: `parentsub`, `valuesrange` .. `texid`, none for it): the
  objects take their places in the file's order, the n allocated past the
  last given stay zeroed (a FRAME of no area or texture, never drawn).
  openRTS (2026-12-02) makes up the n the same way (it made only those
  given, and a DLL setting all n wrote past them: the 3ЭС4К's MPSU hung
  on its event window). Beyond RTS: where every object has a `SubID`, all
  different, ascending, with gaps, the last one n - 1 (objects taken out,
  n and the numbers kept), each takes its SubID's place.
  Their authors number them as their DLLs address them: the 3ЭС4К's
  MPSU has its ЭПТ's objects (SubID 366 .. 377) taken out, the rest not
  renumbered, and in the file's order its fault window's black background
  (SubID 378) came where the DLL shows the ЭПТ's current, a black screen
  (black as openRTS sampled it till 2026-12-13, clamped to the edge; RTS's
  repeat makes it a quarter covering, «Drawing» below).
  Of the 380 screens with SubIDs in the installation, 376 have them as
  their positions (as RTS); the 3ЭС4К's MPSU and the ЭД9М's УПУ screen
  have gaps. The УПУ's stop short of its n (50 declared, 34 given, numbered
  0-26 and 30-36) and its DLL counts them in the file's order, as RTS: so
  its numbers are not places, and since 2026-12-10 only the MPSU (383, 371,
  the last 382) is placed by its SubIDs (2026-12-02 .. 2026-12-10 the
  УПУ's controller squares stood three places on, testers).
- **CONFIRMED** `0x519B8C` (sub-object): `Type` FRAME 0, ARROW 1, LINK 2,
  LABEL 3, BAR 4, GRID 5, SECTOR 6; `ParentSub` (+196, stored + 1); `Hint`;
  `Area` / `UV` / `Activation` (x0 y0 x1 y1, 0..1) set flags 0x20 / 0x80 /
  0x40; `Textures ( n files )` relative to the cab file's folder;
  `NamedShader` (+8: Tex 1, TexDiff 2, BlendATex 3, BlendATexDiff 4, Gloss 5,
  AddATex 6, AddATexDiff 7, `0x45B1E0`); `InitialState` → `State` and
  `SetState`; `Flags`: the switch keywords minus 0x20..0x80, plus
  `CONTROLLERY` → 2 and `PRECISE` → 0x200; `AnimFlags`, `AnimTime`;
  `SubFade ( fade blink )` → `Fade[1]`, `Fade[2]` (no SubFade: `Fade[2]` =
  −1); `SubColour` → `Colour` and flag 0x100.
  - ARROW: `Center` → Pt[0..1], `ValuesRange` → Pt[2..5].
  - LINK: `LinkTo` → Pt[0] (−1 without).
  - LABEL: Pt[0] points at a 44-byte font record: `CharacterWidth`,
    `CharacterHeight`, `CharacterSpacing`, `LineSpacing` (screen, texture
    units), `Alignment` (LEFT 0, CENTER 1, RIGHT 2, JUSTIFIED 3, BOTTOM 4,
    TOP 5; `0x45BF44`), characters per texture row = floor((u1 − u0) /
    (width + spacing)), `Alphabet` (the block's first word, `0x4588BC`:
    its end found counting brackets outside quotes, `0x4578C0`, the word up
    to a space or that end, `0x458688`, or a quoted string; brackets inside
    are characters: the EP2D's `0123456789.АБВ…I:-…()+/Ё`), `MaxStringLength`. A texture height ≤ 0
    or no character per row turns the label off. Pt[1] = MaxStringLength + 1
    and the text buffer (`hint`) has that many characters.
  - BAR: `BarStyle` H_LEFT 1, V_UP 2, V_DOWN 3, H_RIGHT 4 → Pt[0];
    ValuesRange → Pt[2..5].
  - GRID: `GridNumRows ( shown texture )` → Pt[0], Pt[1]; `GridNumCols` →
    Pt[2], Pt[3].
  - SECTOR: `SectorShape` ROUND 0 / RECT 1 plus `SectorFillType` STARTPOS
    10 / ENDPOS 20 → Pt[6], `SectorGranularity` → Pt[7], ValuesRange →
    Pt[2..5].
  - `AnimationFrames ( n Frame ( Area Activation UV TexID ) )` (`0x51B6CC`,
    64 bytes each), `AnimTimeScale`.
  - Value starts at min(0, ValuesRange min).

## DLL access

- **CONFIRMED** `_RTSGetCabObject` (`0x536B14`): code 10 → the display's
  `ActScreen` (only for a screen display), code 11 → its sub-object at
  position `sub` (not by ID). ts.h's helpers write `SetState`, `Value`,
  `Area`, `Fade[1..2]`, the label text (`lstrcpynW(hint, text, Pt[1])`) and
  grid bits (`SetState`, bit row × Pt[2] + column).

## Drawing (`0x46B668`)

- **CONFIRMED** A screen display is drawn while its `State` is non-zero (and
  its display blink allows). Depth test on, depth writes off, texturing on.
- Every object, every drawn frame: `State = SetState`. It is drawn when
  `CurrentTex` is a loaded texture, `State ≥ 0` and no parent has a
  negative `State` (`0x52B054`).
- `0x52AAD4`: with animation frames, frame `State` sets the area,
  activation, UV and texture; `PRECISE` takes the frame from `(int) Value`
  and blends two frames' areas by the fraction. A child's area is relative
  to its parent's.
- Shaders Tex, BlendATex, AddATex draw unlit; BlendATex, BlendATexDiff,
  AddATex, AddATexDiff blended.
- **PROBABLE** The textures are sampled as every RTS texture (`0x44150C`:
  `GL_REPEAT`, `GL_LINEAR_MIPMAP_LINEAR`, `reverse/shape-rendering.md`; not
  traced that the cab's `Textures` take that upload). An object whose UV
  is one point (u0 = u1, v0 = v1) has no derivatives, so all its quad takes
  the top level filtered at that point: an inner point a flat colour (the
  ЭП20's and 2ЭС6's coloured fills), the corner (UV 0 0 0 0) the image's
  four corners a quarter each, wrapped. The installed MSUDs root each page's
  objects in such a full-screen FRAME (the 2ЭС4К's «фон ПСН», «фон ЭПТ»,
  «фон ошибки», the 3ЭС4К's «фон ПСН» and «фон ошибки»: UV 0 0 0 0 on
  `mpsu1e.ace` / `mpsu1.ace`, whose top left texel is opaque black, the
  other corners clear), over the page's picture that object 0's frame
  draws (on the 2ЭС4К its 14th frame the ЭПТ page, its 3rd the ПСН page):
  so black covering a quarter. Whether RTS draws screens with an alpha
  test (which would leave it out) is UNKNOWN.
- Blink: with `Fade[2]` > 0, `Fade[0]` runs modulo 2 × `Fade[2]` and the
  object shows while it is ≤ `Fade[2]`.
- FRAME: the area quad. ARROW: turned about Center by (Pt[4] − v) × Pt[5] /
  (Pt[4] − Pt[2]) degrees, v moving to Value by Pt[5] × dt / AnimTime and
  clamped to the range; turned in the screen's metres (the corners times
  `Width` / `Height` about Center, then `glRotatef`), so a round hub stays
  round on a screen wider than high. BAR: the area cut to (v − min) / (max − min) by
  style; the UV is cut as well unless `STRETCH_UV`. GRID: the State bits;
  the area's cells divided by the texture counts, the texture's by the
  shown counts (as written). SECTOR: a fan from the area's centre over the
  angles the value reaches (STARTPOS: from Pt[4] up to Pt[4] + sweep
  rounded up to the granularity; ENDPOS: down from Pt[5]), 5° steps without
  a granularity; angle 0 is up, clockwise; RECT maps the angle onto the
  square's edge. Nothing at a STARTPOS value ≤ min.
- LABEL: characters found in the alphabet, laid out per line by the
  alignments; with a parent, character sizes scale by the parent's area;
  `\n` (or `\r\n`) starts a line (the line step is not scaled). Unknown
  characters leave a gap.

## Clicks (`0x417114`, `0x46DAEC`, `0x4121BC`, `0x43823C`)

- **CONFIRMED** Picking: every display of the screen type (flag 0x800)
  with a non-zero Radius in reach is tried, whatever its `State` (a dark
  screen takes clicks). Its FRAME, LINK, LABEL and BAR objects with a
  loaded texture and `State` ≥ 0 are drawn as untextured quads into the
  stencil, depth tested: the `Activation` rectangle (flag 0x40; relative
  to the parents' activations, `0x52AF5C`), else the area as the frame
  sets it (`0x52AAD4`). The object counted last over the cursor wins.
- **CONFIRMED** A click (`0x4121BC`, picked type 18): CONTROLLERX / KEY
  objects (flags & 3) become held; otherwise `0x43823C` steps the
  `SetState` by +1, or −1 while bit 0x10 is set. Below 0: LOOP → last
  frame, else 0 and the bit cleared; above the number of frames (not at
  it): LOOP → 0, else the last frame and the bit set (only for objects
  without flags & 7). A NONFIXED object (flags & 4) steps and is held. A
  changed state on an object with an `ID` (+0, `ID ( n )`) and a wagon:
  `CanSwitch(ID, new)`; allowed: `SetState` = `State` = new, then
  `Switched(ID, old)` at once. Without an ID only `SetState` changes. A
  LINK opens its close-up scene instead.
- The ЧМЭ3эко's monitor stays dark until its «ВКЛ БИ» (`ID ( 100 )`, an
  invisible object at the screen's lower left) is clicked: its DLL turns
  the screen on in `Switched(100)`.
- openRTS (2026-12-08): `CabScreens::pick` (depth: a switch nearer than
  the screen wins), the click goes to the host as a CanSwitch request
  with `dllhost::screen_click_flag` (the switches' road, the server's
  helpers too), `Host::screen_click`. Not done: held (dragged) objects
  and LINK.
- openRTS (2026-12-08, testers: the ЭП20's БЛОК keypad did not answer):
  an object the click would not change (DISABLED, a LINK, dragged, or
  without frames: the ЭП20's lit overlay `DISP3` / `DISP4` over the
  keypad's `block*` buttons) leaves the click to a control under it
  (`CabScreens::Picked::works`, `screen_takes_click`); with no control
  there it goes to the screen as before. RTS gets the same by its depth
  test (its keys work).

## openRTS

- `formats::CabScreen` / `ScreenObject` (cab_description) parse it; the
  host builds the `ActScreen` and `CloseUpSubObject`s (`build_screens`),
  answers codes 10 / 11, copies `SetState` to `State` after each step and
  sends states, values, areas and label texts (`CarOutput::screens`).
- `viewer/src/cab_screens` lays the objects out as above;
  `renderer::ScreenQuadRenderer` draws them before the translucent pass (the
  cab glass covers them), 0.05 mm towards the eye: a panel in the screen's
  own plane stays under it, a face drawn over it stays over it. Until
  2026-12-03 a millimetre: the ЭП20's БЛОК keyboard and МСУД buttons (and
  the ЭП1М's) are lit by solid screen frames 0.4 .. 1.7 mm under the
  panel's face, whose symbols are cut out (alpha 0) to show them; lifted 1
  mm, the frames came out over the face as solid patches (testers).
- Fixed 2026-11-11 (the EP2D's screens): an `Alphabet` with brackets was
  read as a nested block and lost, so most labels drew nothing (the
  speedometer's "0.00", the clock, the kilometre post); arrows turned in the
  screen's 0..1 units, which sheared them and made the speedometer's round
  hub an oval swinging with the speed.
- The log's report at a capture (`--capture`) lists the labels with a text:
  display/object, the text the DLL wrote, `(hidden)`, and `[drawn/all]`
  when some characters are not in the alphabet (a space in an alphabet
  without one leaves a gap, as in RTS).
- `CopySubObjects` by `ScreenID` (above). The screens are sampled
  anisotropically (16) and half a mip level sharper than RTS samples them
  (`renderer/src/screen_quads.cpp`; testers found the ЭП20's БЛОК blurry).
- **Repeated textures** (2026-12-13; testers: the 2ЭС4К's MSUD showed its
  ЭПТ page black, its needles and figures alone on it). The screens'
  textures were sampled clamped to the edge, so a point UV at the corner
  took the top left texel alone: the page roots above («Drawing») drew
  opaque black over their pages' pictures (the 2ЭС4К's ЭПТ and ПСН pages
  and fault window, the 3ЭС4К's ПСН page and fault window). Now they
  repeat, as RTS (`ScreenQuadRenderer`'s samplers of the textures, both
  paths; the supersampled path's own images still stop at their edges):
  the pages show under a quarter covering black. `viewer::screen_texel`
  samples the same on the CPU (`openrts-train-check --screens-image`,
  test `openrts.cab_screen_sampling`). An object whose UV reaches its
  image's edge takes the far edge's texels into its outer half texel, as
  in RTS (the model shader keeps such draws inside, `keep_inside`; the
  screens do not).
- **Supersampled screens** (openRTS, 2026-11-14; on by default, "Sharp cab
  screens" in the Graphics panel; off: every object straight onto the
  panel, as RTS). The ЭП2Д's БЛОК (`block1.ace`, 2048 x 2048) is the
  2ЭС6's (`block.ace`, 1024) at twice the size, the same layout (its
  background frame UV 0..0.625 x 0..0.469), but its yellow lines are one
  texel wide against two: on the panel four times thinner, under a fifth
  of a pixel on a Full HD monitor (the 0.23 m screen some 185 pixels
  across for 1280 texels). Its transparent texels are black (the 2ЭС6's
  light beige), so straight-alpha filtering darkened a line twice (its
  colour mixed with the black, then its alpha): a fifth covered, it showed
  about 4 % of its light. The ACE's own mipmaps are a plain 2 x 2 box
  filter (within 0.0004 of openRTS's), not the cause. Now:
  - each screen drawn this frame (`CabScreens::build`'s `ScreenPlane`) is
    drawn into an image of its own (RGBA8UnormSrgb, 5000 pixels a metre
    of screen, 64 to 2048 a side; widened where an object reaches past the
    screen) before the main pass, its objects blended with premultiplied
    alpha in linear light from textures premultiplied in linear light
    (`premultiplied_linear_levels`: the colour times alpha, the mipmaps
    from that, the file's own left);
  - its mipmaps averaged in linear light, then the image laid on the panel
    as one quad (anisotropic 16, half a mip sharper), turned back to the
    display's values and blended as before (straight alpha).

  A line a fifth of a pixel wide now shows about half its brightness (a
  fifth of its light in linear light); turned needles and hard alpha edges
  lose their steps.
- **Characters a font lacks** (openRTS, 2026-12-12; RTS leaves a gap).
  A label's character not drawn in its alphabet's image (its cell empty,
  as І, Ї, Є, Ґ in the КЛУБ's `stanc.ace`, or not in the alphabet) is
  stood in for from the glyphs that are (`viewer/src/screen_glyphs`):
  its look-alike in the other script (Latin H for Н, Cyrillic Т for T,
  І for I; Е for Ё), else I as the stem of Т, T or Г, V as Н's arms
  above its bar over Х's lower crossing; parts of other glyphs' cells
  laid into the character's box. Nothing for the rest. The cells are read
  from the alphabet's image (alpha, or brightness for an opaque one),
  once per font. The texts the DLLs write are drawn as they come; the
  own КЛУБ's turns Roman numerals into Arabic itself
  (`brakes-dll-replacement.md`).
- **The САВПЭ's screen glows** (openRTS, 2026-12-28; a setting): the texts of
  that one display in a vacuum fluorescent display's blue-green with a halo
  (`CabScreens::set_glow`, `viewer/src/screen_glow`; `savpe.md`, "Its
  colour"). Every other display as the cab has it.
- Not done: LINK (2-D scenes), close-up scenes, `CopySubObjects` by
  `SceneID`, the lighting of the `…Diff` shaders.

## The other displays (`0x525DB0`)

- **CONFIRMED** `DisplayFade ( fade blink )` (`0x51CD88`, display `+76`
  / `+80`): with a blink the display counts its clock (`+72`) to twice the
  blink and is hidden in the second half.
- **CONFIRMED** a LAMP display (type bit 2) shows its node while its State
  is set and not blinked off (`0x4B355C(node, fade, on)`).
- **CONFIRMED** only an ARROW (type bit 1) sets its node's frame, from its
  value over the `ValuesRange`. A LAMP leaves the frame alone, lit or out:
  its node stands as the shape has it, or where another control of the
  same node turned it. The ЧМЭ3's 3СЛ2М (`mdd_CHME3-Alias` `cab.s`) has
  the needle's glow `speezdel_l`, LAMP 29, as a child of the needle
  `speezdel` with the needle's own keys 0..15; until 2026-12-12 openRTS
  drew a lit glow at its last key: a second needle at 150 km/h (testers).
- **CONFIRMED** a DISPLAY (type bit 4) has `StateNodes ( n "node" ... )`
  (`+52` names, `+56` nodes, `+68` count): node j is shown for bit j of the
  State, or, with flag `0x40000` (`DISPLAY_SEQUENCE`), when the State is
  j + 1; all hidden while blinked off. 202 DISPLAYs in the installed cabs
  (the ЧС4т's lamp groups among them).
- openRTS: `CabView::adjustments` (show / hide; the fade is not done).
- `openrts-train-check --screens` prints what every screen shows;
  `--screens-image <dir>` writes them as PPM images.
