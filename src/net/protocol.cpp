#include "net/protocol.h"

namespace vx::net {

namespace {
constexpr size_t MAX_STRING = 4096, MAX_CHAT = 256;

u8 angleByte(float a) { float t = a / (2 * PI); t -= std::floor(t); return (u8)std::lround(t * 256.0f); }   // 1.4 degree steps
float byteAngle(u8 b) { return (float)b * (2 * PI / 256.0f); }

void payload(const Message& m, ByteWriter& w) {
    std::visit([&](const auto& v) {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, Hello>) { w.u16_(v.protocol); w.str(v.name.substr(0, 64)); }
        else if constexpr (std::is_same_v<T, WorldInfo>) {
            w.u16_(v.protocol); w.u64_(v.seed); w.u32_(v.genVersion); w.str(v.preset); w.str(v.dimension);
            w.f32_(v.terrainScale); w.u8_(v.genFlags); w.svar(v.tick); w.svar(v.dayTime);
        }
        else if constexpr (std::is_same_v<T, DefineString>) { w.var(v.id); w.str(v.text); }
        else if constexpr (std::is_same_v<T, ChunkData>) { w.svar(v.cx); w.svar(v.cz); w.var(v.record.size()); w.bytes(v.record.data(), v.record.size()); }
        else if constexpr (std::is_same_v<T, BlockUpdate>) { w.svar(v.x); w.u8_(v.y); w.svar(v.z); w.var(v.state); }
        else if constexpr (std::is_same_v<T, EntityState>) {
            w.var(v.id); w.var(v.type);
            w.svar(quantize(v.pos.x)); w.svar(quantize(v.pos.y)); w.svar(quantize(v.pos.z));
            w.u8_(angleByte(v.yaw)); w.u8_(angleByte(v.pitch)); w.u8_(v.flags);
        }
        else if constexpr (std::is_same_v<T, EntityRemove>) { w.var(v.id); }
        else if constexpr (std::is_same_v<T, PlayerInput>) { w.var(v.seq); w.u8_((u8)v.forward); w.u8_((u8)v.strafe); w.u8_(v.buttons); w.f32_(v.yaw); w.f32_(v.pitch); }
        else if constexpr (std::is_same_v<T, Chat>) { w.str(v.text.substr(0, MAX_CHAT)); }
    }, m);
}

bool boundedStr(ByteReader& r, std::string& out, size_t maxLen) {
    size_t at = r.pos; u64 n = r.var();
    if (!r.ok() || n > maxLen) return false;
    r.pos = at; out = r.str();
    return r.ok();
}

std::optional<Message> parse(MsgType t, ByteReader& r) {
    switch (t) {
        case MsgType::Hello: { Hello m; m.protocol = r.u16_(); if (!boundedStr(r, m.name, 64)) return std::nullopt; return m; }
        case MsgType::WorldInfo: {
            WorldInfo m; m.protocol = r.u16_(); m.seed = r.u64_(); m.genVersion = r.u32_();
            if (!boundedStr(r, m.preset, 64) || !boundedStr(r, m.dimension, 64)) return std::nullopt;
            m.terrainScale = r.f32_(); m.genFlags = r.u8_(); m.tick = r.svar(); m.dayTime = r.svar();
            if (!(m.terrainScale > 0.0f && m.terrainScale < 100.0f)) return std::nullopt;   // also rejects NaN
            return m;
        }
        case MsgType::DefineString: { DefineString m; u64 id = r.var(); if (id > 1u << 20) return std::nullopt; m.id = (u32)id; if (!boundedStr(r, m.text, MAX_STRING)) return std::nullopt; return m; }
        case MsgType::ChunkData: {
            ChunkData m; m.cx = (i32)r.svar(); m.cz = (i32)r.svar(); u64 n = r.var();
            if (!r.ok() || n > r.remaining()) return std::nullopt;
            const u8* p = r.skip((size_t)n); if (!p) return std::nullopt;
            m.record.assign(p, p + n); return m;
        }
        case MsgType::BlockUpdate: { BlockUpdate m; m.x = (i32)r.svar(); m.y = r.u8_(); m.z = (i32)r.svar(); m.state = (u32)r.var(); return m; }
        case MsgType::EntityState: {
            EntityState m; m.id = (u32)r.var(); m.type = (u32)r.var();
            m.pos.x = dequantize((i32)r.svar()); m.pos.y = dequantize((i32)r.svar()); m.pos.z = dequantize((i32)r.svar());
            m.yaw = byteAngle(r.u8_()); m.pitch = byteAngle(r.u8_()); m.flags = r.u8_();
            return m;
        }
        case MsgType::EntityRemove: { EntityRemove m; m.id = (u32)r.var(); return m; }
        case MsgType::PlayerInput: {
            PlayerInput m; m.seq = (u32)r.var(); m.forward = (i8)r.u8_(); m.strafe = (i8)r.u8_(); m.buttons = r.u8_(); m.yaw = r.f32_(); m.pitch = r.f32_();
            if (!std::isfinite(m.yaw) || !std::isfinite(m.pitch)) return std::nullopt;   // never trust client floats
            return m;
        }
        case MsgType::Chat: { Chat m; if (!boundedStr(r, m.text, MAX_CHAT)) return std::nullopt; return m; }
    }
    return std::nullopt;
}
} // namespace

void encode(const Message& m, std::vector<u8>& out) {
    ByteWriter body; payload(m, body);
    ByteWriter frame; frame.var(body.size() + 1); frame.u8_((u8)(m.index() + 1)); frame.bytes(body.buf.data(), body.size());
    out.insert(out.end(), frame.buf.begin(), frame.buf.end());
}

std::optional<Message> FrameReader::next() {
    if (failed_) return std::nullopt;
    auto fail = [&](const char* e) { failed_ = true; error_ = e; return std::nullopt; };
    ByteReader hdr(buf_.data() + pos_, buf_.size() - pos_);
    u64 len = 0; int shift = 0; size_t used = 0;
    for (;;) {   // varint length, tolerating a partially received header
        if (used >= hdr.n) return std::nullopt;
        u8 b = hdr.p[used++];
        len |= (u64)(b & 0x7f) << shift;
        if (!(b & 0x80)) break;
        shift += 7;
        if (shift > 28) return fail("frame length varint too long");
    }
    if (len == 0) return fail("empty frame");
    if (len > MAX_FRAME) return fail("frame too large");
    if (hdr.n - used < len) return std::nullopt;   // wait for the rest
    const u8* f = hdr.p + used;
    u8 type = f[0];
    if (type < (u8)MsgType::Hello || type > (u8)MsgType::Chat) return fail("unknown message type");
    ByteReader r(f + 1, (size_t)len - 1);
    std::optional<Message> m = parse((MsgType)type, r);
    if (!m || !r.ok() || r.remaining() != 0) return fail("malformed message");
    pos_ += used + (size_t)len;
    if (pos_ > 65536 && pos_ * 2 > buf_.size()) { buf_.erase(buf_.begin(), buf_.begin() + (long)pos_); pos_ = 0; }   // compact consumed bytes
    return m;
}

u32 StringTable::intern(const std::string& s, std::vector<u8>& out) {
    auto it = ids_.find(s);
    if (it != ids_.end()) return it->second;
    u32 id = (u32)ids_.size() + 1;   // 0 is reserved for "unknown"
    ids_[s] = id;
    define({id, s});
    encode(DefineString{id, s}, out);
    return id;
}

} // namespace vx::net
