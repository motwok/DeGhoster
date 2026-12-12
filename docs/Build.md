# DeGhoster — Build & Packaging

How to build DeGhoster, run its tests and produce the ZIP and MSI.

## Prerequisites

| Tool | Needed for | Notes |
|---|---|---|
| **Visual Studio 2026** with the C++ workload (MSVC for **x64 and x86**) | compiling | includes CMake ≥ 3.28 and Ninja |
| **Windows SDK** (`muirct.exe`) | MUI language files | ships with the VS C++ workload |
| **.NET 8 SDK** | integration tests, the WiX tool | WiX is pinned in `dotnet-tools.json` |
| **OpenCppCoverage** | code coverage | `choco install opencppcoverage` |

No .NET runtime is required to *run* DeGhoster.

## Repository layout (build-relevant)

```
CMakeLists.txt            CMake root
CMakePresets.json         presets: windows-{x64,x86}-{debug,release}
dotnet-tools.json         pinned WiX
cmake/Warnings.cmake      compiler settings of every target (warnings as errors)
cmake/Version.cmake       the version -> src/Version.h
cmake/Languages.cmake     language list (culture=LANGID=rc) - single source of truth
src/Version.h.in          template for the version resource (generates Version.h)
src/version.rc            shared VERSIONINFO for every binary
src/DeGhoster/            Win32 host (C++)
src/DeGhoster.Hook/       hook DLL (x64 + x86)
src/DeGhoster.Helper/     injector helper (x64 + x86)
src/DeGhoster.Lang/       per-language resource sources (muirct inputs)
packaging/windows/        WiX source and build-windows.ps1 (ZIP + MSI)
packaging/smoke/          smoke test of the packages
packaging/checksums.sh    SHA256SUMS for a release
tools/                    MSVC environment, coverage, source checks
tests/unit/               native unit tests
tests/integration/        xUnit integration tests
tests/simulators/         GhostSim, CursorSim, FailingHelper
tests/coverage-data/      committed coverage of the local and manual runs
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
| `windows-{x64,x86}-release` | Release | not built | none |

Every target gets the same compiler settings from `cmake/Warnings.cmake`: `/W4 /WX
/permissive- /utf-8`, C++20, and the Unicode and lean Windows headers. A warning is an
error; fix it in the code, do not switch it off.

**Test entry points** exist only in a debug build (`DEGHOSTER_TEST_HOOKS`): the
replaceable Win32 calls of `src\DeGhoster\Sys.h` and the environment variables the
tests set (`DEGHOSTER_SETTINGS_ROOT`, `DEGHOSTER_UILANG`, `DEGHOSTER_FORCE_THEME`,
`DEGHOSTER_TEST_FAULTS`). A release program has none of them; the CI checks that.

The debug presets of both bitnesses write their programs flat into `build\`, the
release presets into `build\release\`, so the two never mix:

```
build\DeGhoster.exe                  host (x64, language-neutral)
build\DeGhoster.Hook64.dll           64-bit hook
build\DeGhoster.Hook32.dll           32-bit hook
build\DeGhoster.Helper32.exe         32-bit injector helper
build\DeGhoster.Helper64.exe         64-bit injector helper
build\LICENSE.txt  build\NOTICE.txt  license / third-party notices
build\<culture>\DeGhoster.exe.mui    one language file per UI language (en-US = fallback)
```

> **Note (MUI split idempotency):** the host exe is linked into the CMake tree and
> `muirct` reads it via `$<TARGET_FILE:DeGhosterApp>` to write the language-neutral
> `build\DeGhoster.exe`. This keeps the en-US split idempotent — `muirct` refuses to
> re-split an already-split MUI file, so the linker output must stay pristine.

## Versioning

`cmake/Version.cmake` takes the version from `-DDEGHOSTER_VERSION=X.Y.Z` (the build
server passes the next release, see [RELEASING.md](../RELEASING.md)); otherwise from
`git describe` (e.g. `0.4.0-3-gabc1234`, three commits after `v0.4.0`); otherwise
`0.0.0-dev`. It generates `src/Version.h`, which stamps a `VERSIONINFO` resource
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

- **`tests/simulators/GhostSim`** (C++, built for x64 **and** x86 as `build\GhostSim64.exe` /
  `GhostSim32.exe`) creates a real ghost window matching every `IsBlocker` criterion.
- **`tests/simulators/CursorSim`** (C++, `build\CursorSim64.exe` / `CursorSim32.exe`) simulates an
  AnyDesk session window: class `ad_win#1`, custom cursors created with
  `CreateIconIndirect` (colour with alpha, colour without alpha, monochrome with
  inverting pixels, a rapid switch between two, or an animation of 20 frames with a
  cursor handle each), a system-cursor band at the top like AnyDesk's own UI, and a
  click counter in the title. With `--rdp` it plays a program hosting the RDP
  control instead: a top-level window holding the child chain `UIMainClass` >
  `UIContainerClass` > `IHWindowClass` (plus `OPContainerClass`), or any other chain
  for the negative cases, with the custom cursors on the innermost window.
- **`tests/simulators/FailingHelper`** (C++, `build\FailingHelper64.exe` / `FailingHelper32.exe`)
  stands in for an injector helper whose hook is refused (an elevated target): it
  logs every launch next to itself and exits like the real helper does.
