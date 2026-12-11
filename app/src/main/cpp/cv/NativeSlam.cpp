#include "cv/NativeSlam.h"
#include <android/hardware_buffer.h>
#include <cstring>
#include <cmath>

namespace terra {
namespace {

inline float sampleBi(const uint8_t* d, int w, int h, float x, float y) {
    if (x < 0 || y < 0 || x > w - 1.001f || y > h - 1.001f) return -1.0f;
    int x0 = int(x), y0 = int(y);
    float fx = x - x0, fy = y - y0;
    const uint8_t* r0 = d + y0 * w + x0;
    const uint8_t* r1 = r0 + w;
    float a = r0[0] + (r0[1] - r0[0]) * fx;
    float b = r1[0] + (r1[1] - r0[0]) * fx;
    return a + (b - a) * fy;
}

// FAST-9 burchak tekshiruvi
const int kCircle[16][2] = {
    {0,-3},{1,-3},{2,-2},{3,-1},{3,0},{3,1},{2,2},{1,3},
    {0,3},{-1,3},{-2,2},{-3,1},{-3,0},{-3,-1},{-2,-2},{-1,-3}
};
inline float fastScore(const uint8_t* d, int w, int h, int x, int y, int thr) {
    int c = d[y * w + x];
    int b1 = c + thr, b2 = c - thr;
    int p0 = d[(y + kCircle[0][1]) * w + x + kCircle[0][0]];
    int p8 = d[(y + kCircle[8][1]) * w + x + kCircle[8][0]];
    int p4 = d[(y + kCircle[4][1]) * w + x + kCircle[4][0]];
    int p12 = d[(y + kCircle[12][1]) * w + x + kCircle[12][0]];
    int nBright = (p0 > b1) + (p8 > b1) + (p4 > b1) + (p12 > b1);
    int nDark = (p0 < b2) + (p8 < b2) + (p4 < b2) + (p12 < b2);
    if (nBright < 2 && nDark < 2) return 0;
    int vals[16];
    for (int i = 0; i < 16; ++i) vals[i] = d[(y + kCircle[i][1]) * w + x + kCircle[i][0]];
    int best = 0;
    for (int start = 0; start < 16; ++start) {
        if (vals[start] > b1) {
            int cnt = 0;
            for (int k = 0; k < 16; ++k) { if (vals[(start + k) & 15] > b1) ++cnt; else break; }
            best = std::max(best, cnt);
        } else if (vals[start] < b2) {
            int cnt = 0;
            for (int k = 0; k < 16; ++k) { if (vals[(start + k) & 15] < b2) ++cnt; else break; }
            best = std::max(best, cnt);
        }
    }
    if (best < 9) return 0;
    float s = 0;
    for (int i = 0; i < 16; ++i) s += std::abs(vals[i] - c);
    return s;
}

void onCamDisconnected(void*, ACameraDevice*) { TLOGE("Camera2 uzildi"); }
void onCamError(void*, ACameraDevice*, int err) { TLOGE("Camera2 xato: %d", err); }
void onSessClosed(void*, ACameraCaptureSession*) {}
void onSessReady(void*, ACameraCaptureSession*) {}
void onSessActive(void*, ACameraCaptureSession*) {}

} // namespace

void NativeSlam::setStat(const char* s) {
    std::lock_guard<std::mutex> lk(statMu_);
    stat_ = s;
}
std::string NativeSlam::status() const {
    std::lock_guard<std::mutex> lk(statMu_);
    return stat_;
}

bool NativeSlam::start() {
    if (camRun_.load()) return true;
    mgr_ = ACameraManager_create();
    if (!mgr_) { setStat("CameraManager yaratilmadi"); return false; }
    ACameraIdList* ids = nullptr;
    if (ACameraManager_getCameraIdList(mgr_, &ids) != ACAMERA_OK || !ids) {
        ACameraManager_delete(mgr_); mgr_ = nullptr;
        setStat("Kamera ro'yxati yo'q"); return false;
    }
    const char* backId = nullptr;
    for (int i = 0; i < ids->numCameras; ++i) {
        ACameraMetadata* meta = nullptr;
        if (ACameraManager_getCameraCharacteristics(mgr_, ids->cameraIds[i], &meta) == ACAMERA_OK && meta) {
            ACameraMetadata_const_entry e{};
            if (ACameraMetadata_getConstEntry(meta, ACAMERA_LENS_FACING, &e) == ACAMERA_OK &&
                e.data.u8[0] == ACAMERA_LENS_FACING_BACK) {
                backId = ids->cameraIds[i];
                ACameraMetadata_const_entry so{};
                if (ACameraMetadata_getConstEntry(meta, ACAMERA_SENSOR_ORIENTATION, &so) == ACAMERA_OK)
                    sensorOri_ = so.data.i32[0];
                ACameraMetadata_const_entry intr{};
                ACameraMetadata_const_entry arr{};
                if (ACameraMetadata_getConstEntry(meta, ACAMERA_LENS_INTRINSIC_CALIBRATION, &intr) == ACAMERA_OK &&
                    ACameraMetadata_getConstEntry(meta, ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE, &arr) == ACAMERA_OK &&
                    intr.count >= 5 && intr.data.f[0] > 1.0f) {
                    float sx = float(imgW_) / float(arr.data.i32[2]);
                    float sy = float(imgH_) / float(arr.data.i32[3]);
                    fx_ = intr.data.f[0] * sx; fy_ = intr.data.f[1] * sy;
                    cx_ = intr.data.f[2] * sx; cy_ = intr.data.f[3] * sy;
                } else {
                    fx_ = fy_ = float(imgW_) * 0.85f;
                    cx_ = imgW_ * 0.5f; cy_ = imgH_ * 0.5f;
                }
                ACameraMetadata_const_entry fps{};
                int bestRange[2] = {0, 0};
                if (ACameraMetadata_getConstEntry(meta, ACAMERA_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, &fps) == ACAMERA_OK) {
                    for (uint32_t k = 0; k + 1 < fps.count; k += 2) {
                        int lo = fps.data.i32[k], hi = fps.data.i32[k + 1];
                        if (hi > bestRange[1] || (hi == bestRange[1] && lo > bestRange[0])) {
                            bestRange[0] = lo; bestRange[1] = hi;
                        }
                    }
                }
                fpsRange_[0] = bestRange[0]; fpsRange_[1] = bestRange[1];
                ACameraMetadata_free(meta);
                break;
            }
            ACameraMetadata_free(meta);
        }
    }
    if (!backId) {
        ACameraManager_deleteCameraIdList(ids);
        ACameraManager_delete(mgr_); mgr_ = nullptr;
        setStat("Orqa kamera topilmadi"); return false;
    }
    std::string idStr = backId;
    ACameraManager_deleteCameraIdList(ids);

    media_status_t ms = AImageReader_newWithUsage(imgW_, imgH_, AIMAGE_FORMAT_YUV_420_888,
        AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, 3, &reader_);
    if (ms != AMEDIA_OK || !reader_) {
        ACameraManager_delete(mgr_); mgr_ = nullptr;
        setStat("ImageReader yaratilmadi"); return false;
    }
    AImageReader_getWindow(reader_, &win_);

    ACameraDevice_stateCallbacks devCb{};
    devCb.context = this;
    devCb.onDisconnected = onCamDisconnected;
    devCb.onError = onCamError;
    if (ACameraManager_openCamera(mgr_, idStr.c_str(), &devCb, &dev_) != ACAMERA_OK || !dev_) {
        AImageReader_delete(reader_); reader_ = nullptr;
        ACameraManager_delete(mgr_); mgr_ = nullptr;
        setStat("Kamera ochilmadi (ruxsat?)"); return false;
    }
    ACaptureSessionOutputContainer_create(&container_);
    ACaptureSessionOutput_create(win_, &sessOut_);
    ACaptureSessionOutputContainer_add(container_, sessOut_);
    ACameraDevice_createCaptureRequest(dev_, TEMPLATE_PREVIEW, &req_);
    ACameraOutputTarget_create(win_, &target_);
    ACaptureRequest_addTarget(req_, target_);
    if (fpsRange_[1] > 0)
        ACaptureRequest_setEntry_i32(req_, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, 2, fpsRange_);

    ACameraCaptureSession_stateCallbacks sessCb{};
    sessCb.context = this;
    sessCb.onClosed = onSessClosed;
    sessCb.onReady = onSessReady;
    sessCb.onActive = onSessActive;
    if (ACameraDevice_createCaptureSession(dev_, container_, &sessCb, &sess_) != ACAMERA_OK || !sess_) {
        stop();
        setStat("CaptureSession yaratilmadi"); return false;
    }
    if (ACameraCaptureSession_setRepeatingRequest(sess_, nullptr, 1, &req_, nullptr) != ACAMERA_OK) {
        stop();
        setStat("Repeating request rad etildi"); return false;
    }
    camRun_.store(true);
    havePrev_ = false;
    feats_.clear();
    setStat("Native SLAM: kamera 60 FPS rejimda");
    TLOGI("NativeSlam ishga tushdi: %dx%d ori=%d fps=[%d,%d]", imgW_, imgH_, sensorOri_, fpsRange_[0], fpsRange_[1]);
    return true;
}

void NativeSlam::stop() {
    camRun_.store(false);
    if (sess_) { ACameraCaptureSession_stopRepeating(sess_); ACameraCaptureSession_close(sess_); sess_ = nullptr; }
    if (req_) { ACaptureRequest_free(req_); req_ = nullptr; }
    if (target_) { ACameraOutputTarget_free(target_); target_ = nullptr; }
    if (container_) { ACaptureSessionOutputContainer_free(container_); container_ = nullptr; }
    if (sessOut_) { ACaptureSessionOutput_free(sessOut_); sessOut_ = nullptr; }
    if (dev_) { ACameraDevice_close(dev_); dev_ = nullptr; }
    if (reader_) { AImageReader_delete(reader_); reader_ = nullptr; win_ = nullptr; }
    if (mgr_) { ACameraManager_delete(mgr_); mgr_ = nullptr; }
}

void NativeSlam::buildPyramid(const uint8_t* y, int w, int h, int rowStride, Pyr& out, ThreadOrchestrator& orch) {
    // Level 0: yarim o'lcham (CV uchun), 2x2 o'rtacha
    int w0 = w / 2, h0 = h / 2;
    out.w[0] = w0; out.h[0] = h0;
    out.d[0].resize(size_t(w0) * h0);
    uint8_t* d0 = out.d[0].data();
    orch.cvFor(size_t(h0), 24, [&](size_t b, size_t e) {
        for (size_t yy = b; yy < e; ++yy) {
            const uint8_t* r0 = y + (yy * 2) * rowStride;
            const uint8_t* r1 = r0 + rowStride;
            uint8_t* dst = d0 + yy * w0;
            for (int xx = 0; xx < w0; ++xx) {
                int s = r0[xx * 2] + r0[xx * 2 + 1] + r1[xx * 2] + r1[xx * 2 + 1];
                dst[xx] = uint8_t(s >> 2);
            }
        }
    });
    for (int L = 1; L < 3; ++L) {
        int pw = out.w[L - 1], ph = out.h[L - 1];
        int cw = pw / 2, ch = ph / 2;
        out.w[L] = cw; out.h[L] = ch;
        out.d[L].resize(size_t(cw) * ch);
        const uint8_t* src = out.d[L - 1].data();
        uint8_t* dst = out.d[L].data();
        for (int yy = 0; yy < ch; ++yy)
            for (int xx = 0; xx < cw; ++xx) {
                const uint8_t* r0 = src + (yy * 2) * pw + xx * 2;
                dst[yy * cw + xx] = uint8_t((r0[0] + r0[1] + r0[pw] + r0[pw + 1]) >> 2);
            }
    }
}

void NativeSlam::detectFast(const Pyr& p, std::vector<Feat>& out, int maxFeat, ThreadOrchestrator& orch) {
    int w = p.w[0], h = p.h[0];
    const uint8_t* d = p.d[0].data();
    const int GX = 16, GY = 12;
    struct Cand { float u, v, s; };
    std::vector<std::vector<Cand>> bands(4);
    orch.cvFor(size_t(h - 8), 32, [&](size_t b, size_t e) {
        int band = int(b * 4 / size_t(h - 8));
        auto& local = bands[std::min(3, band)];
        for (size_t yy = b + 4; yy < e + 4 && yy < size_t(h - 4); ++yy) {
            for (int xx = 4; xx < w - 4; ++xx) {
                float s = fastScore(d, w, h, xx, int(yy), 20);
                if (s > 0) local.push_back({float(xx), float(yy), s});
            }
        }
    });
    // Grid NMS: har katakda eng kuchli nomzod
    std::vector<Cand> best(size_t(GX * GY), {0, 0, -1});
    for (auto& band : bands)
        for (auto& c : band) {
            int gx = std::min(GX - 1, int(c.u * GX / w));
            int gy = std::min(GY - 1, int(c.v * GY / h));
            auto& slot = best[size_t(gy * GX + gx)];
            if (c.s > slot.s) slot = c;
        }
    std::vector<Cand> all;
    for (auto& c : best) if (c.s > 0) all.push_back(c);
    std::sort(all.begin(), all.end(), [](const Cand& a, const Cand& b) { return a.s > b.s; });
    int added = 0;
    for (auto& c : all) {
        if (int(out.size()) >= maxFeat || added >= maxFeat / 2) break;
        bool near = false;
        for (auto& f : feats_) {
            float du = f.u - c.u, dv = f.v - c.v;
            if (du * du + dv * dv < 100.0f) { near = true; break; }
        }
        if (near) continue;
        Feat f;
        f.u = c.u; f.v = c.v; f.score = c.s; f.age = 0;
        out.push_back(f);
        ++added;
    }
}

bool NativeSlam::trackLK(const Pyr& prev, const Pyr& cur, float pu, float pv, float& nu, float& nv) {
    const int R = 3;
    float gx = 0, gy = 0;
    for (int L = 2; L >= 0; --L) {
        float scale = float(1 << L);
        float px = pu / scale, py = pv / scale;
        int w = prev.w[L], h = prev.h[L];
        const uint8_t* A = prev.d[L].data();
        const uint8_t* B = cur.d[L].data();
        if (px < R + 1 || py < R + 1 || px > w - R - 2 || py > h - R - 2) return false;
        float H00 = 0, H01 = 0, H11 = 0;
        float Ix[49], Iy[49], I0[49];
        int n = 0;
        for (int dy = -R; dy <= R; ++dy)
            for (int dx = -R; dx <= R; ++dx) {
                float x = px + dx, y = py + dy;
                float ix = (sampleBi(A, w, h, x + 1, y) - sampleBi(A, w, h, x - 1, y)) * 0.5f;
                float iy = (sampleBi(A, w, h, x, y + 1) - sampleBi(A, w, h, x, y - 1)) * 0.5f;
                Ix[n] = ix; Iy[n] = iy; I0[n] = sampleBi(A, w, h, x, y);
                H00 += ix * ix; H01 += ix * iy; H11 += iy * iy;
                ++n;
            }
        float det = H00 * H11 - H01 * H01;
        if (det < 1e-4f) return false;
        float i00 = H11 / det, i01 = -H01 / det, i11 = H00 / det;
        float cx = px + gx, cy = py + gy;
        for (int it = 0; it < 6; ++it) {
            if (cx < R + 1 || cy < R + 1 || cx > cur.w[L] - R - 2 || cy > cur.h[L] - R - 2) return false;
            float b0 = 0, b1 = 0;
            int k = 0;
            bool bad = false;
            for (int dy = -R; dy <= R; ++dy)
                for (int dx = -R; dx <= R; ++dx) {
                    float s = sampleBi(B, cur.w[L], cur.h[L], cx + dx, cy + dy);
                    if (s < 0) { bad = true; break; }
                    float r = s - I0[k];
                    b0 += r * Ix[k]; b1 += r * Iy[k];
                    ++k;
                }
            if (bad) return false;
            float dx = i00 * b0 + i01 * b1;
            float dy = i01 * b0 + i11 * b1;
            cx -= dx; cy -= dy;
            if (dx * dx + dy * dy < 0.0004f) break;
        }
        gx = cx - px; gy = cy - py;
    }
    nu = pu + gx; nv = pv + gy;
    if (nu < 4 || nv < 4 || nu > cur.w[0] - 5 || nv > cur.h[0] - 5) return false;
    return true;
}

// Kamera->sensor o'q映射 (sensorOrientation ga mos)
static M4 camToSensor(int sensorOri) {
    // s=90 uchun: camX=(0,1,0), camY=(1,0,0), camZ=(0,0,-1)
    M4 base{};
    base.m[0] = 0; base.m[1] = 1; base.m[2] = 0;
    base.m[4] = 1; base.m[5] = 0; base.m[6] = 0;
    base.m[8] = 0; base.m[9] = 0; base.m[10] = -1;
    base.m[15] = 1;
    float alpha = float(sensorOri - 90) * 0.0174532925f;
    return mMul(mRotZ(alpha), base);
}

void NativeSlam::computeBgAndProj(int rotation, int sw, int sh, Output& out) {
    int dispDeg = rotation * 90;
    int theta = ((sensorOri_ - dispDeg) % 360 + 360) % 360; // soat yo'nalishi
    bool swap = (theta % 180) != 0;
    float effW = swap ? float(imgH_) : float(imgW_);
    float effH = swap ? float(imgW_) : float(imgH_);
    float screenAsp = float(sw) / float(sh);
    float imgAsp = effW / effH;
    float fxCrop = 1.0f, fyCrop = 1.0f;
    if (screenAsp > imgAsp) fyCrop = imgAsp / screenAsp;
    else fxCrop = screenAsp / imgAsp;
    float rad = float(theta) * 0.0174532925f;
    float cs = std::cos(rad), sn = std::sin(rad);
    const float ndc[4][2] = {{-1,-1},{1,-1},{-1,1},{1,1}};
    for (int i = 0; i < 4; ++i) {
        float ux = ndc[i][0] * fxCrop, uy = ndc[i][1] * fyCrop;
        // displayed(y-up) -> original: soat yo'nalishiga TESKARI (ccw) burish
        float ox = ux * cs - uy * sn;
        float oy = ux * sn + uy * cs;
        out.bgUv[i * 2] = ox * 0.5f + 0.5f;
        out.bgUv[i * 2 + 1] = 0.5f - oy * 0.5f;
    }
    float fyEff = swap ? fx_ : fy_;
    float fovY = 2.0f * std::atan((effH * fyCrop * 0.5f) / fyEff);
    M4 p = mPerspective(fovY, screenAsp, 0.05f, 120.0f);
    std::memcpy(out.proj, p.m, 64);
}

bool NativeSlam::screenToRay(float x, float y, int rotation, int sw, int sh, V3& rayCam) {
    int dispDeg = rotation * 90;
    int theta = ((sensorOri_ - dispDeg) % 360 + 360) % 360;
    bool swap = (theta % 180) != 0;
    float effW = swap ? float(imgH_) : float(imgW_);
    float effH = swap ? float(imgW_) : float(imgH_);
    float screenAsp = float(sw) / float(sh);
    float imgAsp = effW / effH;
    float fxCrop = 1.0f, fyCrop = 1.0f;
    if (screenAsp > imgAsp) fyCrop = imgAsp / screenAsp;
    else fxCrop = screenAsp / imgAsp;
    float sx = 2.0f * x / float(sw) - 1.0f;
    float sy = 1.0f - 2.0f * y / float(sh);
    float ux = sx * fxCrop, uy = sy * fyCrop;
    float rad = float(theta) * 0.0174532925f;
    float cs = std::cos(rad), sn = std::sin(rad);
    float ox = ux * cs - uy * sn;
    float oy = ux * sn + uy * cs;
    float px = (ox * 0.5f + 0.5f) * float(imgW_);
    float py = (0.5f - oy * 0.5f) * float(imgH_);
    rayCam = norm({(px - cx_) / fx_, (py - cy_) / fy_, 1.0f});
    return true;
}

NativeSlam::Output NativeSlam::tick(int rotation, int sw, int sh, const ImuFusion& imu, ThreadOrchestrator& orch) {
    Output out = lastOut_;
    if (!camRun_.load()) { out.cameraOk = false; return out; }

    if (resetPend_.exchange(false)) { anchorValid_ = false; setStat("Anchor o'chirildi — qayta joylang"); }

    AImage* img = nullptr;
    bool gotFrame = false;
    if (AImageReader_acquireLatestImage(reader_, &img) == AMEDIA_OK && img) {
        int32_t w = 0, h = 0;
        AImage_getWidth(img, &w);
        AImage_getHeight(img, &h);
        uint8_t* yData = nullptr; uint8_t* uData = nullptr; uint8_t* vData = nullptr;
        int yLen = 0, uLen = 0, vLen = 0, yStride = 0, uStride = 0, vStride = 0, uPix = 0, vPix = 0;
        AImage_getPlaneData(img, 0, &yData, &yLen);
        AImage_getPlaneData(img, 1, &uData, &uLen);
        AImage_getPlaneData(img, 2, &vData, &vLen);
        AImage_getPlaneRowStride(img, 0, &yStride);
        AImage_getPlaneRowStride(img, 1, &uStride);
        AImage_getPlaneRowStride(img, 2, &vStride);
        AImage_getPlanePixelStride(img, 1, &uPix);
        AImage_getPlanePixelStride(img, 2, &vPix);
        if (yData && uData && vData && w == imgW_ && h == imgH_ && yStride >= w) {
            // UV -> interleave RG (NV21/NV12/I420 farqi avtomatik)
            uvBuf_.resize(size_t(w / 2) * (h / 2) * 2);
            bool vFirst = vData < uData; // NV21: VU tartibi
            for (int yy = 0; yy < h / 2; ++yy) {
                const uint8_t* ur = uData + yy * uStride;
                const uint8_t* vr = vData + yy * vStride;
                uint8_t* dst = uvBuf_.data() + size_t(yy) * (w / 2) * 2;
                for (int xx = 0; xx < w / 2; ++xx) {
                    uint8_t u = ur[xx * uPix], v = vr[xx * vPix];
                    if (vFirst) std::swap(u, v);
                    dst[xx * 2] = u; dst[xx * 2 + 1] = v;
                }
            }
            // GL yuklash (render thread)
            if (!yTex_) glGenTextures(1, &yTex_);
            if (!uvTex_) glGenTextures(1, &uvTex_);
            glBindTexture(GL_TEXTURE_2D, yTex_);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, yStride);
            if (w != texW_ || h != texH_) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, yData);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, GL_UNSIGNED_BYTE, yData);
            }
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glBindTexture(GL_TEXTURE_2D, uvTex_);
            if (w != texW_ || h != texH_) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, w / 2, h / 2, 0, GL_RG, GL_UNSIGNED_BYTE, uvBuf_.data());
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                texW_ = w; texH_ = h;
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w / 2, h / 2, GL_RG, GL_UNSIGNED_BYTE, uvBuf_.data());
            }
            glBindTexture(GL_TEXTURE_2D, 0);
            // CV piramidasi (Y dan)
            buildPyramid(yData, w, h, yStride, pyrCur_, orch);
            gotFrame = true;
        }
        AImage_delete(img);
    }

    // Orientatsiya: IMU fusion (1000 Hz) -> dunyo
    M4 Rws = mFromQuatPos(imu.q, {0, 0, 0});
    M4 Rwc = mMul(Rws, camToSensor(sensorOri_));
    Quat qwc = qFromM4(Rwc);

    if (gotFrame) {
        int maxFeat = orch.tel().maxFeatures.load();
        std::vector<Feat> kept;
        kept.reserve(feats_.size());
        if (havePrev_ && !feats_.empty()) {
            std::vector<float> nu(feats_.size()), nv(feats_.size());
            std::vector<uint8_t> ok(feats_.size(), 0);
            orch.cvFor(feats_.size(), 24, [&](size_t b, size_t e) {
                for (size_t i = b; i < e; ++i) {
                    float a, c;
                    if (trackLK(pyrPrev_, pyrCur_, feats_[i].u, feats_[i].v, a, c)) {
                        nu[i] = a; nv[i] = c; ok[i] = 1;
                    }
                }
            });
            // Metrik translatsiya: yer nuqtalari (world-anchored) bo'yicha 2D least squares
            float hCam = pos_.y - groundY_;
            double sx = 0, sz = 0; int cnt = 0;
            for (size_t i = 0; i < feats_.size(); ++i) {
                if (!ok[i]) continue;
                Feat f = feats_[i];
                f.u = nu[i]; f.v = nv[i]; f.age++;
                float px = f.u * 2.0f, py = f.v * 2.0f;
                V3 d = norm({(px - cx_) / fx_, (py - cy_) / fy_, 1.0f});
                V3 rayW = norm(mTransformDir(Rwc, d));
                bool ground = rayW.y < -0.08f;
                if (ground && hCam > 0.3f) {
                    float s = hCam / (-rayW.y);
                    if (s > 0.3f && s < 30.0f) {
                        if (!f.hasWorld) {
                            f.world = pos_ + rayW * s;
                            f.hasWorld = true;
                        } else {
                            V3 pred = f.world - rayW * s;
                            sx += pred.x; sz += pred.z; ++cnt;
                        }
                    }
                }
                if (f.age < 600) kept.push_back(f);
            }
            if (cnt >= 8) {
                float tx = float(sx / cnt), tz = float(sz / cnt);
                float dx = clampf(tx - pos_.x, -0.05f, 0.05f);
                float dz = clampf(tz - pos_.z, -0.05f, 0.05f);
                pos_.x = kx_.update(pos_.x + dx);
                pos_.z = kz_.update(pos_.z + dz);
            }
        }
        feats_.swap(kept);
        if (int(feats_.size()) < maxFeat * 2 / 3) {
            std::vector<Feat> fresh;
            detectFast(pyrCur_, fresh, maxFeat, orch);
            float hCam = pos_.y - groundY_;
            for (auto& f : fresh) {
                float px = f.u * 2.0f, py = f.v * 2.0f;
                V3 d = norm({(px - cx_) / fx_, (py - cy_) / fy_, 1.0f});
                V3 rayW = norm(mTransformDir(Rwc, d));
                if (rayW.y < -0.08f && hCam > 0.3f) {
                    float s = hCam / (-rayW.y);
                    if (s > 0.3f && s < 30.0f) { f.world = pos_ + rayW * s; f.hasWorld = true; }
                }
                feats_.push_back(f);
            }
        }
        pyrPrev_ = pyrCur_;
        havePrev_ = true;
    }

    lastRwc_ = Rwc;
    M4 camPose = mFromQuatPos(qwc, pos_);
    M4 view = mRigidInverse(camPose);
    std::memcpy(out.view, view.m, 64);
    out.camPos[0] = pos_.x; out.camPos[1] = pos_.y; out.camPos[2] = pos_.z;
    computeBgAndProj(rotation, sw, sh, out);
    out.yTex = yTex_; out.uvTex = uvTex_;
    out.cameraOk = texW_ > 0;
    out.features = int(feats_.size());
    out.tracking = out.cameraOk && imu.valid && out.features > 30;
    out.groundY = groundY_;

    if (placePend_.exchange(false) && out.tracking) {
        V3 rayCam;
        screenToRay(placeX_.load(), placeY_.load(), rotation, sw, sh, rayCam);
        V3 rayW = norm(mTransformDir(Rwc, rayCam));
        if (rayW.y < -0.02f) {
            float t = (groundY_ - pos_.y) / rayW.y;
            if (t > 0.3f && t < 40.0f) {
                anchorPos_ = pos_ + rayW * t;
                anchorValid_ = true;
                setStat("Uy joylashtirildi — Native World Lock");
            }
        } else {
            V3 fwd = norm({rayW.x, 0, rayW.z});
            anchorPos_ = pos_ + fwd * 3.0f;
            anchorPos_.y = groundY_;
            anchorValid_ = true;
            setStat("Uy 3 m oldinga joylashtirildi");
        }
    }
    out.anchorValid = anchorValid_;
    out.anchorPos[0] = anchorPos_.x; out.anchorPos[1] = anchorPos_.y; out.anchorPos[2] = anchorPos_.z;
    lastOut_ = out;
    return out;
}

} // namespace terra
