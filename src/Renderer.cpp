#include "Renderer.h"

#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace vdis {
namespace {

using Microsoft::WRL::ComPtr;

void throwIfFailed(const HRESULT result, const char* action) {
  if (FAILED(result)) {
    std::ostringstream message;
    message << action << " failed (HRESULT 0x" << std::hex
            << static_cast<unsigned long>(result) << ").";
    throw std::runtime_error(message.str());
  }
}

ComPtr<ID3DBlob> compileShader(const char* source, const char* target) {
  ComPtr<ID3DBlob> shader;
  ComPtr<ID3DBlob> errors;
  const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS |
#ifndef NDEBUG
                     D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
                     D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
  const HRESULT result = D3DCompile(source, std::strlen(source), "embedded", nullptr,
                                    nullptr, "main", target, flags, 0, &shader, &errors);
  if (FAILED(result)) {
    std::string message = "Shader compilation failed.";
    if (errors) {
      message += " ";
      message.append(static_cast<const char*>(errors->GetBufferPointer()),
                     errors->GetBufferSize());
    }
    throw std::runtime_error(message);
  }
  return shader;
}

constexpr char kVertexShader[] = R"(
struct VertexOutput {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
};

VertexOutput main(uint vertexId : SV_VertexID) {
  VertexOutput output;
  float2 position = float2((vertexId << 1) & 2, vertexId & 2);
  output.uv = position;
  output.position = float4(position * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
  return output;
}
)";

constexpr char kPixelShader[] = R"(
Texture2D previousTexture : register(t0);
Texture2D currentTexture : register(t1);
SamplerState linearSampler : register(s0);

cbuffer BlendParameters : register(b0) {
  float blendAmount;
  float3 padding;
};

float4 main(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
  return lerp(previousTexture.Sample(linearSampler, uv),
              currentTexture.Sample(linearSampler, uv),
              saturate(blendAmount));
}
)";

struct ImageMetadata {
  UINT width{};
  UINT height{};
};

ImageMetadata readImageMetadata(IWICImagingFactory* factory,
                                const std::filesystem::path& path) {
  ComPtr<IWICBitmapDecoder> decoder;
  throwIfFailed(factory->CreateDecoderFromFilename(
                    path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                    &decoder),
                "Opening image metadata");
  ComPtr<IWICBitmapFrameDecode> frame;
  throwIfFailed(decoder->GetFrame(0, &frame), "Reading image frame");
  ImageMetadata metadata;
  throwIfFailed(frame->GetSize(&metadata.width, &metadata.height),
                "Reading image dimensions");
  if (metadata.width == 0 || metadata.height == 0) {
    throw std::runtime_error("Image has zero width or height: " + path.string());
  }
  return metadata;
}

std::vector<std::uint8_t> decodeRgba(IWICImagingFactory* factory,
                                     const std::filesystem::path& path,
                                     const ImageMetadata& metadata) {
  ComPtr<IWICBitmapDecoder> decoder;
  throwIfFailed(factory->CreateDecoderFromFilename(
                    path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                    &decoder),
                "Opening image");
  ComPtr<IWICBitmapFrameDecode> frame;
  throwIfFailed(decoder->GetFrame(0, &frame), "Decoding image frame");
  ComPtr<IWICFormatConverter> converter;
  throwIfFailed(factory->CreateFormatConverter(&converter), "Creating WIC converter");
  throwIfFailed(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                                      WICBitmapDitherTypeNone, nullptr, 0.0,
                                      WICBitmapPaletteTypeCustom),
                "Converting image to RGBA");

  const std::uint64_t rowBytes = static_cast<std::uint64_t>(metadata.width) * 4;
  const std::uint64_t totalBytes = rowBytes * metadata.height;
  if (rowBytes > std::numeric_limits<UINT>::max() ||
      totalBytes > std::numeric_limits<UINT>::max()) {
    throw std::runtime_error("Image is too large for WIC: " + path.string());
  }
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(totalBytes));
  throwIfFailed(converter->CopyPixels(nullptr, static_cast<UINT>(rowBytes),
                                      static_cast<UINT>(totalBytes), pixels.data()),
                "Copying decoded image pixels");
  return pixels;
}

