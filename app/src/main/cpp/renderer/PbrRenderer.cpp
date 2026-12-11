#include "renderer/PbrRenderer.h"
#include <GLES2/gl2ext.h>
#include <cstring>
#include <cstdio>

namespace terra {
namespace {

const char* kBgVs = R"GLSL(#version 320 es
layout(location=0) in vec2 aPos;
uniform vec2 uUv[4];
out vec2 vUv;
void main(){
  gl_Position = vec4(aPos, 0.9999, 1.0);
  vec2 c = aPos * 0.5 + 0.5;
  vUv = mix(mix(uUv[0], uUv[1], c.x), mix(uUv[2], uUv[3], c.x), c.y);
}
)GLSL";

const char* kBgFs = R"GLSL(#version 320 es
#extension GL_OES_EGL_image_external_essl3 : require
precision mediump float;
precision mediump samplerExternalOES;
uniform samplerExternalOES uTex;
in vec2 vUv;
out vec4 o;
void main(){ o = vec4(texture(uTex, vUv).rgb, 1.0); }
)GLSL";

const char* kBgYuvFs = R"GLSL(#version 320 es
precision mediump float;
uniform sampler2D uY;
uniform sampler2D uUV;
in vec2 vUv;
out vec4 o;
void main(){
  float y = texture(uY, vUv).r - 0.0625;
  vec2 uv = texture(uUV, vUv).rg - 0.5;
  vec3 rgb = mat3(1.164, 1.164, 1.164,
                  0.0, -0.392, 2.017,
                  1.596, -0.813, 0.0) * vec3(y, uv);
  o = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
)GLSL";

const char* kPbrVs = R"GLSL(#version 320 es
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUv;
uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProj;
uniform mat3 uNormalMat;
out vec3 vWorld;
out vec3 vNormal;
out vec2 vUv;
out vec3 vView;
void main(){
  vec4 wp = uModel * vec4(aPos, 1.0);
  vWorld = wp.xyz;
  vNormal = normalize(uNormalMat * aNormal);
  vUv = aUv;
  vec4 vp = uView * wp;
  vView = vp.xyz;
  gl_Position = uProj * vp;
}
)GLSL";

const char* kPbrFs = R"GLSL(#version 320 es
precision highp float;
in vec3 vWorld;
in vec3 vNormal;
in vec2 vUv;
in vec3 vView;
uniform vec4 uBaseColor;
uniform vec3 uEmissive;
uniform float uMetal;
uniform float uRough;
uniform int uAlphaMode;
uniform float uAlphaCutoff;
uniform int uHasTex;
uniform sampler2D uAlbedoTex;
uniform vec3 uCamPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uSH[9];
uniform mat4 uLightVP;
uniform highp sampler2DShadow uShadowTex;
uniform float uShadowOn;
uniform float uFade;
uniform int uDepthOn;
uniform sampler2D uDepthTex;
uniform vec2 uDepthUv[4];
uniform vec2 uViewport;
uniform float uOccTol;
out vec4 o;
const float PI = 3.14159265359;

