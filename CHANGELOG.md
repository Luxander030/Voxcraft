# Changelog

## Unreleased

### Developer runs
- `--smoke` runs keep their worlds in `<user data>/Voxcraft/smoke-saves`, so scripted test worlds
  never clutter the player's world list.

### Insight and imbuing
- New progression: insight (experience) from mining ores (more for rarer ores), from defeating
  creatures (more for hostile ones) and from fishing. Levels show on a thin bar above the hotbar.
  Insight is lost on death.
- New block: the imbuing altar (azurite, glimmer dust, a bookshelf and slate cobble). Put a tool,
  weapon or armor piece and glimmer dust in it to see three offers. Offers stay the same until you
  imbue something, and glowcrystals around the altar (up to 12) unlock stronger ones. Imbuing
  spends 1-3 levels and the same amount of dust.
- Imbuements: Swift (faster mining), Enduring (less wear), Keen (more melee damage), Warding (more
  armor protection), Bountiful (extra ore drops). Tooltips list them, and imbued items shimmer in
  slots.
- Saves: stacks carry imbuements through a backward-compatible encoding. player.dat v5 stores
  insight and the offer seed; older files load with insight at zero.
- Tests: `imbue_levels_pack_into_the_stack_and_describe`,
  `imbue_offers_are_deterministic_applicable_and_scale_with_power`, `imbue_effects_and_insight_curve`,
  `imbue_persists_in_containers_and_old_records_still_load`.

### Save corruption fallback for world.json and player.dat
- Every save keeps the previous generation of `world.json` and `player.dat` as `.prev`. `player.dat`
  gets a CRC-32 trailer. A damaged or unparsable current file falls back to the previous save
  instead of making the world impossible to open; the damaged file is kept as `.corrupt`. Older
  files without the trailer load unchanged.
- Test: `storage_meta_and_player_fall_back_to_previous_generation`.

### Dependency audit
- `tools/audit_deps.py` (run in CI) pins every vendored file by SHA-256, checks licences, and flags
  unexpected files and libraries nothing includes. It found stb_image vendored but unused, so
  stb_image was removed.

### Sanitizer sweep
- The full test suite runs clean under AddressSanitizer + UndefinedBehaviorSanitizer and under
  ThreadSanitizer (no data races in the job system, streaming, lighting or async saves). One
  use-after-free in the breeding test was fixed. Instructions are in CONTRIBUTING.md.

### Network protocol foundation (not multiplayer)
- New `src/net/protocol`: versioned message framing with stream reassembly, a per-session string
  table for block and entity names, and messages for handshake, world info, chunk data, block
  updates, entity state/removal, player input and chat. Malformed input fails cleanly and is
  fuzz-tested.
- Chunks are sent as their sparse save records on top of deterministic regeneration: an
  unmodified chunk is 13 bytes on the wire against 128 KiB raw.
- No transport or server exists yet; the game remains single-player.
- Tests: `net_messages_round_trip_through_fragmented_stream`, `net_string_table_defines_names_once`,
  `net_malformed_and_fuzzed_input_never_crashes`, `net_unmodified_chunks_are_nearly_free_on_the_wire`.

### Profiling and allocation diet
- F3 overlay: GPU frame time (Metal timestamps; "n/a" on D3D11), process CPU %, heap allocations per
  second, world size on disk, texture VRAM, average record load time and light-update counters. The
  smoke run prints the same values.
- Heap allocations in a settled scene fell from 87,191/s to 3,328/s (−96%). The occlusion traversal
  used a per-frame hash set; it now reuses a dense bitset and queue.
- Fixed a data race: the audio thread read the listener position even when it had not acquired
  the lock. It now keeps the last position it read safely.

### Local light updates
- Placing or removing a light source, or a block that blocks light, now relights only the box
  within 15 blocks of the edit instead of the 3×3 chunks around it: 1.4 ms instead of 6.2 ms of
  worker time per edit. Edits made while a relight is running are batched (245 edits → 13 jobs in
  the test). Lamps on circuit clocks and pistons benefit most.
- The light solver now works on any box (`computeLightRegion`). Whole chunks use the same code with
  a compile-time region size, at the same speed as before (interleaved A/B benchmark). Pinned light
  output is unchanged.
- `voxbench` reports the relight cost of one edit (box vs. 3×3 chunks) and creature collision cost.
- Test: `lighting_local_updates_match_full_recompute` (bit-for-bit equal to full recomputation,
  heightmaps included).

