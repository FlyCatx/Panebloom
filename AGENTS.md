# Desktop Widget — agent and contributor rules

This repository implements a native Windows desktop widget host. The application
stack is fixed: Win32, DXGI, D3D11, Direct2D, DirectWrite, WIC and
DirectComposition. C and C++ are mixed where each is appropriate; C++ is
permitted in the per-frame render path. The public plugin ABI is a C ABI.
Community DLLs are loaded only by `plugin_worker.exe`.

## Local build and release isolation

- The repository holds source, test source and fixed fixtures, configuration
  templates, schemas, build/test/package scripts, dependency declarations and
  documentation.
- Every project-controlled local generated artifact lives outside the repository
  in the sibling `Desktop-widget-local` directory by default, and may be
  overridden with an explicit `-ArtifactsRoot`. Never hard-code a current user's
  absolute path into a committed file.
- Development and release builds are separated into `build/dev-debug`,
  `build/dev-release` and `build/release-candidate`. In-source CMake builds are
  forbidden and old CMake caches are never copied. Multi-config generators must
  be given an explicit configuration (`--config Debug|Release`, `ctest -C`).
- Tests use a unique `test-runs/<run-id>` and `runtime/acceptance/<run-id>`.
  Repository fixtures, default configuration and the real user's settings are
  never modified. Runtime data directories are passed explicitly (`--data-dir`).
- Project-controlled caches go under the artifact root's `cache`. Source,
  tests, fixtures and schemas are never moved out of the repository.
- Scripts resolve the repository from their own location, support spaces and
  non-ASCII paths, check every external command's exit code, and never depend on
  the process working directory.
- A formal release must come from a clean, explicit Git commit and record the
  full SHA, version, toolchain and dependencies. A dirty worktree may only
  produce a clearly marked development candidate.
- Packaging uses install rules or an explicit whitelist into a unique staging
  directory, then validates that staging directory from an independent working
  directory, then archives into a unique `releases` directory. Never zip an
  entire build directory, overwrite an accepted release record, or include user
  data, logs or caches.
- Staging and the unpacked release archive are exercised from independent
  directories so they cannot silently depend on the source tree, the developer's
  PATH, or undeclared runtime libraries.
- Local packaging does not authorize remote uploads, release publication or tag
  pushes.
- `clean.ps1` previews by default and deletes only explicitly selected
  subdirectories inside the artifact root. It validates absolute paths,
  directory boundaries and reparse points, and refuses the repository, its
  parent, the user profile, a drive root, and the artifact root itself. It uses
  one PowerShell process, `-LiteralPath`, and keeps `releases` unless explicitly
  requested.
- Do not manufacture a clean release worktree with `git reset`, `git clean`, or
  by deleting unknown untracked files. Preserve existing developer changes.
- After checks, report the real artifact paths and `git status`. Acceptance that
  cannot be executed is marked `BLOCKED`, never `PASS`.

## Engineering rules

- Validate every external input: JSON depth/size/duplicates/UTF-8/NUL/numbers,
  IPC frame lengths and sequences, scene coordinates and resource IDs, relative
  resource paths, plugin metadata and ABI struct sizes.
- Never pass STL types, exceptions, virtual interfaces or COM pointers across
  the plugin C ABI. Catch C++ exceptions inside the worker and plugin wrapper;
  never let one cross `extern "C"`.
- The main process must never `LoadLibrary` a community plugin. It reads only
  metadata, spawns the worker, and re-validates every scene command.
- Per-frame rendering reads immutable snapshots only. It never parses files,
  samples PDH, waits for IPC, runs scripts or reads back the GPU.
- Render resources are cached by lifetime and invalidated on GPU generation
  changes. Static scenes do not keep presenting frames.
- Resize releases D2D targets and back-buffer references before
  `ResizeBuffers`, and zero-size/minimized windows pause drawing.
- Device loss classifies `D2DERR_RECREATE_TARGET` separately from
  `DXGI_ERROR_DEVICE_REMOVED/RESET`, logs HRESULT and removal reason, and retries
  with bounded backoff.
- Tests record the exact command, working directory, environment summary, exit
  code and logs. Test failures are not cleaned away automatically.
- Never label `NOT_IMPLEMENTED` or `BLOCKED` work as `PASS`. The acceptance
  report is generated from the same run that produced the raw logs.