vec3 evalSH(vec3 n){
  vec3 r = uSH[0]*0.886227;
  r += uSH[1]*1.023328*n.y;
  r += uSH[2]*1.023328*n.z;
  r += uSH[3]*1.023328*n.x;
  r += uSH[4]*0.858086*n.x*n.y;
  r += uSH[5]*0.858086*n.y*n.z;
  r += uSH[6]*(0.743125*n.z*n.z-0.247708);
  r += uSH[7]*0.858086*n.x*n.z;
  r += uSH[8]*0.429043*(n.x*n.x-n.y*n.y);
  return max(r, vec3(0.0));
}
float shadowFactor(vec3 world, float ndotl){
  if(uShadowOn < 0.5) return 1.0;
  vec4 sc = uLightVP * vec4(world, 1.0);
  vec3 p = sc.xyz / sc.w * 0.5 + 0.5;
  if(p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) return 1.0;
  float bias = max(0.0028*(1.0-ndotl), 0.0009);
  float refZ = p.z - bias;
  vec2 ts = 1.0 / vec2(textureSize(uShadowTex, 0));
  float s = 0.0;
  for(int i=-1;i<=1;i++)
    for(int j=-1;j<=1;j++)
      s += texture(uShadowTex, vec3(p.xy + vec2(float(i),float(j))*ts, refZ));
  return s / 9.0;
}
float occlusionVisibility(){
  if(uDepthOn < 1) return 1.0;
  vec2 s = gl_FragCoord.xy / uViewport;
  vec2 uv = mix(mix(uDepthUv[0], uDepthUv[1], s.x), mix(uDepthUv[2], uDepthUv[3], s.x), s.y);
  if(uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return 1.0;
  vec2 dc = texture(uDepthTex, uv).rg;
  float depthMm = dc.r * 1000.0;
  if(depthMm < 150.0) return 1.0;
  float assetMm = -vView.z * 1000.0;
  float vis = clamp(0.5*(depthMm - assetMm)/(uOccTol*max(assetMm,1.0)) + 0.5, 0.0, 1.0);
  vis = max(vis, smoothstep(20000.0, 25000.0, depthMm));
  return mix(1.0, vis, smoothstep(0.05, 0.4, dc.g));
}
vec3 aces(vec3 x){ return clamp((x*(2.51*x+0.03))/(x*(2.43*x+0.59)+0.14), 0.0, 1.0); }
void main(){
  vec4 base = uBaseColor;
  if(uHasTex == 1){
    vec4 t = texture(uAlbedoTex, vUv);
    base.rgb *= pow(t.rgb, vec3(2.2));
    base.a *= t.a;
  }
  vec3 albedo = base.rgb;
  vec3 N = normalize(vNormal);
  vec3 V = normalize(uCamPos - vWorld);
  if(dot(N, V) < 0.0) N = -N;
  vec3 L = normalize(uLightDir);
  vec3 H = normalize(V + L);
  float ndotl = clamp(dot(N, L), 0.0, 1.0);
  float ndotv = clamp(dot(N, V), 1e-4, 1.0);
  float ndoth = clamp(dot(N, H), 0.0, 1.0);
  float vdoth = clamp(dot(V, H), 0.0, 1.0);
  float rough = clamp(uRough, 0.05, 1.0);
  float a = rough*rough; float a2 = a*a;
  float dd = ndoth*ndoth*(a2-1.0)+1.0;
  float D = a2 / (PI*dd*dd);
  float k = (rough+1.0); k = k*k/8.0;
  float G = (ndotv/(ndotv*(1.0-k)+k)) * (ndotl/(ndotl*(1.0-k)+k));
  vec3 F0 = mix(vec3(0.04), albedo, uMetal);
  vec3 F = F0 + (1.0-F0)*pow(1.0-vdoth, 5.0);
  vec3 kd = (1.0-F)*(1.0-uMetal);
  float sh = shadowFactor(vWorld, ndotl);
  vec3 spec = (D*G)*F / (4.0*ndotv + 1e-4);
  vec3 direct = (kd*albedo/PI*ndotl + spec) * uLightColor * sh;
  vec3 irr = evalSH(N);
  vec3 ambient = kd * albedo * irr / PI;
  vec3 Fr = F0 + (max(vec3(1.0-rough), F0)-F0)*pow(1.0-ndotv, 5.0);
  vec3 color = direct + ambient + irr*0.22*Fr*(1.0-rough*0.6) + uEmissive;
  float vis = occlusionVisibility();
  float alpha = base.a * vis * uFade;
  if(uAlphaMode == 1 && base.a < uAlphaCutoff) discard;
  if(alpha < 0.02) discard;
  color = pow(aces(color), vec3(1.0/2.2));
  o = vec4(color, alpha);
}
)GLSL";

const char* kDepthVs = R"GLSL(#version 320 es
layout(location=0) in vec3 aPos;
uniform mat4 uModel;
uniform mat4 uLightVP;
void main(){ gl_Position = uLightVP * uModel * vec4(aPos, 1.0); }
)GLSL";

const char* kDepthFs = R"GLSL(#version 320 es
precision mediump float;
void main(){}
)GLSL";

