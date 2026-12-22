#define NOMINMAX
#include "player_gpu.h"

#include <cstring>
#include <d3dcompiler.h>
#include <future>

namespace player {
namespace {

const char* kCommon = R"(
cbuffer Params : register(b0) {
    uint2 rawSize; uint2 outSize;
    uint blocksX; uint bin; uint2 redSite;
    float4 blackLevel;
    float4 inverseRange;
    float4 gains;
    float4 matrix0; float4 matrix1; float4 matrix2;
    float exposure; uint tone; uint lensOn; float pad0;
    float2 lensOrigin; float2 lensScale;
    uint2 lensSize; float2 pad1;
};
uint site(int2 p) { return ((uint)p.y & 1) * 2 + ((uint)p.x & 1); }
)";

// Every block holds 64 samples of one CFA position, stored as eight interleaved lanes.
const char* kUnpack = R"(
ByteAddressBuffer Data : register(t0);
ByteAddressBuffer Blocks : register(t1);
#if MODE == 0
RWTexture2D<uint> Mosaic : register(u0);
#else
RWTexture2D<unorm float4> Binned : register(u0);
#endif

uint byteAt(uint at) { return (Data.Load(at & ~3u) >> ((at & 3) * 8)) & 255; }
uint sampleBlock(uint2 block, uint i) {
    uint at = block.x, bits = block.y >> 16, reference = block.y & 65535;
    uint lane = i & 7, g = i >> 3, value = 0;
    #define ROW(n) byteAt(at + (n) * 8 + lane)
    if (bits == 0) value = 0;
    else if (bits == 1) value = (ROW(0) >> g) & 1;
    else if (bits == 2) value = (ROW(g >> 2) >> ((g & 3) * 2)) & 3;
    else if (bits == 3) {
        uint tail = ROW(2);
        if (g < 2) value = (ROW(0) >> (g * 3)) & 7;
        else if (g == 2) value = (ROW(0) >> 6) | (((tail >> 6) & 1) << 2);
        else if (g < 5) value = (ROW(1) >> ((g - 3) * 3)) & 7;
        else if (g == 5) value = (ROW(1) >> 6) | (((tail >> 7) & 1) << 2);
        else value = (tail >> ((g - 6) * 3)) & 7;
    }
    else if (bits == 4) value = (ROW(g >> 1) >> ((g & 1) * 4)) & 15;
    else if (bits == 5) {
        if (g < 5) value = ROW(g) & 31;
        else if (g == 5) value = (ROW(0) >> 5) | (((ROW(3) >> 5) & 3) << 3);
        else if (g == 6) value = (ROW(1) >> 5) | (((ROW(4) >> 5) & 3) << 3);
        else value = (ROW(2) >> 5) | ((ROW(3) >> 7) << 3) | ((ROW(4) >> 7) << 4);
    }
    else if (bits == 6) {
        if (g < 6) value = ROW(g) & 63;
        else { uint k = (g - 6) * 3; value = (ROW(k) >> 6) | ((ROW(k + 1) >> 6) << 2) | ((ROW(k + 2) >> 6) << 4); }
    }
    else if (bits <= 8) value = ROW(g);
    else if (bits <= 10) {
        uint halfBase = g < 4 ? 0 : 5, k = g & 3;
        value = ROW(halfBase + k) | (((ROW(halfBase + 4) >> (k * 2)) & 3) << 8);
    }
    else { uint word = Data.Load((at + i * 2) & ~3u); value = (word >> ((i & 1) * 16)) & 65535; }
    return (value + reference) & 65535;
}
uint4 quad(uint2 group, uint2 q) {
    uint base = (group.y * blocksX + group.x) * 4;
    uint4 a = Blocks.Load4(base * 8), b = Blocks.Load4(base * 8 + 16);
    uint i = q.y * 32 + q.x;
    return uint4(sampleBlock(a.xy, i), sampleBlock(a.zw, i), sampleBlock(b.xy, i), sampleBlock(b.zw, i));
}
#if MODE == 2
[numthreads(16, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 t : SV_GroupThreadID) {
    uint4 sum = quad(group.xy, uint2(t.x * 2, 0)) + quad(group.xy, uint2(t.x * 2 + 1, 0))
              + quad(group.xy, uint2(t.x * 2, 1)) + quad(group.xy, uint2(t.x * 2 + 1, 1));
    Binned[uint2(group.x * 16 + t.x, group.y)] = sum / (4.0 * 65535.0);
}
#else
[numthreads(32, 2, 1)]
void main(uint3 group : SV_GroupID, uint3 t : SV_GroupThreadID) {
    uint4 v = quad(group.xy, t.xy);
    uint2 p = group.xy * uint2(32, 2) + t.xy;
#if MODE == 1
    Binned[p] = v / 65535.0;
#else
    Mosaic[p * 2] = v.x;
    Mosaic[p * 2 + uint2(1, 0)] = v.y;
    Mosaic[p * 2 + uint2(0, 1)] = v.z;
    Mosaic[p * 2 + uint2(1, 1)] = v.w;
#endif
}
#endif
)";

// Green reconstruction along the direction with the smaller gradient.
const char* kGreen = R"(
Texture2D<uint> Mosaic : register(t0);
RWTexture2D<float2> Output : register(u0);
int2 mirror(int2 p) { int2 last = (int2)rawSize - 1; p = abs(p); return last - abs(last - p); }
float at(int2 p) {
    p = mirror(p);
    uint s = site(p);
    float gain = s == redSite.y * 2 + redSite.x ? gains.x : s == 3 - (redSite.y * 2 + redSite.x) ? gains.z : gains.y;
    return (Mosaic[p] - blackLevel[s]) * inverseRange[s] * gain;
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    int2 p = id.xy;
    if (any(id.xy >= rawSize)) return;
    float c = at(p);
    uint s = site(p), red = redSite.y * 2 + redSite.x;
    if (s != red && s != 3 - red) { Output[p] = float2(c, c); return; }
    float l = at(p + int2(-1, 0)), r = at(p + int2(1, 0)), u = at(p + int2(0, -1)), d = at(p + int2(0, 1));
    float l2 = at(p + int2(-2, 0)), r2 = at(p + int2(2, 0)), u2 = at(p + int2(0, -2)), d2 = at(p + int2(0, 2));
    float l3 = at(p + int2(-3, 0)), r3 = at(p + int2(3, 0)), u3 = at(p + int2(0, -3)), d3 = at(p + int2(0, 3));
    float gh = abs(l - r) + abs(2 * c - l2 - r2) + 0.5 * (abs(l - l3) + abs(r - r3)) + 1e-4;
    float gv = abs(u - d) + abs(2 * c - u2 - d2) + 0.5 * (abs(u - u3) + abs(d - d3)) + 1e-4;
    float h = (l + r) * 0.5 + (2 * c - l2 - r2) * 0.25;
    float v = (u + d) * 0.5 + (2 * c - u2 - d2) * 0.25;
    h = clamp(h, min(l, r) - 0.25 * abs(l - r) - 0.02, max(l, r) + 0.25 * abs(l - r) + 0.02);
    v = clamp(v, min(u, d) - 0.25 * abs(u - d) - 0.02, max(u, d) + 0.25 * abs(u - d) + 0.02);
    float wh = 1 / (gh * gh), wv = 1 / (gv * gv);
    Output[p] = float2((h * wh + v * wv) / (wh + wv), c);
}
)";

