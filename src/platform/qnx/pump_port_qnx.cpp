// bolusguard's side of /dev/pump0: open() + devctl(). The resource manager decides who may
// open it for writing (pumpd_resmgr.cpp); a refused open comes back here as EPERM/EACCES.
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

#include "pump_devctl.h"
#include "pump_port.h"

namespace bg::plat {

namespace {

class QnxPump final : public PumpPort {
public:
    explicit QnxPump(int fd) : fd_(fd) {}
    ~QnxPump() override { ::close(fd_); }
    int set_basal(int32_t cuh) override { return dc(DCMD_PUMP_SET_BASAL, &cuh, sizeof cuh); }
    int bolus(int32_t cu) override { return dc(DCMD_PUMP_BOLUS, &cu, sizeof cu); }
    int stop() override { return dc(DCMD_PUMP_STOP, nullptr, 0); }
    int keepalive() override { return dc(DCMD_PUMP_KEEPALIVE, nullptr, 0); }
    int status(PumpWireStatus& out) override { return dc(DCMD_PUMP_STATUS, &out, sizeof out); }
    int history(PumpHistory& out) override { return dc(DCMD_PUMP_HISTORY, &out, sizeof out); }
    int connection_id() const override { return fd_; }  // an fd is a connection id on QNX

private:
    int dc(int cmd, void* data, size_t n) {
        const int r = devctl(fd_, cmd, data, n, nullptr);  // returns an errno value, EOK on success
        return r == EOK ? 0 : -r;
    }
    int fd_;
};

}  // namespace

std::unique_ptr<PumpPort> PumpPort::open(const char* path, bool write, int* err) {
    const int fd = ::open(path, write ? O_RDWR : O_RDONLY);
    if (fd == -1) {
        if (err) *err = errno;
        return nullptr;
    }
    return std::unique_ptr<PumpPort>(new QnxPump(fd));
}

}  // namespace bg::plat
