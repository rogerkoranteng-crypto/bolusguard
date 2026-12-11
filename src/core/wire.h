// Wire format between the dose controller, the CGM feed, the console and bolusguard.
//
// Every message is a fixed-size, naturally aligned struct of integers. There are no floats and
// no strings on the command path, so nothing here ever parses "0,1" or ".3". The same structs
// travel over QNX MsgSend() and over the host test adapter.
#pragma once
#include <cstddef>
#include <cstdint>

namespace bg {

constexpr uint16_t kWireVersion = 1;

// Types sit well above the QNX resource-manager I/O range (_IO_BASE 0x100 .. _IO_MAX 0x1FF), so a
// stray _IO_CONNECT from name_open() can never be mistaken for a command.
enum MsgType : uint16_t {
    MT_HELLO     = 0x4201,  // controller starts a session
    MT_COMMAND   = 0x4202,  // bolus / basal / suspend / resume request
    MT_HEARTBEAT = 0x4203,  // controller liveness
    MT_CGM       = 0x4204,  // glucose sample from the sensor feed
    MT_QUERY     = 0x4205,  // console: status + audit events since id
    MT_ACK       = 0x4206,  // clinician acknowledges a latched stop
    MT_STATS     = 0x4207,  // command-to-verdict latency histogram (same layout as MT_QUERY)
};

struct MsgHeader {
    uint16_t type;
    uint16_t version;
    uint32_t length;  // whole message in bytes
    uint32_t seq;     // per-sender sequence number, strictly increasing within a session
    uint32_t crc;     // CRC-32 (IEEE) over the whole message with this field set to 0
};
static_assert(sizeof(MsgHeader) == 16, "header layout");

enum class CmdKind : uint8_t { Bolus = 1, SetBasal = 2, Suspend = 3, Resume = 4 };
enum class BolusSource : uint8_t { None = 0, Manual = 1, Calculator = 2 };

// carbs_g values that are not grams. Undeclared is judged as if no food came with it.
constexpr int32_t kCarbsUndeclared = -1;
constexpr int32_t kCarbsUncountedMeal = -2;  // a meal, size not counted (explicit claim)

struct HelloMsg {
    MsgHeader h;
    int64_t started_wall_ms;
    uint32_t session;  // random per controller start
    uint32_t pid;
};
static_assert(sizeof(HelloMsg) == 32, "hello layout");

struct CommandMsg {
    MsgHeader h;
    int64_t issued_wall_ms;   // monotonic wall clock when the controller built the command
    int64_t bg_time_ms;       // therapy-clock time of the glucose value used, -1 if none
    uint32_t session;
    uint8_t kind;             // CmdKind
    uint8_t source;           // BolusSource
    uint16_t reserved;
    int32_t amount_cu;        // bolus: centi-units (0.01 U); basal: centi-units per hour
    int32_t carbs_g;          // grams; 0 = pure correction; kCarbsUndeclared; kCarbsUncountedMeal
    int32_t bg_mgdl;          // glucose the controller used, -1 if none
    int32_t declared_iob_cu;  // controller's own insulin on board, -1 if not declared
};
static_assert(sizeof(CommandMsg) == 56, "command layout");

struct HeartbeatMsg {
    MsgHeader h;
    int64_t sent_wall_ms;
    uint32_t session;
    uint32_t reserved;
};
static_assert(sizeof(HeartbeatMsg) == 32, "heartbeat layout");

struct CgmMsg {
    MsgHeader h;
    int64_t sample_ms;  // therapy clock
    int32_t mgdl;
    uint32_t flags;     // reserved, 0
};
static_assert(sizeof(CgmMsg) == 32, "cgm layout");

struct QueryMsg {
    MsgHeader h;
    uint32_t since_event;  // return events with id > since_event
    uint32_t max_events;
};
static_assert(sizeof(QueryMsg) == 24, "query layout");

struct AckMsg {
    MsgHeader h;
    uint32_t operator_id;
    uint32_t reserved;
};
static_assert(sizeof(AckMsg) == 24, "ack layout");

// ---- replies -------------------------------------------------------------------------------

enum class Verdict : uint16_t { Accept = 1, Veto = 2, Reject = 3 /* not a valid command at all */ };

struct VerdictReply {
    uint32_t seq;
    uint16_t verdict;  // Verdict
    uint16_t rule;     // Rule (rules.h), 0 when accepted
    int32_t allowed_cu;
    uint32_t event_id;
    char text[112];    // human sentence, NUL-terminated
};
static_assert(sizeof(VerdictReply) == 128, "verdict layout");

// Command-to-verdict latency measured inside bolusguard with the CPU cycle counter, from the
// moment MsgReceive() returns a command to just before MsgReply(). Buckets are powers of two
// in microseconds: bucket i counts samples in [2^i, 2^(i+1)) us, bucket 0 also takes < 1 us.
struct LatencyStats {
    uint64_t count;
    uint64_t max_ns;
    uint64_t sum_ns;
    uint64_t bucket[24];
};

struct SimpleReply {
    int32_t status;  // 0 ok, otherwise a Rule value
    uint32_t event_id;
};

// ---- validation ------------------------------------------------------------------------------

enum class WireError : uint8_t {
    Ok = 0,
    TooShort,
    BadLength,
    BadVersion,
    BadCrc,
    UnknownType,
    BadField,
};

const char* wire_error_name(WireError e);

uint32_t crc32(const void* data, size_t len);

// Fill in version/length/crc. Call after every other field is set.
void seal(MsgHeader& h, uint16_t type, uint32_t seq, size_t total_len);

// Check header, length for the type, CRC and field ranges. `type_out` gets the header type when
// the header itself is readable.
WireError validate(const void* buf, size_t len, uint16_t* type_out);

size_t expected_size(uint16_t type);

}  // namespace bg