// Red and blue from colour differences against the reconstructed green.
const char* kDemosaic = R"(
Texture2D<float2> Green : register(t0);
RWTexture2D<float4> Output : register(u0);
int2 mirror(int2 p) { int2 last = (int2)rawSize - 1; p = abs(p); return last - abs(last - p); }
float difference(int2 p) { float2 v = Green[mirror(p)]; return v.y - v.x; }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    int2 p = id.xy;
    if (any(id.xy >= rawSize)) return;
    float2 v = Green[p];
    uint s = site(p), red = redSite.y * 2 + redSite.x;
    float g = v.x;
    float3 rgb;
    if (s == red || s == 3 - red) {
        float a = difference(p + int2(-1, -1)), b = difference(p + int2(1, -1)), c = difference(p + int2(-1, 1)), d = difference(p + int2(1, 1));
        float w1 = 1 / (abs(a - d) + 0.01), w2 = 1 / (abs(b - c) + 0.01);
        float other = g + ((a + d) * w1 + (b + c) * w2) * 0.5 / (w1 + w2);
        rgb = s == red ? float3(v.y, g, other) : float3(other, g, v.y);
    } else {
        float h = (difference(p + int2(-1, 0)) + difference(p + int2(1, 0))) * 0.5;
        float w = (difference(p + int2(0, -1)) + difference(p + int2(0, 1))) * 0.5;
        bool redRow = ((uint)p.y & 1) == redSite.y;
        rgb = redRow ? float3(g + h, g, g + w) : float3(g + w, g, g + h);
    }
    Output[p] = float4(rgb, 1);
}
)";

