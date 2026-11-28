// Network protocol foundation: framing, round trips, fragmentation, fuzzing, bandwidth.
#include "testing.h"
#include "net/protocol.h"
#include "world/world.h"

using namespace vx;
using namespace vx::net;
using vxtest::blocks;

TEST(net_messages_round_trip_through_fragmented_stream) {
    std::vector<u8> wire;
    WorldInfo wi; wi.seed = 0xDEADBEEFCAFEull; wi.genVersion = 5; wi.preset = "default"; wi.dimension = "hollow"; wi.terrainScale = 1.5f; wi.genFlags = 0x0B; wi.tick = 123456789; wi.dayTime = 6000;
    encode(Hello{PROTOCOL_VERSION, "wanderer"}, wire);
    encode(wi, wire);
    encode(BlockUpdate{-123456, 64, 98765, 7}, wire);
    encode(EntityState{42, 3, {10.53f, 70.0f, -5.97f}, 1.0f, -0.5f, 5}, wire);
    encode(EntityRemove{42}, wire);
    encode(PlayerInput{9, 1, -1, 0x5, 3.1f, -0.2f}, wire);
    encode(Chat{"hello there"}, wire);
    encode(ChunkData{-7, 12, {1, 2, 3, 4, 5}}, wire);
    // deliver one byte at a time: every message must come out intact and in order
    FrameReader fr; std::vector<Message> got;
    for (u8 b : wire) { fr.feed(&b, 1); while (auto m = fr.next()) got.push_back(*m); }
    CHECK(!fr.failed());
    REQUIRE(got.size() == 8);
    CHECK_EQ(std::get<Hello>(got[0]).name, std::string("wanderer"));
    const WorldInfo& w2 = std::get<WorldInfo>(got[1]);
    CHECK(w2.seed == wi.seed && w2.genVersion == 5 && w2.dimension == "hollow" && w2.terrainScale == 1.5f && w2.genFlags == 0x0B && w2.tick == wi.tick && w2.dayTime == 6000);
    const BlockUpdate& bu = std::get<BlockUpdate>(got[2]);
    CHECK(bu.x == -123456 && bu.y == 64 && bu.z == 98765 && bu.state == 7);
    const EntityState& es = std::get<EntityState>(got[3]);
    CHECK(es.id == 42 && es.type == 3 && es.flags == 5);
    CHECK(std::fabs(es.pos.x - 10.53f) <= 1.0f / 64 && std::fabs(es.pos.z + 5.97f) <= 1.0f / 64);   // 1/32-block quantization
    CHECK(std::fabs(std::remainder(es.yaw - 1.0f, 2 * PI)) < 0.03f);
    CHECK_EQ(std::get<EntityRemove>(got[4]).id, 42u);
    CHECK(std::get<PlayerInput>(got[5]).strafe == -1 && std::get<PlayerInput>(got[5]).buttons == 0x5);
    CHECK_EQ(std::get<Chat>(got[6]).text, std::string("hello there"));
    CHECK(std::get<ChunkData>(got[7]).record == (std::vector<u8>{1, 2, 3, 4, 5}));
}

TEST(net_string_table_defines_names_once) {
    std::vector<u8> wire; StringTable tx, rx;
    u32 a = tx.intern("stone", wire), b = tx.intern("oak_slab[type=1,waterlogged=1]", wire), a2 = tx.intern("stone", wire);
    CHECK(a == a2 && a != b && a != 0);
    encode(BlockUpdate{1, 2, 3, b}, wire);
    FrameReader fr; fr.feed(wire.data(), wire.size());
    int defs = 0; u32 resolvedState = 0;
    while (auto m = fr.next()) {
        if (auto* d = std::get_if<DefineString>(&*m)) { rx.define(*d); defs++; }
        if (auto* u = std::get_if<BlockUpdate>(&*m)) resolvedState = u->state;
    }
    CHECK_EQ(defs, 2);   // "stone" sent once even though interned twice
    REQUIRE(rx.resolve(resolvedState));
    CHECK_EQ(*rx.resolve(resolvedState), std::string("oak_slab[type=1,waterlogged=1]"));
    CHECK(blocks().parseState(*rx.resolve(resolvedState)) != AIR);   // names map back to registry states
}

