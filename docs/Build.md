# DeGhoster — Build & Packaging

How to build DeGhoster, run its tests and produce the ZIP and MSI.

## Prerequisites

| Tool | Needed for | Notes |
|---|---|---|
| **Visual Studio 2026** with the C++ workload (MSVC for **x64 and x86**) | compiling | includes CMake ≥ 3.28 and Ninja |
| **Windows SDK** (`muirct.exe`) | MUI language files | ships with the VS C++ workload |
| **vcpkg** | GoogleTest for the tests | ships with the VS C++ workload; `tools\win-env.cmd` finds it (or set `VCPKG_ROOT`) |
| **.NET 8 SDK** | the WiX tool | WiX is pinned in `dotnet-tools.json` |
| **OpenCppCoverage** | code coverage | `choco install opencppcoverage` |

No .NET runtime and no library is required to *run* DeGhoster; GoogleTest is only for the tests.

## Repository layout (build-relevant)

```
CMakeLists.txt            CMake root
CMakePresets.json         presets: windows-{x64,x86}-{debug,coverage,release}
vcpkg.json                GoogleTest (feature "tests", for the tests only)
dotnet-tools.json         pinned WiX
cmake/Warnings.cmake      compiler settings of every target (warnings as errors)
cmake/Version.cmake       the version -> build/<preset>/generated/Version.h
cmake/Version.h.in        template of Version.h
cmake/Languages.cmake     language list (culture=LANGID=rc) - single source of truth
src/CMakeLists.txt        the programs and libraries
src/version.rc            shared VERSIONINFO for every binary
src/core/                 detection, injection, settings, cursor overlay (library deghoster_core)
src/ui/                   the windows of the host (library deghoster_ui)
src/lang/                 string catalogs, resource ids, per-language MUI sources
src/hook/                 hook DLL (x64 + x86)
src/apps/deghoster/       the host DeGhoster.exe (x64)
src/apps/helper/          injector helper (x64 + x86)
packaging/windows/        WiX source and build-windows.ps1 (ZIP + MSI)
packaging/smoke/          smoke test of the packages
packaging/checksums.sh    SHA256SUMS for a release
tools/                    MSVC environment, coverage, the test VM run, source checks
tests/unit/               unit tests (GoogleTest)
tests/integration/        integration tests (GoogleTest)
tests/simulators/         GhostSim, CursorSim, FailingHelper
tests/coverage-data/      committed coverage of the test VM run
build/                    all build artifacts (gitignored)
dist/                     finished ZIP/MSI (gitignored)
```

## Building

CMake presets with Ninja, one per bitness and configuration. DeGhoster needs both
bitnesses: the x64 host and hook, and the x86 hook and helper for 32-bit programs.
`tools\win-env.cmd x64|x86 <command>` runs a command in the matching MSVC
environment:

```bat
tools\win-env.cmd x86 cmake --preset windows-x86-release
tools\win-env.cmd x86 cmake --build --preset windows-x86-release
tools\win-env.cmd x64 cmake --preset windows-x64-release
tools\win-env.cmd x64 cmake --build --preset windows-x64-release
```

| Preset | Configuration | Tests and simulators | Test entry points |
|---|---|---|---|
| `windows-{x64,x86}-debug` | Debug | built | yes |
| `windows-{x64,x86}-coverage` | Debug | built | yes |
| `windows-{x64,x86}-release` | Release | not built | none |

The debug and coverage presets differ only in their folders: develop with the first,
measure with the second. Only the x64 presets build the tests; the x86 ones build the
simulators.

Every target gets the same compiler settings from `cmake/Warnings.cmake`: `/W4 /WX
/permissive- /utf-8`, C++20, and the Unicode and lean Windows headers. A warning is an
error; fix it in the code, do not switch it off.

**Test entry points** exist only in a debug build (`DEGHOSTER_TEST_HOOKS`): the
replaceable Win32 calls of `src\core\Sys.h` and the environment variables the
tests set (`DEGHOSTER_SETTINGS_ROOT`, `DEGHOSTER_UILANG`, `DEGHOSTER_FORCE_THEME`,
`DEGHOSTER_TEST_FAULTS`). A release program has none of them; the CI checks that.