std::string narrowAdapterName(const wchar_t* name) {
  if (!name) {
    return {};
  }
  const int size = WideCharToMultiByte(CP_UTF8, 0, name, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1) {
    return {};
  }
  std::string result(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, name, -1, result.data(), size, nullptr, nullptr);
  result.pop_back();
  return result;
}

}  // namespace

class Renderer::Impl {
 public:
  void initialize(bool windowed) {
    windowed_ = windowed;
    createWindow();
    createDevice();
    createRenderTarget();
    createPipeline();
  }

  void loadTextures(const std::vector<ReferenceFrame>& frames) {
    if (!device_) {
      throw std::logic_error("Renderer must be initialized before loading textures.");
    }
    ComPtr<IWICImagingFactory> factory;
    throwIfFailed(CoCreateInstance(CLSID_WICImagingFactory2, nullptr,
                                   CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
                  "Creating Windows Imaging Component factory");

    std::vector<ImageMetadata> metadata;
    metadata.reserve(frames.size());
    estimatedBytes_ = 0;
    for (const auto& frame : frames) {
      const auto info = readImageMetadata(factory.Get(), frame.path);
      const std::uint64_t bytes = static_cast<std::uint64_t>(info.width) *
                                  static_cast<std::uint64_t>(info.height) * 4ULL;
      if (estimatedBytes_ > std::numeric_limits<std::uint64_t>::max() - bytes) {
        throw std::runtime_error("Texture memory estimate overflowed.");
      }
      estimatedBytes_ += bytes;
      metadata.push_back(info);
    }

    const auto available = availableVideoMemory();
    std::cout << "Texture allocation estimate: " << formatBytes(estimatedBytes_);
    if (available.has_value()) {
      std::cout << "; current local VRAM budget headroom: " << formatBytes(*available);
      if (estimatedBytes_ > *available) {
        throw std::runtime_error(
            "Insufficient GPU memory budget. Textures need approximately " +
            formatBytes(estimatedBytes_) + ", but only " + formatBytes(*available) +
            " is currently available.");
      }
    }
    std::cout << std::endl;

    textures_.clear();
    textures_.reserve(frames.size());
    for (std::size_t index = 0; index < frames.size(); ++index) {
      auto pixels = decodeRgba(factory.Get(), frames[index].path, metadata[index]);
      D3D11_TEXTURE2D_DESC description{};
      description.Width = metadata[index].width;
      description.Height = metadata[index].height;
      description.MipLevels = 1;
      description.ArraySize = 1;
      description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      description.SampleDesc.Count = 1;
      description.Usage = D3D11_USAGE_IMMUTABLE;
      description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      D3D11_SUBRESOURCE_DATA initial{};
      initial.pSysMem = pixels.data();
      initial.SysMemPitch = metadata[index].width * 4;

      ComPtr<ID3D11Texture2D> texture;
      const HRESULT createResult = device_->CreateTexture2D(&description, &initial, &texture);
      if (createResult == E_OUTOFMEMORY) {
        throw std::runtime_error("GPU ran out of memory while uploading: " +
                                 frames[index].path.string());
      }
      throwIfFailed(createResult, "Creating GPU texture");
      ComPtr<ID3D11ShaderResourceView> view;
      throwIfFailed(device_->CreateShaderResourceView(texture.Get(), nullptr, &view),
                    "Creating texture view");
      textures_.push_back(std::move(view));
      // pixels is destroyed here; only the GPU texture remains resident.
    }
  }

  bool pumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      if (message.message == WM_QUIT) {
        quit_ = true;
      }
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    return !quit_;
  }

  void render(const std::size_t previousIndex, const std::size_t currentIndex,
              const float blend) {
    if (previousIndex >= textures_.size() || currentIndex >= textures_.size()) {
      throw std::out_of_range("Texture index is outside the loaded sequence.");
    }
    if (!renderTarget_) {
      return;
    }
    const float black[4]{};
    context_->ClearRenderTargetView(renderTarget_.Get(), black);
    context_->OMSetRenderTargets(1, renderTarget_.GetAddressOf(), nullptr);

    RECT rectangle{};
    GetClientRect(window_, &rectangle);
    D3D11_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(std::max<LONG>(1, rectangle.right));
    viewport.Height = static_cast<float>(std::max<LONG>(1, rectangle.bottom));
    viewport.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &viewport);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context_->PSSetShader(pixelShader_.Get(), nullptr, 0);

