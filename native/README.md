# WeMM GGUF runtime

`wemm-native` runs WeMM GGUF bundles with llama.cpp. Each bundle contains
`language.gguf`, `mmproj.gguf`, and `audio.gguf` from the same Hub repository and revision.

From the project root, build on Linux with CMake 3.20+, a C++17 compiler, Git, and Python 3.10+.
On Ubuntu, install the build and media dependencies with APT.

```bash
sudo apt-get install build-essential cmake git python3 python3-venv ffmpeg
python3 native/build.py --backend cpu
```

For GPU offload, install a compatible NVIDIA driver and CUDA toolkit with `nvcc`.
Set the architecture for your GPU (89 for L20, 90 for H20, or 120 for RTX PRO 5000).

```bash
python3 native/build.py --backend cuda --cuda-architectures 89
```

The build fetches and verifies the llama.cpp revision pinned in
[llama.cpp.lock.json](llama.cpp.lock.json). Use `--llama-source` to use an existing
checkout at that revision.

## Build for Windows x64 (CPU)

Use CMake 4.2 or newer, Visual Studio Build Tools 2026 with the C++ toolset
and Windows SDK, Git, and Python 3.10 or newer. From this worktree in PowerShell,
point the build script at the sibling checkout of the pinned llama.cpp revision.

```powershell
$env:CMAKE_GENERATOR = 'Visual Studio 18 2026'
$env:CMAKE_GENERATOR_PLATFORM = 'x64'
python .\native\build.py --backend cpu --llama-source ..\llama.cpp-pinned --build-dir ..\build-win-cpu --prefix ..\runtime-win-cpu --jobs 4
..\runtime-win-cpu\bin\wemm-native.exe --help
..\runtime-win-cpu\bin\wemm-native-audio.exe --help
```

Make a native FFmpeg build supporting `-fps_mode passthrough` available on PATH
with `ffmpeg.exe` and `ffprobe.exe` for video and audio. The executables can
exercise preprocessing with `--prepare-only` before
the model weights are available. Use a new output path on each run.

## Build for Windows x64 (CUDA SM89)

Install NVIDIA CUDA Toolkit 13.4.3 x64 with `nvcc`, cuBLAS development files,
and Visual Studio integration. From this worktree in a new PowerShell session,
pin CMake to the installed Toolkit directory and build the RTX 4060 variant.

```powershell
$project = Split-Path -Parent (Get-Location).Path
$toolkit = $env:CUDA_PATH_V13_4
$build = Join-Path $project 'build-win-cuda-sm89'
$options = @(
    '-S', 'native', '-B', $build, '-G', 'Visual Studio 18 2026', '-A', 'x64',
    '-T', "cuda=$toolkit", "-DCUDAToolkit_ROOT=$toolkit",
    "-DLLAMA_CPP_DIR=$project\llama.cpp-pinned",
    "-DCMAKE_INSTALL_PREFIX=$project\runtime-win-cuda-sm89",
    '-DGGML_CUDA=ON', '-DGGML_CUDA_NCCL=OFF',
    '-DCMAKE_CUDA_ARCHITECTURES=89-real', '-DCMAKE_CUDA_FLAGS=--split-compile=2'
)
cmake @options
cmake --build $build --config Release --target wemm-native wemm-native-audio --parallel 4
cmake --install $build --config Release
```

Launch the executables in `runtime-win-cuda-sm89\bin` with the Toolkit's
`bin\x64` directory on PATH for the CUDA runtime and cuBLAS libraries.

## Run from the Hub

```bash
python3 -m venv .venv-gguf
source .venv-gguf/bin/activate
python -m pip install huggingface_hub
export PATH="$PWD/native/install-cpu/bin:$PATH"
python native/run_hf.py --repo-id tencent/WeMM-Video-2B-GGUF \
  --prompt "In one sentence, explain what an eclipse is." --output result.json
```

Use any GGUF repository in the [Model Zoo](../README.md#model-zoo).
Use `--revision` to pin a Hub commit.
The launcher uses the Hub cache and downloads all three components together.

Pass `--image image.jpg`, `--audio audio.wav`, `--video input.mp4`, or
`--video-audio input.mp4` with media you supply. To offload layers to CUDA,
put `native/install-cuda/bin` on `PATH` and pass `--gpu-layers 99`. Choose a new
`--output` filename for each run.

Video sampling defaults match the model's `processor_config.json`:
`fps=2.0`, `max_frames=128`, `min_frames=4`, `total_pixels=25165824`, and
`min_pixels=4096`. Both `native/run_hf.py` and the native CLI use a 73728-token
context by default. The maximum frame count is a ceiling; short clips may use
fewer frames.

If memory or compute is limited, pass
`--fps 1 --max-frames 16 --total-pixels 262144` for a **low-resource quick check**.
This reduces temporal coverage and spatial detail and may miss short events.
Lower `--context` as needed while leaving room for all input and output tokens.
For denser sampling, increase the frame limit and pixel budget together.

See [third-party notices](THIRD_PARTY_NOTICES.md) for dependency attribution.
