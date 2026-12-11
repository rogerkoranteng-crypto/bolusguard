// bgload: CPU load for latency tests. N threads spin at a chosen priority for S seconds.
//   bgload --threads 4 --prio 30 --seconds 60
// On QNX run it at a priority above the controller and below bolusguard to show the
// supervisor's deadlines hold while lower-priority work is starved. Exits 3 if any thread was
// refused the priority it asked for (it still spins, at its default priority).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <pthread.h>
#include <sched.h>
#include <thread>
#include <vector>

#include "common.h"
#include "rt.h"

int main(int argc, char** argv) {
    const bg::app::Args a = bg::app::parse_args(argc, argv);
    const int threads = static_cast<int>(a.num("threads", 2));
    const int prio = static_cast<int>(a.num("prio", 0));
    const int64_t seconds = a.num("seconds", 30);
    std::atomic<bool> stop{false};
    std::atomic<int> refused{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < threads; ++i) {
        ts.emplace_back([&]() {
            if (prio > 0) {
                sched_param sp{};
                sp.sched_priority = prio;
                if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) {
                    std::fprintf(stderr, "bgload: SCHED_FIFO %d not granted\n", prio);
                    refused.fetch_add(1);
                }
            }
            // Each spinner checks its own deadline: when every CPU is taken, main (priority 10)
            // never runs again to set `stop`, and the load would never end.
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
            volatile uint64_t x = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                for (int k = 0; k < 4096; ++k) x = x * 6364136223846793005ull + 1;
                if (std::chrono::steady_clock::now() >= end) break;
            }
        });
    }
    bg::app::sleep_ms(seconds * 1000);
    stop = true;
    for (auto& t : ts) t.join();
    return refused.load() ? 3 : 0;
}
