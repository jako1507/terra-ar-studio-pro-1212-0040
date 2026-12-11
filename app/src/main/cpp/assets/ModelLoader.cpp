#include "assets/ModelLoader.h"
#include <cstring>
#include <cstdlib>
#include <stdexcept>
#include <unordered_map>
#include <sstream>
#include <android/imagedecoder.h>
#include <android/api-level.h>

namespace terra {
namespace {

constexpr size_t kMaxVerts = 2000000;
constexpr size_t kMaxIndices = 6000000;
constexpr int kMaxTexDim = 4096;
inline size_t align4(size_t v) { return (v + 3) & ~size_t(3); }

struct JVal {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } type = NUL;
    double num = 0; bool boo = false;
    std::string str;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;
    const JVal* find(const char* k) const {
        if (type != OBJ) return nullptr;
        for (auto& kv : obj) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    double numOr(double d) const { return type == NUM ? num : d; }
    int intOr(int d) const { return type == NUM ? int(num) : d; }
    bool boolOr(bool d) const { return type == BOOL ? boo : d; }
    const char* strOr(const char* d) const { return type == STR ? str.c_str() : d; }
    size_t size() const { return type == ARR ? arr.size() : 0; }
    const JVal& at(size_t i) const {
        if (type != ARR || i >= arr.size()) throw std::runtime_error("JSON indeks chegarasi");
        return arr[i];
    }
};

class JsonParser {
public:
    JsonParser(const char* p, const char* e) : p_(p), end_(e) {}
    JVal parse() { return value(0); }
private:
    const char* p_; const char* end_;
    [[noreturn]] void fail(const char* m) { throw std::runtime_error(std::string("JSON: ") + m); }
    void ws() { while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r')) ++p_; }
    char peek() { ws(); if (p_ >= end_) fail("fayl oxiri"); return *p_; }
    void expect(char c) { if (peek() != c) fail("belgi"); ++p_; }
    void utf8(uint32_t cp, std::string& out) {
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
        else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
    }
    uint32_t hex4() {
        if (end_ - p_ < 4) fail("unicode");
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = *p_++; v <<= 4;
            if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
            else fail("hex");
        }
        return v;
    }
    std::string string() {
        expect('"');
        std::string out;
        while (p_ < end_) {
            char c = *p_++;
            if (c == '"') return out;
            if (c == '\\') {
                if (p_ >= end_) fail("escape");
                char e = *p_++;
                switch (e) {
                    case '"': out += '"'; break; case '\\': out += '\\'; break;
                    case '/': out += '/'; break; case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break; case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break; case 't': out += '\t'; break;
                    case 'u': {
                        uint32_t cp = hex4();
                        if (cp >= 0xD800 && cp <= 0xDBFF && end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
                            p_ += 2; uint32_t lo = hex4();
                            if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                        utf8(cp, out); break;
                    }
                    default: fail("escape tur");
                }
            } else out += c;
        }
        fail("yopilmagan satr");
    }
    JVal value(int depth) {
        if (depth > 64) fail("chuqur JSON");
        char c = peek();
        JVal v;
        if (c == '{') {
            ++p_; v.type = JVal::OBJ;
            if (peek() == '}') { ++p_; return v; }
            for (;;) {
                std::string key = string();
                expect(':');
                v.obj.emplace_back(std::move(key), value(depth + 1));
                char n = peek();
                if (n == ',') { ++p_; continue; }
                if (n == '}') { ++p_; break; }
                fail("objekt");
            }
        } else if (c == '[') {
            ++p_; v.type = JVal::ARR;
            if (peek() == ']') { ++p_; return v; }
            for (;;) {
                v.arr.push_back(value(depth + 1));
                char n = peek();
                if (n == ',') { ++p_; continue; }
                if (n == ']') { ++p_; break; }
                fail("massiv");
            }
        } else if (c == '"') { v.type = JVal::STR; v.str = string(); }
        else if (c == 't') { if (end_ - p_ < 4 || std::memcmp(p_, "true", 4)) fail("literal"); p_ += 4; v.type = JVal::BOOL; v.boo = true; }
        else if (c == 'f') { if (end_ - p_ < 5 || std::memcmp(p_, "false", 5)) fail("literal"); p_ += 5; v.type = JVal::BOOL; }
        else if (c == 'n') { if (end_ - p_ < 4 || std::memcmp(p_, "null", 4)) fail("literal"); p_ += 4; }
        else {
            char buf[64]; int n = 0;
            while (p_ < end_ && n < 63) {
                char d = *p_;
                if ((d >= '0' && d <= '9') || d == '-' || d == '+' || d == '.' || d == 'e' || d == 'E') buf[n++] = *p_++;
                else break;
            }
            if (n == 0) fail("raqam emas");
            buf[n] = 0;
            char* ep = nullptr;
            v.num = std::strtod(buf, &ep);
            if (ep == buf) fail("raqam");
            v.type = JVal::NUM;
        }
        return v;
    }
};

std::vector<uint8_t> base64Decode(const std::string& in) {
    static int8_t T[256];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 256; ++i) T[i] = -1;
        const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) T[uint8_t(A[i])] = int8_t(i);
        init = true;
    }
    std::vector<uint8_t> out;
    out.reserve(in.size() * 3 / 4);
    uint32_t acc = 0; int bits = 0;
    for (char c : in) {
        if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
        int8_t v = T[uint8_t(c)];
        if (v < 0) throw std::runtime_error("Base64 belgisi");
        acc = (acc << 6) | uint32_t(v); bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(uint8_t((acc >> bits) & 0xFF)); }
    }
    return out;
}

