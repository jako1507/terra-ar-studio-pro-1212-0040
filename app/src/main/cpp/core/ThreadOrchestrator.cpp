#define _GNU_SOURCE 1
#include "core/ThreadOrchestrator.h"
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <android/sensor.h>
#include <android/looper.h>
#include <android/api-level.h>
#include <android/thermal.h>

namespace terra {

// --- Yadroga pinlash: pthread_setaffinity_np API 36+; ekvivalent sched_setaffinity ---
static bool pinThread(pthread_t th, int core) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
#if __ANDROID_API__ >= 36
    if (__builtin_available(android 36, *)) {
        return pthread_setaffinity_np(th, sizeof(set), &set) == 0;
    }
#endif
    return sched_setaffinity(pthread_gettid_np(th), sizeof(set), &set) == 0;
}

void ThreadOrchestrator::pinCurrent(CoreRole r) {
    int core = coreFor(r);
    bool ok = pinThread(pthread_self(), core);
    char name[16];
    std::snprintf(name, sizeof(name), "TERRA_r%d_c%d", int(r), core);
    pthread_setname_np(pthread_self(), name);
    TLOGI("Thread pin role=%d core=%d ok=%d", int(r), core, int(ok));
}

// --- Pool ---
void ThreadOrchestrator::Pool::loop() {
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lk(m);
            cv.wait(lk, [this] { return stop || !q.empty(); });
            if (stop && q.empty()) return;
            job = std::move(q.front());
            q.pop();
        }
        try { job(); } catch (...) { TLOGE("Pool job xato"); }
    }
}
std::future<void> ThreadOrchestrator::Pool::submit(std::function<void()> f) {
    auto pt = std::make_shared<std::packaged_task<void()>>(std::move(f));
    auto fut = pt->get_future();
    {
        std::lock_guard<std::mutex> lk(m);
        q.emplace([pt]() { (*pt)(); });
    }
    cv.notify_one();
    return fut;
}
void ThreadOrchestrator::Pool::parallelFor(size_t n, size_t grain, const std::function<void(size_t, size_t)>& fn) {
    if (n == 0) return;
    if (grain == 0) grain = 1;
    size_t chunks = (n + grain - 1) / grain;
    size_t maxChunks = size_t(workers) * 2;
    if (chunks > maxChunks) { grain = (n + maxChunks - 1) / maxChunks; chunks = (n + grain - 1) / grain; }
    if (chunks <= 1 || workers == 0) { fn(0, n); return; }
    std::vector<std::future<void>> futs;
    futs.reserve(chunks - 1);
    for (size_t c = 1; c < chunks; ++c) {
        size_t b = c * grain, e = std::min(n, b + grain);
        futs.push_back(submit([&fn, b, e] { fn(b, e); }));
    }
    fn(0, std::min(n, grain));
    for (auto& f : futs) f.wait();
}

bool ThreadOrchestrator::start() {
    if (running_.exchange(true)) return true;
    long nc = sysconf(_SC_NPROCESSORS_CONF);
    nCores_ = nc > 0 ? int(nc) : 4;
    for (int i = 0; i < 8; ++i) {
        roleCore_[i] = i % nCores_;
        tel_.coreLoad[i].store(0);
    }
    auto spawnPool = [this](Pool& p, unsigned n, CoreRole r0) {
        p.workers = n;
        for (unsigned i = 0; i < n; ++i) {
            CoreRole role = CoreRole(int(r0) + int(i));
            p.th.emplace_back([this, &p, role] { pinCurrent(role); p.loop(); });
        }
    };
    spawnPool(cvPool_, 2, CoreRole::CV0);
    spawnPool(physPool_, 2, CoreRole::PHYS0);
    spawnPool(assetPool_, 1, CoreRole::ASSET);
    imuTh_ = std::thread([this] { pinCurrent(CoreRole::IMU); imuLoop(); });
    guardTh_ = std::thread([this] { pinCurrent(CoreRole::GUARDIAN); guardianLoop(); });
    TLOGI("Orchestrator: %d CPU, 8 rol taqsimlandi", nCores_);
    return true;
}