The presets of both bitnesses of one configuration write their programs flat into
`build\debug\`, `build\coverage\` or `build\release\`, so they never mix:

```
build\release\DeGhoster.exe                  host (x64, language-neutral)
build\release\DeGhoster.Hook64.dll           64-bit hook
build\release\DeGhoster.Hook32.dll           32-bit hook
build\release\DeGhoster.Helper32.exe         32-bit injector helper
build\release\DeGhoster.Helper64.exe         64-bit injector helper
build\release\LICENSE.txt, NOTICE.txt       license / third-party notices
build\release\<culture>\DeGhoster.exe.mui    one language file per UI language (en-US = fallback)
```

> **Note (MUI split idempotency):** the host exe is linked into the CMake tree and
> `muirct` reads it via `$<TARGET_FILE:DeGhosterApp>` to write the language-neutral
> `build\<configuration>\DeGhoster.exe`. This keeps the en-US split idempotent — `muirct` refuses to
> re-split an already-split MUI file, so the linker output must stay pristine.

## Versioning

`cmake/Version.cmake` takes the version from `-DDEGHOSTER_VERSION=X.Y.Z` (the build
server passes the next release, see [RELEASING.md](../RELEASING.md)); otherwise from
`git describe` (e.g. `0.4.0-3-gabc1234`, three commits after `v0.4.0`); otherwise
`0.0.0-dev`. It generates `Version.h` in the build tree, which stamps a `VERSIONINFO` resource
(via `src/version.rc`) into **every** binary: file version `X.Y.Z.0`, product version
the full string.

## Packaging

```powershell
packaging\windows\build-windows.ps1 -BinDir build\release -Version 0.4.0 -OutDir dist
```

Both packages come from one staged payload, so they hold the same files, and are
named after the version (`DeGhoster-0.4.0-win-x64.{zip,msi}`). Build the two release
presets first.

- **ZIP** — portable; unzip and run `DeGhoster.exe`. No install, no Start-menu entry,
  no autostart.
- **MSI** (WiX from `dotnet-tools.json`, extensions in the same version):
  - **Language selection** via the `FeaturesDlg` feature tree (en-US always
    installed; the OS then shows the language matching the user's Windows UI
    language).
  - **Per-user / per-machine** via `WixUI_Advanced`'s `InstallScopeDlg` (default:
    per-user, `%LocalAppData%\Apps\DeGhoster`, no admin; "Global" → `Program Files`).
  - **Start-menu shortcut** and a **"Launch DeGhoster"** finish-page checkbox.
  - **Autostart always per-user**:
    a direct HKCU `Run` value for per-user installs; **Active Setup** (running
    `DeGhoster.exe --register-autostart` per user at logon) for per-machine installs.
    The Run value launches the app with `--taskbar`, so sign-in starts it hidden in
    the tray.

The script generates the per-language WiX fragment and the license page (RTF); the
main authoring lives in `packaging\windows\DeGhoster.wxs`.

`packaging\smoke\smoke-windows.ps1 -Dir dist -Version 0.4.0` installs the MSI per
user, checks the files, the version and the autostart entry, starts and quits
DeGhoster, uninstalls it again and checks the ZIP's contents. It needs a clean
machine (the CI runner); do not run it on a desktop with DeGhoster installed.

## Installing / uninstalling (MSI)

For the full end-user / admin guide (scopes, language features, upgrades) see
[Install.md](Install.md). Quick reference:

```powershell
msiexec /i dist\DeGhoster-<version>-win-x64.msi           # interactive
msiexec /i dist\DeGhoster-<version>-win-x64.msi /qn       # silent, per-user default
msiexec /x dist\DeGhoster-<version>-win-x64.msi /qn       # silent uninstall
```

Select specific languages silently with `ADDLOCAL`, e.g.
`ADDLOCAL=Core,lang_de_DE,lang_fr_FR`. Otherwise remove it via **Settings → Apps**.

## Tests

- **`tests/simulators/GhostSim`** (C++, built for x64 **and** x86 as `GhostSim64.exe` /
  `GhostSim32.exe`) creates a real ghost window matching every `IsBlocker` criterion.
- **`tests/simulators/CursorSim`** (C++, `CursorSim64.exe` / `CursorSim32.exe`) simulates an
  AnyDesk session window: class `ad_win#1`, custom cursors created with
  `CreateIconIndirect` (colour with alpha, colour without alpha, monochrome with
  inverting pixels, a rapid switch between two, or an animation of 20 frames with a
  cursor handle each), a system-cursor band at the top like AnyDesk's own UI, and a
  click counter in the title. With `--rdp` it plays a program hosting the RDP
  control instead: a top-level window holding the child chain `UIMainClass` >
  `UIContainerClass` > `IHWindowClass` (plus `OPContainerClass`), or any other chain
  for the negative cases, with the custom cursors on the innermost window.