struct Buf { const uint8_t* data = nullptr; size_t size = 0; };
int compCount(const char* t) {
    if (!std::strcmp(t, "SCALAR")) return 1;
    if (!std::strcmp(t, "VEC2")) return 2;
    if (!std::strcmp(t, "VEC3")) return 3;
    if (!std::strcmp(t, "VEC4")) return 4;
    throw std::runtime_error("Accessor turi mos emas");
}
int compSize(int ct) {
    switch (ct) { case 5120: case 5121: return 1; case 5122: case 5123: return 2; case 5125: case 5126: return 4; }
    throw std::runtime_error("componentType noto'g'ri");
}
float readComp(const uint8_t* p, int ct, bool norm) {
    switch (ct) {
        case 5120: { int8_t v; std::memcpy(&v, p, 1); return norm ? std::max(float(v) / 127.0f, -1.0f) : float(v); }
        case 5121: { uint8_t v = *p; return norm ? float(v) / 255.0f : float(v); }
        case 5122: { int16_t v; std::memcpy(&v, p, 2); return norm ? std::max(float(v) / 32767.0f, -1.0f) : float(v); }
        case 5123: { uint16_t v; std::memcpy(&v, p, 2); return norm ? float(v) / 65535.0f : float(v); }
        case 5125: { uint32_t v; std::memcpy(&v, p, 4); return float(v); }
        case 5126: { float v; std::memcpy(&v, p, 4); return v; }
    }
    return 0;
}
const JVal& arrItem(const JVal* a, int i, const char* what) {
    if (!a || a->type != JVal::ARR || i < 0 || size_t(i) >= a->arr.size())
        throw std::runtime_error(std::string(what) + " indeksi noto'g'ri");
    return a->at(size_t(i));
}

// Accessor o'qish: bufferView chegaralari glTF 2.0 spetsifikatsiyasi bo'yicha qat'iy,
// lekin to'g'ri hisoblangan: (count-1)*stride + comps*compSize + byteOffset <= byteLength.
void readAccessor(const JVal& root, const std::vector<Buf>& buffers, int accIdx,
                  std::vector<float>& out, int& comps, size_t& count) {
    const JVal& acc = arrItem(root.find("accessors"), accIdx, "accessor");
    comps = compCount(acc.find("type") ? acc.find("type")->strOr("SCALAR") : "SCALAR");
    int ct = acc.find("componentType") ? acc.find("componentType")->intOr(5126) : 5126;
    count = size_t(std::max(0.0, acc.find("count") ? acc.find("count")->numOr(0) : 0));
    bool norm = acc.find("normalized") && acc.find("normalized")->boolOr(false);
    size_t total = count * size_t(comps);
    if (total > kMaxVerts * 4) throw std::runtime_error("Accessor juda katta");
    out.assign(total, 0.0f);
    const JVal* bvRef = acc.find("bufferView");
    if (bvRef) {
        const JVal& bv = arrItem(root.find("bufferViews"), bvRef->intOr(-1), "bufferView");
        int bufIdx = bv.find("buffer") ? bv.find("buffer")->intOr(-1) : -1;
        if (bufIdx < 0 || size_t(bufIdx) >= buffers.size()) throw std::runtime_error("buffer topilmadi");
        const Buf& buf = buffers[size_t(bufIdx)];
        size_t bvOff = size_t(std::max(0.0, bv.find("byteOffset") ? bv.find("byteOffset")->numOr(0) : 0));
        size_t bvLen = bv.find("byteLength") ? size_t(std::max(0.0, bv.find("byteLength")->numOr(0) : 0))
                                             : (buf.size > bvOff ? buf.size - bvOff : 0);
        if (bvOff > buf.size || bvLen > buf.size - bvOff) throw std::runtime_error("bufferView chegarasi (buzilgan fayl)");
        size_t accOff = size_t(std::max(0.0, acc.find("byteOffset") ? acc.find("byteOffset")->numOr(0) : 0));
        size_t cs = size_t(compSize(ct));
        size_t stride = bv.find("byteStride") ? size_t(std::max(0.0, bv.find("byteStride")->numOr(0) : 0)) : 0;
        if (stride == 0) stride = cs * size_t(comps);
        size_t needed = count ? (count - 1) * stride + cs * size_t(comps) : 0;
        if (accOff + needed > bvLen) throw std::runtime_error("accessor bufferView ichiga sig'maydi (buzilgan fayl)");
        const uint8_t* base = buf.data + bvOff + accOff;
        for (size_t i = 0; i < count; ++i)
            for (int c = 0; c < comps; ++c)
                out[i * size_t(comps) + size_t(c)] = readComp(base + i * stride + size_t(c) * cs, ct, norm);
    }
    // Sparse accessor substitutsiyasi (to'liq qo'llab-quvvatlanadi)
    if (const JVal* sp = acc.find("sparse")) {
        int sc = sp->find("count") ? sp->find("count")->intOr(0) : 0;
        if (sc > 0 && size_t(sc) <= count) {
            const JVal* si = sp->find("indices");
            const JVal* sv = sp->find("values");
            if (si && sv) {
                const JVal& ibv = arrItem(root.find("bufferViews"), si->find("bufferView")->intOr(-1), "sparse indices bv");
                const JVal& vbv = arrItem(root.find("bufferViews"), sv->find("bufferView")->intOr(-1), "sparse values bv");
                int ict = si->find("componentType") ? si->find("componentType")->intOr(5125) : 5125;
                auto readBuf = [&](const JVal& bv, const JVal& offJ, size_t extra) -> const uint8_t* {
                    int bi = bv.find("buffer") ? bv.find("buffer")->intOr(-1) : -1;
                    if (bi < 0 || size_t(bi) >= buffers.size()) throw std::runtime_error("sparse buffer yo'q");
                    size_t off = size_t(std::max(0.0, bv.find("byteOffset") ? bv.find("byteOffset")->numOr(0) : 0));
                    off += size_t(std::max(0.0, offJ ? offJ->numOr(0) : 0));
                    if (off + extra > buffers[size_t(bi)].size) throw std::runtime_error("sparse chegara");
                    return buffers[size_t(bi)].data + off;
                };
                size_t ics = size_t(compSize(ict));
                size_t vcs = size_t(compSize(ct));
                const uint8_t* ip = readBuf(ibv, si->find("byteOffset"), size_t(sc) * ics);
                const uint8_t* vp = readBuf(vbv, sv->find("byteOffset"), size_t(sc) * vcs * size_t(comps));
                for (int i = 0; i < sc; ++i) {
                    size_t idx = size_t(readComp(ip + size_t(i) * ics, ict, false));
                    if (idx >= count) continue;
                    for (int c = 0; c < comps; ++c)
                        out[idx * size_t(comps) + size_t(c)] = readComp(vp + (size_t(i) * comps + c) * vcs, ct, norm);
                }
            }
        }
    }
}