TEST(net_malformed_and_fuzzed_input_never_crashes) {
    // oversized frame
    { FrameReader fr; ByteWriter bw; bw.var(MAX_FRAME + 1); fr.feed(bw.buf.data(), bw.size()); CHECK(!fr.next()); CHECK(fr.failed()); }
    // unknown type
    { FrameReader fr; u8 f[] = {2, 99, 0}; fr.feed(f, 3); CHECK(!fr.next()); CHECK(fr.failed()); }
    // trailing garbage inside a frame
    { std::vector<u8> w; encode(EntityRemove{5}, w); w[0]++; w.push_back(0); FrameReader fr; fr.feed(w.data(), w.size()); CHECK(!fr.next()); CHECK(fr.failed()); }
    // non-finite client floats are rejected
    { std::vector<u8> w; encode(PlayerInput{1, 0, 0, 0, std::nanf(""), 0}, w); FrameReader fr; fr.feed(w.data(), w.size()); CHECK(!fr.next()); CHECK(fr.failed()); }
    // random bytes and random mutations of valid streams: decoding terminates without crashing
    Rng rng(1234);
    std::vector<u8> valid;
    for (int i = 0; i < 20; i++) encode(EntityState{(u32)i, 1, {(float)i, 64, (float)-i}, 0, 0, 0}, valid);
    encode(Chat{"x"}, valid);
    int decodedTotal = 0;
    for (int trial = 0; trial < 2000; trial++) {
        std::vector<u8> buf = trial % 2 ? valid : std::vector<u8>((size_t)(64 + rng.range(512)));
        if (trial % 2) { for (int k = 0; k < 1 + rng.range(6); k++) buf[(size_t)rng.range((int)buf.size())] = (u8)rng.nextU32(); }
        else for (auto& b : buf) b = (u8)rng.nextU32();
        FrameReader fr;
        size_t off = 0;
        while (off < buf.size()) { size_t n = std::min(buf.size() - off, (size_t)(1 + rng.range(40))); fr.feed(buf.data() + off, n); off += n; while (fr.next()) decodedTotal++; }
    }
    CHECK(decodedTotal > 0);   // mutated streams still yield their intact prefix
}

TEST(net_unmodified_chunks_are_nearly_free_on_the_wire) {
    // a client regenerates terrain from WorldInfo; chunks only carry their sparse record
    auto dir = vxtest::tempDir("net_chunks");
    JobSystem jobs(2);
    World w(blocks(), jobs, vxtest::testItems());
    WorldMeta m; m.gen.seed = 99; std::string err; REQUIRE(w.create(dir, m, &err));
    ChunkPtr c = w.loadChunkSync({0, 0});
    std::vector<u8> unmodified, modified;
    encode(ChunkData{0, 0, encodeChunkRecord(*c, blocks(), w.items, 0)}, unmodified);
    for (int i = 0; i < 20; i++) w.setBlock({i % 16, 120 + i / 16, 3}, blocks().stateOf("bricks"));
    encode(ChunkData{0, 0, encodeChunkRecord(*c, blocks(), w.items, 0)}, modified);
    size_t full = (size_t)16 * 16 * WORLD_H * sizeof(BlockState);
    printf("    chunk on the wire: unmodified %zu B, 20 edits %zu B, raw chunk %zu B\n", unmodified.size(), modified.size(), full);
    CHECK(unmodified.size() < 16);
    CHECK(modified.size() < 128);
    // the receiver reproduces the server's chunk exactly
    FrameReader fr; fr.feed(modified.data(), modified.size());
    auto msg = fr.next(); REQUIRE(msg);
    const ChunkData& cd = std::get<ChunkData>(*msg);
    Chunk client({cd.cx, cd.cz}); w.generator().generate(client);
    REQUIRE(decodeChunkRecord(cd.record.data(), cd.record.size(), client, blocks(), w.items, 0));
    int diff = 0;
    for (int y = 0; y < WORLD_H; y++) for (int z = 0; z < 16; z++) for (int x = 0; x < 16; x++) if (client.get(x, y, z) != c->get(x, y, z)) diff++;
    CHECK_EQ(diff, 0);
}