    ID3D11ShaderResourceView* views[] = {textures_[previousIndex].Get(),
                                        textures_[currentIndex].Get()};
    context_->PSSetShaderResources(0, 2, views);
    context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    const std::array<float, 4> constants{std::clamp(blend, 0.0f, 1.0f), 0, 0, 0};
    context_->UpdateSubresource(blendBuffer_.Get(), 0, nullptr, constants.data(), 0, 0);
    context_->PSSetConstantBuffers(0, 1, blendBuffer_.GetAddressOf());
    context_->Draw(3, 0);

    // Unbind SRVs so texture lifetime and subsequent updates remain unambiguous.
    ID3D11ShaderResourceView* empty[] = {nullptr, nullptr};
    context_->PSSetShaderResources(0, 2, empty);
    const HRESULT result = swapChain_->Present(0, 0);
    if (result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET) {
      throw std::runtime_error("GPU device was removed or reset during presentation.");
    }
    throwIfFailed(result, "Presenting frame");
  }

  std::string adapterDescription() const { return adapterDescription_; }
  std::uint64_t estimatedTextureBytes() const noexcept { return estimatedBytes_; }

 private:
  static LRESULT CALLBACK windowProcedure(HWND window, UINT message, WPARAM wParam,
                                          LPARAM lParam) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
      const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
      self = static_cast<Impl*>(create->lpCreateParams);
      SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) {
      switch (message) {
        case WM_CLOSE:
          self->quit_ = true;
          DestroyWindow(window);
          return 0;
        case WM_DESTROY:
          self->quit_ = true;
          PostQuitMessage(0);
          return 0;
        case WM_KEYDOWN:
          if (wParam == VK_ESCAPE) {
            self->quit_ = true;
            DestroyWindow(window);
            return 0;
          }
          break;
        case WM_SIZE:
          if (self->swapChain_ && wParam != SIZE_MINIMIZED) {
            self->resize(static_cast<UINT>(LOWORD(lParam)),
                         static_cast<UINT>(HIWORD(lParam)));
          }
          return 0;
        default:
          break;
      }
    }
    return DefWindowProcW(window, message, wParam, lParam);
  }

  void createWindow() {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = windowProcedure;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = L"LEDVDISRendererWindow";
    RegisterClassExW(&windowClass);

    DWORD style = WS_POPUP;
    int x = 0;
    int y = 0;
    int width = GetSystemMetrics(SM_CXSCREEN);
    int height = GetSystemMetrics(SM_CYSCREEN);
    if (windowed_) {
      style = WS_OVERLAPPEDWINDOW;
      width = 1280;
      height = 720;
      x = CW_USEDEFAULT;
      y = CW_USEDEFAULT;
    }
    window_ = CreateWindowExW(0, windowClass.lpszClassName, L"LED VDIS Renderer",
                              style, x, y, width, height, nullptr, nullptr, instance, this);
    if (!window_) {
      throw std::runtime_error("Creating the renderer window failed.");
    }
    ShowWindow(window_, SW_SHOW);
    UpdateWindow(window_);
    if (!windowed_) {
      ShowCursor(FALSE);
    }
  }

  void createDevice() {
    DXGI_SWAP_CHAIN_DESC swapDescription{};
    swapDescription.BufferCount = 2;
    swapDescription.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapDescription.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDescription.OutputWindow = window_;
    swapDescription.SampleDesc.Count = 1;
    swapDescription.Windowed = TRUE;  // Borderless fullscreen avoids mode switches.
    swapDescription.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifndef NDEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    constexpr D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                            D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL obtained{};
    HRESULT result = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
        static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &swapDescription,
        &swapChain_, &device_, &obtained, &context_);
#ifndef NDEBUG
    if (result == DXGI_ERROR_SDK_COMPONENT_MISSING) {
      flags &= ~D3D11_CREATE_DEVICE_DEBUG;
      result = D3D11CreateDeviceAndSwapChain(
          nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
          static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &swapDescription,
          &swapChain_, &device_, &obtained, &context_);
    }