bool decodeImage(const uint8_t* data, size_t size, TextureData& tex) {
    if (size == 0 || size > 64ull * 1024 * 1024) return false;
    if (android_get_device_api_level() < 30) return false;
    if (__builtin_available(android 30, *)) {
        AImageDecoder* dec = nullptr;
        if (AImageDecoder_createFromBuffer(data, size, &dec) != ANDROID_IMAGE_DECODER_SUCCESS || !dec) return false;
        AImageDecoder_setAndroidBitmapFormat(dec, ANDROID_BITMAP_FORMAT_RGBA_8888);
        const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(dec);
        int w = AImageDecoderHeaderInfo_getWidth(info);
        int h = AImageDecoderHeaderInfo_getHeight(info);
        if (w <= 0 || h <= 0 || w > kMaxTexDim || h > kMaxTexDim) { AImageDecoder_delete(dec); return false; }
        size_t stride = AImageDecoder_getMinimumStride(dec);
        tex.rgba.resize(stride * size_t(h));
        int r = AImageDecoder_decodeImage(dec, tex.rgba.data(), stride, tex.rgba.size());
        AImageDecoder_delete(dec);
        if (r != ANDROID_IMAGE_DECODER_SUCCESS) { tex.rgba.clear(); return false; }
        tex.w = w; tex.h = h;
        return true;
    }
    return false;
}

M4 nodeMatrix(const JVal& node) {
    if (const JVal* m = node.find("matrix"); m && m->size() == 16) {
        M4 r{};
        for (int i = 0; i < 16; ++i) r.m[i] = float(m->at(size_t(i)).numOr(0));
        return r;
    }
    Quat q{};
    if (const JVal* r = node.find("rotation"); r && r->size() == 4)
        q = {float(r->at(0).numOr(0)), float(r->at(1).numOr(0)), float(r->at(2).numOr(0)), float(r->at(3).numOr(1))};
    V3 t{0,0,0}, s{1,1,1};
    if (const JVal* v = node.find("translation"); v && v->size() == 3)
        t = {float(v->at(0).numOr(0)), float(v->at(1).numOr(0)), float(v->at(2).numOr(0))};
    if (const JVal* v = node.find("scale"); v && v->size() == 3)
        s = {float(v->at(0).numOr(1)), float(v->at(1).numOr(1)), float(v->at(2).numOr(1))};
    return mMul(mTranslate(t.x, t.y, t.z), mMul(mFromQuatPos(qNorm(q), {0,0,0}), mScale(s.x, s.y, s.z)));
}

void computeSmoothNormals(Mesh& m, ThreadOrchestrator& orch) {
    for (auto& v : m.vertices) { v.nx = v.ny = v.nz = 0; }
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        uint32_t a = m.indices[i], b = m.indices[i + 1], c = m.indices[i + 2];
        if (a >= m.vertices.size() || b >= m.vertices.size() || c >= m.vertices.size()) continue;
        Vertex& A = m.vertices[a]; Vertex& B = m.vertices[b]; Vertex& C = m.vertices[c];
        V3 n = cross({B.px - A.px, B.py - A.py, B.pz - A.pz}, {C.px - A.px, C.py - A.py, C.pz - A.pz});
        A.nx += n.x; A.ny += n.y; A.nz += n.z;
        B.nx += n.x; B.ny += n.y; B.nz += n.z;
        C.nx += n.x; C.ny += n.y; C.nz += n.z;
    }
    orch.physFor(m.vertices.size(), 4096, [&m](size_t b, size_t e) {
        for (size_t i = b; i < e; ++i) {
            Vertex& v = m.vertices[i];
            V3 n = norm({v.nx, v.ny, v.nz});
            v.nx = n.x; v.ny = n.y; v.nz = n.z;
        }
    });
}

