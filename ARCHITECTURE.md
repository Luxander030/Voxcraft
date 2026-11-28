# Architecture

## Technology stack (decided)

| Concern | Choice | Why |
|---|---|---|
| Language | C++20 | Installed toolchains on both platforms (clang / MSVC). Full control over memory layout. Rust + wgpu was the other candidate but needs an install that has not been approved; nothing below depends on that decision. |
| Build | CMake ≥ 3.20 | One build for Xcode/Makefiles/Ninja/Visual Studio |
| Window, input, GPU | Vendored `sokol_app` + `sokol_gfx` (zlib licence, header-only) | Thin layer over Metal (macOS) and D3D11 (Windows). The renderer itself (meshing, atlases, culling, passes) is our own code. |
| Audio | `sokol_audio` (vendored) + our own mixer | Stream callback only; mixing and 3D attenuation are in-house |
| Compression | LZ4 block (vendored, BSD-2) | ~GB/s decode, which keeps loading off the critical path |
| Images | `stb_image` (public domain) | PNG decode in the asset tool only; the game loads pre-packed atlases |
| Physics, serialization, JSON, job system, noise | In-house | Small and specific to voxels; avoids dependencies |

## Module layout

```
src/core      platform-free basics: types/math, logging, binary I/O, CRC, LZ4 wrappers, atomic file
              writes, JSON, job system, noise, profiler counters
src/world     block registry, chunk data, world generation, lighting, World (lifecycle + streaming)
src/storage   region files, sparse chunk records, save journal, maintenance (optimize/verify)
src/render    CPU side of rendering (meshing, atlas layout) - testable without a GPU   [next]
src/game      player, physics, inventory, items, crafting, entities, block behaviours    [next]
src/app       sokol app entry, GPU backend glue, UI                                       [next]
src/platform  sokol implementation units (Metal on macOS, D3D11 on Windows)
src/tools     vxworld maintenance CLI
tools/        asset pipeline scripts (texture packer, OpenSCAD export)
```

Dependency direction: `app → render → game → world → storage → core`. Everything below `app` runs
headless, which is what `voxtests` and `voxbench` link against.

## Chunk lifecycle

`Requested → Generating → Generated → Ready (lit) → [unsaved] → Unloading → Cached | gone`

- `World::update()` (main thread) requests every chunk within `loadRadius` and unloads beyond
  `loadRadius + 2` (hysteresis).
- Generation runs on the `JobSystem`. A job's priority is the squared distance to the *current*
  focus, re-evaluated each time a worker picks a job, so stale far-away requests sink. Results
  come back through `postMain`; a cancel token plus slot identity check drops results that arrive
  for chunks unloaded in the meantime. One slot per position means a chunk is never generated
  twice at once.
- Lighting needs the 3×3 neighbourhood to be `Generated`. It runs as a pure function of
  copy-on-write section snapshots (no locks). `computeLightRegion` solves any box from blocks
  within 15 blocks of it. Light is the unique fixpoint of "brightest source minus path cost", and
  nothing further than 15 blocks away can reach a cell, so the result is exact for every
  enclosing region. Whole-chunk lighting is the 16×16 instance (compile-time sized, as fast as
  the old dedicated code).
- Local light updates: an opacity or emission edit is relit in a box of edit ± 15 blocks, not the
  3×3 chunks (1.4 ms vs 6.2 ms of worker time). Only one box job runs at a time, so results
  apply in edit order. Edits made meanwhile are batched into the next job, up to a 32×32 spread.
  Each chunk slot has a light epoch that bumps when a whole-chunk relight is queued. A box result
  is not applied to a chunk whose epoch changed, because the newer full job covers it. An edit
  whose surroundings are not loaded (± 30 blocks) or not lit yet falls back to the whole-chunk
  path. Test `lighting_local_updates_match_full_recompute` checks bit-for-bit equality with full
  recomputation after 70 random edits.
- Unloading: if the chunk has unsaved persistent data, its record is encoded right away into
  `pending_` (an in-memory write-back set that is read *before* disk). Clean chunks go to a
  byte-bounded LRU cache (`MemoryBudget::chunkCacheBytes`). Evicting from the cache never loses
  data, because cached chunks are clean by construction.
- A chunk reused from the cache must behave exactly like one rebuilt from its record. It keeps
  its entities (handed back on reuse, exactly one source is ever used), and its scheduled ticks
  are shifted by the time it spent unloaded, because the disk record stores `due - worldTick`.