void ThreadOrchestrator::stop() {
    if (!running_.exchange(false)) return;
    for (Pool* p : {&cvPool_, &physPool_, &assetPool_}) {
        { std::lock_guard<std::mutex> lk(p->m); p->stop = true; }
        p->cv.notify_all();
        for (auto& t : p->th) if (t.joinable()) t.join();
        p->th.clear();
        p->stop = false;
    }
    if (imuTh_.joinable()) imuTh_.join();
    if (guardTh_.joinable()) guardTh_.join();
}

void ThreadOrchestrator::cvFor(size_t n, size_t grain, const std::function<void(size_t, size_t)>& fn) {
    cvPool_.parallelFor(n, grain, fn);
}
void ThreadOrchestrator::physFor(size_t n, size_t grain, const std::function<void(size_t, size_t)>& fn) {
    physPool_.parallelFor(n, grain, fn);
}
void ThreadOrchestrator::submitAsset(std::function<void()> job) {
    assetPool_.submit(std::move(job));
}
ImuFusion ThreadOrchestrator::imuSnapshot() {
    std::lock_guard<std::mutex> lk(imuMu_);
    return fusion_;
}
void ThreadOrchestrator::reportFrame(float dt) {
    if (dt <= 1e-4f) return;
    float inst = 1.0f / dt;
    float old = fpsInst_.load();
    float f = old > 0 ? old * 0.92f + inst * 0.08f : inst;
    fpsInst_.store(f);
    tel_.fps.store(f);
    tel_.frameMs.store(dt * 1000.0f);
}

// --- Yadro 4: 1000 Hz IMU ---
void ThreadOrchestrator::imuLoop() {
    ALooper* looper = ALooper_prepare(0);
    ASensorManager* mgr = ASensorManager_getInstanceForPackage("com.terra.arstudio");
    if (!mgr || !looper) { TLOGE("SensorManager yo'q"); return; }
    const ASensor* gyro = ASensorManager_getDefaultSensor(mgr, ASENSOR_TYPE_GYROSCOPE);
    const ASensor* accel = ASensorManager_getDefaultSensor(mgr, ASENSOR_TYPE_ACCELEROMETER);
    if (!gyro || !accel) { TLOGE("Gyro/Accel yo'q"); return; }
    ASensorEventQueue* queue = ASensorManager_createEventQueue(mgr, looper, 1, nullptr, nullptr);
    if (!queue) return;
    ASensorEventQueue_enableSensor(queue, gyro);
    ASensorEventQueue_enableSensor(queue, accel);
    int gd = std::max(1000, ASensor_getMinDelay(gyro));
    int ad = std::max(1000, ASensor_getMinDelay(accel));
    ASensorEventQueue_setEventRate(queue, gyro, gd);
    ASensorEventQueue_setEventRate(queue, accel, ad);
    float g[3] = {0, 0, 0}, a[3] = {0, 9.81f, 0};
    int64_t lastTs = 0;
    int cnt = 0;
    auto t0 = std::chrono::steady_clock::now();
    ASensorEvent ev[128];
    while (running_.load()) {
        ALooper_pollOnce(2, nullptr, nullptr, nullptr);
        ssize_t n;
        while ((n = ASensorEventQueue_getEvents(queue, ev, 128)) > 0) {
            for (ssize_t i = 0; i < n; ++i) {
                if (ev[i].type == ASENSOR_TYPE_ACCELEROMETER) {
                    a[0] = ev[i].data[0]; a[1] = ev[i].data[1]; a[2] = ev[i].data[2];
                } else if (ev[i].type == ASENSOR_TYPE_GYROSCOPE) {
                    g[0] = ev[i].data[0]; g[1] = ev[i].data[1]; g[2] = ev[i].data[2];
                    float dt = lastTs ? float(ev[i].timestamp - lastTs) * 1e-9f : 0.001f;
                    lastTs = ev[i].timestamp;
                    std::lock_guard<std::mutex> lk(imuMu_);
                    fusion_.update(g, a, dt);
                    ++cnt;
                }
            }
        }
        auto now = std::chrono::steady_clock::now();
        float sec = std::chrono::duration<float>(now - t0).count();
        if (sec >= 1.0f) { tel_.imuHz.store(float(cnt) / sec); cnt = 0; t0 = now; }
    }
    ASensorEventQueue_disableSensor(queue, gyro);
    ASensorEventQueue_disableSensor(queue, accel);
    ASensorManager_destroyEventQueue(mgr, queue);
}