const char* kGroundVs = R"GLSL(#version 320 es
layout(location=0) in vec2 aPos;
uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProj;
out vec3 vWorld;
out vec2 vCorner;
out vec3 vView;
void main(){
  vec4 wp = uModel * vec4(aPos.x, 0.0, aPos.y, 1.0);
  vWorld = wp.xyz;
  vCorner = aPos;
  vec4 vp = uView * wp;
  vView = vp.xyz;
  gl_Position = uProj * vp;
}
)GLSL";

const char* kGroundFs = R"GLSL(#version 320 es
precision highp float;
in vec3 vWorld;
in vec2 vCorner;
in vec3 vView;
uniform mat4 uLightVP;
uniform highp sampler2DShadow uShadowTex;
uniform float uShadowOn;
uniform float uStrength;
uniform float uPcfSpread;
uniform int uDepthOn;
uniform sampler2D uDepthTex;
uniform vec2 uDepthUv[4];
uniform vec2 uViewport;
uniform float uOccTol;
out vec4 o;
float occlusionVisibility(){
  if(uDepthOn < 1) return 1.0;
  vec2 s = gl_FragCoord.xy / uViewport;
  vec2 uv = mix(mix(uDepthUv[0], uDepthUv[1], s.x), mix(uDepthUv[2], uDepthUv[3], s.x), s.y);
  if(uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return 1.0;
  vec2 dc = texture(uDepthTex, uv).rg;
  float depthMm = dc.r * 1000.0;
  if(depthMm < 150.0) return 1.0;
  float assetMm = -vView.z * 1000.0;
  float vis = clamp(0.5*(depthMm - assetMm)/(uOccTol*max(assetMm,1.0)) + 0.5, 0.0, 1.0);
  vis = max(vis, smoothstep(20000.0, 25000.0, depthMm));
  return mix(1.0, vis, smoothstep(0.05, 0.4, dc.g));
}
void main(){
  float edge = 1.0 - smoothstep(0.55, 1.0, length(vCorner));
  float shadow = 1.0;
  if(uShadowOn > 0.5){
    vec4 sc = uLightVP * vec4(vWorld, 1.0);
    vec3 p = sc.xyz / sc.w * 0.5 + 0.5;
    if(p.x >= 0.0 && p.x <= 1.0 && p.y >= 0.0 && p.y <= 1.0 && p.z <= 1.0){
      vec2 ts = 1.0 / vec2(textureSize(uShadowTex, 0));
      float s = 0.0;
      for(int i=-2;i<=2;i++)
        for(int j=-2;j<=2;j++)
          s += texture(uShadowTex, vec3(p.xy + vec2(float(i),float(j))*ts*uPcfSpread, p.z - 0.0015));
      shadow = s / 25.0;
    }
  }
  float alpha = (1.0 - shadow) * uStrength * edge * occlusionVisibility();
  if(alpha < 0.01) discard;
  o = vec4(0.0, 0.0, 0.0, alpha);
}
)GLSL";

GLuint compileShader(GLenum type, const std::string& src, bool es32) {
    std::string s = src;
    if (!es32) {
        auto pos = s.find("#version 320 es");
        if (pos != std::string::npos) s.replace(pos, 15, "#version 300 es");
    }
    GLuint sh = glCreateShader(type);
    const char* p = s.c_str();
    glShaderSource(sh, 1, &p, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
        TLOGE("Shader: %s", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

} // namespace

bool PbrRenderer::makeProgram(Prog& p, const char* vs, const char* fs) {
    GLuint v = compileShader(GL_VERTEX_SHADER, vs, es32_);
    GLuint f = compileShader(GL_FRAGMENT_SHADER, fs, es32_);
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return false; }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, v);
    glAttachShader(prog, f);
    glLinkProgram(prog);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        TLOGE("Link: %s", log);
        glDeleteProgram(prog);
        return false;
    }
    p.id = prog;
    p.cache.clear();
    return true;
}

void PbrRenderer::resize(int w, int h) { w_ = std::max(1, w); h_ = std::max(1, h); }