void finalize(const std::shared_ptr<Model>& model, ThreadOrchestrator& orch) {
    if (model->meshes.empty()) throw std::runtime_error("Modelda geometriya yo'q");
    model->minB = {1e30f, 1e30f, 1e30f};
    model->maxB = {-1e30f, -1e30f, -1e30f};
    model->triCount = 0;
    size_t tv = 0, ti = 0;
    for (auto& m : model->meshes) {
        tv += m.vertices.size(); ti += m.indices.size();
        if (tv > kMaxVerts || ti > kMaxIndices) throw std::runtime_error("Model juda katta (2M vertex limit)");
        bool need = true;
        for (auto& v : m.vertices) if (v.nx != 0 || v.ny != 0 || v.nz != 0) { need = false; break; }
        if (need) computeSmoothNormals(m, orch);
        for (auto& v : m.vertices) {
            model->minB.x = std::min(model->minB.x, v.px); model->maxB.x = std::max(model->maxB.x, v.px);
            model->minB.y = std::min(model->minB.y, v.py); model->maxB.y = std::max(model->maxB.y, v.py);
            model->minB.z = std::min(model->minB.z, v.pz); model->maxB.z = std::max(model->maxB.z, v.pz);
        }
        model->triCount += m.indices.size() / 3;
    }
    if (model->materials.empty()) model->materials.emplace_back();
}

