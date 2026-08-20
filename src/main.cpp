#include "Core.h"
#include "Renderer.h"
#include "ViconSource.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

// Ask hybrid-laptop drivers to select the discrete high-performance GPU.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

namespace vdis {
namespace {

struct Options {
  std::filesystem::path images;
  std::filesystem::path positions;
  std::string viconHost;
  std::string rigidBody;
  double displayHz = 60.0;
  std::size_t filterWindow = 5;
  int blendMilliseconds = 50;
  bool windowed = false;
  bool simulate = false;
  bool help = false;
};

std::string wideToUtf8(const std::wstring& value) {
  if (value.empty()) {
    return {};
  }
  const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                       static_cast<int>(value.size()), nullptr, 0,
                                       nullptr, nullptr);
  if (size <= 0) {
    throw std::runtime_error("Cannot convert command-line text to UTF-8.");
  }
  std::string result(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      result.data(), size, nullptr, nullptr);
  return result;
}

double parseDouble(const std::wstring& text, const wchar_t* option) {
  std::size_t consumed = 0;
  const double value = std::stod(text, &consumed);
  if (consumed != text.size()) {
    throw std::runtime_error("Invalid numeric value for " + wideToUtf8(option) + ".");
  }
  return value;
}

long long parseInteger(const std::wstring& text, const wchar_t* option) {
  std::size_t consumed = 0;
  const long long value = std::stoll(text, &consumed);
  if (consumed != text.size()) {
    throw std::runtime_error("Invalid integer value for " + wideToUtf8(option) + ".");
  }
  return value;
}

Options parseOptions(const std::vector<std::wstring>& arguments) {
  Options options;
  auto valueAfter = [&](std::size_t& index, const wchar_t* name) -> const std::wstring& {
    if (++index >= arguments.size()) {
      throw std::runtime_error("Missing value after " + wideToUtf8(name) + ".");
    }
    return arguments[index];
  };

  for (std::size_t index = 1; index < arguments.size(); ++index) {
    const auto& argument = arguments[index];
    if (argument == L"--images") {
      options.images = valueAfter(index, L"--images");
    } else if (argument == L"--positions") {
      options.positions = valueAfter(index, L"--positions");
    } else if (argument == L"--vicon-host") {
      options.viconHost = wideToUtf8(valueAfter(index, L"--vicon-host"));
    } else if (argument == L"--rigid-body") {
      options.rigidBody = wideToUtf8(valueAfter(index, L"--rigid-body"));
    } else if (argument == L"--display-hz") {
      options.displayHz = parseDouble(valueAfter(index, L"--display-hz"),
                                      L"--display-hz");
    } else if (argument == L"--filter-window") {
      const auto value = parseInteger(valueAfter(index, L"--filter-window"),
                                      L"--filter-window");
      if (value < 1) {
        throw std::runtime_error("--filter-window must be at least 1.");
      }
      options.filterWindow = static_cast<std::size_t>(value);
    } else if (argument == L"--blend-ms") {
      const auto value = parseInteger(valueAfter(index, L"--blend-ms"), L"--blend-ms");
      if (value < 0 || value > 60000) {
        throw std::runtime_error("--blend-ms must be between 0 and 60000.");
      }
      options.blendMilliseconds = static_cast<int>(value);
    } else if (argument == L"--windowed") {
      options.windowed = true;
    } else if (argument == L"--simulate") {
      options.simulate = true;
    } else if (argument == L"--help" || argument == L"-h") {
      options.help = true;
    } else {
      throw std::runtime_error("Unknown option: " + wideToUtf8(argument));
    }
  }

  if (!options.help) {
    if (options.images.empty() || options.positions.empty() ||
        options.rigidBody.empty()) {
      throw std::runtime_error(
          "--images, --positions and --rigid-body are required.");
    }
    if (!options.simulate && options.viconHost.empty()) {
      throw std::runtime_error("--vicon-host is required unless --simulate is used.");
    }
    if (!std::isfinite(options.displayHz) || options.displayHz < 1.0 ||
        options.displayHz > 240.0) {
      throw std::runtime_error("--display-hz must be between 1 and 240.");
    }
  }
  return options;
}

void printUsage() {
  std::cout
      << "LED Video Dependent Image Sequence Renderer\n\n"
      << "Usage:\n"
      << "  led-vdis-renderer.exe --images DIR --positions FILE --rigid-body NAME\n"
      << "    [--vicon-host IP:PORT | --simulate] [options]\n\n"
      << "Options:\n"
      << "  --display-hz HZ       Presentation rate, default 60\n"
      << "  --filter-window N     Moving-average Vicon frame count, default 5\n"
      << "  --blend-ms MS         GPU crossfade duration, default 50; 0 disables\n"
      << "  --windowed            1280x720 diagnostic window instead of fullscreen\n"
      << "  --simulate            Keyboard simulation; arrows X/Y, PageUp/PageDown Z\n"
      << "  --help                Show this help\n\n"
      << "Escape exits the player. Coordinates and Vicon data must use the same units.\n";
}

Vec3 simulationDelta() {
  constexpr double step = 10.0;
  Vec3 delta;
  if (GetAsyncKeyState(VK_LEFT) & 0x8000) delta.x -= step;
  if (GetAsyncKeyState(VK_RIGHT) & 0x8000) delta.x += step;
  if (GetAsyncKeyState(VK_DOWN) & 0x8000) delta.y -= step;
  if (GetAsyncKeyState(VK_UP) & 0x8000) delta.y += step;
  if (GetAsyncKeyState(VK_NEXT) & 0x8000) delta.z -= step;
  if (GetAsyncKeyState(VK_PRIOR) & 0x8000) delta.z += step;
  return delta;
}

class ComApartment {
 public:
  ComApartment() {
    const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(result) && result != RPC_E_CHANGED_MODE) {
      throw std::runtime_error("COM initialization failed.");
    }
    owns_ = SUCCEEDED(result);
  }
  ~ComApartment() {
    if (owns_) CoUninitialize();
  }

