# Research leads (2026-12-20)

Technologies worth studying for openRTS, gathered on 2026-12-20. These are
leads, not plans: each says what it is, what it could give openRTS, what
stands in the way and where it would go. A lead becomes work only after a
short study note, with numbers measured on openRTS itself.

## Rules for every lead

- **Measure on weak and strong computers.** A gain is shown by the
  benchmark (`benchmark.md`: CPU and GPU time, draws, passes) on a weak
  processor (FX-8370 class) and a strong one, before and after.
- **Licences are checked three times:** the source code, the geodata, and
  any ready assets (models, textures) a tool brings. Each has its own terms.
  Code taken into openRTS must go with the GPL v3 (MIT, BSD, Apache 2.0 and
  LGPL 3 do).
- **Anything generated is reproducible:** the generator's version and the
  seed (and the date of the source data) are kept with what it made, so
  every player sees the same and a network game's check agrees.
- **A study before code.** No lead is built in one go.

## The order

| # | Lead | What it gives | How hard |
|---|---|---|---|
| 1 | Drawing driven by the GPU (meshoptimizer, culling, merged draws) | fewer draw calls: speed on weak processors | medium |
| 2 | Surroundings from OSM (rsgeotools / rvtgen3d) | buildings, trees, roads, power lines along a stretch | medium |
| 3 | OSRD as a reference | timetables, running times, finding a free path | medium |
| 4 | Far terrain to the horizon from open DEM (Cesium Native as a reference) | views over 4 km and more | high |
| 5 | Procedural trees | forests from a species, an age and a seed | high |
| 6 | Virtual textures | unique ground textures over long routes in little video memory | high |
| 7 | Gaussian splats | photo-real far surroundings | very high |

## 1. Fewer draw calls: drawing driven by the GPU

- **Today:** the benchmark of 2026-12-20 on the Uspensk flight shows about
  3600 draw calls a frame. MSTS models are light; the cost is the number of
  calls, which holds weak processors back, not the triangles. A copy of
  Nanite would not help before that is solved.
- **Culling on the GPU alone does not cut the calls** (the user,
  2026-12-20): the calls must be merged too. One indirect draw
  (multi-draw indirect) per pipeline and material group, the objects' data
  in storage buffers, textures reached by index (binding arrays or atlases),
  and culling (frustum, then occlusion by a depth pyramid) writing the draws'
  arguments.
- **Steps:**
  1. the benchmark already counts draws; split them by kind (models,
     track, terrain, grass, shadows) to see where they come from;
  2. instancing of repeated models where it is not used yet;
  3. static objects of a tile merged by material when a route is built
     (meshoptimizer: merging, simplification, vertex cache order);
  4. culling on the GPU writing indirect draws, the old path kept for
     OpenGL and cards without the features;
  5. clusters (meshlets) and cluster LOD only for heavy native models.
- **To check:** what our wgpu fork offers on each backend (multi-draw
  indirect with a count, binding arrays) and the OpenGL fallback.
