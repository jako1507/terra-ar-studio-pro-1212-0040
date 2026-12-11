// TERRA AR Studio Pro — 8 yadroli vazifa taqsimoti.
// Yadro 0/1: CV (FAST+LK) | 2/3: fizika/geometriya/depth/raycast | 4: IMU 1000Hz
// 5: asinxron asset loader | 6: Thermal & FPS Guardian | 7: render (GL thread pin).
// Pinning: pthread_setaffinity_np (API 36+) yoki sched_setaffinity ekvivalenti.
#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>
#include "math/TerraMath.h"

namespace terra {

enum class CoreRole : int { CV0 = 0, CV1, PHYS0, PHYS1, IMU, ASSET, GUARDIAN, RENDER, COUNT };

struct Telemetry {
    std::atomic<float> fps{0}, frameMs{0}, resScale{1.0f}, imuHz{0};
    std::atomic<int> thermal{0}, shadowSize{1024}, mode{0}, tracking{0}, features{0}, anchor{0};
    std::atomic<int> coreLoad[8];
    std::atomic<int> maxFeatures{350};
};

class ThreadOrchestrator {
public:
    bool start();
    void stop();
    int coreFor(CoreRole r) const { return roleCore_[int(r)]; }
    void pinCurrent(CoreRole r);
    void cvFor(size_t n, size_t grain, const std::function<void(size_t, size_t)>& fn);
    void physFor(size_t n, size_t grain, const std::function<void(size_t, size_t)>& fn);
    void submitAsset(std::function<void()> job);
    ImuFusion imuSnapshot();
    void reportFrame(float dt);
    Telemetry& tel() { return tel_; }
    int cpuCount() const { return nCores_; }

private:
    struct Pool {
        std::vector<std::thread> th;
        std::queue<std::function<void()>> q;
        std::mutex m;
        std::condition_variable cv;
        bool stop = false;
        unsigned workers = 0;
        void loop();
        std::future<void> submit(std::function<void()> f);
        void parallelFor(size_t n, size_t grain, const std::function<void(size_t, size_t)>& fn);
    };
    void imuLoop();
    void guardianLoop();

    Pool cvPool_, physPool_, assetPool_;
    std::thread imuTh_, guardTh_;
    std::atomic<bool> running_{false};
    std::mutex imuMu_;
    ImuFusion fusion_;
    Telemetry tel_;
    int roleCore_[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    int nCores_ = 8;
    std::atomic<float> fpsInst_{60};
};

} // namespace terra