 private:
  bool owns_{};
};

int run(const Options& options) {
  const auto references = loadReferenceFrames(options.images, options.positions);
  std::cout << "Validated " << references.size() << " reference images." << std::endl;

  ComApartment com;
  Renderer renderer;
  renderer.initialize(options.windowed);
  std::cout << "D3D11 adapter: " << renderer.adapterDescription() << std::endl;
  renderer.loadTextures(references);
  std::cout << "All images are resident as GPU textures; CPU decode buffers released."
            << std::endl;

  std::unique_ptr<ViconSource> vicon;
  MovingAverageFilter simulationFilter(options.filterWindow);
  Vec3 simulatedPosition = references.front().position;
  if (!options.simulate) {
    vicon = std::make_unique<ViconSource>(options.viconHost, options.rigidBody,
                                          options.filterWindow);
    vicon->start();
  } else {
    std::cout << "Simulation active: arrows move X/Y; PageUp/PageDown move Z."
              << std::endl;
  }

  std::size_t currentIndex = 0;
  std::size_t previousIndex = 0;
  auto transitionStart = std::chrono::steady_clock::now();
  const auto frameDuration = std::chrono::duration<double>(1.0 / options.displayHz);
  auto nextFrame = std::chrono::steady_clock::now();
  std::string lastSourceError;

  while (renderer.pumpMessages()) {
    const auto now = std::chrono::steady_clock::now();
    if (now < nextFrame) {
      std::this_thread::sleep_until(nextFrame);
      continue;
    }
    // Skip obsolete deadlines instead of trying to render a burst of stale frames.
    do {
      nextFrame += std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          frameDuration);
    } while (nextFrame <= now);

    std::optional<Vec3> position;
    if (options.simulate) {
      simulatedPosition += simulationDelta();
      position = simulationFilter.push(simulatedPosition);
    } else {
      position = vicon->latestPosition();
      const auto sourceError = vicon->lastError();
      if (!sourceError.empty() && sourceError != lastSourceError) {
        std::cerr << "Vicon: " << sourceError << std::endl;
        lastSourceError = sourceError;
      }
    }

    if (position.has_value()) {
      const std::size_t nearest = nearestFrameIndex(references, *position);
      if (nearest != currentIndex) {
        previousIndex = currentIndex;
        currentIndex = nearest;
        transitionStart = now;
        std::cout << "Frame " << currentIndex << ": "
                  << references[currentIndex].filenameUtf8 << std::endl;
      }
    }

    float blend = 1.0f;
    if (previousIndex != currentIndex && options.blendMilliseconds > 0) {
      const auto elapsed = std::chrono::duration<double, std::milli>(now - transitionStart);
      blend = static_cast<float>(elapsed.count() / options.blendMilliseconds);
      blend = std::clamp(blend, 0.0f, 1.0f);
      if (blend >= 1.0f) {
        previousIndex = currentIndex;
      }
    }
    renderer.render(previousIndex, currentIndex, blend);
  }

  if (vicon) {
    vicon->stop();
  }
  return EXIT_SUCCESS;
}

}  // namespace
}  // namespace vdis

int wmain(const int argumentCount, wchar_t* rawArguments[]) {
  try {
    std::vector<std::wstring> arguments;
    arguments.reserve(static_cast<std::size_t>(argumentCount));
    for (int index = 0; index < argumentCount; ++index) {
      arguments.emplace_back(rawArguments[index]);
    }
    const auto options = vdis::parseOptions(arguments);
    if (options.help) {
      vdis::printUsage();
      return EXIT_SUCCESS;
    }
    return vdis::run(options);
  } catch (const std::exception& error) {
    std::cerr << "LED VDIS Renderer error: " << error.what() << std::endl;
    MessageBoxA(nullptr, error.what(), "LED VDIS Renderer error",
                MB_OK | MB_ICONERROR);
    return EXIT_FAILURE;
  }
}