- **References:**
  - [meshoptimizer](https://github.com/zeux/meshoptimizer) (MIT), with
    `clusterlod.h` for cluster hierarchies;
  - [niagara](https://github.com/zeux/niagara) (MIT), an experimental
    GPU-driven renderer;
  - [vk_lod_clusters](https://github.com/nvpro-samples/vk_lod_clusters)
    (Apache 2.0), NVIDIA's sample of cluster LOD with streaming under a
    memory budget.

## 2. Surroundings from OSM: rsgeotools / rvtgen3d

- [rsgeotools](https://www.github.com/romanshuvalov/rsgeotools) holds
  rvtgen3d, the world generator of the game Generation Streets, under the
  BSD 3-clause licence
  ([OSM wiki](https://wiki.openstreetmap.org/wiki/Generation_Streets)).
  From OSM it makes buildings with roofs, rural houses, ground, roads,
  railways, trees and bushes, street lights and power lines, written as OBJ
  or PLY; its heightmap step takes ASTER GDEM V3. How active the repository
  is now was not checked.
- **For openRTS:** an import in the editor (`editor.md`, stages 7 and 8, and
  "Big routes"): an area of a stretch in, editable objects and prefabs out.
  OSM's railways stay guides under the track tool, never finished track.
- **Reproducible:** the generator's version, its settings, the seed and the
  OSM extract's date kept in the project; the built route holds the result.
- **Licences:** the code (BSD 3); OSM's data (ODbL: "© OpenStreetMap
  contributors" in the route, a database made from it shared under the
  ODbL); ASTER GDEM's terms; any models or textures the tool ships.

## 3. OSRD as a reference for timetables and dispatching

- [OSRD](https://github.com/OpenRailAssociation/osrd), the Open Source
  Railway Designer, started by SNCF Réseau and kept by the OpenRail
  Association: infrastructure design, running time by physics, capacity,
  timetabling, and STDCM, the short-term path request (finding a path for
  an extra train in a finished timetable). Licence: the README says LGPL 3
  (one index lists Apache 2.0: read the LICENSE file before relying on it).
  Written in Kotlin, Rust and TypeScript.
- **For openRTS:** ideas for `timetables.md`, the ДСП console's train graph,
  the САВПЭ timetable maker's running times, and a "find a free path" for
  extra trains in network games. Their documentation and conference talks
  first; their code is in other languages anyway.

## 4. Far terrain to the horizon

- **The need:** along a stretch the view reaches 4 km to each side, more
  from a line on a height (the user, 2026-12-20).
- **The way:** open elevation data (SRTM, Copernicus GLO-30; stage 7 of
  `editor.md` plans the download) made into a coarse far ring beyond the
  route's own tiles, coloured from open imagery (Sentinel-2) or by the
  season's ground; its radius grows with the eye's height.
- [Cesium Native](https://github.com/CesiumGS/cesium-native) (Apache 2.0) is
  a reference for streaming, hierarchical LOD, caching and WGS 84 maths. It
  is not taken into the game: a large tree of dependencies, made for a whole
  globe. Google's and Cesium ion's 3D Tiles are not used: their terms do not
  allow caching or passing them on.

## 5. Procedural trees

- "Real-Time GPU Tree Generation", Kuth et al., HPG 2025
  ([paper](https://gpuopen.com/download/Real-Time_GPU_Tree_Generation.pdf),
  [record](https://diglib.eg.org/handle/10.2312/hpg20251168)): trees made
  on the GPU every frame with D3D12 work graphs and mesh nodes; continuous
  LOD, animation, blossom, fruit, snow; 3.13 ms for the teaser scene's
  generation and G-buffer on an RX 7900 XTX (the paper's number).
- **In our renderer:** wgpu has no work graphs and its mesh shaders are
  experimental. The path: a tree described by its species, age and seed,
  built on the CPU or by compute shaders at load into LOD meshes and far
  impostors; generation on the GPU every frame later. It is part 5 of
  `vegetation.md` ("modelled or procedural").
- Every tree's or forest's seed and the generator's version kept, so all
  players see the same trees.

## 6. Virtual textures

- **When:** once there are unique textures over large areas: satellite or
  aerial images, painted ground masks, unique textures of big stations.
  After the terrain materials (`pbr-materials.md`).
- **How:** a page table texture, a feedback pass saying which pages were
  read, a physical atlas filled by streaming; no hardware sparse textures
  needed.
- **References:**
  [wgpu-virtual-texturing](https://github.com/Carlosted/wgpu-virtual-texturing)
  (experimental, on wgpu);
  [Virtual Texturing in Software and Hardware](https://www.quaddicted.com/webarchive/mrelusive.com_20170131/publications/presentations/2012_siggraph/Virtual_Texturing_in_Software_and_Hardware_final.pdf)
  (SIGGRAPH 2012 course).

## 7. Gaussian splats

- "Gaussian Point Splatting", Rijsdijk, Peters, Weinmann, Marroquim,
  SIGGRAPH 2026 ([page](https://momentsingraphics.de/Siggraph2026.html)):
  pixel-sized opaque points sampled from the Gaussians and splatted with
  64-bit atomics instead of sorting; hundreds of millions of Gaussians in
  real time; source code published.
- **What stands in the way:** the content (scans of real places); lighting
  baked into the capture, while openRTS has time of day and seasons;
  64-bit atomics in our API (to check per backend). Research on relighting
  Gaussians exists, so the lead stays open.
- **Where it could go:** far city backdrops, a scanned station hall as an
  experiment, next to ordinary geometry for track, trains and anything
  touched.