void PbrRenderer::ensureDrsFbo() {
    if (drsFbo_ && drsW_ == w_ && drsH_ == h_) return;
    if (drsFbo_) { glDeleteFramebuffers(1, &drsFbo_); drsFbo_ = 0; }
    if (drsColor_) { glDeleteTextures(1, &drsColor_); drsColor_ = 0; }
    if (drsDepth_) { glDeleteRenderbuffers(1, &drsDepth_); drsDepth_ = 0; }
    glGenTextures(1, &drsColor_);
    glBindTexture(GL_TEXTURE_2D, drsColor_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w_, h_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenRenderbuffers(1, &drsDepth_);
    glBindRenderbuffer(GL_RENDERBUFFER, drsDepth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w_, h_);
    glGenFramebuffers(1, &drsFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, drsFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, drsColor_, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, drsDepth_);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteFramebuffers(1, &drsFbo_); drsFbo_ = 0;
        TLOGE("DRS FBO to'liq emas");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    drsW_ = w_; drsH_ = h_;
}

void PbrRenderer::ensureShadow(int size) {
    if (shadowOk_ && shadowSize_ == size) return;
    if (shadowTex_) { glDeleteTextures(1, &shadowTex_); shadowTex_ = 0; }
    if (shadowFbo_) { glDeleteFramebuffers(1, &shadowFbo_); shadowFbo_ = 0; }
    shadowOk_ = false;
    glGenTextures(1, &shadowTex_);
    glBindTexture(GL_TEXTURE_2D, shadowTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glGenFramebuffers(1, &shadowFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTex_, 0);
    GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    shadowOk_ = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    shadowSize_ = size;
}

bool PbrRenderer::initGL() {
    const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    es32_ = false;
    if (ver) {
        const char* p = std::strstr(ver, "OpenGL ES ");
        if (p) es32_ = float(std::atof(p + 10)) >= 3.19f;
    }
    TLOGI("GL: %s (%s)", ver ? ver : "?", es32_ ? "320 es" : "300 es fallback");
    glGenTextures(1, &cameraTex_);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, cameraTex_);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenTextures(1, &whiteTex_);
    glBindTexture(GL_TEXTURE_2D, whiteTex_);
    uint8_t white[4] = {255, 255, 255, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
    const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glGenVertexArrays(1, &quadVao_);
    glGenBuffers(1, &quadVbo_);
    glBindVertexArray(quadVao_);
    glBindBuffer(GL_ARRAY_BUFFER, quadVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
    glBindVertexArray(0);
    bool ok = makeProgram(bgProg_, kBgVs, kBgFs);
    ok = makeProgram(bgYuvProg_, kBgVs, kBgYuvFs) && ok;
    ok = makeProgram(pbrProg_, kPbrVs, kPbrFs) && ok;
    ok = makeProgram(depthProg_, kDepthVs, kDepthFs) && ok;
    ok = makeProgram(groundProg_, kGroundVs, kGroundFs) && ok;
    if (!ok) return false;
    ensureShadow(1024);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glClearColor(0.04f, 0.06f, 0.09f, 1.0f);
    glReady_ = true;
    return true;
}

void PbrRenderer::releaseGpuModel() {
    for (auto& m : gpuMeshes_) {
        if (m.vao) glDeleteVertexArrays(1, &m.vao);
        if (m.vbo) glDeleteBuffers(1, &m.vbo);
        if (m.ebo) glDeleteBuffers(1, &m.ebo);
    }
    gpuMeshes_.clear();
    for (auto& t : gpuTex_) if (t.id) glDeleteTextures(1, &t.id);
    gpuTex_.clear();
    model_.reset();
}

void PbrRenderer::destroyGL() {
    if (!glReady_) return;
    releaseGpuModel();
    if (cameraTex_) { glDeleteTextures(1, &cameraTex_); cameraTex_ = 0; }
    if (whiteTex_) { glDeleteTextures(1, &whiteTex_); whiteTex_ = 0; }
    if (quadVao_) { glDeleteVertexArrays(1, &quadVao_); quadVao_ = 0; }
    if (quadVbo_) { glDeleteBuffers(1, &quadVbo_); quadVbo_ = 0; }
    if (shadowTex_) { glDeleteTextures(1, &shadowTex_); shadowTex_ = 0; }
    if (shadowFbo_) { glDeleteFramebuffers(1, &shadowFbo_); shadowFbo_ = 0; }
    if (drsFbo_) { glDeleteFramebuffers(1, &drsFbo_); drsFbo_ = 0; }
    if (drsColor_) { glDeleteTextures(1, &drsColor_); drsColor_ = 0; }
    if (drsDepth_) { glDeleteRenderbuffers(1, &drsDepth_); drsDepth_ = 0; }
    for (Prog* p : {&bgProg_, &bgYuvProg_, &pbrProg_, &depthProg_, &groundProg_})
        if (p->id) { glDeleteProgram(p->id); p->id = 0; p->cache.clear(); }
    glReady_ = false;
}

void PbrRenderer::resetCpu() {
    std::lock_guard<std::mutex> lk(pendingMu_);
    pending_.reset();
}
void PbrRenderer::setPendingModel(const std::shared_ptr<Model>& m) {
    std::lock_guard<std::mutex> lk(pendingMu_);
    pending_ = m;
}

void PbrRenderer::uploadPending() {
    std::shared_ptr<Model> next;
    {
        std::lock_guard<std::mutex> lk(pendingMu_);
        if (!pending_) return;
        next = pending_;
        pending_.reset();
    }
    releaseGpuModel();
    model_ = next;
    gpuTex_.resize(model_->textures.size());
    for (size_t i = 0; i < model_->textures.size(); ++i) {
        const TextureData& td = model_->textures[i];
        GLuint id = 0;
        glGenTextures(1, &id);
        glBindTexture(GL_TEXTURE_2D, id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, td.w, td.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, td.rgba.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, td.wrapS);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, td.wrapT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, td.magFilter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, td.minFilter);
        if (td.minFilter != GL_LINEAR && td.minFilter != GL_NEAREST) glGenerateMipmap(GL_TEXTURE_2D);
        gpuTex_[i].id = id;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    gpuMeshes_.resize(model_->meshes.size());
    for (size_t i = 0; i < model_->meshes.size(); ++i) {
        const Mesh& m = model_->meshes[i];
        GpuMesh& g = gpuMeshes_[i];
        g.material = m.material;
        g.count = GLsizei(m.indices.size());
        glGenVertexArrays(1, &g.vao);
        glGenBuffers(1, &g.vbo);
        glGenBuffers(1, &g.ebo);
        glBindVertexArray(g.vao);
        glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(m.vertices.size() * sizeof(Vertex)), m.vertices.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(m.indices.size() * sizeof(uint32_t)), m.indices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(24));
        glBindVertexArray(0);
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf), "Model: %s | %.1fk tri | %zu mesh",
                  model_->name.c_str(), float(model_->triCount) / 1000.0f, model_->meshes.size());
    std::lock_guard<std::mutex> lk(statsMu_);
    statsMsg_ = buf;
}

void PbrRenderer::setCommonUniforms(Prog& p, const FrameData& fd, const M4& lightVP, float fade, float vw, float vh) {
    glUniformMatrix4fv(p.loc("uView"), 1, GL_FALSE, fd.view);
    glUniformMatrix4fv(p.loc("uProj"), 1, GL_FALSE, fd.proj);
    glUniformMatrix4fv(p.loc("uLightVP"), 1, GL_FALSE, lightVP.m);
    glUniform3fv(p.loc("uCamPos"), 1, fd.camPos);
    glUniform3fv(p.loc("uLightDir"), 1, fd.lightDir);
    glUniform3fv(p.loc("uLightColor"), 1, fd.lightColor);
    glUniform3fv(p.loc("uSH[0]"), 9, fd.sh);
    glUniform1f(p.loc("uFade"), fade);
    glUniform1f(p.loc("uShadowOn"), shadowOk_ ? 1.0f : 0.0f);
    glUniform1i(p.loc("uDepthOn"), fd.depthValid ? 1 : 0);
    glUniform2fv(p.loc("uDepthUv[0]"), 4, fd.depthUv);
    glUniform2f(p.loc("uViewport"), vw, vh);
    glUniform1f(p.loc("uOccTol"), fd.occTol);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, fd.depthValid ? fd.depthTex : whiteTex_);
    glUniform1i(p.loc("uDepthTex"), 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, shadowOk_ ? shadowTex_ : whiteTex_);
    glUniform1i(p.loc("uShadowTex"), 2);
}