std::shared_ptr<Model> loadGltf(const uint8_t* data, size_t size, const std::string& name,
                                const uint8_t* binChunk, size_t binSize, ThreadOrchestrator& orch) {
    JsonParser parser(reinterpret_cast<const char*>(data), reinterpret_cast<const char*>(data) + size);
    JVal root = parser.parse();
    if (root.type != JVal::OBJ) throw std::runtime_error("glTF ildizi objekt emas");
    auto model = std::make_shared<Model>();
    model->name = name;

    std::vector<std::vector<uint8_t>> owned;
    std::vector<Buf> buffers;
    const JVal* jbufs = root.find("buffers");
    size_t nBuf = jbufs ? jbufs->size() : 0;
    owned.reserve(nBuf);
    for (size_t i = 0; i < nBuf; ++i) {
        const JVal& b = jbufs->at(i);
        const JVal* uri = b.find("uri");
        if (!uri) {
            if (i == 0 && binChunk && binSize) buffers.push_back({binChunk, binSize});
            else buffers.push_back({nullptr, 0});
        } else {
            std::string u = uri->strOr("");
            auto pos = u.find("base64,");
            if (u.rfind("data:", 0) == 0 && pos != std::string::npos) {
                owned.push_back(base64Decode(u.substr(pos + 7)));
                buffers.push_back({owned.back().data(), owned.back().size()});
            } else {
                throw std::runtime_error("Tashqi .bin topilmadi — GLB (ichki binar) ishlating");
            }
        }
    }

    const JVal* jimages = root.find("images");
    const JVal* jtextures = root.find("textures");
    const JVal* jsamplers = root.find("samplers");
    std::vector<int> imageToTex;
    if (jimages) {
        imageToTex.resize(jimages->size(), -1);
        for (size_t i = 0; i < jimages->size(); ++i) {
            const JVal& img = jimages->at(i);
            TextureData tex;
            bool ok = false;
            if (const JVal* bvr = img.find("bufferView")) {
                const JVal& bv = arrItem(root.find("bufferViews"), bvr->intOr(-1), "image bv");
                int bi = bv.find("buffer") ? bv.find("buffer")->intOr(-1) : -1;
                if (bi >= 0 && size_t(bi) < buffers.size()) {
                    size_t off = size_t(std::max(0.0, bv.find("byteOffset") ? bv.find("byteOffset")->numOr(0) : 0));
                    size_t len = size_t(std::max(0.0, bv.find("byteLength") ? bv.find("byteLength")->numOr(0) : 0));
                    if (off <= buffers[size_t(bi)].size && len <= buffers[size_t(bi)].size - off)
                        ok = decodeImage(buffers[size_t(bi)].data + off, len, tex);
                }
            } else if (const JVal* uri = img.find("uri")) {
                std::string u = uri->strOr("");
                auto pos = u.find("base64,");
                if (u.rfind("data:", 0) == 0 && pos != std::string::npos) {
                    auto bytes = base64Decode(u.substr(pos + 7));
                    ok = decodeImage(bytes.data(), bytes.size(), tex);
                }
            }
            if (ok) { imageToTex[i] = int(model->textures.size()); model->textures.push_back(std::move(tex)); }
        }
    }
    if (jtextures && jsamplers) {
        for (size_t i = 0; i < jtextures->size(); ++i) {
            const JVal& t = jtextures->at(i);
            int src = t.find("source") ? t.find("source")->intOr(-1) : -1;
            int smp = t.find("sampler") ? t.find("sampler")->intOr(-1) : -1;
            if (src < 0 || size_t(src) >= imageToTex.size() || imageToTex[size_t(src)] < 0) continue;
            if (smp < 0 || size_t(smp) >= jsamplers->size()) continue;
            const JVal& s = jsamplers->at(size_t(smp));
            TextureData& td = model->textures[size_t(imageToTex[size_t(src)])];
            td.wrapS = s.find("wrapS") ? s.find("wrapS")->intOr(0x2901) : 0x2901;
            td.wrapT = s.find("wrapT") ? s.find("wrapT")->intOr(0x2901) : 0x2901;
            td.magFilter = s.find("magFilter") ? s.find("magFilter")->intOr(0x2601) : 0x2601;
            int minF = s.find("minFilter") ? s.find("minFilter")->intOr(0x2703) : 0x2703;
            td.minFilter = (minF == 0x2600 || minF == 0x2601) ? 0x2601 : minF;
        }
    }

    if (const JVal* jmats = root.find("materials")) {
        for (size_t i = 0; i < jmats->size(); ++i) {
            const JVal& jm = jmats->at(i);
            Material mat;
            if (const JVal* pbr = jm.find("pbrMetallicRoughness")) {
                if (const JVal* bc = pbr->find("baseColorFactor"); bc && bc->size() == 4)
                    for (int c = 0; c < 4; ++c) mat.baseColor[c] = float(bc->at(size_t(c)).numOr(1));
                mat.metallic = float(pbr->find("metallicFactor") ? pbr->find("metallicFactor")->numOr(1) : 1);
                mat.roughness = float(pbr->find("roughnessFactor") ? pbr->find("roughnessFactor")->numOr(1) : 1);
                if (const JVal* bt = pbr->find("baseColorTexture")) {
                    int ti = bt->find("index") ? bt->find("index")->intOr(-1) : -1;
                    if (ti >= 0 && jtextures && size_t(ti) < jtextures->size()) {
                        int src = jtextures->at(size_t(ti)).find("source") ? jtextures->at(size_t(ti)).find("source")->intOr(-1) : -1;
                        if (src >= 0 && size_t(src) < imageToTex.size()) mat.texture = imageToTex[size_t(src)];
                    }
                }
            }
            if (const JVal* em = jm.find("emissiveFactor"); em && em->size() == 3)
                for (int c = 0; c < 3; ++c) mat.emissive[c] = float(em->at(size_t(c)).numOr(0));
            mat.doubleSided = jm.find("doubleSided") && jm.find("doubleSided")->boolOr(false);
            std::string am = jm.find("alphaMode") ? jm.find("alphaMode")->strOr("OPAQUE") : "OPAQUE";
            mat.alphaMode = am == "MASK" ? 1 : (am == "BLEND" ? 2 : 0);
            mat.alphaCutoff = float(jm.find("alphaCutoff") ? jm.find("alphaCutoff")->numOr(0.5) : 0.5);
            model->materials.push_back(mat);
        }
    }
    if (model->materials.empty()) model->materials.emplace_back();

    const JVal* jmeshes = root.find("meshes");
    const JVal* jnodes = root.find("nodes");
    if (!jmeshes) throw std::runtime_error("glTF da meshes yo'q");

    auto emitMesh = [&](int meshIdx, const M4& world) {
        const JVal& jm = arrItem(jmeshes, meshIdx, "mesh");
        const JVal* prims = jm.find("primitives");
        if (!prims) return;
        float nm[9]; mNormalMatrix(world, nm);
        for (size_t p = 0; p < prims->size(); ++p) {
            const JVal& prim = prims->at(p);
            int mode = prim.find("mode") ? prim.find("mode")->intOr(4) : 4;
            if (mode != 4 && mode != 5 && mode != 6) continue;
            const JVal* attrs = prim.find("attributes");
            if (!attrs || !attrs->find("POSITION")) continue;
            std::vector<float> pos, nrm, uv; int pc = 3, nc = 3, uc = 2; size_t pn = 0, nn = 0, un = 0;
            readAccessor(root, buffers, attrs->find("POSITION")->intOr(-1), pos, pc, pn);
            if (pc != 3 || pn == 0) continue;
            if (const JVal* a = attrs->find("NORMAL")) readAccessor(root, buffers, a->intOr(-1), nrm, nc, nn);
            if (const JVal* a = attrs->find("TEXCOORD_0")) readAccessor(root, buffers, a->intOr(-1), uv, uc, un);
            std::vector<uint32_t> idx;
            if (const JVal* ji = prim.find("indices")) {
                std::vector<float> raw; int ic = 1; size_t in = 0;
                readAccessor(root, buffers, ji->intOr(-1), raw, ic, in);
                idx.reserve(in);
                for (float f : raw) {
                    if (f < 0 || f >= float(pn)) throw std::runtime_error("glTF indeks chegarasi");
                    idx.push_back(uint32_t(f));
                }
            } else {
                idx.resize(pn);
                for (size_t i = 0; i < pn; ++i) idx[i] = uint32_t(i);
            }
            if (mode == 5 && idx.size() >= 3) {
                std::vector<uint32_t> tri;
                for (size_t i = 0; i + 2 < idx.size(); ++i) {
                    if (i & 1) { tri.push_back(idx[i + 1]); tri.push_back(idx[i]); tri.push_back(idx[i + 2]); }
                    else { tri.push_back(idx[i]); tri.push_back(idx[i + 1]); tri.push_back(idx[i + 2]); }
                }
                idx.swap(tri);
            } else if (mode == 6 && idx.size() >= 3) {
                std::vector<uint32_t> tri;
                for (size_t i = 1; i + 1 < idx.size(); ++i) { tri.push_back(idx[0]); tri.push_back(idx[i]); tri.push_back(idx[i + 1]); }
                idx.swap(tri);
            }
            Mesh mesh;
            mesh.material = prim.find("material") ? prim.find("material")->intOr(0) : 0;
            if (mesh.material < 0 || size_t(mesh.material) >= model->materials.size()) mesh.material = 0;
            mesh.vertices.resize(pn);
            for (size_t i = 0; i < pn; ++i) {
                V3 wp = mTransformPoint(world, {pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]});
                V3 wn{0,0,0};
                if (nn == pn && nc == 3) {
                    V3 ln{nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]};
                    wn = norm({nm[0] * ln.x + nm[3] * ln.y + nm[6] * ln.z,
                               nm[1] * ln.x + nm[4] * ln.y + nm[7] * ln.z,
                               nm[2] * ln.x + nm[5] * ln.y + nm[8] * ln.z});
                }
                float u = (un == pn && uc >= 2) ? uv[i * size_t(uc)] : 0.0f;
                float v = (un == pn && uc >= 2) ? uv[i * size_t(uc) + 1] : 0.0f;
                mesh.vertices[i] = {wp.x, wp.y, wp.z, wn.x, wn.y, wn.z, u, v};
            }
            mesh.indices = std::move(idx);
            model->meshes.push_back(std::move(mesh));
        }
    };

    if (jnodes) {
        std::vector<bool> isChild(jnodes->size(), false);
        std::vector<int> roots;
        const JVal* jscenes = root.find("scenes");
        if (jscenes && jscenes->size() > 0) {
            int si = root.find("scene") ? root.find("scene")->intOr(0) : 0;
            if (si < 0 || size_t(si) >= jscenes->size()) si = 0;
            if (const JVal* ns = jscenes->at(size_t(si)).find("nodes"))
                for (size_t i = 0; i < ns->size(); ++i) roots.push_back(ns->at(i).intOr(-1));
        }
        for (size_t i = 0; i < jnodes->size(); ++i)
            if (const JVal* ch = jnodes->at(i).find("children"))
                for (size_t c = 0; c < ch->size(); ++c) {
                    int ci = ch->at(c).intOr(-1);
                    if (ci >= 0 && size_t(ci) < jnodes->size()) isChild[size_t(ci)] = true;
                }
        if (roots.empty())
            for (size_t i = 0; i < jnodes->size(); ++i) if (!isChild[i]) roots.push_back(int(i));
        std::vector<std::pair<int, M4>> stack;
        for (int r : roots) if (r >= 0 && size_t(r) < jnodes->size()) stack.emplace_back(r, mIdentity());
        int guard = 0;
        while (!stack.empty()) {
            if (++guard > 100000) throw std::runtime_error("Node grafi juda katta");
            auto [ni, parent] = stack.back(); stack.pop_back();
            const JVal& node = jnodes->at(size_t(ni));
            M4 w = mMul(parent, nodeMatrix(node));
            if (const JVal* m = node.find("mesh")) emitMesh(m->intOr(-1), w);
            if (const JVal* ch = node.find("children"))
                for (size_t c = 0; c < ch->size(); ++c) {
                    int ci = ch->at(c).intOr(-1);
                    if (ci >= 0 && size_t(ci) < jnodes->size()) stack.emplace_back(ci, w);
                }
        }
        if (model->meshes.empty())
            for (size_t i = 0; i < jnodes->size(); ++i)
                if (const JVal* m = jnodes->at(i).find("mesh")) emitMesh(m->intOr(-1), nodeMatrix(jnodes->at(i)));
    }
    if (model->meshes.empty()) throw std::runtime_error("Chiziladigan mesh topilmadi");
    finalize(model, orch);
    return model;
}