### Entity collision
- Creatures no longer stand inside each other: overlapping creatures push apart, and creatures and
  the player jostle each other (the player half as much; not in creative). The push is soft and
  proportional to the overlap. Pairs come from a 2-block spatial hash; `voxbench` reports
  0.007 ms per tick for 200 creatures (0.08 ms when packed into a 6×6 pen).
- Test: `mobs_entity_collision_pushes_creatures_apart_and_jostles_player`.

### Waterlogging
- Slabs, stairs, fences, glass panes, walls, trapdoors, fence gates and ladders can hold water.
  Placing one into still water keeps the water inside it, and a water bucket fills a dry one. An
  empty bucket drains it, and breaking it leaves the water behind. Flowing water is pushed aside,
  and stacking a second slab displaces the water.
- A waterlogged shape behaves as a water source: water flows out of it, two of them renew the water
  between them, and lava next to it hardens. Flowing water never overwrites a shape.
- Swimming, drowning and fish treat waterlogged shapes as water. The water inside renders with the
  same smooth surface as other water and joins neighbouring water seamlessly.
- Saves store block names, so worlds from before this change load unchanged (shapes are dry).
- New test `storage_generation_content_golden_all_versions`: a content-level hash of generated terrain
  for every generator version. It hashes block names and non-default property values, so it is
  immune to state-id renumbering. It confirms that generation is unchanged by this release.
- Tests: `waterlog_registry_states_and_names`, `waterlog_placing_into_still_water_holds_it`,
  `waterlog_shape_is_a_source_that_flows_out_and_is_never_overwritten`, `waterlog_meets_lava_and_persists`,
  `waterlog_renders_water_inside_the_shape`.

### Neutral and aquatic creatures
- New neutral behaviour class. Bristlebacks (stocky tusked foragers, OpenSCAD model, quadruped rig)
  roam grassy ground in herds of 2-3 and ignore the player until struck. Then the struck
  creature and grown-up kin within 12 blocks charge for 20 seconds. The player's arrows count,
  sunlight or suffocation do not. Escaping beyond 32 blocks or switching to creative calms them.
  Feeding them capshrooms breeds them. Drops: venison and hide.
- New aquatic creatures: glassfins (small pale fish, new "fish" rig) swim in schools of 3-5 through
  water at least 3 blocks deep, scatter when the player comes close and never swim out of the water.
  Stranded on land they flop, and after 15 seconds they start to suffocate. They drop a silverfin.
- Aquatic creatures have their own population cap (8), so fish and land animals no longer compete
  for the passive cap.
- Animation: procedural fish layer (tail sweep scaled by speed, fin flutter, lying on its side
  out of water). `AnimInput::inWater` for creatures.
- Projectile hits tell whether the player fired them (`ProjectileHooks::hitMob` gained a
  `fromPlayer` argument).
- Tests: `mobs_neutral_ignores_player_until_provoked_then_herd_charges`,
  `mobs_aquatic_swims_stays_in_water_and_suffocates_on_land`, `mobs_aquatic_spawn_only_in_deep_water`,
  `anim_fish_tail_and_fins_move_and_flop_on_land`.

### Fishing
- Fishing rods (3 sticks and 2 shadow thread, 64 uses). Right-click casts the line; right-click
  again reels in. The bobber floats on water. After a wait of 5 to 25 seconds (twice as long under
  a roof), a fish bites: the bobber dips and splashes for 1.5 seconds. Reeling in then pulls the
  catch toward you.
- Catches: silverfin (60%) and glowgill (15%), both cookable in a kiln; junk (20%: sticks, hide,
  shadow thread); treasure (5%: azurite, gold, ember shards).
- New original textures: four fish icons, the rod, the bobber and the line. New synthesized
  "cast" sound.
- Tests: `fishing_bobber_lands_and_floats_on_the_pond`,
  `fishing_bites_come_and_go_and_only_a_timely_reel_catches`,
  `fishing_covered_water_bites_slower_and_catch_table_is_mostly_fish`.

### Creatures riding carts, trip rails
- An empty cart that is moving picks up a walking creature up to one block wide that it runs into.
  The creature rides along until the cart crosses an active trip rail or is broken. A player can't
  climb into an occupied cart, and the cart the player rides never picks anything up.
- Trip rails (6 iron, 2 sticks and a spark torch, makes 6) become active while they receive a
  circuit signal. An active trip rail drops off any rider, the player included, and stops a hopper
  cart on it from moving items.