## Deterministic world generation

`WorldGenerator::generate(chunk)` is a pure function of *(generator version, seed, settings,
dimension, chunk position)*.

- Noise is integer-hashed gradient noise using only `+ - * /` and floor. There are no lookup tables
  seeded from `rand` and no `sin`/`exp` calls.
- The build sets `-ffp-contract=off` (clang/gcc) and `/fp:precise` (MSVC) so x64 and arm64 produce
  bit-identical floats.
- Features that cross chunk borders (trees, ruins) are produced by evaluating the candidate
  features of all 3×3 neighbours and clipping them to the current chunk. No chunk ever reads
  another chunk's data.
- Stages: climate/biome → base terrain → surface → caves → ores → cross-chunk features.
- Version 2 added structures. It is implemented as "v1 plus extra placement gated on
  `version >= 2`", so v1 output is unchanged (golden test). The worldgen v2 test also checks
  that v2 differs from v1 only in structure chunks.
- Version 3 added villages. They are larger than the 3×3-chunk feature window, so each 8×8-chunk
  region decides deterministically whether it holds a village. Every chunk recomputes that
  region's layout, which is cheap, and keeps only its own blocks, so chunks still never read
  each other.
- Version 4 added biome features (boulders, lily pads, capshrooms, ice spires, flower meadows).
  It uses the same pattern: gated on `version >= 4`, with an extent of at most 4 blocks.
- Generated chests are empty. Loot is rolled from (seed, position) the first time a chest is
  opened, so the generated baseline never contains block entities.
- The generator version is stored in `world.json`. Old generators stay in the codebase. Changing
  output requires bumping `LATEST_GENERATOR_VERSION`, and the golden hash test enforces that.

## Sparse persistence

`Chunk::set()` is the only gameplay write path. It maintains `delta` (block index → the original
generated state):

- The first change records the original.
- Writing the original back erases the entry.
- So `delta.empty()` exactly means "blocks equal the baseline", regardless of the edit history.

A record stores only the current state at the delta positions, plus block entities, scheduled
ticks and entities. On load: regenerate, then apply. If no persistent data is left, the record is
deleted at the next save. Format details are in [docs/WORLD_FORMAT.md](docs/WORLD_FORMAT.md).

### Safe cleanup rules

- A record is deleted only by a successful journaled commit of an *empty* record, which happens
  only when the in-memory chunk is loaded and `hasPersistentData()` is false.
- Unloaded chunks are never inspected for deletion.
- `vxworld optimize` decodes each record against a regenerated baseline and re-encodes it. It
  removes a record only if the re-encoded result is empty, writes a backup first, and supports a
  dry run.
- Undecodable regions or records are left exactly as they are (`.corrupt` copy + log).
- Commits are serialised and sequence-numbered. A background autosave that reaches the commit
  after a newer save is skipped, so it never writes older data over newer data.
- A world is never closed after a failed save, except when the process is exiting anyway. Rift
  travel, quit-to-title and window close all keep the session open and report the error.

## Building shapes

Slabs, stairs, fences, panes, doors and trapdoors are "boxed" shapes. At load, `BlockRegistry`
precomputes up to 15 visual boxes and 15 collision boxes per state (pixel units; fence collision
reaches 24 px). Everything else reads the same tables:

- **Mesher:** emits the boxes, skipping boundary faces against opaque neighbours, and lights
  them from the cell they face.
- **Physics:** `sweepAxis` / `collidesAny` clip movement against the box list. The player's step-up
  of 0.6 blocks is a second raised attempt that is kept only if it gets further.
- **Picking:** `raycastBlocks` intersects the boxes and returns the hit point.
- **Outline:** the union of the boxes.

Fence and pane connections are state properties ("north", ...) that neighbour updates refresh
(`game/building.cpp`), so shapes stay a pure function of state. Door halves keep each other
alive through neighbour updates. `applyPlacement` writes the upper half first without neighbour
updates, so neither half is ever briefly alone.

## Creature behaviour
Creatures are data-driven (`assets/data/mobs.json`) and simulated by `MobSystem` at 20 ticks per
second inside the simulation distance (frozen beyond it). Three behaviour classes:
- **passive**: wander, panic when hurt, breed when fed.
- **hostile**: chase and attack the player within 16 blocks; despawn when far away.
- **neutral**: ignore the player until struck by them (melee or a player's arrow, never by
  environmental damage). The struck creature and grown-up kin within 12 blocks then chase for
  20 s (`Mob::angerTicks`), refreshed on every new hit. Anger ends early when the player escapes
  beyond 32 blocks or is not targetable (creative, dead). Anger is runtime-only, so a reloaded
  herd is calm. Babies flee instead of fighting.

