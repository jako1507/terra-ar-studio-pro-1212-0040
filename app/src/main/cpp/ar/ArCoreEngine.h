// TERRA AR Studio Pro — ARCore rejimi (optional): V-SLAM, Anchor, Depth, HDR.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include "ar/arcore_c_api.h"
#include "math/TerraMath.h"
#include "core/ThreadOrchestrator.h"
#include <jni.h>

namespace terra {

struct FrameData {
    bool sessionOk = false;
    bool tracking = false;
    int bgMode = 0;              // 0 = ARCore external OES, 1 = Native YUV
    float view[16];
    float proj[16];
    float camPos[3] = {0, 0, 0};
    float bgUv[8];
    float depthUv[8];
    unsigned depthTex = 0;
    unsigned yTex = 0, uvTex = 0;
    bool depthValid = false;
    bool lightValid = false;
    float lightDir[3] = {-0.35f, 0.88f, -0.32f};
    float lightColor[3] = {1.6f, 1.58f, 1.5f};
    float sh[27];
    float occTol = 0.015f;
    bool anchorValid = false;
    float anchorPos[3] = {0, 0, 0};
    float fade = 1.0f;
};

class ArCoreEngine {
public:
    explicit ArCoreEngine(ThreadOrchestrator& orch) : orch_(orch) {
        for (int i = 0; i < 27; ++i) fallbackSh_[i] = 0;
        fallbackSh_[0] = 0.55f; fallbackSh_[1] = 0.56f; fallbackSh_[2] = 0.58f;
    }
    ~ArCoreEngine() { destroySession(false); }
    bool createSession(JNIEnv* env, jobject appContext, unsigned cameraTex);
    void destroySession(bool glValid);
    void resume();
    void pause();
    void setSurface(int w, int h);
    void requestTap(float x, float y);
    void requestPlaceCenter();
    void resetAnchor();
    FrameData update(int displayRotation, const ImuFusion& imu);
    std::string status() const;
    bool depthEnabled() const { return depthEnabled_; }
    bool hasAnchor() const { return anchor_ != nullptr; }

private:
    void placeAt(float x, float y);
    const char* statusText(ArStatus s) const;
    ThreadOrchestrator& orch_;
    std::mutex sessionMu_;
    ArSession* session_ = nullptr;
    ArFrame* frame_ = nullptr;
    ArPose* camPose_ = nullptr;
    ArPose* sensorPose_ = nullptr;
    ArPose* anchorPose_ = nullptr;
    ArHitResultList* hitList_ = nullptr;
    ArHitResult* hit_ = nullptr;
    ArLightEstimate* light_ = nullptr;
    ArAnchor* anchor_ = nullptr;
    std::atomic<bool> wantRunning_{false};
    bool running_ = false;
    bool depthEnabled_ = false;
    int surfaceW_ = 1, surfaceH_ = 1;
    unsigned cameraTex_ = 0;
    std::atomic<bool> tapPending_{false}, resetPending_{false};
    std::atomic<float> tapX_{0}, tapY_{0};
    bool hasRef_ = false;
    M4 refCamPose_ = mIdentity();
    float lastView_[16];
    float lastProj_[16];
    Quat refSensorQ_{}, refImuQ_{};
    int64_t lastTs_ = 0;
    bool anchorValid_ = false;
    V3 anchorPos_{};
    unsigned depthTex_ = 0;
    int depthTexW_ = 0, depthTexH_ = 0;
    std::vector<uint16_t> depthCpu_;
    mutable std::mutex statusMu_;
    std::string statusMsg_ = "ARCore boshlanmoqda...";
    std::string trackMsg_ = "Kutilmoqda";
    float fallbackSh_[27];
};

} // namespace terra