// --- Yadro 6: Thermal & FPS Guardian + /proc/stat yadro yuklamasi ---
void ThreadOrchestrator::guardianLoop() {
    AThermalManager* thermalMgr = nullptr;
    bool thermalApi = false;
    if (android_get_device_api_level() >= 30) {
        if (__builtin_available(android 30, *)) {
            thermalMgr = AThermal_acquireManager();
            thermalApi = thermalMgr != nullptr;
        }
    }
    uint64_t prevIdle[16] = {0}, prevTotal[16] = {0};
    float scale = 1.0f;
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        int thermal = 0;
        if (thermalApi) {
            if (__builtin_available(android 30, *)) {
                thermal = int(AThermal_getCurrentThermalStatus(thermalMgr));
                if (thermal < 0) thermal = 0;
            }
        }
        tel_.thermal.store(thermal);

        // /proc/stat -> har yadro yuklamasi
        FILE* f = std::fopen("/proc/stat", "r");
        if (f) {
            char line[512];
            while (std::fgets(line, sizeof(line), f)) {
                if (std::strncmp(line, "cpu", 3) != 0) break;
                int idx = -1;
                if (line[3] >= '0' && line[3] <= '9') idx = std::atoi(line + 3);
                else if (line[3] == ' ') idx = -2; // umumiy
                if (idx < 0 || idx >= 16) continue;
                uint64_t u, n, s, idle, io, irq, sirq, st;
                if (std::sscanf(line, "%*s %llu %llu %llu %llu %llu %llu %llu %llu",
                        (unsigned long long*)&u, (unsigned long long*)&n, (unsigned long long*)&s,
                        (unsigned long long*)&idle, (unsigned long long*)&io, (unsigned long long*)&irq,
                        (unsigned long long*)&sirq, (unsigned long long*)&st) >= 4) {
                    uint64_t total = u + n + s + idle + io + irq + sirq + st;
                    uint64_t dI = idle - prevIdle[idx], dT = total - prevTotal[idx];
                    prevIdle[idx] = idle; prevTotal[idx] = total;
                    if (dT > 0 && idx < 8) {
                        int load = int(100.0f * (1.0f - float(dI) / float(dT)));
                        tel_.coreLoad[roleCore_[idx] % 8].store(clampf(load, 0, 100));
                    }
                }
            }
            std::fclose(f);
        }

        // DRS qarori: harorat yoki FPS past bo'lsa masshtabni tushirish
        float fps = fpsInst_.load();
        if (thermal >= 2 /*MODERATE*/ || fps < 50.0f) scale = std::max(0.6f, scale - 0.1f);
        else if (thermal <= 1 && fps > 57.0f) scale = std::min(1.0f, scale + 0.05f);
        tel_.resScale.store(scale);
        tel_.shadowSize.store((thermal >= 3 /*SEVERE*/ || scale < 0.75f) ? 512 : 1024);
        tel_.maxFeatures.store(thermal >= 3 ? 200 : 350);
    }
    if (thermalMgr) {
        if (__builtin_available(android 30, *)) AThermal_releaseManager(thermalMgr);
    }
}

} // namespace terra