const char* kResolve = R"(
#if BINNED
Texture2D<float4> Binned : register(t0);
#else
Texture2D<float4> Rgb : register(t0);
#endif
Texture2D<float4> Lens : register(t1);
SamplerState Linear : register(s0);
RWTexture2D<unorm float4> Output : register(u0);

float3 lensGain(float2 uv) {
    if (!lensOn) return 1;
    // Map points span the sensor from edge to edge.
    float2 p = saturate(lensOrigin + uv * lensScale) * (lensSize - 1.0);
    uint2 a = (uint2)p, b = min(a + 1, lensSize - 1);
    float2 f = p - a;
    float4 g = lerp(lerp(Lens[a], Lens[uint2(b.x, a.y)], f.x), lerp(Lens[uint2(a.x, b.y)], Lens[b], f.x), f.y);
    uint red = redSite.y * 2 + redSite.x, green = redSite.y * 2 + 1 - redSite.x;
    return float3(g[red], 0.5 * (g[green] + g[3 - green]), g[3 - red]);
}
// Rebuilds clipped channels from the ones that still hold detail and fades to neutral when all are lost.
float3 recoverHighlights(float3 rgb) {
    const float3 rgb0 = rgb;
    float3 clipped = smoothstep(0.92, 0.99, rgb / gains.xyz);
    float3 w = 1 - clipped, weighted = rgb * w;
    float3 estimate = float3(weighted.y + weighted.z, weighted.x + weighted.z, weighted.x + weighted.y)
                    / (float3(w.y + w.z, w.x + w.z, w.x + w.y) + 1e-3);
    rgb = lerp(rgb, max(rgb, estimate), clipped);
    float peak = max(rgb.r, max(rgb.g, rgb.b));
    // With two channels lost the colour is unknown, so it fades to neutral early and smoothly.
    float3 lost = smoothstep(0.7, 0.98, rgb0 / gains.xyz);
    return lerp(rgb, peak, saturate(max(lost.r * lost.g, max(lost.g * lost.b, lost.r * lost.b))));
}
float3 encode(float3 x) { return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(max(x, 1e-6), 1 / 2.4) - 0.055; }
float3 finish(float3 balanced, float2 uv) {
    float3 rgb = recoverHighlights(balanced) * lensGain(uv);
    float3 c = float3(dot(matrix0.xyz, rgb), dot(matrix1.xyz, rgb), dot(matrix2.xyz, rgb)) * exposure;
    if (tone == 2) return saturate(c > 0.010591 ? 0.247190 * log10(max(5.555556 * c + 0.052272, 1e-6)) + 0.385537 : 5.367655 * c + 0.092809);
    c = max(c, 0);
    if (tone == 0) {
        const float knee = 0.6;
        #define ROLL(v) ((v) < knee ? (v) : knee + (1 - knee) * (1 - exp(-((v) - knee) / (1 - knee))))
        // Mixing both forms keeps the hue of bright colours without oversaturating them.
        float peak = max(c.r, max(c.g, c.b));
        float3 kept = c * (ROLL(peak) / max(peak, 1e-6));
        c = lerp(kept, ROLL(c), 0.45);
    }
    return encode(saturate(c));
}
#if BINNED
float3 fetch(float2 raw, float2 texel) {
    // Each CFA position is sampled at its true place on the sensor to avoid colour fringes.
    float4 v;
    [unroll] for (uint c = 0; c < 4; ++c) {
        float2 position = (raw - float2(c & 1, c >> 1) - (float)bin + 0.5) / (2.0 * bin);
        v[c] = Binned.SampleLevel(Linear, (position + 0.5) * texel, 0)[c];
    }
    v = (v * 65535.0 - blackLevel) * inverseRange;
    uint red = redSite.y * 2 + redSite.x, green = redSite.y * 2 + 1 - redSite.x;
    return float3(v[red], 0.5 * (v[green] + v[3 - green]), v[3 - red]) * gains.xyz;
}
#endif
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= outSize)) return;
    float2 step = (float2)rawSize / outSize;
    float3 sum = 0;
