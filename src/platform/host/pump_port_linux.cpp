// Host client for the simulated pump driver (pumpd_host.cpp). On QNX this is open()/devctl()
// on /dev/pump0 (pump_port_qnx.cpp).
#include <cerrno>
#include <cstring>

#include "ipc.h"
#include "pump_port.h"
#include "pump_proto_host.h"

namespace bg::plat {

namespace {

class HostPump final : public PumpPort {
public:
    explicit HostPump(std::unique_ptr<Client> c) : c_(std::move(c)) {}
    int set_basal(int32_t cuh) override { return op(POP_SET_BASAL, cuh, nullptr, 0); }
    int bolus(int32_t cu) override { return op(POP_BOLUS, cu, nullptr, 0); }
    int stop() override { return op(POP_STOP, 0, nullptr, 0); }
    int keepalive() override { return op(POP_KEEPALIVE, 0, nullptr, 0); }
    int status(PumpWireStatus& out) override { return op(POP_STATUS, 0, &out, sizeof out); }
    int history(PumpHistory& out) override { return op(POP_HISTORY, 0, &out, sizeof out); }
    int connection_id() const override { return -1; }  // host: a dead pumpd shows as failed requests

    int op(uint32_t code, int32_t value, void* out, size_t cap) {
        HostPumpReq r{code, value};
        const int n = c_->send(&r, sizeof r, out, cap);
        return n < 0 ? n : 0;
    }

private:
    std::unique_ptr<Client> c_;
};

}  // namespace

std::unique_ptr<PumpPort> PumpPort::open(const char* path, bool write, int* err) {
    (void)path;  // host: always the "pump0" socket in the run directory
    auto c = Client::open("pump0");
    if (!c) {
        if (err) *err = ENOENT;
        return nullptr;
    }
    HostPumpReq r{write ? HOST_POP_OPEN_WRITE : HOST_POP_OPEN_READ, 0};
    const int n = c->send(&r, sizeof r, nullptr, 0);
    if (n < 0) {
        if (err) *err = -n;
        return nullptr;
    }
    return std::unique_ptr<PumpPort>(new HostPump(std::move(c)));
}

}  // namespace bg::plat