void PbrRenderer::drawMeshes(const FrameData& fd, const M4& model, const float* normalMat, bool blendPass) {
    Prog& p = pbrProg_;
    glUniformMatrix4fv(p.loc("uModel"), 1, GL_FALSE, model.m);
    glUniformMatrix3fv(p.loc("uNormalMat"), 1, GL_FALSE, normalMat);
    for (size_t i = 0; i < gpuMeshes_.size(); ++i) {
        const GpuMesh& g = gpuMeshes_[i];
        const Material& mat = model_->materials[size_t(g.material)];
        bool isBlend = mat.alphaMode == 2;
        if (blendPass != isBlend) continue;
        glUniform4fv(p.loc("uBaseColor"), 1, mat.baseColor);
        glUniform3fv(p.loc("uEmissive"), 1, mat.emissive);
        glUniform1f(p.loc("uMetal"), mat.metallic);
        glUniform1f(p.loc("uRough"), mat.roughness);
        glUniform1i(p.loc("uAlphaMode"), mat.alphaMode);
        glUniform1f(p.loc("uAlphaCutoff"), mat.alphaCutoff);
        bool hasTex = mat.texture >= 0 && size_t(mat.texture) < gpuTex_.size() && gpuTex_[size_t(mat.texture)].id;
        glUniform1i(p.loc("uHasTex"), hasTex ? 1 : 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, hasTex ? gpuTex_[size_t(mat.texture)].id : whiteTex_);
        glUniform1i(p.loc("uAlbedoTex"), 0);
        if (mat.doubleSided) glDisable(GL_CULL_FACE); else glEnable(GL_CULL_FACE);
        glBindVertexArray(g.vao);
        glDrawElements(GL_TRIANGLES, g.count, GL_UNSIGNED_INT, nullptr);
        glBindVertexArray(0);
    }
    glEnable(GL_CULL_FACE);
}