#if BINNED
    float2 size; Binned.GetDimensions(size.x, size.y);
    float2 perTexel = step / (2.0 * bin);
#else
    float2 size = rawSize;
    float2 perTexel = step;
#endif
    if (all(perTexel < 1.01)) {
#if BINNED
        sum = fetch((id.xy + 0.5) * step, 1 / size);
#else
        sum = Rgb[id.xy].rgb;
#endif
    } else {
        int taps = clamp((int)ceil(max(perTexel.x, perTexel.y) / 1.5), 2, 6);
        for (int y = 0; y < taps; ++y)
            for (int x = 0; x < taps; ++x) {
                float2 raw = (id.xy + (float2(x, y) + 0.5) / taps) * step;
#if BINNED
                sum += fetch(raw, 1 / size);
#else
                sum += Rgb.SampleLevel(Linear, raw / size, 0).rgb;
#endif
            }
        sum /= taps * taps;
    }
    Output[id.xy] = float4(finish(sum, (id.xy + 0.5) / outSize), 1);
}
)";

const char* kPresent = R"(
cbuffer View : register(b0) {
    float2 center; float2 size;
    float2 target; float2 image;
    float2 axisU; float2 axisV;
    float opacity; float3 pad;
};
Texture2D<float4> Image : register(t0);
SamplerState Linear : register(s0);
struct V { float4 position : SV_Position; float2 uv : TEXCOORD0; };
V vertex(uint id : SV_VertexID) {
    float2 corner = float2(id & 1, id >> 1) - 0.5;
    float2 p = (center + corner * size) / target;
    V o;
    o.position = float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1);
    o.uv = float2(dot(corner, axisU), dot(corner, axisV)) + 0.5;
    return o;
}
float3 cubic(float2 uv) {
    float2 p = uv * image - 0.5, base = floor(p), f = p - base;
    float2 w0 = f * (-0.5 + f * (1 - 0.5 * f)), w1 = 1 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 t0 = (base - 0.5) / image, t12 = (base + 0.5 + w2 / w12) / image, t3 = (base + 2.5) / image;
    float3 c = Image.SampleLevel(Linear, float2(t12.x, t0.y), 0).rgb * w12.x * w0.y
             + Image.SampleLevel(Linear, float2(t0.x, t12.y), 0).rgb * w0.x * w12.y
             + Image.SampleLevel(Linear, float2(t12.x, t12.y), 0).rgb * w12.x * w12.y
             + Image.SampleLevel(Linear, float2(t3.x, t12.y), 0).rgb * w3.x * w12.y
             + Image.SampleLevel(Linear, float2(t12.x, t3.y), 0).rgb * w12.x * w3.y;
    return c / (w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y);
}
float4 pixel(V i) : SV_Target {
    float2 dx = ddx(i.uv), dy = ddy(i.uv);
    float2 texels = max(abs(dx), abs(dy)) * image;
    float ratio = max(texels.x, texels.y);
    float3 c = 0;
    if (ratio < 0.99) c = cubic(i.uv);
    else if (ratio < 1.01) c = Image.SampleLevel(Linear, i.uv, 0).rgb;
    else {
        int n = clamp((int)ceil(ratio / 1.5), 2, 5);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                c += Image.SampleLevel(Linear, i.uv + dx * ((x + 0.5) / n - 0.5) + dy * ((y + 0.5) / n - 0.5), 0).rgb;
        c /= n * n;
    }
    float noise = frac(52.9829189 * frac(dot(i.position.xy, float2(0.06711056, 0.00583715))));
    return float4(saturate(c) + (noise - 0.5) / 255.0, opacity);
}
)";