std::shared_ptr<Model> loadObj(const uint8_t* data, size_t size, const std::string& name, ThreadOrchestrator& orch) {
    auto model = std::make_shared<Model>();
    model->name = name;
    model->materials.emplace_back();
    std::vector<float> P, N, T;
    Mesh mesh;
    std::unordered_map<uint64_t, uint32_t> cache;
    cache.reserve(1 << 16);
    std::istringstream in(std::string(reinterpret_cast<const char*>(data), size));
    std::string line;
    size_t lineNo = 0;
    auto resolve = [](long v, size_t count) -> long {
        if (v > 0) return v - 1;
        if (v < 0) return long(count) + v;
        return -1;
    };
    while (std::getline(in, line)) {
        if (++lineNo > 4000000) throw std::runtime_error("OBJ juda uzun");
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        std::string tag; ls >> tag;
        if (tag == "v") { float x, y, z; if (ls >> x >> y >> z) { P.push_back(x); P.push_back(y); P.push_back(z); } }
        else if (tag == "vn") { float x, y, z; if (ls >> x >> y >> z) { N.push_back(x); N.push_back(y); N.push_back(z); } }
        else if (tag == "vt") { float u, v; if (ls >> u >> v) { T.push_back(u); T.push_back(v); } }
        else if (tag == "f") {
            std::vector<uint32_t> face;
            std::string tok;
            while (ls >> tok) {
                long vi = 0, ti = 0, ni = 0;
                const char* s = tok.c_str();
                char* e = nullptr;
                vi = std::strtol(s, &e, 10);
                if (e && *e == '/') {
                    s = e + 1;
                    if (*s != '/' && *s != 0) ti = std::strtol(s, &e, 10); else e = const_cast<char*>(s);
                    if (e && *e == '/') ni = std::strtol(e + 1, nullptr, 10);
                }
                long p = resolve(vi, P.size() / 3);
                if (p < 0 || size_t(p) >= P.size() / 3) throw std::runtime_error("OBJ vertex indeks (satr " + std::to_string(lineNo) + ")");
                long t = ti ? resolve(ti, T.size() / 2) : -1;
                long n = ni ? resolve(ni, N.size() / 3) : -1;
                if (t >= long(T.size() / 2)) t = -1;
                if (n >= long(N.size() / 3)) n = -1;
                uint64_t key = (uint64_t(p + 1) << 42) | (uint64_t(t + 1) << 21) | uint64_t(n + 1);
                auto it = cache.find(key);
                uint32_t idx;
                if (it != cache.end()) idx = it->second;
                else {
                    if (mesh.vertices.size() >= kMaxVerts) throw std::runtime_error("OBJ juda katta");
                    Vertex v{};
                    v.px = P[size_t(p) * 3]; v.py = P[size_t(p) * 3 + 1]; v.pz = P[size_t(p) * 3 + 2];
                    if (n >= 0) { v.nx = N[size_t(n) * 3]; v.ny = N[size_t(n) * 3 + 1]; v.nz = N[size_t(n) * 3 + 2]; }
                    if (t >= 0) { v.u = T[size_t(t) * 2]; v.v = T[size_t(t) * 2 + 1]; }
                    idx = uint32_t(mesh.vertices.size());
                    mesh.vertices.push_back(v);
                    cache.emplace(key, idx);
                }
                face.push_back(idx);
            }
            for (size_t i = 1; i + 1 < face.size(); ++i) {
                mesh.indices.push_back(face[0]);
                mesh.indices.push_back(face[i]);
                mesh.indices.push_back(face[i + 1]);
            }
        }
    }
    if (mesh.indices.empty()) throw std::runtime_error("OBJ da uchburchak yo'q");
    model->meshes.push_back(std::move(mesh));
    model->note = "OBJ: standart PBR material";
    finalize(model, orch);
    return model;
}