void PbrRenderer::drawFrame(const FrameData& fd, const ModelParams& params, float resScale, int shadowSize) {
    if (!glReady_) return;
    uploadPending();
    ensureDrsFbo();
    ensureShadow(shadowSize);
    resScale = clampf(resScale, 0.5f, 1.0f);
    int rw = std::max(2, int(float(w_) * resScale));
    int rh = std::max(2, int(float(h_) * resScale));
    bool useDrs = drsFbo_ != 0;
    if (useDrs) glBindFramebuffer(GL_FRAMEBUFFER, drsFbo_);
    glViewport(0, 0, rw, rh);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    if (fd.sessionOk || fd.bgMode == 1) {
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_BLEND);
        if (fd.bgMode == 1 && fd.yTex && fd.uvTex) {
            glUseProgram(bgYuvProg_.id);
            glUniform2fv(bgYuvProg_.loc("uUv[0]"), 4, fd.bgUv);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, fd.yTex);
            glUniform1i(bgYuvProg_.loc("uY"), 0);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, fd.uvTex);
            glUniform1i(bgYuvProg_.loc("uUV"), 1);
        } else {
            glUseProgram(bgProg_.id);
            glUniform2fv(bgProg_.loc("uUv[0]"), 4, fd.bgUv);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, cameraTex_);
            glUniform1i(bgProg_.loc("uTex"), 0);
        }
        glBindVertexArray(quadVao_);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindVertexArray(0);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
    }

    if (model_ && fd.anchorValid) {
        V3 ext{model_->maxB.x - model_->minB.x, model_->maxB.y - model_->minB.y, model_->maxB.z - model_->minB.z};
        if (ext.x < 1e-6f) ext.x = 1; if (ext.y < 1e-6f) ext.y = 1; if (ext.z < 1e-6f) ext.z = 1;
        float sx = params.length / ext.x, sy = params.height / ext.y, sz = params.width / ext.z;
        float cx = (model_->minB.x + model_->maxB.x) * 0.5f;
        float cz = (model_->minB.z + model_->maxB.z) * 0.5f;
        M4 model = mMul(mTranslate(fd.anchorPos[0], fd.anchorPos[1] + params.elevation, fd.anchorPos[2]),
                   mMul(mRotY(params.rotation * 0.0174532925f),
                   mMul(mScale(sx, sy, sz), mTranslate(-cx, -model_->minB.y, -cz))));
        float normalMat[9];
        mNormalMatrix(model, normalMat);
        V3 center{fd.anchorPos[0], fd.anchorPos[1] + params.elevation + params.height * 0.5f, fd.anchorPos[2]};
        float radius = std::max({params.length, params.width, params.height}) * 0.75f + 0.5f;
        V3 ldir = norm({fd.lightDir[0], fd.lightDir[1], fd.lightDir[2]});
        if (ldir.y < 0.15f) ldir = norm({ldir.x, 0.15f, ldir.z});
        V3 eye = center + ldir * (radius * 2.5f);
        V3 up = std::fabs(ldir.y) > 0.98f ? V3{0, 0, 1} : V3{0, 1, 0};
        M4 lightVP = mMul(mOrtho(-radius, radius, -radius, radius, 0.1f, radius * 6.0f), mLookAt(eye, center, up));

        if (shadowOk_) {
            glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
            glViewport(0, 0, shadowSize_, shadowSize_);
            glEnable(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
            glClear(GL_DEPTH_BUFFER_BIT);
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(2.0f, 4.0f);
            glUseProgram(depthProg_.id);
            glUniformMatrix4fv(depthProg_.loc("uModel"), 1, GL_FALSE, model.m);
            glUniformMatrix4fv(depthProg_.loc("uLightVP"), 1, GL_FALSE, lightVP.m);
            for (auto& g : gpuMeshes_) {
                glBindVertexArray(g.vao);
                glDrawElements(GL_TRIANGLES, g.count, GL_UNSIGNED_INT, nullptr);
            }
            glBindVertexArray(0);
            glDisable(GL_POLYGON_OFFSET_FILL);
            glBindFramebuffer(GL_FRAMEBUFFER, useDrs ? drsFbo_ : 0);
            glViewport(0, 0, rw, rh);
        }

        float elevFade = 1.0f / (1.0f + params.elevation * 0.4f);
        float quadR = std::max(params.length, params.width) * (0.8f + params.elevation * 0.05f);
        M4 groundM = mMul(mTranslate(fd.anchorPos[0], fd.anchorPos[1] + 0.003f, fd.anchorPos[2]), mScale(quadR, 1, quadR));
        glUseProgram(groundProg_.id);
        glUniformMatrix4fv(groundProg_.loc("uModel"), 1, GL_FALSE, groundM.m);
        setCommonUniforms(groundProg_, fd, lightVP, fd.fade, float(rw), float(rh));
        glUniform1f(groundProg_.loc("uStrength"), 0.5f * elevFade);
        glUniform1f(groundProg_.loc("uPcfSpread"), 1.0f + params.elevation * 0.6f);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glBindVertexArray(quadVao_);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindVertexArray(0);
        glEnable(GL_CULL_FACE);
        glDepthMask(GL_TRUE);

        glUseProgram(pbrProg_.id);
        setCommonUniforms(pbrProg_, fd, lightVP, fd.fade, float(rw), float(rh));
        if (fd.depthValid) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        drawMeshes(fd, model, normalMat, false);
        glEnable(GL_BLEND);
        glDepthMask(GL_FALSE);
        drawMeshes(fd, model, normalMat, true);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    // DRS: kichik render -> to'liq ekranga linear upscale
    if (useDrs) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, drsFbo_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, rw, rh, 0, 0, w_, h_, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

std::string PbrRenderer::stats() const {
    std::lock_guard<std::mutex> lk(statsMu_);
    return statsMsg_;
}

} // namespace terra
