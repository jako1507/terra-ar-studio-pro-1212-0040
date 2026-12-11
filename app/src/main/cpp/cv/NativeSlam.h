// TERRA AR Studio Pro — Native C++ V-SLAM fallback.
// Camera2 NDK (YUV 60FPS) + FAST-9 + piramida Lucas-Kanade + IMU fusion.
// Metrik translatsiya: yer tekisligi farazi (kamera balandligi 1.5 m, tekis pol).
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <camera/NdkCameraManager.h>
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraCaptureSession.h>
#include <camera/NdkCameraMetadata.h>
#include <media/NdkImageReader.h>
#include <GLES3/gl3.h>
#include "math/TerraMath.h"
#include "core/ThreadOrchestrator.h"

namespace terra {

class NativeSlam {
public:
    struct Output {
        bool cameraOk = false;
        bool tracking = false;
        float view[16];
        float proj[16];
        float camPos[3] = {0, 1.5f, 0};
        float bgUv[8] = {0, 0, 1, 0, 0, 1, 1, 1};
        unsigned yTex = 0, uvTex = 0;
        int features = 0;
        bool anchorValid = false;
        float anchorPos[3] = {0, 0, 0};
        float groundY = 0;
    };
    NativeSlam() { std::memcpy(lastRwc_.m, mIdentity().m, 64); }
    ~NativeSlam() { stop(); }
    bool start();
    void stop();
    bool running() const { return camRun_.load(); }
    Output tick(int rotation, int sw, int sh, const ImuFusion& imu, ThreadOrchestrator& orch);
    void place(float x, float y) { placeX_.store(x); placeY_.store(y); placePend_.store(true); }
    void reset() { resetPend_.store(true); }
    std::string status() const;

private:
    struct Feat { float u = 0, v = 0; V3 world{}; bool hasWorld = false; int age = 0; float score = 0; };
    struct Pyr { int w[3] = {0,0,0}, h[3] = {0,0,0}; std::vector<uint8_t> d[3]; };

    void buildPyramid(const uint8_t* y, int w, int h, int rowStride, Pyr& out, ThreadOrchestrator& orch);
    void detectFast(const Pyr& p, std::vector<Feat>& out, int maxFeat, ThreadOrchestrator& orch);
    bool trackLK(const Pyr& prev, const Pyr& cur, float pu, float pv, float& nu, float& nv);
    void computeBgAndProj(int rotation, int sw, int sh, Output& out);
    bool screenToRay(float x, float y, int rotation, int sw, int sh, V3& rayCam);
    void setStat(const char* s);

    ACameraManager* mgr_ = nullptr;
    ACameraDevice* dev_ = nullptr;
    ACameraCaptureSession* sess_ = nullptr;
    ACaptureRequest* req_ = nullptr;
    ACaptureSessionOutputContainer* container_ = nullptr;
    ACaptureSessionOutput* sessOut_ = nullptr;
    ACameraOutputTarget* target_ = nullptr;
    AImageReader* reader_ = nullptr;
    ANativeWindow* win_ = nullptr;
    std::atomic<bool> camRun_{false};
    int imgW_ = 1280, imgH_ = 720, sensorOri_ = 90;
    float fx_ = 1000, fy_ = 1000, cx_ = 640, cy_ = 360;

    Pyr pyrPrev_, pyrCur_;
    std::vector<Feat> feats_;
    bool havePrev_ = false;
    V3 pos_{0, 1.5f, 0};
    float groundY_ = 0;
    Kalman1D kx_, kz_;
    M4 lastRwc_;
    bool anchorValid_ = false;
    V3 anchorPos_{};
    GLuint yTex_ = 0, uvTex_ = 0;
    int texW_ = 0, texH_ = 0;
    std::vector<uint8_t> uvBuf_;
    std::atomic<bool> placePend_{false}, resetPend_{false};
    std::atomic<float> placeX_{0}, placeY_{0};
    Output lastOut_;
    mutable std::mutex statMu_;
    std::string stat_ = "Native SLAM kutilmoqda";
};

} // namespace terra