- **`tests/integration`** (xUnit, .NET) launches GhostSim + DeGhoster and asserts
  the window becomes `DWMWA_CLOAKED`, for both bitnesses. `CursorOverlayTests` drive
  DeGhoster against CursorSim and move the real mouse cursor. On a desktop without a
  visible cursor (no mouse attached) those tests are skipped.
- **`tests/unit`** (native) test the host modules in-process.

`ctest` runs them all from the x64 debug build, after both debug presets are built:

```bat
tools\win-env.cmd x64 ctest --preset windows-x64-debug
```

The tests labelled `interactive` need real clicks and a visible mouse cursor
(`ctest -LE interactive` leaves them out). All of them need an **interactive desktop
with DWM**, not a headless or session-0 context. The simulators are test-only and are
not shipped.

### Code coverage

Native coverage uses **[OpenCppCoverage](https://github.com/OpenCppCoverage/OpenCppCoverage)**,
which measures the native processes the tests launch (`--cover_children`) using the
binaries' **PDBs**. The build emits PDBs for every configuration; they are not shipped.

```bat
tools\coverage-windows.cmd        & rem the tests the build server runs -> build\coverage-windows.xml
tools\coverage-windows.cmd all    & rem every test
```

The goal is **100 %** of the lines of `src\`, with every run merged line by line (both
bitnesses, the CI's tests, the local and the manual run). Lines that hold only
closing brackets do not count: the compiler attributes function epilogues and
cleanup to them, there is nothing to test. There are no other exceptions. A failure
path Windows cannot be made to take on demand goes through `src\DeGhoster\Sys.h`:
the unit tests swap in failing functions there, and the integration tests start
the app with `DEGHOSTER_TEST_FAULTS` (names of steps to fail, see `sys::Fault`).

#### The runs the build server cannot do

The build server has no visible mouse cursor and must not have its mouse and display
scaling taken over. Two runs therefore happen in a test VM, and their results are
committed:

- `tools\coverage-local.cmd` runs every test under coverage and stores the result in
  `tests\coverage-data\local.cobertura.xml`.
- `tools\coverage-manual.ps1` does the formerly manual test (below) and stores it in
  `manual.cobertura.xml`.

`tools\coverage-normalize.ps1` makes them mergeable (repo-relative paths, covered lines
only) and stores a `*.fingerprint.json` next to each: the git blob id of every file
under `src\` at the time of the run. Both take `DEGHOSTER_NO_BUILD=1` or `-NoBuild` to
use the programs already in `build\` (the VM has no compiler).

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

### Unattended "manual" coverage — required for code changes

`tools\coverage-manual.ps1` runs DeGhoster under OpenCppCoverage and lets
`tools\manual-driver.ps1` do what used to take a human, with the real mouse and
real system calls: hover over and press and hold the status window's buttons and
the per-window eye, pick tray menu entries with the mouse, change the display
scaling of the primary monitor while the status and About windows are open, and
finally kill DeGhoster (`TerminateProcess`) to check that the helpers unhook,
release their hook DLLs and reveal the windows on their own. Every step is
checked; a failed check stops the run before anything is stored.

The run takes over the mouse and the display scaling, so it belongs in a
throwaway Windows VM with an automatic logon, not on a desktop someone works on:
the script refuses to run outside a virtual machine unless `-OnThisDesktop` is
given. Like the integration tests, it uses a throwaway settings root
(`HKCU\Software\DeGhoster_Manual_<id>`, removed afterwards), so switching windows on
and off during the run never changes your own DeGhoster settings.

The CI checks that it was done: a pull request that changes code under `src\` can only
merge once the committed manual run matches that code. The *Manual test is current*
job runs `tools\check_manual_coverage.py`, which compares `manual.fingerprint.json`
with every file under `src\` of the PR merged into `master`; a changed, new or removed
file fails it and is listed in the job summary. A PR that leaves `src\` alone passes,
and so does a change to comments or formatting only: the check compares the code's
tokens (`tools\code_tokens.py`).

Because the branch must also be up to date with `master` before it merges, the order
for a PR with code changes is:

1. Merge `master` into the branch (only needed if `master` has moved).
2. Run `tools\coverage-local.cmd` and `tools\coverage-manual.ps1` on that state in
   the VM. The manual run refuses to start while DeGhoster runs: the measured copy
   would hand off to the running one and exit at once, recording nothing but
   startup code.
3. Commit `tests\coverage-data` and push.

If `master` gets new code before the merge, the branch has to merge it and both runs
have to be repeated.

## Continuous integration

[`.github/workflows/build.yml`](../.github/workflows/build.yml) holds every check; the
Windows jobs share the set-up of [`.github/actions/setup`](../.github/actions/setup/action.yml).
All actions are pinned to a commit SHA (with the version as a comment); Dependabot
moves the pins.

| Job | Runner | What it does |
|---|---|---|
| **Checks** | Linux | `tools/check_sources.py` (license header, no raw non-ASCII characters in code, string catalogs with the same ids) and `clang-format` (version pinned in the workflow, style in `.clang-format`) on every C++ file |
| **Tests** | Windows | both debug presets, the tests without the label `interactive` under coverage (`tools\coverage-windows.cmd`) |
| **Coverage** | Linux | `tools/coverage_merge.py`: the Tests job's report merged with `tests/coverage-data`; below 100 % it fails |
| **Manual test is current** | Linux | pull requests only: the committed manual run matches the code |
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
