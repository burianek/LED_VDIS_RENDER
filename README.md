# LED Video Dependent Image Sequence Renderer

LED VDIS Renderer is a standalone Windows player that selects a fullscreen
JPEG/PNG texture from the nearest recorded 3D reference position. Live position
data comes from a rigid body in Vicon Shogun Live through the Vicon DataStream
SDK. A keyboard simulation mode is included for GPU and dataset testing without
Vicon hardware.

## Runtime behavior

- Validates every `filename X Y Z` record and referenced image before playback.
- Decodes JPEG/PNG through Windows Imaging Component (WIC).
- Estimates texture allocation against the current local GPU memory budget.
- Uploads every image to D3D11 VRAM, then releases its CPU decode buffer.
- Uses a borderless fullscreen D3D11 texture stretched to the complete display.
- Samples Vicon in a worker thread, including a configurable moving-average
  window, while the presentation loop runs at the requested 50/60 Hz.
- Selects the nearest reference using squared 3D Euclidean distance.
- Optionally crossfades old/new textures entirely on the GPU.
- Exports NVIDIA Optimus and AMD PowerXpress preference symbols so hybrid
  laptops request their discrete GPU.

## Input file

Blank lines and `#` comments are ignored. Whitespace or semicolons can separate
fields. Quote filenames that contain spaces.

```text
# filename             X       Y       Z
capture_0001.jpg        1250.0  -340.0  1800.0
capture_0002.png;       1300.0; -340.0; 1800.0
"capture 0003.png"      1350.0  -340.0  1800.0
```

Coordinates must use the same coordinate system and unit as Vicon DataStream
(normally millimetres). Image extensions are `.jpg`, `.jpeg`, and `.png`.

## Build on Windows

Requirements:

- Windows 10 or 11 x64
- Visual Studio 2022 or newer with Desktop development with C++
- CMake 3.24 or newer
- Vicon DataStream SDK compatible with the installed Shogun Live version
  (only required for the live Vicon build)

Simulation-only Release build:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Live Vicon Release build:

```powershell
cmake -S . -B build-vicon -A x64 `
  -DVICON_DATASTREAM_SDK_DIR="C:/Program Files/Vicon/DataStream SDK"
cmake --build build-vicon --config Release
ctest --test-dir build-vicon -C Release --output-on-failure
```

CMake searches the supplied root and its `Win64`, `CPP`, `include`, and `lib`
subdirectories for `DataStreamClient.h` and `ViconDataStreamSDK_CPP.lib`.
Matching runtime DLLs are copied next to the executable. With the official
installer, either `C:/Program Files/Vicon/DataStream SDK` or its `Win64`
subdirectory can be supplied as `VICON_DATASTREAM_SDK_DIR`.

## Run

First validate the dataset and renderer without Vicon:

```powershell
.\build\Release\led-vdis-renderer.exe `
  --images D:\show\reference-images `
  --positions D:\show\reference-positions.txt `
  --rigid-body test `
  --simulate --windowed
```

Arrow keys move simulated X/Y, PageUp/PageDown move Z, and Escape exits.

Live Shogun example:

```powershell
.\build-vicon\Release\led-vdis-renderer.exe `
  --images D:\show\reference-images `
  --positions D:\show\reference-positions.txt `
  --vicon-host 10.0.0.20:801 `
  --rigid-body CameraRig `
  --display-hz 60 `
  --filter-window 5 `
  --blend-ms 50
```

The rigid-body name may match either a Vicon Subject or Segment. When a Subject
matches, its root segment supplies the global translation. Occluded samples are
ignored.

## Command-line options

```text
--images DIR          required image directory
--positions FILE      required filename/position map
--vicon-host IP:PORT  required for live mode
--rigid-body NAME     required Vicon Subject or Segment name
--display-hz HZ       default 60; accepted range 1..240
--filter-window N     default 5; moving-average source frames
--blend-ms MS         default 50; 0 disables crossfade
--windowed            diagnostic 1280x720 window
--simulate            replace Vicon with keyboard control
--help                usage text
```

For sizing, one 6144 x 1920 RGBA texture is 45 MiB. One hundred such images
require about 4.4 GiB before driver overhead, so use a GPU with substantial
headroom. The application refuses startup when DXGI reports less current local
VRAM budget than the calculated texture requirement, and it reports the exact
image if a later GPU allocation fails.

## Verification still required on the show PC

The core parser, filtering, nearest-frame selection, no-SDK build, and D3D/WIC
code can be tested independently. A production acceptance test must additionally
confirm the installed vendor SDK ABI/DLLs, Shogun host/port, rigid-body naming,
axis orientation, occlusion behavior, NVIDIA VRAM capacity, and sustained timing
with the actual 6144 x 1920 sequence.