void addBox(Mesh& m, float cx, float cy, float cz, float sx, float sy, float sz) {
    static const float faces[6][3][3] = {
        {{0,0,1},{1,0,0},{0,1,0}}, {{0,0,-1},{-1,0,0},{0,1,0}},
        {{1,0,0},{0,0,-1},{0,1,0}}, {{-1,0,0},{0,0,1},{0,1,0}},
        {{0,1,0},{1,0,0},{0,0,-1}}, {{0,-1,0},{1,0,0},{0,0,1}}
    };
    for (auto& f : faces) {
        V3 n{f[0][0], f[0][1], f[0][2]}, u{f[1][0], f[1][1], f[1][2]}, v{f[2][0], f[2][1], f[2][2]};
        float hu = (std::fabs(u.x) * sx + std::fabs(u.y) * sy + std::fabs(u.z) * sz) * 0.5f;
        float hv = (std::fabs(v.x) * sx + std::fabs(v.y) * sy + std::fabs(v.z) * sz) * 0.5f;
        float hn = (std::fabs(n.x) * sx + std::fabs(n.y) * sy + std::fabs(n.z) * sz) * 0.5f;
        V3 c{cx + n.x * hn, cy + n.y * hn, cz + n.z * hn};
        uint32_t base = uint32_t(m.vertices.size());
        const float us[4] = {-1, 1, 1, -1}, vs[4] = {-1, -1, 1, 1};
        for (int i = 0; i < 4; ++i) {
            Vertex vert{};
            vert.px = c.x + u.x * us[i] * hu + v.x * vs[i] * hv;
            vert.py = c.y + u.y * us[i] * hu + v.y * vs[i] * hv;
            vert.pz = c.z + u.z * us[i] * hu + v.z * vs[i] * hv;
            vert.nx = n.x; vert.ny = n.y; vert.nz = n.z;
            vert.u = (us[i] + 1) * 0.5f; vert.v = (vs[i] + 1) * 0.5f;
            m.vertices.push_back(vert);
        }
        m.indices.insert(m.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
}

} // namespace

std::shared_ptr<Model> ModelLoader::buildDemoHouse(ThreadOrchestrator& orch) {
    auto model = std::make_shared<Model>();
    model->name = "TERRA Demo Uy";
    Material walls; walls.baseColor[0] = 0.93f; walls.baseColor[1] = 0.91f; walls.baseColor[2] = 0.87f; walls.roughness = 0.9f;
    Material roof; roof.baseColor[0] = 0.62f; roof.baseColor[1] = 0.27f; roof.baseColor[2] = 0.20f; roof.roughness = 0.7f;
    Material door; door.baseColor[0] = 0.36f; door.baseColor[1] = 0.23f; door.baseColor[2] = 0.13f; door.roughness = 0.6f;
    Material glass; glass.baseColor[0] = 0.45f; glass.baseColor[1] = 0.66f; glass.baseColor[2] = 0.82f; glass.roughness = 0.15f; glass.metallic = 0.2f;
    model->materials = {walls, roof, door, glass};
    Mesh mw; mw.material = 0;
    addBox(mw, 0.0f, 0.35f, 0.0f, 1.0f, 0.7f, 0.8f);
    model->meshes.push_back(std::move(mw));
    Mesh mr; mr.material = 1;
    {
        float x0 = -0.56f, x1 = 0.56f, y0 = 0.70f, y1 = 1.02f, z0 = -0.46f, z1 = 0.46f;
        auto quad = [&](V3 a, V3 b, V3 c, V3 d) {
            V3 n = norm(cross(b - a, d - a));
            uint32_t base = uint32_t(mr.vertices.size());
            V3 pts[4] = {a, b, c, d};
            const float uv[4][2] = {{0,0},{1,0},{1,1},{0,1}};
            for (int i = 0; i < 4; ++i)
                mr.vertices.push_back({pts[i].x, pts[i].y, pts[i].z, n.x, n.y, n.z, uv[i][0], uv[i][1]});
            mr.indices.insert(mr.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        };
        auto tri = [&](V3 a, V3 b, V3 c) {
            V3 n = norm(cross(b - a, c - a));
            uint32_t base = uint32_t(mr.vertices.size());
            V3 pts[3] = {a, b, c};
            for (int i = 0; i < 3; ++i)
                mr.vertices.push_back({pts[i].x, pts[i].y, pts[i].z, n.x, n.y, n.z, float(i), 0.0f});
            mr.indices.insert(mr.indices.end(), {base, base + 1, base + 2});
        };
        quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, 0}, {x0, y1, 0});
        quad({x1, y0, z0}, {x0, y0, z0}, {x0, y1, 0}, {x1, y1, 0});
        tri({x1, y0, z1}, {x1, y0, z0}, {x1, y1, 0});
        tri({x0, y0, z0}, {x0, y0, z1}, {x0, y1, 0});
    }
    model->meshes.push_back(std::move(mr));
    Mesh md; md.material = 2;
    addBox(md, 0.0f, 0.19f, 0.405f, 0.20f, 0.38f, 0.03f);
    model->meshes.push_back(std::move(md));
    Mesh mg; mg.material = 3;
    addBox(mg, -0.28f, 0.45f, 0.405f, 0.22f, 0.22f, 0.02f);
    addBox(mg, 0.28f, 0.45f, 0.405f, 0.22f, 0.22f, 0.02f);
    addBox(mg, -0.505f, 0.45f, 0.0f, 0.02f, 0.22f, 0.30f);
    addBox(mg, 0.505f, 0.45f, 0.0f, 0.02f, 0.22f, 0.30f);
    model->meshes.push_back(std::move(mg));
    finalize(model, orch);
    return model;
}

