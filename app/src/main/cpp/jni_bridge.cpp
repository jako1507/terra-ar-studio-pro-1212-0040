// TERRA AR Studio Pro — Kotlin <-> C++20 ko'prik. Barcha kirishlar try-catch bilan.
#include <jni.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>
#include <chrono>
#include "core/ThreadOrchestrator.h"
#include "cv/NativeSlam.h"
#include "ar/ArCoreEngine.h"
#include "assets/ModelLoader.h"
#include "renderer/PbrRenderer.h"

using namespace terra;

namespace {
JavaVM* gVm = nullptr;
jobject gAppCtx = nullptr;
std::unique_ptr<ThreadOrchestrator> gOrch;
std::unique_ptr<ArCoreEngine> gAr;
std::unique_ptr<NativeSlam> gSlam;
std::unique_ptr<PbrRenderer> gRenderer;

std::atomic<bool> gArPreferred{false};
std::atomic<int> gMode{0};          // 0 = aniqlanmoqda, 1 = ARCore, 2 = Native
std::atomic<bool> gSurfaceReady{false}, gResumed{false}, gEnginesStarted{false};
std::atomic<bool> gTapPend{false}, gPlacePend{false}, gResetPend{false};
std::atomic<float> gTapX{0}, gTapY{0};
int gSurfW = 1, gSurfH = 1;

std::mutex gParamsMu;
ModelParams gTargets;
Kalman1D gSmooth[5];
bool gSmoothInit = false;

std::mutex gLoaderMu;
std::string gLoaderStatus = "Loader: tayyor";

std::chrono::steady_clock::time_point gLastFrame;

JNIEnv* getEnv(bool& attached) {
    attached = false;
    JNIEnv* env = nullptr;
    if (!gVm) return nullptr;
    jint r = gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (r == JNI_EDETACHED) {
        if (gVm->AttachCurrentThread(&env, nullptr) == JNI_OK) attached = true;
        else return nullptr;
    }
    return env;
}
void dropEnv(bool attached) { if (attached && gVm) gVm->DetachCurrentThread(); }

ModelParams smoothedParams() {
    ModelParams t;
    { std::lock_guard<std::mutex> lk(gParamsMu); t = gTargets; }
    if (!gSmoothInit) {
        gSmooth[0].update(t.length); gSmooth[1].update(t.width); gSmooth[2].update(t.height);
        gSmooth[3].update(t.rotation); gSmooth[4].update(t.elevation);
        gSmoothInit = true;
    }
    ModelParams s;
    s.length = std::max(0.05f, gSmooth[0].update(t.length));
    s.width = std::max(0.05f, gSmooth[1].update(t.width));
    s.height = std::max(0.05f, gSmooth[2].update(t.height));
    s.rotation = gSmooth[3].update(t.rotation);
    s.elevation = std::max(0.0f, gSmooth[4].update(t.elevation));
    return s;
}

void tryStartEngines() {
    if (!gSurfaceReady.load() || !gResumed.load() || gEnginesStarted.load()) return;
    if (!gRenderer || !gOrch) return;
    bool arOk = false;
    if (gArPreferred.load() && gAr) {
        bool attached = false;
        JNIEnv* env = getEnv(attached);
        if (env && gAppCtx) arOk = gAr->createSession(env, gAppCtx, gRenderer->cameraTexture());
        dropEnv(attached);
        if (arOk) { gAr->resume(); gMode.store(1); }
    }
    if (!arOk) {
        if (gSlam && gSlam->start()) gMode.store(2);
        else gMode.store(0);
    }
    gEnginesStarted.store(true);
    TLOGI("AR rejimi: %s", gMode.load() == 1 ? "ARCore" : "Native V-SLAM");
}
} // namespace