struct Constants {
    uint32_t rawSize[2], outSize[2];
    uint32_t blocksX, bin, redSite[2];
    float black[4], inverseRange[4], gains[4];
    float matrix[3][4];
    float exposure; uint32_t tone, lensOn; float pad0;
    float lensOrigin[2], lensScale[2];
    uint32_t lensSize[2]; float pad1[2];
};
struct ViewConstants {
    float center[2], size[2], target[2], image[2], axisU[2], axisV[2], opacity, pad[3];
};

bool compile(const std::string& source, const char* entry, const char* target, const D3D_SHADER_MACRO* macros, ComPtr<ID3DBlob>& blob, std::string& error) {
    ComPtr<ID3DBlob> messages;
    const HRESULT hr = D3DCompile(source.data(), source.size(), nullptr, macros, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &messages);
    if (FAILED(hr)) error = messages ? std::string((const char*)messages->GetBufferPointer(), messages->GetBufferSize()) : "Shader compilation failed.";
    return SUCCEEDED(hr);
}

bool createConstants(ID3D11Device* device, UINT bytes, ComPtr<ID3D11Buffer>& buffer) {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = (bytes + 15) & ~15u;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(device->CreateBuffer(&desc, nullptr, &buffer));
}

void writeConstants(ID3D11DeviceContext* context, ID3D11Buffer* buffer, const void* data, size_t bytes) {
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return;
    std::memcpy(map.pData, data, bytes);
    context->Unmap(buffer, 0);
}

} // namespace

OutputPlan planOutput(int width, int height, int targetShort) {
    OutputPlan plan;
    const int shortSide = std::min(width, height);
    if (targetShort <= 0 || targetShort >= shortSide) {
        plan.width = width;
        plan.height = height;
        return plan;
    }
    const double ratio = (double)shortSide / targetShort;
    plan.width = std::max(2, (int)std::lround(width / ratio / 2) * 2);
    plan.height = std::max(2, (int)std::lround(height / ratio / 2) * 2);
    plan.mode = ratio >= 3.95 ? DecodeMode::Quarter : ratio >= 1.95 ? DecodeMode::Half : DecodeMode::Full;
    return plan;
}

