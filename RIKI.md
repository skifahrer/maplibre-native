# Riki Maps' MapLibre Native

This is maplibre/maplibre-native's `feature/terrain-3d` with `main` merged in, plus our changes as
ordinary commits: iOS switches for settings the core already has, terrain and Metal fixes, and
upstream fixes not merged yet. Riki Maps takes it as a binary release.

What is ours besides those commits:

- `.github/workflows/terrain-ios.yml` and `upstream.yml`, with `.github/scripts/terrain_ios.py`;
  upstream's own workflows stay in the tree but are switched off.
- `.github/workflows/android-terrain.yml`, with `.github/scripts/android_terrain.py`: the Android
  release ([Android](#android)).
- `platform/ios/riki-test/`: simulator tests of what our changes promise the app.
- `CLAUDE.md` and this file.

## Where a pull request is tested

A pull request labelled `mac` or `local` is tested on the Mac it was made on: `tools/ready/ready.py`
does there what `terrain-ios` does on CI: it builds the XCFramework as a release does, and runs
the core's tests, upstream's iOS tests, ours and the core's terrain and cover tests on a simulator.
`terrain-ios` builds nothing for it; its status stays pending until ready's full run labels it
`done-full`, and a push after that takes the label off until ready marks it again. A change touching
3D needs the full run: `--basic` leaves the simulator out and fails on one. Once marked, the pull
request is ready to merge without waiting for a CI runner. A pull request labelled `cloud`, one from
`upstream` or `upstream-terrain`, and one with neither label is built and tested by `terrain-ios`.
Run `terrain-ios` by hand to test a Mac's branch on CI as well.

## Upstream comes in by pull request

`upstream` runs every night at 01:23 CET. It keeps two branches of ours, each with `master` merged in and
merged again whenever either moves: `upstream` follows upstream's `main`, `upstream-terrain` its
`feature/terrain-3d`. It keeps one pull request open from each into `master` and mentions
@skifahrer when it opens one. Nothing is merged on its own. Once a pull request is merged, its next
one starts from `master`.

`feature/terrain-3d` and our terrain work solve the same problems their own ways, so its pull
request stays red until a pull request of ours per area (camera, tile cover, drapes) brings the two
together; `main` comes in meanwhile.

Each pull request's `terrain-ios` run builds the framework from its head, so from upstream's
changes on top of ours, and runs upstream's iOS tests (`//platform/ios/test:ios_test`), ours
(`//platform/ios/riki-test:riki_test`) and the core's terrain tests on an iOS simulator, one at a
time. Merge only when its `terrain-ios` status is green on the head. When the run ends it comments
on the pull request, mentioning @skifahrer: green or red, which test failed, each test's time
against master's last release build and the framework zip's size against the last release.

When a branch conflicts, `upstream` leaves the conflicting merge out, marks the head red with the
branch's name and, when nothing has merged yet, opens the pull request on an empty booking commit.
Check out the pull request's branch, merge the named branch, resolve, build and push; later nightly
runs merge on top of what you resolved.

Pushing upstream's workflow changes, and having that push start the pipeline, takes an
`UPSTREAM_TOKEN` secret: a token with the `repo` and `workflow` scopes. Without it `upstream`
starts `terrain-ios` on the branch itself and fails on any upstream change to `.github/workflows/`.

It runs on Apple-silicon runners (`macos-26`); Intel runners run the core's timing tests too
slowly. When GitHub has no Mac free it drops the job and the status stays pending; the next
nightly `upstream` run starts it again. Run `terrain-ios` by hand on the branch from the Actions
tab to go sooner.

A pull request or push that changes only `.github/` or `*.md` files is not built: `terrain-ios`
marks it green at once. To try a workflow change, run `terrain-ios` by hand on its branch.

### Fixes taken before upstream merges them

#353 took these open pull requests of upstream, one commit each. When one is merged upstream, git
may ask to resolve it against ours: take upstream's, as the change is theirs.

- Every platform: 4575, 4629, 4640, 4657, 4703, 4704, 4714, 4722, 4833, 4834, 4835, 4891, 4920,
  4921, 4925, 4927, 4931, 4933, 4944, 4973, 4974, 4975, 4977, 4979, 5016, 5189, 5192, 5193,
  5202, 5226, 5283, 5291, 5310, 5318, 4574
- OpenGL and Vulkan: 4578, 4707, 4866, 4951, 5184, 5286
- Android: 4763, 4882, 5122, 5313
- iOS and Metal: 4535, 4537, 4982, 5209, 5245, 5282

Left out, so nobody weighs them again:

| Upstream's open | Why |
|---|---|
| 4342, 4580, 4674, 4706, 4708, 4754, 4800, 4929, 4976 | Ours fixes the same another way |
| 5206 | Drape mips, which #164 took out |
| 4468, 4626, 4966 | They change the camera's moves, which are ours |
| 5125, 5126, 5128, 5285 | They rewrite the tile cover, which is ours |
| 4378 | It changes depth and stencil of 3D layers, which is ours |
| 5181 | It changes our 3D building shader and leaves out the building pictures it moves by a pixel |
| 5161 | It changes when paint is redrawn, which our drapes count on |

## Releases

Each push to `master` that changes the framework runs `terrain-ios` and publishes
`terrain-<commit>`. A merge that lands while an earlier one is still building stops that build
and starts its own, which releases both changes; the stopped commit gets no release.
The release carries:

- `MapLibre.xcframework.zip`: the dynamic framework, without its dSYMs
- `MapLibre.framework.dSYM.zip`: the device dSYM, for crash symbolication
- `checksum.txt`: the Swift Package Manager checksum of the framework zip

Riki Maps' `maplibre-terrain` workflow then opens its own pull request for that release, which
needs an app build, the `ui-maps` suite and 3D on a simulator before it is merged.
`terrain-ios` can be run by hand from the Actions tab (`force` rebuilds a released commit).

When the release step itself fails (a run the Intel fallback dispatched was refused with HTTP
403), the three files are kept a week as the run's `terrain-<commit>` artifact. Publish them by
hand: `gh run download <run> -n terrain-<commit>`, then `gh release create terrain-<commit>
--target <commit> MapLibre.xcframework.zip MapLibre.framework.dSYM.zip checksum.txt`.

## Android

`android-terrain` builds the Android library from this tree, upstream's `platform/android` with
`minSdk` 23. On a pull request it runs the library's JVM unit tests, builds the OpenGL flavour (both
when the workflow or its script changes) and builds a sample app on the `.aar`. No render or device
test runs.

Each push to `master` that changes the library publishes `android-terrain-<commit>`, never as
"latest":

- `MapLibreAndroid-opengl-release.aar` and `MapLibreAndroid-vulkan-release.aar`, `arm64-v8a` and
  `x86_64`
- `debug-symbols.zip`: the unstripped `libmaplibre.so` of each flavour and ABI
- `checksums.txt`: the sha256 of the three files above

A change only to `.github/`, `docs/`, `tools/`, `platform/{ios,darwin,macos}/`, Bazel files,
`Package.swift` or `*.md` builds nothing. Run it by hand with `force` to rebuild a released commit.
When only the release step fails, the files stay a week as the run's artifact. An app that takes an
`.aar` as a file gets no dependencies with it: it declares those `android_terrain.py` lists.

Upstream's terrain haze calls are not in the Android API: our core has no haze.

### Which of our fixes Android has

Our rendering and camera changes since the fork, read from the code at `77c91cc0`, #310 added. Nothing here was
checked on an Android device or emulator, and no Android test was run for it; only #224's row was
run, as Vulkan render tests on Linux, and #323's. Upstream's merges are
not listed, nor #14 and #16 (the cutaway, switched off by #21; #287 keeps the eye clear instead) and
#20 (the map ending where the height model does, replaced by #296).

Code: **C** shared C++ (`src/mln`, `include/mln`), **M** Metal, **G** OpenGL, **V** Vulkan, **A**
`platform/ios` and `platform/darwin`.

#### Needs it

**Shaders: only Metal draws it**

| PR | Fix | Code | Android lacks |
|---|---|---|---|
| 6, 113 | Terrain fog, held still as tiles come and go | C, M, A | GLSL and Vulkan fog, a setter |
| 326 | Where the model ends no triangle is drawn, so a range ends without a wall (it was 25 and 143's clay face, on OpenGL and Vulkan the map's picture) | C, M, G, V | |
| 330 | Where the model ends its wall is drawn in the style's plain background and hides the labels behind it; without one it stays undrawn, as in 326 | C, M, G, V | |
| 29 | A settable clay colour | C, M, A | shaders, a setter |
| 334 | A fill with `"metadata": {"covers-missing-ground": true}` shows the plain background, and only where the terrain has no height | C, M, G, V | |
| 155 | One colour past the height model | C, M, A | shaders, a setter |
| 91 | Buildings hide the symbols behind them | C, M | symbol depth |
| 215, 217 | Lines, dashed too, drawn over terrain and hidden behind it | C, M, V, A | line shaders, a setter |
| 170, 218 | A line stands on the terrain and follows it between points | C, M | line shaders, a setter |
| 220 | Roads over terrain: casing, coarse tiles, high ground | C | follows 215 |
| 205 | KTX2 photos as ASTC textures, a quarter of the memory | C, M, G (enum) | only Metal turns ASTC on |
| 80 | `symbol-z-offset` (Vulkan **has it**) | C, M, V | OpenGL draws it on the ground |

**Settings and gestures: no Java or JNI call reaches them**

| PR | Fix | Code | Android lacks |
|---|---|---|---|
| 4, 114 | Draw distance (and fog), set without stopping a camera move | C, A | a setter |
| 53 | Sky colour above the horizon | C, A | a setter |
| 54 | Close-up terrain mode | C, A | `TerrainLoadMode.CLOSE_UP` |
| 49 | A camera with its centre in the air | A | the camera call |
| 94 | Tilt past the horizon | C, A | the call; `MAXIMUM_TILT` is 60 |
| 131, 138 | Turning and tilting keep the eye where it stands | C, A | gesture calls |
| 182 | A two-finger turn's circle follows the eye's height | C, A | gesture calls |
| 150 | A gentler pinch zoom rate | A | the setting |
| 282 | A terrain pick holding the point's height | C | the call |
| 285 | The pan grabs the ground under the finger | C, A | gesture calls |
| 286 | One pivot for twist, pinch and tilt | C, A | gesture calls |
| 333 | On a map without terrain a turn goes round the fingers, not the eye | C | gesture calls |

#### Has it

The same shared code is built for Android.

| PR | Fix | Code |
|---|---|---|
| 5, 9, 38, 323 | A name or circle behind a hill, or over ground not drawn, is hidden, by one distance rule: OpenGL and Vulkan since #323 (its tests run on both on Linux) | M, G, V |
| 135 | A name shows whole, never cut by slopes: off Metal names take no depth test over terrain (#120) | M |
| 321 | No spike stands at the end of the model | C |
| 23, 117, 310 | Where the model has no ground the map lies flat, with a curtain only over ground: OpenGL and Vulkan since #310 | C, M, G, V |
| 318 | Shading, height colours and photos under a solid photo are left out of a flat frame | C, M, G, V |
| 346 | The copy of a height tile costs the frame a sixth, after a neighbour loaded a twentieth | C |
| 345 | After a gesture the steps that put the centre on the ground are one camera change | C |
| 316 | A tilt or a zoom eases the centre onto new ground, not in its last frame | C |
| 306 | Ground seen edge-on gets a smaller drape | C |
| 255 | A tile laid out during exit no longer crashes | C, A, `platform/android` |
| 198 | A new exaggeration redraws the terrain depth pass | C |
| 164 | A draped layer shows a paint change at once; upstream's drape mips stay out | C, M, G |
| 120 | Screen-aligned symbols drawn again over terrain on GL and Vulkan | C |
| 118 | A drag or fling on a tilted map moves as far as it looks | C |
| 108 | A GeoJSON tile reaches the map without a second copy | C |
| 299 | Label drawables are not rewritten on unchanged frames | C |
| 296 | Past the height model the map lies flat, not sky | C |
| 293 | No drape made from children is left at rest (count not read by Java) | C |
| 288 | A tap on the sky answers the horizon under it (`latLngForPixel`) | C |
| 287 | The eye keeps clear of the terrain, with the centre clamp on | C |
| 281 | Faster tile cover walk, ported onto ours | C |
| 276 | A drape keeps its tile zoom's bake when the camera stops | C |
| 274 | Elevation ranges in flat hash maps | C |
| 273 | Tiles held filed only under the ideal tiles' zooms | C |
| 269 | Flat large table in `TinyUnorderedMap` | C |
| 267 | The horizon shares its cells' corners | C |
| 266 | Flat per-frame tile sets | C |
| 265 | Sources with other zoom ranges share a frame's cover | C |
| 261 | Sources share a frame's far-tile merge | C |
| 259 | Reverts #256's drape keeping, which drew slower | C |
| 256 | Drapes kept as detail changes (reverted by #259) | C |
| 245, 314 | Ground rising into view gets its aerial photo, never over finer ones | C |
| 241 | Loaded 3D tiles no longer vanish (reverts #237) | C |
| 237 | A drape kept while only the detail under it changes (reverted by #241) | C |
| 227 | A bounded source asks for no stand-ins past its bounds | C |
| 226 | Raster texture bytes are counted (not read by Java) | C, M, V; G in #264 |
| 224, 309 | Hillshade not mirrored north to south in each tile: Vulkan since #309 (50 of 50 hillshade render tests run pass on Linux, 2 before), OpenGL's shader never flips | C, V |
| 221 | The DEM loads only the tiles the mesh draws from | C |
| 219 | A mountain looked up at stays in view | C |
| 213 | Unchanged raster and relief drawables are left alone | C, M, G |
| 212 | A drape whose own tile is drawn ignores its ancestors coming and going | C |
| 211 | A drape is never wider than the screen | C |
| 209, 230, 236, 197 | Drape and hillshade counters (not read by Java) | C, A |
| 208 | A new map's terrain loads none of the previous map's ground | C |
| 204 | Kept drape targets have a reserve of their own, so a full cover keeps some | C |
| 202 | Drape targets stay a while after their tile leaves | C |
| 201 | The terrain grid follows the tile's size on screen | C |
| 199 | 32 x 32 mesh in the terrain depth pass | C |
| 196 | Hillshade slopes made on the tile worker | C |
| 181 | Terrain tiles merge only with their siblings | C |
| 178 | No bands where a polygon's tile cut its outline | C |
| 172 | A reloaded DEM tile takes its borders again | C |
| 159 | Faster merging of the farthest tiles | C |
| 158 | Drape budget from `MLN_DRAPE_MEGATEXELS` (no Android code sets it) | C |
| 157 | Switching the centre clamp on puts the centre on the ground (`setCenterClampedToGround`) | C |
| 156 | Drapes that leave the view are freed a few a frame | C |
| 154 | Peak names keep their summit's height | C |
| 153 | Each source walks only its own layers | C |
| 148 | A gesture follows terrain that grows under it (`setGestureInProgress`) | C |
| 144 | Far slopes are not cut off behind the ridge | C |
| 141 | Terrain exaggeration changes keep mesh and drapes | C |
| 136 | Ground hidden behind a ridge is not meshed | C |
| 128 | No tile loads past where the 3D ground ends | C |
| 127 | A held-back drape is redrawn first | C |
| 116 | Terrain covers walk no further than their caps | C |
| 115 | Layers and sources found by id without a scan | C |
| 112 | A hillshade tile keeps its drawable | C |
| 110 | Symbols re-placed at the usual pace in motion | C |
| 106 | A slope across the valley draws sharp | C |
| 101 | Ground between camera and centre draws finer | C |
| 85 | Faster terrain cover | C |
| 84 | New drapes spread over frames | C |
| 78 | Performance drapes as many texels as Balanced | C |
| 72, 69 | A drape redraws deferred and replaced raster layers | C |
| 70 | One shared quad index buffer for hillshade and relief | C |
| 68 | A backfilled hillshade border is not rebuilt (superseded by #196) | C |
| 67 | A point on screen meets the terrain under the centre | C |
| 61 | No lighter hillshade line along a tile edge | C |
| 328 | The ground keeps its detail as the view tips, and until the camera is a kilometre away | C |
| 324 | Ground ending in no-data ends level, so land cut off a height tile has no wall | C |
| 320 | Level ground takes no hillshade (128 of 255 is no slope) | C, M, V |
| 327 | A pan started on the edge of a cut-out range keeps the height it picked, so the map holds still under the finger | C |
| 42 | A still map no longer flips meshes at the model's edge | C |
| 32 | A style's layers are added at once | C |
| 25, 27 | Far tiles merge into parents, near detail kept; drape sized to the screen | C |
| 24, 28 | The centre clamp follows the ground looked at (`setCenterClampedToGround`, `anchorCenterOnTerrain`) | C |
| 22 | Near terrain drapes at screen density | C |
| 21 | The terrain is not cut away in front of the centre | C |
| 15 | Flat ground at sea level where no DEM is loaded | C |
| 12 | A capped cover is whole out to the fog (its camera rule went with #14) | C |
| 8 | Hillshade is prepared once (superseded by #196) | C |
| 2 | Terrain load mode (`setTerrainLoadMode`) | C |
| 3, 11, 18 | Tile LOD mode; Adaptive LOD capped at the view's zoom, finer near the camera (`setTileLodMode`, 359) | C, A |
| 203 | Far drapes draw only fills, hillshade and rasters (`setFarDrapeLevels`, 359; off by default) | C, A |
| 262 | Drape texel share (`setDrapeTexelShare`, 359) and its memory release (`onLowMemory`) | C, A |
| 326, 330 | A range ends without a painted wall: the terrain's plane (`Terrain.plane`, 359) | C, A |
| 284, 289, 290 | Half-size drapes while moving, children's drapes, drapes ahead at rest (359; off by default) | C, A |

#### Does not apply

Judged by where the code is; no test says so.

| PR | Fix | Code |
|---|---|---|
| 7, 298 | Metal depth-stencil cache, texture bind count | M |
| 73 | A drape's depth and stencil take no memory | M |
| 96, 97 | Metal shaders compile in the background | M (and its hooks in C) |
| 111 | A Metal drawable keeps its vertex layout | M |
| 335 | A Metal clipping mask is painted in its own layer's place | M |
| 336 | A relief or photo tile whose finer tiles cover it all draws nothing, not all of itself | C |
| 339 | A name turned away by a collision is not drawn unseen: upstream's open #4628, checked before #299's shortcut | C |
| 129 | No attribution HTML parsed for a bare snapshot | A (`MLNMapSnapshotter`) |
| 132 | Terrain added and removed from iOS (Android has `Style.setTerrain`) | A |

#### Not determined

| PR | Fix | Code | Not determined |
|---|---|---|---|
| 82 | A target Metal cannot allocate is skipped | C | whether GL or Vulkan report that failure |
| 133 | Drawing a drape does not wait for the GPU | M | whether GL or Vulkan wait |
| 142, 151 | GPU time and drawable wait in the stats | C, A | what Android's stats report |
| 302 | The map stays as a finger of a turn lifts | A | how `MapGestureDetector` behaves |