- **`tests/simulators/FailingHelper`** (C++, `FailingHelper64.exe` / `FailingHelper32.exe`)
  stands in for an injector helper whose hook is refused (an elevated target): it
  logs every launch next to itself and exits like the real helper does.
- **`tests/integration`** (GoogleTest, `deghoster_integration_tests.exe`) launches GhostSim +
  DeGhoster and asserts the window becomes `DWMWA_CLOAKED`, for both bitnesses. The
  cursor overlay tests drive DeGhoster against CursorSim and move the real mouse cursor;
  on a desktop without a visible cursor (no mouse attached) they are skipped. Shared
  helpers: `tests/integration/support.h`.
- **`tests/unit`** (GoogleTest, `deghoster_unit_tests.exe`) test `deghoster_core` and
  `deghoster_ui` in-process.

`ctest` runs them all from the x64 debug build, after both debug presets are built:

```bat
tools\win-env.cmd x64 ctest --preset windows-x64-debug
```

The test `interactive` (label `interactive`) runs the integration tests of the suites
whose name ends in `Interactive`: they need real clicks and a visible mouse cursor
(`ctest -LE interactive` leaves them out). All of them need an **interactive desktop
with DWM**, not a headless or session-0 context. The simulators are test-only and are
not shipped.

### Code coverage

