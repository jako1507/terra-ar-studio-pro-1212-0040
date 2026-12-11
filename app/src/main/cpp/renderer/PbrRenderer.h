// TERRA AR Studio Pro — GLES 3.2 PBR + DRS (Dynamic Resolution Scaling) + soyalar.
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <GLES3/gl3.h>
#include "assets/ModelLoader.h"
#include "ar/ArCoreEngine.h"

namespace terra {

struct ModelParams {
    float length = 6.0f, width = 8.0f, height = 5.5f;
    float rotation = 0.0f, elevation = 0.0f;
};

class PbrRenderer {
public:
    explicit PbrRenderer(ThreadOrchestrator& orch) : orch_(orch) {}
    bool initGL();
    void destroyGL();
    void resize(int w, int h);
    unsigned cameraTexture() const { return cameraTex_; }
    void setPendingModel(const std::shared_ptr<Model>& m);
    void drawFrame(const FrameData& fd, const ModelParams& params, float resScale, int shadowSize);
    std::string stats() const;
    void resetCpu();
private:
    struct Prog {
        GLuint id = 0;
        std::unordered_map<std::string, GLint> cache;
        GLint loc(const char* n) {
            auto it = cache.find(n);
            if (it != cache.end()) return it->second;
            GLint l = glGetUniformLocation(id, n);
            cache[n] = l;
            return l;
        }
    };
    struct GpuMesh { GLuint vao = 0, vbo = 0, ebo = 0; GLsizei count = 0; int material = 0; };
    struct GpuTex { GLuint id = 0; };
    bool makeProgram(Prog& p, const char* vs, const char* fs);
    void uploadPending();
    void releaseGpuModel();
    void ensureDrsFbo();
    void ensureShadow(int size);
    void drawMeshes(const FrameData& fd, const M4& model, const float* normalMat, bool blendPass);
    void setCommonUniforms(Prog& p, const FrameData& fd, const M4& lightVP, float fade, float vw, float vh);

    ThreadOrchestrator& orch_;
    int w_ = 1, h_ = 1;
    bool es32_ = true, glReady_ = false;
    unsigned cameraTex_ = 0;
    GLuint whiteTex_ = 0, quadVao_ = 0, quadVbo_ = 0;
    Prog bgProg_, bgYuvProg_, pbrProg_, depthProg_, groundProg_;
    GLuint shadowFbo_ = 0, shadowTex_ = 0;
    int shadowSize_ = 0;
    bool shadowOk_ = false;
    GLuint drsFbo_ = 0, drsColor_ = 0, drsDepth_ = 0;
    int drsW_ = 0, drsH_ = 0;
    std::mutex pendingMu_;
    std::shared_ptr<Model> pending_, model_;
    std::vector<GpuMesh> gpuMeshes_;
    std::vector<GpuTex> gpuTex_;
    mutable std::mutex statsMu_;
    std::string statsMsg_ = "Model: yo'q";
};

} // namespace terra