bool GpuShaders::create(ID3D11Device* device, std::string& error) {
    const std::string common = kCommon;
    auto compute = [&](const std::string& body, const char* name, const char* value, ComPtr<ID3D11ComputeShader>& shader, std::string& message) {
        const D3D_SHADER_MACRO macros[] = {{name, value}, {nullptr, nullptr}};
        ComPtr<ID3DBlob> blob;
        return compile(common + body, "main", "cs_5_0", macros, blob, message) &&
               SUCCEEDED(device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &shader));
    };
    // Compiled side by side, the device is free-threaded.
    std::string errors[7];
    std::future<bool> jobs[] = {
        std::async(std::launch::async, [&] { return compute(kUnpack, "MODE", "0", unpackFull, errors[0]); }),
        std::async(std::launch::async, [&] { return compute(kUnpack, "MODE", "1", unpackHalf, errors[1]); }),
        std::async(std::launch::async, [&] { return compute(kUnpack, "MODE", "2", unpackQuarter, errors[2]); }),
        std::async(std::launch::async, [&] { return compute(kGreen, "PASS", "0", green, errors[3]); }),
        std::async(std::launch::async, [&] { return compute(kDemosaic, "PASS", "1", demosaic, errors[4]); }),
        std::async(std::launch::async, [&] { return compute(kResolve, "BINNED", "1", resolveBinned, errors[5]); }),
        std::async(std::launch::async, [&] { return compute(kResolve, "BINNED", "0", resolveFull, errors[6]); }),
    };
    bool compiled = true;
    for (auto& job : jobs) compiled = job.get() && compiled;
    if (!compiled) {
        for (const auto& message : errors) if (error.empty()) error = message;
        if (error.empty()) error = "The graphics card does not support the required shaders.";
        return false;
    }
    ComPtr<ID3DBlob> blob;
    if (!compile(kPresent, "vertex", "vs_5_0", nullptr, blob, error) || FAILED(device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &presentVertex))) return false;
    blob.Reset();
    if (!compile(kPresent, "pixel", "ps_5_0", nullptr, blob, error) || FAILED(device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &presentPixel))) return false;
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    return SUCCEEDED(device->CreateSamplerState(&sampler, &linear));
}

void FrameRenderer::initialize(ID3D11Device* device, ID3D11DeviceContext* context, const GpuShaders* shaders) {
    m_device = device;
    m_context = context;
    m_shaders = shaders;
    createConstants(device, sizeof(Constants), m_constants);
}

void FrameRenderer::reset() {
    m_mosaic = m_binned = m_green = m_rgb = m_output = m_lens = Texture{};
    m_plan = {};
}

bool FrameRenderer::ensure(Texture& texture, int width, int height, DXGI_FORMAT format) {
    if (texture.texture && texture.width == width && texture.height == height && texture.format == format) return true;
    texture = Texture{};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = (UINT)width;
    desc.Height = (UINT)height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &texture.texture)) ||
        FAILED(m_device->CreateShaderResourceView(texture.texture.Get(), nullptr, &texture.srv)) ||
        FAILED(m_device->CreateUnorderedAccessView(texture.texture.Get(), nullptr, &texture.uav))) {
        texture = Texture{};
        return false;
    }
    texture.width = width;
    texture.height = height;
    texture.format = format;
    return true;
}

