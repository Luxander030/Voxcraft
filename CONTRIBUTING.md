# Contributing

## Code
- C++20. Use the `vx::` namespace and 4-space indent. Keep headers small, and put a comment at
  the top of each file explaining *why* the module is shaped the way it is.
- No exceptions on hot paths. Report errors through `bool` + `std::string* err`.
- Do not allocate per block or per frame on hot paths. Reuse buffers.
- Do not touch the filesystem or sleep on the main thread.
- World-generation code must stay deterministic. No `std::rand`, no unordered-container
  iteration order, no transcendental math (`sin`, `exp`, `pow`), no globals. Any change to
  generated output needs a new generator version (the golden test enforces this).

## Data integrity
- Every gameplay block write goes through `World::setBlock` → `Chunk::set`.
- Any new persistent per-chunk data must be included in `hasPersistentData()`, in the record
  codec, and in `storage_*` tests.
- Destructive maintenance needs a dry run and a backup.

## Tests
Persistence changes must keep `persistence_stress_*` green. It is the broadest data-integrity
check and is verified to catch the chunk-cache entity-loss regression.

`./build/voxtests [filter]`. Add a `TEST(name)` next to related tests. Storage changes must keep
Tests A–F green.

## Scripted runs

`Voxcraft --world <name> --smoke <frames> [--menu <scene>] [--screenshot out.png]` runs a scripted
session, prints frame/GPU/CPU/allocation statistics and exits. Its worlds live in
`<user data>/Voxcraft/smoke-saves`, never in the player's `saves`. A screenshot run brings the
window to the front, so prefer statistics and unit tests, and capture only when a visual change
really needs checking.

## Assets
See ASSET_PIPELINE.md. Only original work is accepted. Use 16×16 for standard block and item
textures.

## Sanitizers

Run the test suite under the sanitizers before merging changes to threading, storage or memory
handling. Neither run needs extra software; Apple clang ships the runtimes:

```sh
# memory errors + undefined behaviour
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DVX_BUILD_GAME=OFF \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined" \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build-asan --target voxtests && (cd build-asan && ASAN_OPTIONS=detect_leaks=0 ./voxtests)

# data races (job system, streaming, lighting, async saves)
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DVX_BUILD_GAME=OFF \
  -DCMAKE_CXX_FLAGS="-fsanitize=thread" -DCMAKE_C_FLAGS="-fsanitize=thread" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread"
cmake --build build-tsan --target voxtests && (cd build-tsan && ./voxtests)
```

Last full run (2026-11-27): 121 tests clean under ASan+UBSan and TSan. The ASan run found one
use-after-free in a test, which kept a `Mob&` across `MobSystem::spawn()` while the vector grew.
Never hold references into `MobSystem::mobs` across `spawn()` or `tick()`.