Entity collision is soft. At the end of every creature tick `MobSystem::separate()` nudges
overlapping creatures apart horizontally (at most 0.05 blocks/tick, proportional to overlap) and
resolves creature-player overlaps in the same way. The player gets half of the push, and none in
creative. Pairs come from a 2-block spatial hash and are visited in index order, so the result is
deterministic. Creatures riding carts are skipped: the cart system positions them.

Aquatic creatures (`"aquatic": true`) swim instead of pathfinding: they pick random goal points
inside the same water body, never steer into a cell that is not water, scatter from a player who
comes within 4 blocks, and are neutrally buoyant. Stranded on land they flop and, after 15 s,
lose one health point per second. They spawn in water at least 3 blocks deep and use their own
population cap (8), separate from land animals (passive + neutral share a cap of 10, hostiles 12),
so neither group can crowd out the other. The fish rig ("tail_fin", "fin_l", "fin_r") is driven by
a procedural layer in `Animator`: tail sweep that speeds up with swimming speed, fin flutter, and
lying on the side when out of water.

## Insight and imbuing
`game/imbue.*` holds the rules and `app/` holds the altar screen and the hooks.
- Insight (experience) comes from ores (`insightForBlock`, 1-5 per ore), from defeating grown
  creatures (`insightForCreature`, more for hostiles) and from fishing catches. Points needed per
  level grow linearly (`7 + 2·level`). Insight is lost on death and does nothing in creative.
