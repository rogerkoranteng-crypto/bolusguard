#include <cstring>

#include "expect.h"
#include "wire.h"

using namespace bg;

namespace {
CommandMsg good_cmd() {
    CommandMsg m;
    std::memset(&m, 0, sizeof m);
    m.issued_wall_ms = 1000;
    m.bg_time_ms = -1;
    m.session = 7;
    m.kind = static_cast<uint8_t>(CmdKind::Bolus);
    m.source = static_cast<uint8_t>(BolusSource::Manual);
    m.amount_cu = 150;
    m.carbs_g = -1;
    m.bg_mgdl = -1;
    m.declared_iob_cu = -1;
    seal(m.h, MT_COMMAND, 3, sizeof m);
    return m;
}
}  // namespace

TEST(crc32_matches_standard_check_value) {
    const char* s = "123456789";
    CHECK_EQ(crc32(s, 9), 0xCBF43926u);
}

TEST(sealed_command_validates) {
    CommandMsg m = good_cmd();
    uint16_t t = 0;
    CHECK(validate(&m, sizeof m, &t) == WireError::Ok);
    CHECK_EQ(t, MT_COMMAND);
}

TEST(any_flipped_bit_is_caught) {
    const CommandMsg base = good_cmd();
    int caught = 0, total = 0;
    for (size_t byte = 0; byte < sizeof base; ++byte)
        for (int bit = 0; bit < 8; ++bit) {
            CommandMsg m = base;
            reinterpret_cast<unsigned char*>(&m)[byte] ^= static_cast<unsigned char>(1u << bit);
            ++total;
            caught += validate(&m, sizeof m, nullptr) != WireError::Ok;
        }
    CHECK_EQ(caught, total);
}

TEST(length_version_type_and_short_buffers_rejected) {
    CommandMsg m = good_cmd();
    CHECK(validate(&m, 10, nullptr) == WireError::TooShort);
    CHECK(validate(&m, sizeof m - 4, nullptr) == WireError::BadLength);
    CommandMsg v = good_cmd();
    v.h.version = 9;
    v.h.crc = 0;
    v.h.crc = crc32(&v, sizeof v);
    CHECK(validate(&v, sizeof v, nullptr) == WireError::BadVersion);
    CommandMsg u = good_cmd();
    u.h.type = 0x0101;  // looks like a resource-manager _IO_* message
    CHECK(validate(&u, sizeof u, nullptr) == WireError::UnknownType);
}

TEST(out_of_range_fields_rejected_even_with_good_crc) {
    auto reseal = [](CommandMsg& m) { seal(m.h, MT_COMMAND, m.h.seq, sizeof m); };
    CommandMsg a = good_cmd();
    a.amount_cu = -5;
    reseal(a);
    CHECK(validate(&a, sizeof a, nullptr) == WireError::BadField);
    CommandMsg b = good_cmd();
    b.source = static_cast<uint8_t>(BolusSource::None);  // a bolus must say where it came from
    reseal(b);
    CHECK(validate(&b, sizeof b, nullptr) == WireError::BadField);
    CommandMsg c = good_cmd();
    c.kind = 9;
    reseal(c);
    CHECK(validate(&c, sizeof c, nullptr) == WireError::BadField);
    CommandMsg d = good_cmd();
    d.bg_mgdl = 5;
    reseal(d);
    CHECK(validate(&d, sizeof d, nullptr) == WireError::BadField);
    CgmMsg g;
    std::memset(&g, 0, sizeof g);
    g.mgdl = 2000;
    seal(g.h, MT_CGM, 1, sizeof g);
    CHECK(validate(&g, sizeof g, nullptr) == WireError::BadField);
}
