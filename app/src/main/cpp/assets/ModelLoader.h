// TERRA AR Studio Pro — crash-proof GLB 2.0 / glTF / OBJ yuklovchi.
// 4-bayt chunk tekislash + qat'iy (spetsifikatsiyaga mos) bufferView/accessor chegaralari.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "math/TerraMath.h"
#include "core/ThreadOrchestrator.h"

namespace terra {

struct Vertex { float px, py, pz; float nx, ny, nz; float u, v; };
struct Material {
    float baseColor[4] = {0.82f, 0.80f, 0.78f, 1.0f};
    float emissive[3] = {0, 0, 0};
    float metallic = 0.0f, roughness = 0.85f;
    int texture = -1;
    int alphaMode = 0;
    float alphaCutoff = 0.5f;
    bool doubleSided = false;
};
struct TextureData {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    int wrapS = 0x2901, wrapT = 0x2901, minFilter = 0x2703, magFilter = 0x2601;
};
struct Mesh { std::vector<Vertex> vertices; std::vector<uint32_t> indices; int material = 0; };
struct Model {
    std::string name;
    std::vector<Mesh> meshes;
    std::vector<Material> materials;
    std::vector<TextureData> textures;
    V3 minB{0,0,0}, maxB{0,0,0};
    size_t triCount = 0;
    std::string note;
};
struct LoadResult { std::shared_ptr<Model> model; std::string error; };

class ModelLoader {
public:
    static constexpr size_t kMaxFileBytes = 200ull * 1024 * 1024;
    static LoadResult loadFromMemory(const uint8_t* data, size_t size, const std::string& name, ThreadOrchestrator& orch);
    static std::shared_ptr<Model> buildDemoHouse(ThreadOrchestrator& orch);
};

} // namespace terra
