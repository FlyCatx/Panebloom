# Build, layout and local artifact separation

## Paths

The repository is the current checkout. All generated artifacts default to the
sibling `Desktop-widget-local`; the scripts accept `-ArtifactsRoot` or
`-BuildDir` to change that. No script hard-codes the current user's path.

```text
Desktop-widget-local/
  build/dev-debug/
  build/dev-release/
  build/release-candidate/<run-id>/
  test-runs/<run-id>/
  runtime/acceptance/<run-id>/
  staging/<version>-<commit>-<run-id>/DesktopWidget-<version>/
  releases/<version>-<commit>-<run-id>/
  logs/
  cache/
```

`build.ps1` refuses an in-source build and any build directory outside the
artifact root. Debug and Release use different CMake caches. Visual Studio is a
multi-config generator, so every build and CTest invocation passes an explicit
`--config`/`-C`.

The build script limits CMake/MSBuild to four parallel projects by default to
avoid worker-node failures on memory-constrained Windows hosts. Override this
with `-Parallelism <1..32>` when the machine has more capacity.

## Prerequisites

- Windows 10/11 x64
- Visual Studio 2026, Desktop C++ workload, MSVC x64
- Windows 10 SDK 10.0.26100 (tested)
- .NET 10 SDK 10.0.402 for the NativeAOT glass material build; the packaged app has no .NET runtime dependency
- Windows SDK `fxc.exe` for the experimental native D2D glass pixel shader
- CMake 3.25+ (the Visual Studio bundled CMake works)
- PowerShell 5.1+

The NativeAOT Windows link step calls `vswhere.exe` to locate the MSVC toolchain.
`scripts/common.ps1` adds the Visual Studio Installer directory to the current
script process PATH, so a clean build does not require a Developer PowerShell
prompt; the system PATH is never modified.

Set `$env:CMAKE` or install `cmake` on PATH if it is not under Visual Studio.

## Commands

```powershell
# Debug
.\scripts\build.ps1 -Configuration Debug

# Release, with test fixtures enabled
.\scripts\build.ps1 -Configuration Release -WithTestPlugins

# Test (uses the existing build if -SkipBuild)
.\scripts\test.ps1 -Configuration Debug -SkipBuild

# Package the clean 0.9.6 release into the local releases record and dist
.\scripts\package.ps1 -Version 0.9.6 -OutputRoot ..\Desktop-widget-local\dist

# Preview cleanup (no deletion without -Apply)
.\scripts\clean.ps1
.\scripts\clean.ps1 -Targets build,test-runs,runtime,logs -Apply
```

## Manual CMake

```powershell
$cmake = & "$env:ProgramFiles\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake -S . -B ..\Desktop-widget-local\build\dev-debug -G "Visual Studio 18 2026" -A x64 `
  -DDW_STRICT_WARNINGS=ON -DDW_BUILD_TESTS=ON -DDW_BUILD_TEST_PLUGINS=ON
& $cmake --build ..\Desktop-widget-local\build\dev-debug --config Debug --parallel 4
& ctest --test-dir ..\Desktop-widget-local\build\dev-debug -C Debug --output-on-failure
```

Visual Studio 2026 is the verified generator. A different CMake installation is
selected with `$env:CMAKE` or `Get-CMakePath` in `scripts/common.ps1`.

Install rules whitelist the host, worker, sample plugins, config, `resources/
design_tokens.json`, schemas, docs, editor, SDK header and licenses. Do not zip
the build directory. The visual sample tool `dw_ui_gallery` is a development
target and is not installed into the release package.

## Runtime library

The project uses the static MSVC runtime (`/MT`) so the staged executables do
not require a separately deployed VC++ redistributable. Windows system DLLs
(D3D11, DXGI, D2D1, DComp, DWrite, WIC, PDH, PSAPI, IPHLPAPI) are OS components.

## Reproducibility metadata

`build-metadata.json` records the git commit, dirty state, CMake version,
Visual Studio/MSVC/SDK versions, configuration and log path. `package.ps1`
requires a clean worktree for a formal release and records the full SHA, dirty
flag, toolchain, test/acceptance results and SHA-256 of the archive.

## UI evidence

`desktop_widget.exe --capture-ui <dir>` renders the six management pages in
dark/light and zh/en, the editor shell in dark/light and zh/en, and 800×560 DIP
responsive pages at 96/120/144/168/192 DPI. These are D2D/WIC outputs from the
same drawing functions, not static design files. Actual DPI and backdrop
verification remains a separate runtime result.