Native coverage uses **[OpenCppCoverage](https://github.com/OpenCppCoverage/OpenCppCoverage)**,
which measures the native processes the tests launch (`--cover_children`) using the
binaries' **PDBs**. The build emits PDBs for every configuration; they are not shipped.

```bat
tools\coverage-windows.cmd        & rem the tests the build server runs -> build\coverage-windows.xml
```

It builds the coverage presets and runs the tests without the label `interactive`.

The goal is **100 %** of the lines of `src\`, with every run merged line by line (both
bitnesses, the CI's tests and the test VM run). Lines that hold only
closing brackets do not count: the compiler attributes function epilogues and
cleanup to them, there is nothing to test. There are no other exceptions. A failure
path Windows cannot be made to take on demand goes through `src\core\Sys.h`:
the unit tests swap in failing functions there, and the integration tests start
the app with `DEGHOSTER_TEST_FAULTS` (names of steps to fail, see `sys::Fault`).

#### The test VM run

The build server has no visible mouse cursor and must not have its mouse and display
scaling taken over. One run therefore happens in a throwaway Windows VM with an
automatic logon, and its result is committed:

- Build the coverage presets on the host and copy the working tree (with `build\`) into
  the VM at the same path; the VM needs no compiler.
- In the VM, `tools\coverage-vm.ps1` runs `tools\vm-driver.ps1` under OpenCppCoverage:
  first all tests, the interactive ones included, then what used to take a human, with
  the real mouse and real system calls: hover over and press and hold the status
  window's buttons and the per-window eye, pick tray menu entries with the mouse,
  change the display scaling of the primary monitor while the status and About windows
  are open, and finally kill DeGhoster (`TerminateProcess`) to check that the helpers
  unhook, release their hook DLLs and reveal the windows on their own. Every step is
  checked; a failed check stops the run before anything is stored.
- `tools\coverage-vm-store.ps1` (called at the end) stores the covered lines in
  `tests\coverage-data\vm.cobertura.xml` with repo-relative paths, and in
  `vm.fingerprint.json` the git blob id of every file under `src\` at the time of the run.

The run takes over the mouse and the display scaling: the script refuses to run outside
a virtual machine unless `-OnThisDesktop` is given, and refuses to start while
DeGhoster runs (the measured copy would hand off to the running one and exit at once).
It uses a throwaway settings root (`HKCU\Software\DeGhoster_VM_<id>`, removed
afterwards), so switching windows on and off never changes your own settings.

`tools\coverage_merge.py` merges the CI's report with the committed ones and fails
below 100 %, listing every line not covered. Committed results for a file whose code
has **changed since** they were recorded are left out, since their line numbers no
longer fit; a file that only changed in comments or formatting keeps its results,
moved to the new line numbers. To check locally (Python, e.g. in a container):

```bat
docker run --rm -v "%CD%:/src" -w /src python:3.12 sh -c "git config --global --add safe.directory /src && python3 tools/coverage_merge.py --committed tests/coverage-data build/coverage-windows.xml"
```

> **Note:** a test that runs the app from a *copy* under `build\` would be
> measured as a second module, and every source line of it counted twice. The
> "missing helpers" test therefore moves the helper executables aside and puts
> them back, rather than copying the app somewhere else.

### The test VM run is required for code changes

The CI checks that it was done: a pull request that changes code under `src\` can only
merge once the committed VM run matches that code. The *VM test is current* job runs
`tools\check_vm_coverage.py`, which compares `vm.fingerprint.json` with every file under
`src\` of the PR merged into `master`; a changed, new or removed file fails it and is
listed in the job summary. A PR that leaves `src\` alone passes, and so does a change to
comments or formatting only: the check compares the code's tokens
(`tools\code_tokens.py`).

Because the branch must also be up to date with `master` before it merges, the order
for a PR with code changes is:

1. Merge `master` into the branch (only needed if `master` has moved).
2. Do the test VM run on that state.
3. Commit `tests\coverage-data` and push.

If `master` gets new code before the merge, the branch has to merge it and the run has
to be repeated.

## Continuous integration

[`.github/workflows/build.yml`](../.github/workflows/build.yml) holds every check; the
Windows jobs share the set-up of [`.github/actions/setup`](../.github/actions/setup/action.yml).
All actions are pinned to a commit SHA (with the version as a comment); Dependabot
moves the pins.

| Job | Runner | What it does |
|---|---|---|
| **Checks** | Linux | `tools/check_sources.py` (license header, no raw non-ASCII characters in code, string catalogs with the same ids) and `clang-format` (version pinned in the workflow, style in `.clang-format`) on every C++ file |
| **Tests** | Windows | both coverage presets, the tests without the label `interactive` under coverage (`tools\coverage-windows.cmd`) |
| **Coverage** | Linux | `tools/coverage_merge.py`: the Tests job's report merged with `tests/coverage-data`; below 100 % it fails |
| **VM test is current** | Linux | pull requests only: the committed test VM run matches the code |
| **Version** | Linux | whether this is a release and its version (see [RELEASING.md](../RELEASING.md)) |
| **Packages** | Windows | both release presets with the version, no test entry points in the programs, ZIP + MSI, smoke test |
| **Release** | Linux | only for a release: checksums, then the GitHub release with the packages |

## Troubleshooting

- **`muirct.exe not found`** — install the Windows SDK (VS C++ workload).
- **`Visual Studio not found`** from `tools\win-env.cmd` — install Visual Studio with
  the C++ workload; the script finds it with `vswhere`.
- **Version is `0.0.0-dev`** — the clone has no release tags (`git fetch --tags`).
- **"Source file is type MUI and cannot be split"** on an incremental build — this
  is the idempotency case the build already guards against; delete the preset's
  directory under `build\` and configure again.
