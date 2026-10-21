# Build, layout and local artifact separation

## Paths

The repository is `...\deepseek-harness\Desktop-widget`. All generated
artifacts default to the sibling `...\deepseek-harness\Desktop-widget-local`;
the scripts accept `-ArtifactsRoot` or `-BuildDir` to change that. No script
hard-codes the current user's path.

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

## Prerequisites

- Windows 10/11 x64
- Visual Studio 2026, Desktop C++ workload, MSVC x64
- Windows 10 SDK 10.0.26100 (tested)
- CMake 3.25+ (the Visual Studio bundled CMake works)
- PowerShell 5.1+

Set `$env:CMAKE` or install `cmake` on PATH if it is not under Visual Studio.

## Commands

```powershell
# Debug
.\scripts\build.ps1 -Configuration Debug

# Release, with test fixtures enabled
.\scripts\build.ps1 -Configuration Release -WithTestPlugins

# Test (uses the existing build if -SkipBuild)
.\scripts\test.ps1 -Configuration Debug -SkipBuild

# Package a clean 0.0.0 release into the local releases record and dist
.\scripts\package.ps1 -Version 0.0.0 -OutputRoot ..\Desktop-widget-local\dist

# Preview cleanup (no deletion without -Apply)
.\scripts\clean.ps1
.\scripts\clean.ps1 -Targets build,test-runs,runtime,logs -Apply
```

## Manual CMake

```powershell
$cmake = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake -S . -B ..\Desktop-widget-local\build\dev-debug -G "Visual Studio 18 2026" -A x64 `
  -DDW_STRICT_WARNINGS=ON -DDW_BUILD_TESTS=ON -DDW_BUILD_TEST_PLUGINS=ON
& $cmake --build ..\Desktop-widget-local\build\dev-debug --config Debug --parallel
& ctest --test-dir ..\Desktop-widget-local\build\dev-debug -C Debug --output-on-failure
```

Install rules whitelist the host, worker, sample plugins, config, schemas,
docs, editor, SDK header and licenses. Do not zip the build directory.

## Runtime library

The project uses the static MSVC runtime (`/MT`) so the staged executables do
not require a separately deployed VC++ redistributable. Windows system DLLs
(D3D11, DXGI, D2D1, DComp, DWrite, WIC, PDH, PSAPI, IPHLPAPI) are OS components.

## Reproducibility metadata

`build-metadata.json` records the git commit, dirty state, CMake version,
Visual Studio/MSVC/SDK versions, configuration and log path. `package.ps1`
requires a clean worktree for a formal release and records the full SHA, dirty
flag, toolchain, test/acceptance results and SHA-256 of the archive.