- Creature record v4 adds an "in a cart" flag; a saved rider boards its cart again on load.
- Tests: `creatures_ride_carts_until_a_trip_rail_drops_them_off`, `trip_rail_locks_hopper_carts`.

### Hopper carts
- Hopper carts (a hopper on a cart) hold 5 slots. Every 4 ticks they pull an item from a container
  above the track, or pick up items lying on it. A hopper under the track empties them like a
  storage cart. Cart record v2 kind 2.
- Test: `hopper_carts_pull_from_containers_and_pick_up_items`.

### Storage carts
- Storage carts (a chest on a cart) carry 27 slots. Right-click one to open it. Breaking it drops
  the storage cart and spills its contents.
- Hoppers unload a storage cart on the track above them and load one passing underneath, so a
  track can run between a loading and an unloading station.
- Cart entity record v2 adds the kind and the non-empty slots (v1 records still load).
- Tests: `storage_carts_persist_contents_and_drop_them_when_broken`,
  `hoppers_unload_and_load_storage_carts`.

### Cart collisions and detector rails
- Carts bump each other: a moving cart hands its speed to the one it hits, and carts dropped on the
  same spot separate along the track.
- A cart running into a creature knocks it aside and loses some speed. Walking into a resting cart
  pushes it along the track; a fast cart shoves the player out of the way.
- Detector rails (6 iron, a pressure plate and glimmer dust, 6 rails) give a full-strength circuit
  signal while a cart is on them, so a cart can power the powered rail next to it. Like powered
  rails they only run straight or up slopes.
- Tests: `carts_collide_and_hand_over_speed`, `carts_knock_creatures_aside_and_players_push_carts`,
  `detector_rail_signals_while_a_cart_is_on_it`.

### Rails and carts
- Rails (16 from 6 iron + a stick) shape themselves from their neighbours: straight lines, curves, and
  slopes up or down one block. Slopes connect diagonally, so a rail re-checks the rails above and
  below it whenever it changes. Rails need a solid block underneath.
- Powered rails (gold, a stick and glimmer dust) boost a moving cart while powered and brake it
  while unpowered. They follow circuit signals like doors.
- Carts (5 iron, new OpenSCAD model `cart.scad`) follow the rail's centre line and keep their
  speed through curves. They speed up downhill, coast to a stop by friction, and roll off the end
  of a track.
- Right-click a rail holding a cart to place it. Right-click a cart to ride it and push with
  forward; sneak to step off. Hitting a cart three times breaks it and drops the cart item.
- Carts are saved with their chunk (entity record `cart` v1).
- Tests: `rails_connect_straight_curve_and_slope`, `carts_roll_curve_climb_and_stop`,
  `carts_slopes_and_powered_rails`, `carts_circle_a_closed_loop_without_derailing`,
  `carts_persist_with_their_chunk`.

### Animal breeding
- Feed grazers grain or puffbirds seeds (right-click) and they fall in love; hearts drift up from them. Two
  in love within 8 blocks walk to each other, and a baby is born.
- Babies are half size with a larger head and a matching smaller hitbox. They stay near grown-ups
  of their kind, drop nothing, and grow up after 10 minutes. Each feeding takes 10% off the time left.
- Parents can breed again after 5 minutes. Love mode lasts 30 seconds.
- Creature records are now version 3 (growth, love and cooldown). Versions 1 and 2 still load.
- Data-driven: `"food"` in `mobs.json`. Test: `mobs_breeding_feed_love_baby_grows_and_persists`.

### World generator v5: villages with building shapes
- New worlds use generator v5. Existing worlds keep their version and generate exactly as before.
- Cottages have a real door facing the plaza, glass-pane windows and a stepped roof: a ring of
  stairs with outer corner pieces, a smaller ring, and a slab cap.
- Half of the cottages have a fenced crop garden behind them: a gate toward the cottage, 3×3
  farmland with grain at random growth stages, and a water source in the middle.
- Plaza lamp posts are walls.
- Generated shapes are written exactly as the runtime rules would compute them from their
  neighbours, so a neighbour update never rewrites them and an untouched village chunk stays
  free of saved data. `worldgen_v5_villages_use_building_shapes_consistently` checks every
  building-shape block in three villages (644 blocks). It found one case during development:
  lamp posts next to terrain, which were then moved inside the plaza.

