#include "ar/ArCoreEngine.h"
#include <GLES3/gl3.h>
#include <cstring>

namespace terra {

const char* ArCoreEngine::statusText(ArStatus s) const {
    switch (s) {
        case AR_SUCCESS: return "OK";
        case AR_ERROR_CAMERA_PERMISSION_NOT_GRANTED: return "Kamera ruxsati yo'q";
        case AR_ERROR_CAMERA_NOT_AVAILABLE: return "Kamera band";
        case AR_UNAVAILABLE_ARCORE_NOT_INSTALLED: return "ARCore o'rnatilmagan — Native SLAM";
        case AR_UNAVAILABLE_DEVICE_NOT_COMPATIBLE: return "Qurilma ARCore bilan mos emas — Native SLAM";
        case AR_UNAVAILABLE_APK_TOO_OLD: return "ARCore APK eski — Native SLAM";
        case AR_UNAVAILABLE_SDK_TOO_OLD: return "ARCore SDK mos emas — Native SLAM";
        case AR_UNAVAILABLE_USER_DECLINED_INSTALLATION: return "ARCore rad etildi — Native SLAM";
        case AR_ERROR_SESSION_UNSUPPORTED: return "Sessiya mos emas — Native SLAM";
        default: return "ARCore xatosi — Native SLAM";
    }
}

bool ArCoreEngine::createSession(JNIEnv* env, jobject appContext, unsigned cameraTex) {
    std::lock_guard<std::mutex> lk(sessionMu_);
    if (session_) return true;
    cameraTex_ = cameraTex;
    ArStatus st = ArSession_create(env, appContext, &session_);
    if (st != AR_SUCCESS || !session_) {
        std::lock_guard<std::mutex> sl(statusMu_);
        statusMsg_ = statusText(st);
        return false;
    }
    int32_t depthOk = 0;
    ArSession_isDepthModeSupported(session_, AR_DEPTH_MODE_AUTOMATIC, &depthOk);
    depthEnabled_ = depthOk != 0;
    ArConfig* config = nullptr;
    ArConfig_create(session_, &config);
    ArConfig_setDepthMode(session_, config, depthEnabled_ ? AR_DEPTH_MODE_AUTOMATIC : AR_DEPTH_MODE_DISABLED);
    ArConfig_setLightEstimationMode(session_, config, AR_LIGHT_ESTIMATION_MODE_ENVIRONMENTAL_HDR);
    ArConfig_setPlaneFindingMode(session_, config, AR_PLANE_FINDING_MODE_HORIZONTAL_AND_VERTICAL);
    ArConfig_setUpdateMode(session_, config, AR_UPDATE_MODE_BLOCKING);
    ArConfig_setFocusMode(session_, config, AR_FOCUS_MODE_FIXED);
    st = ArSession_configure(session_, config);
    if (st != AR_SUCCESS && depthEnabled_) {
        depthEnabled_ = false;
        ArConfig_setDepthMode(session_, config, AR_DEPTH_MODE_DISABLED);
        st = ArSession_configure(session_, config);
    }
    ArConfig_destroy(config);
    if (st != AR_SUCCESS) {
        std::lock_guard<std::mutex> sl(statusMu_);
        statusMsg_ = statusText(st);
        ArSession_destroy(session_); session_ = nullptr;
        return false;
    }
    ArSession_setCameraTextureName(session_, cameraTex_);
    ArFrame_create(session_, &frame_);
    ArPose_create(session_, nullptr, &camPose_);
    ArPose_create(session_, nullptr, &sensorPose_);
    ArPose_create(session_, nullptr, &anchorPose_);
    ArHitResultList_create(session_, &hitList_);
    ArHitResult_create(session_, &hit_);
    ArLightEstimate_create(session_, &light_);
    if (wantRunning_.load()) running_ = ArSession_resume(session_) == AR_SUCCESS;
    std::lock_guard<std::mutex> sl(statusMu_);
    statusMsg_ = "ARCore tayyor — skanerlang va bosing";
    return true;
}

void ArCoreEngine::destroySession(bool glValid) {
    std::lock_guard<std::mutex> lk(sessionMu_);
    if (!session_) return;
    if (running_) { ArSession_pause(session_); running_ = false; }
    if (anchor_) { ArAnchor_detach(session_, anchor_); ArAnchor_release(anchor_); anchor_ = nullptr; }
    anchorValid_ = false;
    if (light_) { ArLightEstimate_destroy(light_); light_ = nullptr; }
    if (hit_) { ArHitResult_destroy(hit_); hit_ = nullptr; }
    if (hitList_) { ArHitResultList_destroy(hitList_); hitList_ = nullptr; }
    if (anchorPose_) { ArPose_destroy(anchorPose_); anchorPose_ = nullptr; }
    if (sensorPose_) { ArPose_destroy(sensorPose_); sensorPose_ = nullptr; }
    if (camPose_) { ArPose_destroy(camPose_); camPose_ = nullptr; }
    if (frame_) { ArFrame_destroy(frame_); frame_ = nullptr; }
    if (glValid && depthTex_) glDeleteTextures(1, &depthTex_);
    depthTex_ = 0; depthTexW_ = depthTexH_ = 0;
    ArSession_destroy(session_);
    session_ = nullptr;
    hasRef_ = false;
}

void ArCoreEngine::resume() {
    wantRunning_.store(true);
    std::lock_guard<std::mutex> lk(sessionMu_);
    if (session_ && !running_) {
        ArStatus st = ArSession_resume(session_);
        running_ = st == AR_SUCCESS;
        std::lock_guard<std::mutex> sl(statusMu_);
        statusMsg_ = running_ ? "Skanerlang va ekranga bosing" : statusText(st);
    }
}
void ArCoreEngine::pause() {
    wantRunning_.store(false);
    std::lock_guard<std::mutex> lk(sessionMu_);
    if (session_ && running_) { ArSession_pause(session_); running_ = false; }
}
void ArCoreEngine::setSurface(int w, int h) { surfaceW_ = std::max(1, w); surfaceH_ = std::max(1, h); }
void ArCoreEngine::requestTap(float x, float y) { tapX_.store(x); tapY_.store(y); tapPending_.store(true); }
void ArCoreEngine::requestPlaceCenter() { requestTap(float(surfaceW_) * 0.5f, float(surfaceH_) * 0.55f); }
void ArCoreEngine::resetAnchor() { resetPending_.store(true); }

void ArCoreEngine::placeAt(float x, float y) {
    if (!session_ || !frame_) return;
    ArFrame_hitTest(session_, frame_, x, y, hitList_);
    int32_t n = 0;
    ArHitResultList_getSize(session_, hitList_, &n);
    for (int32_t i = 0; i < n; ++i) {
        ArHitResultList_getItem(session_, hitList_, i, hit_);
        ArTrackable* tr = nullptr;
        ArHitResult_acquireTrackable(session_, hit_, &tr);
        ArTrackableType type = AR_TRACKABLE_NOT_VALID;
        if (tr) ArTrackable_getType(session_, tr, &type);
        bool good = type == AR_TRACKABLE_PLANE || type == AR_TRACKABLE_DEPTH_POINT || type == AR_TRACKABLE_POINT;
        if (tr) ArTrackable_release(tr);
        if (!good) continue;
        ArAnchor* na = nullptr;
        if (ArHitResult_acquireNewAnchor(session_, hit_, &na) == AR_SUCCESS && na) {
            if (anchor_) { ArAnchor_detach(session_, anchor_); ArAnchor_release(anchor_); }
            anchor_ = na;
            ArAnchor_getPose(session_, anchor_, anchorPose_);
            float m[16];
            ArPose_getMatrix(session_, anchorPose_, m);
            anchorPos_ = {m[12], m[13], m[14]};
            anchorValid_ = true;
            std::lock_guard<std::mutex> sl(statusMu_);
            statusMsg_ = "Uy joylashtirildi — ARCore World Lock";
        }
        return;
    }
    std::lock_guard<std::mutex> sl(statusMu_);
    statusMsg_ = "Sirt topilmadi — sekin harakatlantiring";
}

FrameData ArCoreEngine::update(int displayRotation, const ImuFusion& imu) {
    FrameData fd;
    std::memcpy(fd.view, mIdentity().m, 64);
    std::memcpy(fd.proj, mIdentity().m, 64);
    std::memcpy(fd.sh, fallbackSh_, sizeof(fallbackSh_));
    std::lock_guard<std::mutex> lk(sessionMu_);
    if (!session_ || !running_ || !frame_) return fd;

    if (resetPending_.exchange(false) && anchor_) {
        ArAnchor_detach(session_, anchor_); ArAnchor_release(anchor_);
        anchor_ = nullptr; anchorValid_ = false;
    }
    ArSession_setDisplayGeometry(session_, displayRotation, surfaceW_, surfaceH_);
    ArStatus st = ArSession_update(session_, frame_);
    if (st != AR_SUCCESS) {
        std::lock_guard<std::mutex> sl(statusMu_);
        statusMsg_ = statusText(st);
        if (hasRef_) {
            std::memcpy(fd.view, lastView_, 64);
            std::memcpy(fd.proj, lastProj_, 64);
            fd.sessionOk = true;
            fd.anchorValid = anchorValid_;
            fd.anchorPos[0] = anchorPos_.x; fd.anchorPos[1] = anchorPos_.y; fd.anchorPos[2] = anchorPos_.z;
        }
        return fd;
    }
    fd.sessionOk = true;
    int64_t ts = 0;
    ArFrame_getTimestamp(session_, frame_, &ts);
    lastTs_ = ts;

    ArCamera* camera = nullptr;
    ArFrame_acquireCamera(session_, frame_, &camera);
    ArTrackingState tstate = AR_TRACKING_STATE_PAUSED;
    ArCamera_getTrackingState(session_, camera, &tstate);
    fd.tracking = tstate == AR_TRACKING_STATE_TRACKING;

    if (fd.tracking) {
        ArCamera_getViewMatrix(session_, camera, fd.view);
        ArCamera_getProjectionMatrix(session_, camera, 0.05f, 120.0f, fd.proj);
        ArCamera_getPose(session_, camera, camPose_);
        float pm[16];
        ArPose_getMatrix(session_, camPose_, pm);
        fd.camPos[0] = pm[12]; fd.camPos[1] = pm[13]; fd.camPos[2] = pm[14];
        std::memcpy(lastView_, fd.view, 64);
        std::memcpy(lastProj_, fd.proj, 64);
        std::memcpy(refCamPose_.m, pm, 64);
        ArFrame_getAndroidSensorPose(session_, frame_, sensorPose_);
        float sm[16];
        ArPose_getMatrix(session_, sensorPose_, sm);
        M4 sm4{}; std::memcpy(sm4.m, sm, 64);
        refSensorQ_ = qFromM4(sm4);
        refImuQ_ = imu.q;
        hasRef_ = true;
        std::lock_guard<std::mutex> sl(statusMu_);
        trackMsg_ = "TRACKING";
    } else {
        ArTrackingFailureReason reason = AR_TRACKING_FAILURE_REASON_NONE;
        ArCamera_getTrackingFailureReason(session_, camera, &reason);
        const char* rtxt = "Tracking pauza";
        switch (reason) {
            case AR_TRACKING_FAILURE_REASON_INSUFFICIENT_LIGHT: rtxt = "Yorug'lik kam"; break;
            case AR_TRACKING_FAILURE_REASON_EXCESSIVE_MOTION: rtxt = "Juda tez — sekinroq"; break;
            case AR_TRACKING_FAILURE_REASON_INSUFFICIENT_FEATURES: rtxt = "Sirt detallari kam"; break;
            case AR_TRACKING_FAILURE_REASON_CAMERA_UNAVAILABLE: rtxt = "Kamera band"; break;
            default: break;
        }
        { std::lock_guard<std::mutex> sl(statusMu_); trackMsg_ = rtxt; }
        if (hasRef_) {
            Quat dq = qMul(refSensorQ_, qMul(qMul(imu.q, qConj(refImuQ_)), qConj(refSensorQ_)));
            M4 rot = mFromQuatPos(qNorm(dq), {0, 0, 0});
            M4 nc = mMul(rot, refCamPose_);
            nc.m[12] = refCamPose_.m[12]; nc.m[13] = refCamPose_.m[13]; nc.m[14] = refCamPose_.m[14];
            M4 v = mRigidInverse(nc);
            std::memcpy(fd.view, v.m, 64);
            std::memcpy(fd.proj, lastProj_, 64);
            fd.camPos[0] = nc.m[12]; fd.camPos[1] = nc.m[13]; fd.camPos[2] = nc.m[14];
            fd.fade = 0.88f;
        }
    }

    ArFrame_getLightEstimate(session_, frame_, light_);
    ArLightEstimateState ls = AR_LIGHT_ESTIMATE_STATE_NOT_VALID;
    ArLightEstimate_getState(session_, light_, &ls);
    if (ls == AR_LIGHT_ESTIMATE_STATE_VALID) {
        ArLightEstimate_getEnvironmentalHdrMainLightDirection(session_, light_, fd.lightDir);
        ArLightEstimate_getEnvironmentalHdrMainLightIntensity(session_, light_, fd.lightColor);
        ArLightEstimate_getEnvironmentalHdrAmbientSphericalHarmonics(session_, light_, fd.sh);
        fd.lightValid = true;
    }

    static const float ndc[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    ArFrame_transformCoordinates2d(session_, frame_,
        AR_COORDINATES_2D_OPENGL_NORMALIZED_DEVICE_COORDINATES, 4, ndc,
        AR_COORDINATES_2D_TEXTURE_NORMALIZED, fd.bgUv);
    std::memcpy(fd.depthUv, fd.bgUv, sizeof(fd.bgUv));

    if (fd.tracking && depthEnabled_) {
        ArImage* depth = nullptr;
        if (ArFrame_acquireDepthImage16Bits(session_, frame_, &depth) == AR_SUCCESS && depth) {
            int32_t w = 0, h = 0, stride = 0, len = 0;
            const uint8_t* data = nullptr;
            ArImage_getWidth(session_, depth, &w);
            ArImage_getHeight(session_, depth, &h);
            ArImage_getPlaneRowStride(session_, depth, 0, &stride);
            ArImage_getPlaneData(session_, depth, 0, &data, &len);
            if (w > 0 && h > 0 && w <= 1024 && h <= 1024 && data && stride >= w * 2 && len >= stride * h) {
                ArImage* conf = nullptr;
                const uint8_t* confData = nullptr;
                int32_t cw = 0, ch = 0, cs = 0, cl = 0;
                bool haveConf = ArFrame_acquireRawDepthConfidenceImage(session_, frame_, &conf) == AR_SUCCESS && conf;
                if (haveConf) {
                    ArImage_getWidth(session_, conf, &cw);
                    ArImage_getHeight(session_, conf, &ch);
                    ArImage_getPlaneRowStride(session_, conf, 0, &cs);
                    ArImage_getPlaneData(session_, conf, 0, &confData, &cl);
                    if (cw != w || ch != h || cs < w || cl < cs * h || !confData) haveConf = false;
                }
                depthCpu_.resize(size_t(w) * size_t(h) * 2);
                const uint8_t* dptr = data;
                const uint8_t* cptr = haveConf ? confData : nullptr;
                uint16_t* dst = depthCpu_.data();
                int hh = h, ww = w, ss = stride, css = cs;
                orch_.physFor(size_t(hh), 16, [&](size_t b, size_t e) {
                    for (size_t y = b; y < e; ++y)
                        depthRowToRG16F(reinterpret_cast<const uint16_t*>(dptr + y * size_t(ss)),
                                        cptr ? cptr + y * size_t(css) : nullptr,
                                        ww, dst + y * size_t(ww) * 2);
                });
                if (haveConf) ArImage_release(conf);
                if (!depthTex_) glGenTextures(1, &depthTex_);
                glBindTexture(GL_TEXTURE_2D, depthTex_);
                if (w != depthTexW_ || h != depthTexH_) {
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, w, h, 0, GL_RG, GL_HALF_FLOAT, depthCpu_.data());
                    depthTexW_ = w; depthTexH_ = h;
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                } else {
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RG, GL_HALF_FLOAT, depthCpu_.data());
                }
                glBindTexture(GL_TEXTURE_2D, 0);
                fd.depthTex = depthTex_;
                fd.depthValid = true;
                fd.occTol = clampf(0.015f + imu.speed * 0.012f, 0.015f, 0.06f);
            }
            ArImage_release(depth);
        }
    }

    if (tapPending_.exchange(false) && fd.tracking) placeAt(tapX_.load(), tapY_.load());

    if (anchor_) {
        ArTrackingState as = AR_TRACKING_STATE_PAUSED;
        ArAnchor_getTrackingState(session_, anchor_, &as);
        if (as == AR_TRACKING_STATE_TRACKING) {
            ArAnchor_getPose(session_, anchor_, anchorPose_);
            float am[16];
            ArPose_getMatrix(session_, anchorPose_, am);
            anchorPos_ = {am[12], am[13], am[14]};
            anchorValid_ = true;
        } else if (as == AR_TRACKING_STATE_STOPPED) {
            ArAnchor_release(anchor_); anchor_ = nullptr; anchorValid_ = false;
        }
    }
    fd.anchorValid = anchorValid_;
    fd.anchorPos[0] = anchorPos_.x; fd.anchorPos[1] = anchorPos_.y; fd.anchorPos[2] = anchorPos_.z;
    ArCamera_release(camera);
    return fd;
}

std::string ArCoreEngine::status() const {
    std::lock_guard<std::mutex> sl(statusMu_);
    return statusMsg_ + "|" + trackMsg_;
}

} // namespace terra