LoadResult ModelLoader::loadFromMemory(const uint8_t* data, size_t size, const std::string& name, ThreadOrchestrator& orch) {
    LoadResult res;
    try {
        if (!data || size < 4) throw std::runtime_error("Fayl bo'sh");
        if (size > kMaxFileBytes) throw std::runtime_error("Fayl 200MB limitdan katta");
        uint32_t magic; std::memcpy(&magic, data, 4);
        if (magic == 0x46546C67u) {
            if (size < 20) throw std::runtime_error("GLB sarlavhasi buzilgan");
            uint32_t ver, len;
            std::memcpy(&ver, data + 4, 4);
            std::memcpy(&len, data + 8, 4);
            if (ver != 2) throw std::runtime_error("Faqat GLB v2");
            size_t total = std::min(size_t(len), size);
            size_t off = 12;
            const uint8_t* json = nullptr; size_t jsonLen = 0;
            const uint8_t* bin = nullptr; size_t binLen = 0;
            while (off + 8 <= total) {
                uint32_t clen, ctype;
                std::memcpy(&clen, data + off, 4);
                std::memcpy(&ctype, data + off + 4, 4);
                off += 8;
                size_t avail = total - off;
                size_t take = std::min(size_t(clen), avail);
                if (ctype == 0x4E4F534Au) { json = data + off; jsonLen = take; }
                else if (ctype == 0x004E4942u) { bin = data + off; binLen = take; }
                // GLB chunklari 4-baytga tekislangan bo'lishi shart (padding bilan o'tish)
                off += align4(take);
                if (take < clen) break;
            }
            if (!json) throw std::runtime_error("GLB JSON chunk topilmadi");
            res.model = loadGltf(json, jsonLen, name, bin, binLen, orch);
        } else {
            size_t s = 0;
            while (s < size && (data[s] == ' ' || data[s] == '\t' || data[s] == '\n' || data[s] == '\r' || data[s] == 0xEF || data[s] == 0xBB || data[s] == 0xBF)) ++s;
            if (s < size && data[s] == '{') res.model = loadGltf(data + s, size - s, name, nullptr, 0, orch);
            else res.model = loadObj(data, size, name, orch);
        }
    } catch (const std::bad_alloc&) {
        res.error = "Xotira yetarli emas — kichikroq model tanlang";
        res.model.reset();
    } catch (const std::exception& e) {
        res.error = e.what();
        res.model.reset();
    } catch (...) {
        res.error = "Noma'lum yuklash xatosi";
        res.model.reset();
    }
    return res;
}

} // namespace terra