### Stair corners, fence gates and walls
- Stairs form inner and outer corners from their neighbours (a `shape` state property refreshed
  by neighbour updates, like fence connections). Stairs saved before this change load as straight
  stairs and update when a neighbour changes.
- Fence gates (oak, birch, pine): join fences along their axis and open with right-click or a
  signal. An open gate has no collision, and creatures path through it.
- Walls (cobblestone, mossy cobblestone, stone brick, slate, brick): thick posts, with the post
  dropped on straight runs. They join walls, gates and solid blocks and are 1.5 blocks tall for
  collision.
- Tests: `building_stair_corners_inner_and_outer`, `building_gates_and_walls`.

### Building shapes
- 9 slabs, 8 stairs, 3 fences, glass panes, oak and iron doors, and oak trapdoors, with recipes.
  Two slabs of the same kind stack into a double slab. Stairs and trapdoors take the upper half
  when placed against a ceiling or the upper half of a wall. Stairs rise away from the player.
  Fences and panes connect to each other and to solid walls (panes also connect to glass).
  A second door beside the first mirrors its hinge to form a double door.
- Doors and trapdoors open with right-click (both door halves together). Iron doors open only
  with a circuit signal, and any door or trapdoor follows a signal. Breaking either door half
  removes the other, and only one door item drops. A double slab drops two slabs.
- **Engine:** each state's visual and collision boxes are precomputed once at load, and
  connections are block-state properties refreshed by neighbour updates. Meshing, collision
  and saves therefore never look at neighbours. The mesher skips boundary faces against opaque
  neighbours and lights them from the cell they face.
- **Physics:** collision now uses exact box sweeps (full cubes plus shape boxes). The player steps
  up ledges of up to 0.6 blocks (slabs, stairs) without jumping. Fences are 1.5 blocks tall for
  collision and cannot be jumped.
- **Picking:** rays hit the actual boxes, so you can aim through an open doorway, and they return
  the hit point (used to choose slab and stair halves).
- Flat worlds no longer draw distant-terrain LOD, which sampled the default terrain height.
- Creature pathfinding walks through open doors and trapdoors, treats closed ones as walls, and
  never plans to stand on fences or panes.
- `--menu build` smoke scene. Tests: `building_*` (8).

### Third-person camera and player model
- V (remappable as "Camera view") cycles first person, behind the player and facing the player.
  The camera pulls in when a solid block is in the way. Grass, flowers and torches do not block it.
- The wanderer, an original player character (OpenSCAD `wanderer.scad`, 5 new 16×16 textures),
  is shown in third person. Animations: idle, walk/sprint (stride scales with speed), sneak lean,
  jump/fall, swim, climb, swing on attack/dig/use, arm raised while eating or drawing a bow, hurt
  flash, and death. The held item is shown in the right hand.
- `--view 0|1|2` starts in a given view (smoke testing).
- **Fix:** creature animation signs were inverted. Arm attacks swung backwards, grazers raised
  their heads to graze, puffbirds pecked upward, and head-look tilted the wrong way. A sign convention
  is now documented in `animations.json`, and `anim_directions_attack_forward_head_look_up` pins it.
- **Fix:** creature faces were drawn for a 16-pixel-wide face, but head boxes only sample their
  top-left w×h pixels. Settlers and gloomlings showed one off-centre eye, and most mouths were cut
  off. `face()` now takes the head size and places the eyes and mouth symmetrically inside it.

### Fixed: a failed final save no longer discards the session (data integrity)
- **Bug:** quitting to the title screen, closing the window or travelling through a rift closed the
  world even when its save failed (disk full, read-only folder). Every unsaved change was lost, and
  the only sign was a log line.
- **Fix:** the world stays open when the save fails. Travel is cancelled, quit-to-title stays in the
  game, closing the window is cancelled, and a status message shows the error. F5 also reports
  failures. Verified by running the game with a read-only save folder.

### Fixed: scheduled ticks fired early after chunk-cache reuse
- **Bug:** a chunk restored from the disk record resumed its pending ticks with their remaining
  delay, but a chunk reused from the clean-chunk cache fired all overdue ticks at once. Circuit and
  fluid timing depended on whether the chunk happened to be cached.
- **Fix:** cached chunks record their unload tick, and their ticks are shifted on reuse, matching
  the disk path.
- **Test:** `scheduled_ticks_frozen_while_unloaded_cache_or_disk` checks both paths. It fails
  without the fix.