- An **imbuing altar** offers three imbuements for the item in its slot. Offers are a pure function
  of (item, its current imbuements, altar power, the player's imbue seed). Reopening never rerolls
  them; the seed changes only after an imbuement is made. Altar power counts glowcrystal blocks
  in the ring two blocks out, one or two high, up to 12, and raises the requirement and level of
  the stronger offers. Offer i costs i+1 levels and i+1 glimmer dust, and needs a minimum level.
- Effects are applied where the rule lives: Swift divides break time for a matching tool, Enduring
  skips wear with chance lvl/(lvl+1) for tools and armor, Keen adds melee damage, Warding adds 3%
  armor reduction per level (total capped at 80%), and Bountiful adds up to `level` items to ore
  drops, never duplicating the ore block itself.
- Storage: `ItemStack::imbue` (4 bits per kind). See WORLD_FORMAT.md "Item stack damage field"
  for the backward-compatible encoding.

## Rails and carts

A rail's `shape` (straight, ascending or curve) is a state property derived from neighbouring rails
by `game/rails.cpp`, like fence connections. Slopes join rails one level apart, which face-neighbour
updates do not reach, so a changed rail also re-checks the diagonal rails above and below it.
`railGeometry(shape)` gives the centre line (two end points on the cell edges, with heights)
that carts follow. A cart keeps a signed speed along that line. Past an end, it continues in that
end's direction into the next cell with the same speed, so a curve never costs speed. Off the
rails it is a falling box using the same `sweepAxis` as everything else.

Collisions add impulses to a per-cart `push` that the next step applies. On a rail only the part
along the track counts, so a sideways bump never turns into speed. Carts swap their closing speed
along the line between centres (equal masses, elastic) and slowly drift apart when overlapping. A
cart running into a creature hands it the closing speed and loses a quarter of it. A player walking
into a resting cart nudges it, and a fast cart shoves the player. All of this is O(n²) over carts
with a cheap distance reject, and carts are few. Detector rails are circuit sources like pressure
plates: `CartSystem::onRail` reports each occupied rail cell, the rail switches on, and a
scheduled check every 20 ticks switches it off once `cartOnRail` finds no cart in the cell.

Storage carts hold their 27 slots on the `Cart` itself (no block entity: it moves). Hoppers reach
them through `ContainerContext::carts`. A hopper with no container block in front of it loads a
storage cart whose centre column is in that cell, and a hopper with no container above it unloads
the cart there. A cart is matched by its centre, so it is never served by two hoppers side by side.
Creatures ride carts by reference: a riding creature holds its cart's runtime id (`Mob::cartId`),
skips its AI, and `collideCartsWithMobs` snaps it onto the cart each tick after the creatures move.
`Cart::carriesMob` is re-derived from the creatures every tick, so a rider that despawns or dies
can never leave a cart marked as occupied. Saves store only an "in a cart" flag on the creature;
on load it boards the cart at the same spot. Trip rails (`active` while powered) set `Cart::onTrip`
during the cart's step, which drops riders off (creature or player) and locks hopper carts.

Hopper carts (5 slots) run in the same `tickContainers` pass after the hoppers: every 4 ticks
they pull one item from a container directly above the cart's cell, or they pick up dropped items
in the cell. Any cart with an inventory is unloaded by a hopper below the track.
A cart's inventory screen reuses `Screen::Chest` with `openCart` set, and closes when the cart rolls
more than 6 blocks away or breaks.

## Fishing

`game/fishing.cpp` is pure logic over the world: a cast bobber is a small box using the same
`sweepAxis` as everything else. It floats on the water surface, and in water it counts down a random
wait (doubled under an opaque roof). A bite is a 30-tick window in which reeling lands a catch from
a weighted table. The bobber is transient state on the game (`G->bobber`), never saved: switching
items, dying, walking 32 blocks away or leaving the world reels it in.

## Block updates and fluids

`game/behaviors.cpp` subscribes to World's neighbour-update, scheduled-tick and random-tick hooks.
Fluids are cellular: each cell re-derives its level from its feeders when it, or a neighbour,
changes. Nothing scans the world per frame.

- Scheduled ticks are persistent chunk data. They run in a total order (due tick, priority,
  position), so flows and future circuits behave identically on every platform and continue
  exactly where they stopped after a reload (`fluids_flow_resumes_identically_after_reload`).
- A flowing cell whose support weakens drains immediately. This avoids the slow
  "count-to-infinity" decay of mutually-feeding cells.
- Waterlogging: slabs, stairs, fences, panes, walls, trapdoors, gates and ladders have a
  `waterlogged` property. `BlockBehaviors::fluidLevel()` reports a waterlogged shape as a water
  source (level 0), so it feeds flows and renews water between two of them. `canFlowInto()`
  treats it as already full, so flow never overwrites it. Its own scheduled tick spreads water
  without changing the cell, so a trapdoor's circuit behaviour still runs in the same tick.
  Placing a shape into a still source waterlogs it. Flowing water is displaced. A double slab
  is a full block and never holds water. Breaking the shape leaves a source; an empty bucket
  drains it. `BlockRegistry::hasWater()` (water of any level, or a waterlogged shape) drives
  swimming, drowning and fish. The mesher draws the held water with the same smooth-surface code
  as fluid blocks (`emitFluidCell`), joining seamlessly with neighbouring water. Saved states
  are names, and a missing property means its default, so saves from before waterlogging load
  as dry shapes.

## Audio

`src/audio` (platform independent) has two parts:
- `SoundBank` synthesizes every sound from DSP recipes: filtered noise grains per material,
  damped resonators, and FM tones. The sounds are therefore original, need no disk space, and
  are deterministic per platform.
- `Mixer` renders interleaved stereo for sokol_audio's stream callback. Requests from the main
  thread go into a queue that the audio thread drains with `try_lock`, so the audio thread
  never blocks. Voices are stolen when all 32 are busy. Gains are computed once per block
  rather than per sample.

## Circuits

`game/circuits.cpp` defines which blocks emit power into which neighbours, and the rules for
strong and weak powering of solid blocks. The file header documents the full rule set.

- Wire strength is recomputed immediately on neighbour updates. This is bounded, because
  strength strictly decreases along a wire.
- Torches, lamps (turning off), relays, watchers, buttons, plates and pistons act through
  scheduled ticks.
- All updates go through a FIFO work queue rather than recursion.

## Containers and automation

`game/containers.cpp` holds the item-moving logic: kilns, hoppers and dispensing. It reaches
the world only through `World` and the `BlockBehaviors` hooks (`containerSignal`,
`onDispense`, `containerChanged`), so it runs headless in tests.
- Hoppers are processed in position order, so automation is deterministic.
- Any first access to a generated chest rolls its loot, whether the player or a hopper opens it.

## Memory management

- Uniform sections (all air, all stone) cost nothing. Mixed sections are 8 KiB plus light
  (4 KiB, shared when uniform).
- Copy-on-write `shared_ptr` sections let mesh and light jobs snapshot without locks or copies,
  unless a write actually happens.
- `core/budget.h` adapts to memory pressure once per second. It lowers the effective render
  distance and the clean-chunk cache budget when mesh VRAM or process memory exceed their
  budgets, and raises them again with hysteresis.
- Budgets are in `MemoryBudget`. Current limit: the clean-chunk LRU (96 MiB default). Mesh and
  texture budgets come with the renderer.
- Measured resident cost: ~42 KiB per generated chunk (see PERFORMANCE.md).

## Threading

- **Main thread:** input, simulation tick (20 Hz fixed step), world update, GPU submission (sokol
  requires it).
- **Workers:** `hardware_concurrency - 1`. They run generation, lighting, record encoding for
  saves, and meshing (next).
- Main-thread result delivery is time-budgeted (`pumpMain(budgetMs)`) so a burst of finished
  chunks cannot cause a frame spike.

## Rendering

- Per 16³ section mesh with face culling against neighbours. Greedy merging of coplanar faces
  that have identical texture, tint and flat light/AO. Merged quads tile via REPEAT addressing.
- The vertex is 12 bytes packed (`render/mesher.h`): position in 1/16 units, face, AO, UV,
  texture layer, sky/block light, and RGB tint.
- One immutable GPU buffer per non-empty section holds the three layers back to back. Only dirty
  sections are re-meshed, so a block edit touches 1–3 sections. Edge neighbours are re-meshed
  too, because their smooth light samples across the border.
- Index buffer: one shared quad index buffer, no per-mesh indices.
- Three passes: opaque (front-to-back), cutout (alpha test), translucent (back-to-front by
  section).
- Frustum culling per section AABB. A cave-culling visibility graph per section (which faces
  connect through air) cuts underground overdraw.
- Reversed-Z infinite projection. A single 2D array texture stores 16×16 tiles with no bleeding
  and nearest sampling.
- Shaders are hand-written MSL and HLSL in `src/app/shaders.h`, with identical maths.
- UI: one transient vertex buffer per frame, one draw call.

## Multiplayer-ready architecture (protocol foundation only)
Voxcraft is single-player. There is no transport, server loop, interpolation or client
prediction, and multiplayer is not claimed. What exists is the wire format for an authoritative
server (`src/net/protocol.h`), built and tested now so game state can be designed around it:
- **Framing:** `[length varint][type u8][payload]`. `FrameReader` reassembles fragmented streams
  and rejects oversized (> 1 MiB), unknown or malformed frames without crashing. Every read is
  bounds-checked, and the reader is fuzzed with 2,000 random and mutated streams. Client floats
  are rejected when non-finite.
- **Chunks travel as their sparse save record.** The client regenerates terrain from `WorldInfo`
  (seed, generator version and settings), which deterministic generation makes exact. An
  unmodified chunk costs 13 bytes against 128 KiB raw, and 20 edits cost 63 bytes.
- **Names, not ids:** block states and entity types are interned in a per-session `StringTable`
  and announced with `DefineString` the first time. This keeps clients independent of registry
  order across builds, like the save format.
- **Entities:** positions quantized to 1/32 block, angles to 1.4°; the server is authoritative
  and clients send `PlayerInput` (sequence-numbered for future reconciliation).

The intended split: World, block behaviours, creatures and inventories on the server; rendering,
audio and UI on the client. The single-player game already funnels block edits through
`World::setBlock` and creature state through `MobSystem`, which are the points a server would
broadcast from.

## Profiling
`core/profiler.h` keeps relaxed-atomic counters and microsecond timers (generation, lighting,
meshing, record load, save). The F3 overlay adds samples taken once per second:
- CPU use of the whole process (`processCpuSeconds`: getrusage / GetProcessTimes).
- Heap allocations per second (counting `operator new` in `src/app/alloc_count.cpp`).
- GPU frame time (Metal command-buffer timestamps via a hook in `sokol_impl.m`; "n/a" on D3D11).
- World size on disk (measured on a worker every 10 s while the overlay is open).
- Mesh and texture VRAM, draw calls, triangles, chunk and job queue states, light-update counters.

`--smoke` prints the same numbers, which allows a scripted check without screenshots.

## Platform abstraction

- sokol picks Metal or D3D11 at compile time.
- Paths go through `userDataDir()`: Application Support (macOS), `%APPDATA%` (Windows), XDG
  elsewhere.
- UTF-8 paths are handled through `pathFromUtf8()`.
- High-DPI comes from sokol's framebuffer vs window size.
