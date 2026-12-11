# TERRA AR Studio Pro

Gibrid AR + 8 yadroli taqsimot + Thermal Guard.

## Arxitektura
- **Ikki rejimli AR**: ARCore `optional` — Play Store'ga majburiy yuborilmaydi. `ArCoreApk.checkAvailability()` SUPPORTED_INSTALLED bo'lsa ARCore V-SLAM + Depth API + HDR; aks holda **Native C++ V-SLAM**: Camera2 NDK (YUV 60 FPS), FAST-9 burchaklar, 3-darajali piramida Lucas-Kanade optical flow, 1000 Hz Mahony+Kalman IMU fusion, yer tekisligi bo'yicha metrik visual odometriya (kamera balandligi 1.5 m, tekis yer farazi) — oldinga yursangiz uy ichiga kirasiz.
- **ThreadOrchestrator**: 0/1 yadrolar CV (FAST+LK), 2/3 fizika/geometriya/depth/raycast, 4 IMU 1000 Hz, 5 asinxron GLB loader, 6 Thermal&FPS Guardian, 7 render. Pinning: `pthread_setaffinity_np` (API 36+) yoki `sched_setaffinity` ekvivalenti (barcha API 26+ qurilmalar).
- **Thermal Guardian**: `AThermal_getCurrentThermalStatus` (NDK manager API, API 30+; past API'da FPS-asosli rejim). MODERATE/SEVERE da Dynamic Resolution Scaling (0.6–1.0) va soya sifati 1024→512, 60 FPS barqaror.
- **Telemetriya**: FPS, harorat holati, 8 yadro yuklamasi (/proc/stat), AR rejimi, feature soni, IMU Hz, DRS masshtab.
- **GLB/OBJ**: 4-bayt chunk tekislash, qat'iy lekin spetsifikatsiyaga mos bufferView/accessor chegaralari, sparse accessor, data-URI, AImageDecoder teksturalar (API 30+), crash-proof.

## Qurish
Repoga push qiling → Actions APK ni Artifacts'dan oling. Yoki Android Studio / `gradle :app:assembleDebug` (JDK 17, NDK 26.3.11579264, CMake 3.22.1).

## Ishlatish
Kamera ruxsatini bering → sirtni skanerlang → ekranga bosing yoki "Joylash" → uy joylashadi. "Model" bilan .glb/.obj tanlang. Slayderlar: Uzunlik/Eni/Balandlik (m), Burilish (°), Qavat/Balandlik (m).