### Fixed: stale autosave could overwrite a newer save (data integrity)
- **Bug:** a background autosave that reached the disk after a later synchronous save (for example,
  saving on quit) wrote its older chunk data and player state over the newer save.
- **Fix:** saves are sequence-numbered, and a commit older than the last committed save is skipped.
  Its records are still pending, so the newer save already included them.
- **Test:** `storage_stale_async_save_never_overwrites_newer_data` holds an autosave back until a
  newer save has finished. It fails without the fix.

### Fixed: entities lost through the chunk cache (data integrity)
- **Bug:** a chunk unloaded into the clean-chunk cache and then reused lost its dropped items and
  creatures, and the next save also removed them from the chunk's record.
- **Fix:** cached chunks now keep their entities and return them when reused.
- **Test:** `entities_survive_unload_into_cache_and_back` reproduces the bug.
- **Stress test:** `persistence_stress_random_edits_unloads_saves_reopens` runs several hundred
  random edits, chests, dropped items, unloads (cache on and off), saves and reopens, and checks
  everything against an independent model. It fails if this bug is reintroduced.

### Controls and accessibility
- Key remapping, invert mouse, toggle sneak and sprint, and sound subtitles.
- Settler and cinderwisp call sounds.

### Generator v4: biome variety
- Mossy boulders, lily pads (placed on water, pop off without it), capshrooms, ice spires and
  flower meadows.

### Lighting performance
- About 33% faster chunk lighting with identical output (pinned by a test).

### Distant terrain
- A level-of-detail horizon beyond the render distance (settings toggle) and a `--menu vista`
  smoke view.

### Smooth fluids
- Water and lava surfaces slope between levels (per-corner heights).

### Memory pressure
- An adaptive budget policy lowers the render distance and chunk cache under memory pressure,
  then recovers. The debug overlay shows the budget state. Physical memory is queried on every
  platform.

### Settlers and trading
- Settlers populate villages the first time a player comes near, and stay near home.
- A trade screen with deterministic offers that use copper ingots. Mob records (v2) store each
  settler's home and seed.

### Optimization
- Occlusion culling with a section connectivity graph (F6 toggles it). Underground scenes draw
  about 99% fewer triangles.
- LRU bound on the region-file cache.
- Smoke runs only bring the window to the front when a screenshot is requested.

### Farming, armor and bedrolls
- Hoes, farmland with moisture, grain growth stages, seeds and bread.
- Twelve armor pieces with inventory slots, damage reduction, durability and an armor bar.
- Bedrolls skip the night and set the spawn point.
- Growth-stage texture variants (`<name>_0` → `<name>_<age>`). The asset packer now rebuilds
  when its own rules change.

### Generator v3: villages
- Villages with a plaza, well, lamp posts, furnished cottages and paths. New worlds only; v1 and
  v2 worlds are unchanged.
- `/locate village`.

### Sky and weather
- Sun, moon, stars and clouds.
- Rain and snow with persistent timers, overcast lighting, a rain sound and the `/weather`
  command.

### Ranged combat and the cinderwisp
- Projectiles (arrows, ember bolts), a bow with draw strength, and arrow recipes. Dispensers
  shoot arrows.
- Cinderwisp: a flying, ranged creature of the Hollow. Creature spawning is now restricted per
  dimension.
- Per-dimension ambient light in the terrain shader (Metal and HLSL).

### Circuits: automation
- Sticky pistons, comparators, hoppers, droppers and dispensers, plus recipes for every circuit
  block. New container screen layouts.
- Containers module (headless, tested). Kilns now tick through it.

### Dimensions
- The Hollow: a cavern dimension with a lava sea, new blocks (hollowrock, ember ore, ash soil,
  glowcaps) and items (ember shard, ember striker).
- Rift gates: light a closed slate frame with an ember striker. Travel uses 1:8 coordinates and
  arrival gates are found or built. Each dimension saves in its own folder.

### Generator v2: structures
- New worlds get watchtowers, buried caches and desert wells. Existing worlds keep generator v1
  unchanged.
- Structure loot is rolled lazily and deterministically when a chest is first opened, so
  structures add no storage.

### Phase 10: packaging and CI
- `vxshadercheck` compiles every HLSL shader with the D3D compiler in Windows CI.
- `tools/package.py` builds self-contained zips. CI validates assets, then packages and uploads
  the builds for all three platforms.

### Phase 9: particles
- Particle system: debris, puffs, flames and smoke, splashes. Particles are billboards in the
  entity pass.
