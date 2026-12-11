// Synchronous message passing, the QNX way: a client blocks in send() until the server
// replies. On QNX this is name_attach()/MsgReceive()/MsgReply() and name_open()/MsgSend()
// (src/platform/qnx/msg_qnx.cpp). On the Linux host it is a small stand-in over SOCK_SEQPACKET
// sockets (src/platform/host/msg_linux.cpp) so the same processes run in tests; it has no
// priority inheritance and no kernel-enforced types.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

namespace bg::plat {

// Pulse codes delivered to a server's receive loop.
enum PulseCode : int {
    PC_DEADLINE = 1,        // one-shot deadline timer (timer_create + SIGEV_PULSE on QNX)
    PC_KEEPALIVE = 2,       // periodic pump refresh timer
    PC_DISCONNECT = 3,      // a client's connection went away; value = connection id
    PC_SCENARIO = 5,        // periodic timer used by simulated devices for scenario timing
    PC_SERVER_GONE = 6,     // a server we are connected to died (_PULSE_CODE_COIDDEATH); value = coid
};

// What a sender is allowed to ask of a server. On QNX each is a permission in a custom
// security-policy class checked with secpol_check_permission(); on the host, the sender's
// executable name stands in for its security type.
enum class Perm : int { Command, Cgm, Query, Ack, PumpWrite, PumpRead };

struct Rx {
    enum Kind { Message, Pulse, Error } kind = Error;
    int rcvid = -1;        // reply handle
    int conn = -1;         // connection id (QNX scoid, host socket fd)
    int pulse_code = 0;
    int pulse_value = 0;
    size_t len = 0;
    int err = 0;
};

class Server {
public:
    virtual ~Server() = default;
    // name: "bolusguard" (QNX: /dev/name/local/bolusguard). pulse_prio: priority timer
    // pulses are delivered at.
    static std::unique_ptr<Server> attach(const char* name, int pulse_prio);

    virtual Rx receive(void* buf, size_t cap) = 0;
    virtual int reply(int rcvid, const void* data, size_t len) = 0;
    virtual int reply_error(int rcvid, int err) = 0;
    virtual bool permitted(const Rx& rx, Perm p) = 0;

    virtual void arm_deadline(int64_t abs_wall_ms) = 0;  // one-shot, replaces previous; <0 disarms
    virtual void set_periodic(int code, int period_ms) = 0;

    virtual int channel_id() const = 0;
};

class Client {
public:
    virtual ~Client() = default;
    static std::unique_ptr<Client> open(const char* name);  // nullptr if the server is not there
    // Returns reply length, or -errno. Blocks until the server replies.
    virtual int send(const void* msg, size_t len, void* reply, size_t rcap) = 0;
};

// Directory for host sockets and run files (QNX: unused for IPC; /dev/shmem/bolusguard for files).
void set_run_dir(const char* dir);
const char* run_dir();

}  // namespace bg::plat