#endif
    throwIfFailed(result, "Creating a hardware Direct3D 11 device");

    ComPtr<IDXGIDevice> dxgiDevice;
    throwIfFailed(device_.As(&dxgiDevice), "Querying DXGI device");
    ComPtr<IDXGIAdapter> adapter;
    throwIfFailed(dxgiDevice->GetAdapter(&adapter), "Querying GPU adapter");
    DXGI_ADAPTER_DESC description{};
    throwIfFailed(adapter->GetDesc(&description), "Reading GPU adapter description");
    adapterDescription_ = narrowAdapterName(description.Description);
  }

  void createRenderTarget() {
    ComPtr<ID3D11Texture2D> backBuffer;
    throwIfFailed(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer)),
                  "Getting swap-chain back buffer");
    throwIfFailed(device_->CreateRenderTargetView(backBuffer.Get(), nullptr,
                                                   &renderTarget_),
                  "Creating render target");
  }

  void createPipeline() {
    const auto vertexBytecode = compileShader(kVertexShader, "vs_5_0");
    const auto pixelBytecode = compileShader(kPixelShader, "ps_5_0");
    throwIfFailed(device_->CreateVertexShader(vertexBytecode->GetBufferPointer(),
                                               vertexBytecode->GetBufferSize(), nullptr,
                                               &vertexShader_),
                  "Creating vertex shader");
    throwIfFailed(device_->CreatePixelShader(pixelBytecode->GetBufferPointer(),
                                              pixelBytecode->GetBufferSize(), nullptr,
                                              &pixelShader_),
                  "Creating pixel shader");

    D3D11_SAMPLER_DESC samplerDescription{};
    samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
    throwIfFailed(device_->CreateSamplerState(&samplerDescription, &sampler_),
                  "Creating texture sampler");

    D3D11_BUFFER_DESC bufferDescription{};
    bufferDescription.ByteWidth = 16;
    bufferDescription.Usage = D3D11_USAGE_DEFAULT;
    bufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    throwIfFailed(device_->CreateBuffer(&bufferDescription, nullptr, &blendBuffer_),
                  "Creating blend constant buffer");
  }

  std::optional<std::uint64_t> availableVideoMemory() const {
    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(device_.As(&dxgiDevice))) {
      return std::nullopt;
    }
    ComPtr<IDXGIAdapter> baseAdapter;
    if (FAILED(dxgiDevice->GetAdapter(&baseAdapter))) {
      return std::nullopt;
    }
    ComPtr<IDXGIAdapter3> adapter;
    if (FAILED(baseAdapter.As(&adapter))) {
      return std::nullopt;
    }
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (FAILED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL,
                                             &info))) {
      return std::nullopt;
    }
    return info.Budget > info.CurrentUsage ? info.Budget - info.CurrentUsage : 0;
  }

  void resize(const UINT width, const UINT height) {
    if (width == 0 || height == 0) {
      return;
    }
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    renderTarget_.Reset();
    throwIfFailed(swapChain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0),
                  "Resizing swap chain");
    createRenderTarget();
  }

  bool windowed_{};
  bool quit_{};
  HWND window_{};
  std::string adapterDescription_;
  std::uint64_t estimatedBytes_{};
  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> context_;
  ComPtr<IDXGISwapChain> swapChain_;
  ComPtr<ID3D11RenderTargetView> renderTarget_;
  ComPtr<ID3D11VertexShader> vertexShader_;
  ComPtr<ID3D11PixelShader> pixelShader_;
  ComPtr<ID3D11SamplerState> sampler_;
  ComPtr<ID3D11Buffer> blendBuffer_;
  std::vector<ComPtr<ID3D11ShaderResourceView>> textures_;
};

Renderer::Renderer() : impl_(std::make_unique<Impl>()) {}
Renderer::~Renderer() = default;
void Renderer::initialize(const bool windowed) { impl_->initialize(windowed); }
void Renderer::loadTextures(const std::vector<ReferenceFrame>& frames) {
  impl_->loadTextures(frames);
}
bool Renderer::pumpMessages() { return impl_->pumpMessages(); }
void Renderer::render(const std::size_t previousIndex, const std::size_t currentIndex,
                      const float blend) {
  impl_->render(previousIndex, currentIndex, blend);
}
std::string Renderer::adapterDescription() const { return impl_->adapterDescription(); }
std::uint64_t Renderer::estimatedTextureBytes() const noexcept {
  return impl_->estimatedTextureBytes();
}

}  // namespace vdis