bool FrameRenderer::uploadBytes(Buffer& target, const void* data, size_t bytes) {
    const UINT needed = (UINT)((bytes + 15) & ~(size_t)15);
    if (!target.buffer || target.capacity < needed) {
        target = Buffer{};
        const UINT capacity = (needed + needed / 4 + 65535) & ~65535u;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = capacity;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(m_device->CreateBuffer(&desc, nullptr, &target.upload))) return false;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = 0;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        if (FAILED(m_device->CreateBuffer(&desc, nullptr, &target.buffer))) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R32_TYPELESS;
        view.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        view.BufferEx.NumElements = capacity / 4;
        view.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        if (FAILED(m_device->CreateShaderResourceView(target.buffer.Get(), &view, &target.srv))) return false;
        target.capacity = capacity;
    }
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(m_context->Map(target.upload.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return false;
    std::memcpy(map.pData, data, bytes);
    m_context->Unmap(target.upload.Get(), 0);
    const D3D11_BOX box{0, 0, 0, needed, 1, 1};
    m_context->CopySubresourceRegion(target.buffer.Get(), 0, 0, 0, 0, target.upload.Get(), 0, &box);
    return true;
}

void FrameRenderer::dispatch(ID3D11ComputeShader* shader, std::initializer_list<ID3D11ShaderResourceView*> inputs, ID3D11UnorderedAccessView* output, UINT x, UINT y) {
    m_context->CSSetShader(shader, nullptr, 0);
    m_context->CSSetShaderResources(0, (UINT)inputs.size(), inputs.begin());
    m_context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
    m_context->Dispatch(x, y, 1);
    ID3D11UnorderedAccessView* noOutput = nullptr;
    ID3D11ShaderResourceView* noInputs[2] = {};
    m_context->CSSetUnorderedAccessViews(0, 1, &noOutput, nullptr);
    m_context->CSSetShaderResources(0, 2, noInputs);
}

bool FrameRenderer::render(const Packet& packet, const DevelopSettings& settings, std::string& error) {
    const int width = packet.meta.width, height = packet.meta.height;
    OutputPlan plan = planOutput(width, height, settings.targetShort);
    const int bin = plan.mode == DecodeMode::Quarter ? 2 : 1;
    const bool full = plan.mode == DecodeMode::Full;

    bool ready = ensure(m_output, plan.width, plan.height, DXGI_FORMAT_R10G10B10A2_UNORM);
    if (full) {
        m_binned = Texture{};
        ready = ready && ensure(m_mosaic, width, height, DXGI_FORMAT_R16_UINT) &&
                ensure(m_green, width, height, DXGI_FORMAT_R16G16_FLOAT) && ensure(m_rgb, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT);
    } else {
        m_mosaic = m_green = m_rgb = Texture{};
        ready = ready && ensure(m_binned, (width + 2 * bin - 1) / (2 * bin), (height + 2 * bin - 1) / (2 * bin), DXGI_FORMAT_R16G16B16A16_UNORM);
    }
    if (!ready || !uploadBytes(m_data, packet.payload, packet.payloadBytes) || !uploadBytes(m_blocks, packet.blocks.data(), packet.blocks.size() * sizeof(BlockEntry))) {
        reset();
        error = "Not enough graphics memory for this resolution.";
        return false;
    }

    const FrameMeta& meta = packet.meta;
    const bool lens = settings.lensCorrection && !meta.shading.empty();
    if (lens) {
        if (!ensure(m_lens, meta.shadingWidth, meta.shadingHeight, DXGI_FORMAT_R32G32B32A32_FLOAT)) { error = "Not enough graphics memory."; return false; }
        m_context->UpdateSubresource(m_lens.texture.Get(), 0, nullptr, meta.shading.data(), (UINT)meta.shadingWidth * 16, 0);
    }

    Constants c{};
    c.rawSize[0] = width; c.rawSize[1] = height;
    c.outSize[0] = plan.width; c.outSize[1] = plan.height;
    c.blocksX = packet.blocksX;
    c.bin = bin;
    const size_t red = settings.sensor.find('r');
    c.redSite[0] = red == std::string::npos ? 0 : (uint32_t)(red & 1);
    c.redSite[1] = red == std::string::npos ? 0 : (uint32_t)((red >> 1) & 1);
    for (int i = 0; i < 4; ++i) {
        c.black[i] = settings.levels.black[i];
        c.inverseRange[i] = 1.0f / std::max(1.0f, settings.levels.white - settings.levels.black[i]);
    }
    for (int i = 0; i < 3; ++i) {
        c.gains[i] = settings.color.gains[i];
        for (int k = 0; k < 3; ++k) c.matrix[i][k] = (float)settings.color.matrix[i * 3 + k];
    }
    c.exposure = settings.exposure;
    c.tone = (uint32_t)settings.tone;
    c.lensOn = lens;
    // Video modes crop the middle of the sensor area that the gain map describes.
    const float fullWidth = (float)std::max(width, meta.originalWidth), fullHeight = (float)std::max(height, meta.originalHeight);
    c.lensScale[0] = width / fullWidth; c.lensScale[1] = height / fullHeight;
    c.lensOrigin[0] = (1 - c.lensScale[0]) / 2; c.lensOrigin[1] = (1 - c.lensScale[1]) / 2;
    c.lensSize[0] = meta.shadingWidth; c.lensSize[1] = meta.shadingHeight;
    writeConstants(m_context, m_constants.Get(), &c, sizeof(c));

    ID3D11Buffer* constants = m_constants.Get();
    ID3D11SamplerState* sampler = m_shaders->linear.Get();
    m_context->CSSetConstantBuffers(0, 1, &constants);
    m_context->CSSetSamplers(0, 1, &sampler);
    const UINT outX = (plan.width + 7) / 8, outY = (plan.height + 7) / 8;
    if (full) {
        const UINT rawX = (width + 7) / 8, rawY = (height + 7) / 8;
        dispatch(m_shaders->unpackFull.Get(), {m_data.srv.Get(), m_blocks.srv.Get()}, m_mosaic.uav.Get(), packet.blocksX, packet.blocksY);
        dispatch(m_shaders->green.Get(), {m_mosaic.srv.Get()}, m_green.uav.Get(), rawX, rawY);
        dispatch(m_shaders->demosaic.Get(), {m_green.srv.Get()}, m_rgb.uav.Get(), rawX, rawY);
        dispatch(m_shaders->resolveFull.Get(), {m_rgb.srv.Get(), m_lens.srv.Get()}, m_output.uav.Get(), outX, outY);
    } else {
        dispatch(bin == 2 ? m_shaders->unpackQuarter.Get() : m_shaders->unpackHalf.Get(), {m_data.srv.Get(), m_blocks.srv.Get()}, m_binned.uav.Get(), packet.blocksX, packet.blocksY);
        dispatch(m_shaders->resolveBinned.Get(), {m_binned.srv.Get(), m_lens.srv.Get()}, m_output.uav.Get(), outX, outY);
    }
    m_context->CSSetShader(nullptr, nullptr, 0);
    m_plan = plan;
    return true;
}

void Presenter::initialize(ID3D11Device* device, ID3D11DeviceContext* context, const GpuShaders* shaders) {
    m_context = context;
    m_shaders = shaders;
    createConstants(device, sizeof(ViewConstants), m_constants);
    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device->CreateBlendState(&blend, &m_blend);
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    device->CreateRasterizerState(&raster, &m_raster);
}

void Presenter::draw(ID3D11ShaderResourceView* image, int imageWidth, int imageHeight, const PresentView& view, int targetWidth, int targetHeight) {
    if (!image || targetWidth <= 0 || targetHeight <= 0) return;
    ViewConstants c{};
    c.center[0] = view.centerX; c.center[1] = view.centerY;
    c.size[0] = view.width; c.size[1] = view.height;
    c.target[0] = (float)targetWidth; c.target[1] = (float)targetHeight;
    c.image[0] = (float)imageWidth; c.image[1] = (float)imageHeight;
    const int turn = ((view.rotation % 360 + 360) % 360) / 90;
    static const float axes[4][4] = {{1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}, {0, -1, 1, 0}};
    c.axisU[0] = axes[turn][0]; c.axisU[1] = axes[turn][1];
    c.axisV[0] = axes[turn][2]; c.axisV[1] = axes[turn][3];
    c.opacity = view.opacity;
    writeConstants(m_context, m_constants.Get(), &c, sizeof(c));

    const D3D11_VIEWPORT viewport{0, 0, (float)targetWidth, (float)targetHeight, 0, 1};
    const float factor[4] = {};
    ID3D11Buffer* constants = m_constants.Get();
    ID3D11SamplerState* sampler = m_shaders->linear.Get();
    m_context->RSSetViewports(1, &viewport);
    m_context->RSSetState(m_raster.Get());
    m_context->OMSetBlendState(m_blend.Get(), factor, 0xFFFFFFFF);
    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    m_context->VSSetShader(m_shaders->presentVertex.Get(), nullptr, 0);
    m_context->PSSetShader(m_shaders->presentPixel.Get(), nullptr, 0);
    m_context->VSSetConstantBuffers(0, 1, &constants);
    m_context->PSSetConstantBuffers(0, 1, &constants);
    m_context->PSSetShaderResources(0, 1, &image);
    m_context->PSSetSamplers(0, 1, &sampler);
    m_context->Draw(4, 0);
    ID3D11ShaderResourceView* none = nullptr;
    m_context->PSSetShaderResources(0, 1, &none);
}

} // namespace player