- Eight-stage crack overlay. The block outline now follows the block's shape.
- The smoke-test script keeps control when focus changes during window activation, and
  `--menu pause` captures the pause menu.

### Phase 9: audio
- Procedural original sound bank and software mixer (positional, six categories, voice
  stealing), with generative ambient music and cave ambience.
- Sound hooks across gameplay and UI. Volume settings take effect immediately.

### Phase 9: menus
- Title screen and world list: play, create, and delete (moved to `saves/.trash`, so it can be
  recovered). World creation takes a name, seed, game mode and world type.
- Settings: render distance, FOV, mouse sensitivity, GUI scale and six volume categories, saved
  in `options.json`. Pause menu.
- Chat and commands.
- The app now switches between worlds: one-time GPU setup, per-world sessions, and a renderer
  epoch so stale mesh jobs from a closed world are dropped.
- Font descenders.

### Creatures
- OpenSCAD box-model pipeline, plus four original creature models and their skins.
- Animation system: bone hierarchy, keyframed clips, crossfades, state machine, procedural
  layers and distance-based LOD.
- AI: wandering, panicking, chasing, melee, deterministic A* pathfinding, spawning with caps,
  despawning, daylight burning. Creatures persist with their chunk.
- Melee combat, loot (venison, fowl, feathers, hide, shadow thread, flint), cooked foods.
- Entity render pass (CPU-skinned boxes, transient buffer, one draw call). Dropped items are now
  visible.
- Fix: flat worlds spawned the player at sea level, high above the ground.

### Phase 8: circuits
- Glimmer circuits: levers, buttons, pressure plates, wire, inverting spark torches, lamps,
  relays with 4 delays, watchers and pistons.
- Updates go through an iterative FIFO queue. Timing is verified by tests, including a torch
  clock that resumes tick-for-tick after a save and reload.
- Lit texture variants for lamps and kilns (`_off` → `_on`).

### Phase 7: block updates
- Fluid flow (water and lava) on scheduled ticks: levels, falling columns, renewable water, lava
  hardening into slate or cobblestone. Deterministic, and resumes identically after a reload.
- Falling sand and gravel, unsupported plants breaking, turf spreading and decaying, saplings
  growing.
- Buckets.
- Scheduled ticks run in a platform-independent total order.

### Phase 5–6: survival gameplay
- Item registry with block items, materials, tiered tools, food and fuel, plus original item textures.
- Inventory with stacking and container click semantics, crafting (2×2, 3×3, tags, mirroring),
  kiln smelting, chests.
- Survival rules: break time by hardness and tool, harvest tiers, durability, health, hunger,
  regeneration, fall damage, drowning, lava, death, respawn.
- Dropped item entities with physics, merging, pickup and per-chunk persistence.
- Screens: inventory, workbench, chest, kiln, creative palette, death; HUD hearts, hunger and air.

### Phases 1–2: playable renderer
- Window, input and GPU through sokol (Metal / D3D11), with hand-written MSL and HLSL shaders.
- Original procedural block textures, plus an asset packer with validation, deduplication and
  incremental rebuilds.
- Section mesher: culling, greedy merging, smooth light, AO, plants, fluids and small shapes.
  It re-meshes only dirty sections, on worker threads.
- Opaque, cutout and translucent passes; reversed-Z; frustum culling; fog; day/night cycle.
- Player physics: walk, sprint, sneak edge guard, jump, fly, swim, climb, exact collision.
- Raycast targeting with break, place and pick. The player's state is saved with the world.
- Original bitmap font, HUD, hotbar with block icons, block outline, F3 debug overlay.
- `--smoke` scripted run and `--screenshot`, which captures only the game window.

### Engine core
- Engine core:
  - Types and math, logging, binary I/O, CRC32, LZ4, atomic and durable file writes, JSON.
  - Job system with dynamic priorities.
  - Deterministic noise and profiler counters.
- World:
  - Data-driven block registry with flattened states.
  - Chunks with uniform/copy-on-write sections and exact modification tracking.
  - Deterministic generator v1.
  - Snapshot-based lighting, plus streaming with hysteresis and an LRU cache.
- Storage:
  - Sparse chunk records in region files.
  - Journaled multi-file atomic saves with crash recovery.
  - Corrupt-region quarantine.
  - Full→sparse migration and baseline cleanup (`vxworld`).
- Tests: storage Tests A–F plus streaming, lighting, corruption and migration tests.
  `voxbench` benchmarks.
- Docs: the full set required by the project brief.
