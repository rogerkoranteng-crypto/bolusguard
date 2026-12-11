#include "wire.h"

#include <cstring>

namespace bg {

namespace {

struct CrcTable {
    uint32_t v[256];
    constexpr CrcTable() : v{} {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            v[i] = c;
        }
    }
};
constexpr CrcTable kCrc;

bool cmd_fields_ok(const CommandMsg& m) {
    if (m.kind < static_cast<uint8_t>(CmdKind::Bolus) || m.kind > static_cast<uint8_t>(CmdKind::Resume))
        return false;
    if (m.source > static_cast<uint8_t>(BolusSource::Calculator)) return false;
    if (m.reserved != 0) return false;
    // Physical sanity, far wider than any clinical limit: those live in the policy.
    if (m.amount_cu < 0 || m.amount_cu > 100000) return false;
    if (m.carbs_g < kCarbsUncountedMeal || m.carbs_g > 1000) return false;
    if (m.bg_mgdl != -1 && (m.bg_mgdl < 10 || m.bg_mgdl > 1000)) return false;
    if (m.declared_iob_cu < -1 || m.declared_iob_cu > 100000) return false;
    if (m.bg_time_ms < -1) return false;
    if (m.issued_wall_ms < 0) return false;
    const auto kind = static_cast<CmdKind>(m.kind);
    if (kind == CmdKind::Bolus && m.source == static_cast<uint8_t>(BolusSource::None)) return false;
    if (kind != CmdKind::Bolus && m.source != static_cast<uint8_t>(BolusSource::None)) return false;
    return true;
}

}  // namespace

const char* wire_error_name(WireError e) {
    switch (e) {
        case WireError::Ok: return "ok";
        case WireError::TooShort: return "shorter than a header";
        case WireError::BadLength: return "length does not match type";
        case WireError::BadVersion: return "unknown wire version";
        case WireError::BadCrc: return "checksum mismatch";
        case WireError::UnknownType: return "unknown message type";
        case WireError::BadField: return "field out of range";
    }
    return "?";
}

uint32_t crc32(const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) c = kCrc.v[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

size_t expected_size(uint16_t type) {
    switch (type) {
        case MT_HELLO: return sizeof(HelloMsg);
        case MT_COMMAND: return sizeof(CommandMsg);
        case MT_HEARTBEAT: return sizeof(HeartbeatMsg);
        case MT_CGM: return sizeof(CgmMsg);
        case MT_QUERY: return sizeof(QueryMsg);
        case MT_STATS: return sizeof(QueryMsg);
        case MT_ACK: return sizeof(AckMsg);
        default: return 0;
    }
}

void seal(MsgHeader& h, uint16_t type, uint32_t seq, size_t total_len) {
    h.type = type;
    h.version = kWireVersion;
    h.length = static_cast<uint32_t>(total_len);
    h.seq = seq;
    h.crc = 0;
    h.crc = crc32(&h, total_len);
}

WireError validate(const void* buf, size_t len, uint16_t* type_out) {
    if (len < sizeof(MsgHeader)) return WireError::TooShort;
    MsgHeader h;
    std::memcpy(&h, buf, sizeof h);
    if (type_out) *type_out = h.type;
    const size_t want = expected_size(h.type);
    if (want == 0) return WireError::UnknownType;
    if (h.version != kWireVersion) return WireError::BadVersion;
    if (h.length != want || len != want) return WireError::BadLength;

    alignas(8) unsigned char copy[64];
    static_assert(sizeof(CommandMsg) <= sizeof(copy), "copy buffer");
    std::memcpy(copy, buf, want);
    MsgHeader* ch = reinterpret_cast<MsgHeader*>(copy);
    const uint32_t got = ch->crc;
    ch->crc = 0;
    if (crc32(copy, want) != got) return WireError::BadCrc;

    if (h.type == MT_COMMAND) {
        CommandMsg m;
        std::memcpy(&m, buf, sizeof m);
        if (!cmd_fields_ok(m)) return WireError::BadField;
    } else if (h.type == MT_CGM) {
        CgmMsg m;
        std::memcpy(&m, buf, sizeof m);
        if (m.mgdl < 10 || m.mgdl > 1000 || m.sample_ms < 0 || m.flags != 0) return WireError::BadField;
    } else if (h.type == MT_QUERY) {
        QueryMsg m;
        std::memcpy(&m, buf, sizeof m);
        if (m.max_events > 1024) return WireError::BadField;
    }
    return WireError::Ok;
}

}  // namespace bg
