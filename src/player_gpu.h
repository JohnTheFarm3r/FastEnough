#pragma once
// GPU side of the player: unpacks compressed MCRAW blocks and develops them with compute shaders.

#include "player_color.h"

#include <d3d11.h>
#include <string>
#include <wrl/client.h>

namespace player {

template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

struct DevelopSettings {
    Levels levels;
    ColorSolution color;
    std::string sensor = "rggb";
    float exposure = 1.0f;    // linear multiplier
    ToneMode tone = ToneMode::Natural;
    bool lensCorrection = true;
    int targetShort = 1080;   // short side of the output, 0 keeps the recorded size
};

// How the source is read for an output size. Binned modes never decode full resolution pixels.
enum class DecodeMode { Full, Half, Quarter };

struct OutputPlan {
    int width = 0, height = 0;
    DecodeMode mode = DecodeMode::Full;
};
OutputPlan planOutput(int width, int height, int targetShort);

class GpuShaders {
public:
    bool create(ID3D11Device* device, std::string& error);
    ComPtr<ID3D11ComputeShader> unpackFull, unpackHalf, unpackQuarter, green, demosaic, resolveBinned, resolveFull;
    ComPtr<ID3D11VertexShader> presentVertex;
    ComPtr<ID3D11PixelShader> presentPixel;
    ComPtr<ID3D11SamplerState> linear;
};

class FrameRenderer {
public:
    void initialize(ID3D11Device* device, ID3D11DeviceContext* context, const GpuShaders* shaders);
    bool render(const Packet& packet, const DevelopSettings& settings, std::string& error);
    ID3D11ShaderResourceView* output() const { return m_output.srv.Get(); }
    ID3D11Texture2D* mosaicTexture() const { return m_mosaic.texture.Get(); }
    const OutputPlan& plan() const { return m_plan; }
    void reset();

private:
    struct Texture {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11UnorderedAccessView> uav;
        int width = 0, height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    };
    struct Buffer {
        ComPtr<ID3D11Buffer> upload, buffer;
        ComPtr<ID3D11ShaderResourceView> srv;
        UINT capacity = 0;
    };
    bool ensure(Texture& texture, int width, int height, DXGI_FORMAT format);
    bool uploadBytes(Buffer& target, const void* data, size_t bytes);
    void dispatch(ID3D11ComputeShader* shader, std::initializer_list<ID3D11ShaderResourceView*> inputs, ID3D11UnorderedAccessView* output, UINT x, UINT y);

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    const GpuShaders* m_shaders = nullptr;
    Buffer m_data, m_blocks;
    Texture m_mosaic, m_binned, m_green, m_rgb, m_output, m_lens;
    ComPtr<ID3D11Buffer> m_constants;
    OutputPlan m_plan;
};

// Draws the developed frame into the bound render target.
struct PresentView {
    float centerX = 0, centerY = 0;    // image centre in target pixels
    float width = 0, height = 0;       // displayed size in target pixels after rotation
    int rotation = 0;                  // clockwise degrees
    float opacity = 1;
};
class Presenter {
public:
    void initialize(ID3D11Device* device, ID3D11DeviceContext* context, const GpuShaders* shaders);
    void draw(ID3D11ShaderResourceView* image, int imageWidth, int imageHeight, const PresentView& view, int targetWidth, int targetHeight);
private:
    ID3D11DeviceContext* m_context = nullptr;
    const GpuShaders* m_shaders = nullptr;
    ComPtr<ID3D11Buffer> m_constants;
    ComPtr<ID3D11BlendState> m_blend;
    ComPtr<ID3D11RasterizerState> m_raster;
};

} // namespace player