extern "C" {

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeInit(JNIEnv* env, jobject, jobject appContext) {
    try {
        env->GetJavaVM(&gVm);
        if (gAppCtx) env->DeleteGlobalRef(gAppCtx);
        gAppCtx = env->NewGlobalRef(appContext);
        gOrch = std::make_unique<ThreadOrchestrator>();
        gOrch->start();
        gAr = std::make_unique<ArCoreEngine>(*gOrch);
        gSlam = std::make_unique<NativeSlam>();
        gRenderer = std::make_unique<PbrRenderer>(*gOrch);
        gRenderer->setPendingModel(ModelLoader::buildDemoHouse(*gOrch));
        TLOGI("TERRA Pro engine ishga tushdi");
    } catch (...) { TLOGE("nativeInit xato"); }
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeSetArPreference(JNIEnv*, jobject, jboolean pref) {
    gArPreferred.store(pref == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeOnResume(JNIEnv*, jobject) {
    try {
        gResumed.store(true);
        tryStartEngines();
        if (gEnginesStarted.load()) {
            if (gMode.load() == 1 && gAr) gAr->resume();
            else if (gMode.load() == 2 && gSlam && !gSlam->running()) gSlam->start();
        }
    } catch (...) { TLOGE("resume xato"); }
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeOnPause(JNIEnv*, jobject) {
    try {
        gResumed.store(false);
        if (gAr) gAr->pause();
        if (gSlam) gSlam->stop();
        gEnginesStarted.store(false);
    } catch (...) { TLOGE("pause xato"); }
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeOnSurfaceCreated(JNIEnv*, jobject) {
    try {
        if (!gRenderer || !gOrch) return;
        gOrch->pinCurrent(CoreRole::RENDER); // Yadro 7: render thread
        if (!gRenderer->initGL()) return;
        gSurfaceReady.store(true);
        tryStartEngines();
    } catch (...) { TLOGE("surfaceCreated xato"); }
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeOnSurfaceChanged(JNIEnv*, jobject, jint w, jint h) {
    try {
        gSurfW = w; gSurfH = h;
        if (gRenderer) gRenderer->resize(w, h);
        if (gAr) gAr->setSurface(w, h);
    } catch (...) { TLOGE("surfaceChanged xato"); }
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeOnDrawFrame(JNIEnv*, jobject, jint rotation) {
    try {
        if (!gRenderer || !gOrch) return;
        auto now = std::chrono::steady_clock::now();
        if (gLastFrame.time_since_epoch().count() != 0)
            gOrch->reportFrame(std::chrono::duration<float>(now - gLastFrame).count());
        gLastFrame = now;

        auto imu = gOrch->imuSnapshot();
        FrameData fd;
        int mode = gMode.load();
        if (mode == 1 && gAr) {
            fd = gAr->update(rotation, imu);
            fd.bgMode = 0;
            if (gTapPend.exchange(false) && fd.tracking) gAr->requestTap(gTapX.load(), gTapY.load());
            if (gPlacePend.exchange(false)) gAr->requestPlaceCenter();
            if (gResetPend.exchange(false)) gAr->resetAnchor();
            gOrch->tel().tracking.store(fd.tracking ? 1 : 0);
            gOrch->tel().anchor.store(fd.anchorValid ? 1 : 0);
        } else if (mode == 2 && gSlam) {
            if (gTapPend.exchange(false)) gSlam->place(gTapX.load(), gTapY.load());
            if (gPlacePend.exchange(false)) gSlam->place(float(gSurfW) * 0.5f, float(gSurfH) * 0.55f);
            if (gResetPend.exchange(false)) gSlam->reset();
            auto nat = gSlam->tick(rotation, gSurfW, gSurfH, imu, *gOrch);
            fd.sessionOk = nat.cameraOk;
            fd.tracking = nat.tracking;
            fd.bgMode = 1;
            std::memcpy(fd.view, nat.view, 64);
            std::memcpy(fd.proj, nat.proj, 64);
            std::memcpy(fd.camPos, nat.camPos, 12);
            std::memcpy(fd.bgUv, nat.bgUv, 32);
            fd.yTex = nat.yTex; fd.uvTex = nat.uvTex;
            fd.anchorValid = nat.anchorValid;
            std::memcpy(fd.anchorPos, nat.anchorPos, 12);
            fd.lightValid = false;
            for (int i = 0; i < 27; ++i) fd.sh[i] = 0;
            fd.sh[0] = 0.6f; fd.sh[1] = 0.62f; fd.sh[2] = 0.65f;
            gOrch->tel().tracking.store(nat.tracking ? 1 : 0);
            gOrch->tel().features.store(nat.features);
            gOrch->tel().anchor.store(nat.anchorValid ? 1 : 0);
        } else {
            gTapPend.exchange(false); gPlacePend.exchange(false); gResetPend.exchange(false);
        }
        gOrch->tel().mode.store(mode);
        gRenderer->drawFrame(fd, smoothedParams(), gOrch->tel().resScale.load(), gOrch->tel().shadowSize.load());
    } catch (const std::exception& e) { TLOGE("draw: %s", e.what()); }
    catch (...) { TLOGE("draw noma'lum xato"); }
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeOnTap(JNIEnv*, jobject, jfloat x, jfloat y) {
    gTapX.store(x); gTapY.store(y); gTapPend.store(true);
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativePlaceCenter(JNIEnv*, jobject) { gPlacePend.store(true); }

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeResetAnchor(JNIEnv*, jobject) { gResetPend.store(true); }

JNIEXPORT jstring JNICALL
Java_com_terra_arstudio_MainActivity_nativeLoadModel(JNIEnv* env, jobject, jobject buffer, jstring jname) {
    try {
        if (!gOrch || !gRenderer) return env->NewStringUTF("Engine tayyor emas");
        const uint8_t* data = reinterpret_cast<const uint8_t*>(env->GetDirectBufferAddress(buffer));
        jlong cap = env->GetDirectBufferCapacity(buffer);
        if (!data || cap <= 0) return env->NewStringUTF("Buffer noto'g'ri");
        if (size_t(cap) > ModelLoader::kMaxFileBytes) return env->NewStringUTF("Fayl 200MB limitdan katta");
        const char* cn = env->GetStringUTFChars(jname, nullptr);
        std::string name = cn ? cn : "model";
        env->ReleaseStringUTFChars(jname, cn);
        // Yadro 5: asinxron loader — baytlar nusxalanadi, parse fonda
        auto bytes = std::make_shared<std::vector<uint8_t>>(data, data + cap);
        {
            std::lock_guard<std::mutex> lk(gLoaderMu);
            gLoaderStatus = "Loader: yuklanmoqda — " + name;
        }
        gOrch->submitAsset([bytes, name]() {
            LoadResult r = ModelLoader::loadFromMemory(bytes->data(), bytes->size(), name, *gOrch);
            std::lock_guard<std::mutex> lk(gLoaderMu);
            if (r.model) {
                gRenderer->setPendingModel(r.model);
                gLoaderStatus = "Loader: tayyor — " + name;
            } else {
                gLoaderStatus = "Loader XATO: " + r.error;
            }
        });
        return env->NewStringUTF("Fonda yuklanmoqda (yadro 5): " + name);
    } catch (const std::exception& e) {
        return env->NewStringUTF((std::string("Xato: ") + e.what()).c_str());
    } catch (...) {
        return env->NewStringUTF("Xato: noma'lum");
    }
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeSetParams(JNIEnv*, jobject,
        jfloat length, jfloat width, jfloat height, jfloat rotation, jfloat elevation) {
    std::lock_guard<std::mutex> lk(gParamsMu);
    gTargets.length = length; gTargets.width = width; gTargets.height = height;
    gTargets.rotation = rotation; gTargets.elevation = elevation;
}

JNIEXPORT jstring JNICALL
Java_com_terra_arstudio_MainActivity_nativeGetTelemetry(JNIEnv* env, jobject) {
    std::ostringstream os;
    try {
        auto& t = gOrch->tel();
        int mode = t.mode.load();
        const char* modeStr = mode == 1 ? "ARCore V-SLAM" : (mode == 2 ? "Native V-SLAM" : "Aniqlanmoqda...");
        static const char* thermalStr[] = {"NORMAL", "LIGHT", "MODERATE", "SEVERE", "CRITICAL", "EMERGENCY", "SHUTDOWN"};
        int th = clampf(t.thermal.load(), 0, 6);
        os << "Rejim: " << modeStr
           << " | " << int(t.fps.load() + 0.5f) << " FPS (" << int(t.frameMs.load()) << " ms)\n"
           << "Harorat: " << thermalStr[th]
           << " | DRS: " << int(t.resScale.load() * 100) << "%"
           << " | Soya: " << t.shadowSize.load() << "px\n"
           << "Tracking: " << (t.tracking.load() ? "OK" : "—")
           << " | Anchor: " << (t.anchor.load() ? "LOCK" : "—")
           << " | IMU: " << int(t.imuHz.load()) << " Hz"
           << " | Feat: " << t.features.load() << "\n"
           << "Yadrolar: ";
        for (int i = 0; i < 8; ++i) os << "C" << i << ":" << t.coreLoad[i].load() << "% ";
        os << "\n";
        std::string extra;
        if (mode == 1 && gAr) extra = gAr->status();
        else if (mode == 2 && gSlam) extra = gSlam->status();
        auto sep = extra.find('|');
        if (sep != std::string::npos) extra = extra.substr(0, sep);
        os << extra << "\n" << gRenderer->stats() << "\n";
        std::lock_guard<std::mutex> lk(gLoaderMu);
        os << gLoaderStatus;
    } catch (...) { os << "Telemetriya o'qilmadi"; }
    return env->NewStringUTF(os.str().c_str());
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeDestroyGL(JNIEnv*, jobject) {
    try {
        if (gAr) gAr->destroySession(true);
        if (gRenderer) gRenderer->destroyGL();
    } catch (...) { TLOGE("destroyGL xato"); }
}

JNIEXPORT void JNICALL
Java_com_terra_arstudio_MainActivity_nativeDestroy(JNIEnv* env, jobject) {
    try {
        gResumed.store(false);
        gSurfaceReady.store(false);
        gEnginesStarted.store(false);
        if (gSlam) gSlam->stop();
        if (gAr) gAr->destroySession(false);
        if (gRenderer) gRenderer->resetCpu();
        gRenderer.reset();
        gSlam.reset();
        gAr.reset();
        if (gOrch) gOrch->stop();
        gOrch.reset();
        if (gAppCtx) { env->DeleteGlobalRef(gAppCtx); gAppCtx = nullptr; }
        TLOGI("TERRA Pro to'xtatildi");
    } catch (...) { TLOGE("destroy xato"); }
}

} // extern "C"
