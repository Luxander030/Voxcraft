// Network protocol foundation (multiplayer-ready architecture, CLAUDE.md §19).
//
// NOT a multiplayer implementation: there is no transport, server loop or client prediction yet.
// This module defines the wire format an authoritative server and its clients will speak, so that
// game state can be designed around it now and tested in isolation:
//
//  - Framing: [payload length (varint)][message type (u8)][payload]. A FrameReader reassembles
//    frames from arbitrarily fragmented stream data and rejects oversized or malformed frames
//    without crashing (every read is bounds-checked; fuzzed in tests).
//  - Chunks travel as the same sparse records used on disk: the client regenerates terrain from the
//    world's generator settings and applies the record, so an unmodified chunk costs a few bytes
//    instead of a full chunk payload.
//  - Block states and entity types are names, mapped to small per-session ids with DefineString
//    messages the first time they are used (no dependence on registry order across builds).
//  - Entity positions are quantized to 1/32 block (positions are server-authoritative).
#pragma once
#include "core/common.h"
#include "core/util.h"
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>

namespace vx::net {

constexpr u16 PROTOCOL_VERSION = 1;
constexpr size_t MAX_FRAME = 1u << 20;   // 1 MiB: larger frames are rejected as malformed

enum class MsgType : u8 { Hello = 1, WorldInfo, DefineString, ChunkData, BlockUpdate, EntityState, EntityRemove, PlayerInput, Chat };

struct Hello { u16 protocol = PROTOCOL_VERSION; std::string name; };
struct WorldInfo {
    u16 protocol = PROTOCOL_VERSION;
    u64 seed = 0; u32 genVersion = 1; std::string preset = "default", dimension = "overworld";
    float terrainScale = 1.0f; u8 genFlags = 0x0F;   // caves, ores, trees, structures
    i64 tick = 0, dayTime = 0;
};
struct DefineString { u32 id = 0; std::string text; };
struct ChunkData { i32 cx = 0, cz = 0; std::vector<u8> record; };    // empty record = regenerate as-is
struct BlockUpdate { i32 x = 0; u8 y = 0; i32 z = 0; u32 state = 0; };  // state = session string id
struct EntityState {
    u32 id = 0, type = 0;                 // type = session string id
    Vec3 pos; float yaw = 0, pitch = 0; u8 flags = 0;
};
struct EntityRemove { u32 id = 0; };
struct PlayerInput { u32 seq = 0; i8 forward = 0, strafe = 0; u8 buttons = 0; float yaw = 0, pitch = 0; };
struct Chat { std::string text; };

using Message = std::variant<Hello, WorldInfo, DefineString, ChunkData, BlockUpdate, EntityState, EntityRemove, PlayerInput, Chat>;

// Appends one framed message to `out`.
void encode(const Message& m, std::vector<u8>& out);

// Stream reassembly: feed bytes as they arrive, pop complete messages.
class FrameReader {
public:
    void feed(const u8* data, size_t n) { buf_.insert(buf_.end(), data, data + n); }
    // Returns the next message, or nullopt if more bytes are needed. On a malformed frame the
    // reader enters an error state (the connection must be closed) and returns nullopt.
    std::optional<Message> next();
    bool failed() const { return failed_; }
    const std::string& error() const { return error_; }
private:
    std::vector<u8> buf_;
    size_t pos_ = 0;
    bool failed_ = false;
    std::string error_;
};

// Per-session name table (block states, entity types). The sender interns a name and, the first
// time, emits a DefineString; the receiver records definitions and resolves ids.
class StringTable {
public:
    // Returns the id; appends a DefineString message to `out` if the name is new.
    u32 intern(const std::string& s, std::vector<u8>& out);
    void define(const DefineString& d) { if (d.id >= byId_.size()) byId_.resize(d.id + 1); byId_[d.id] = d.text; }
    const std::string* resolve(u32 id) const { return id < byId_.size() && !byId_[id].empty() ? &byId_[id] : nullptr; }
private:
    std::unordered_map<std::string, u32> ids_;
    std::vector<std::string> byId_;
};

// Position quantization (1/32 block) used by EntityState; exposed for tests.
inline i32 quantize(float v) { return (i32)std::lround(v * 32.0f); }
inline float dequantize(i32 q) { return (float)q / 32.0f; }

} // namespace vx::net
