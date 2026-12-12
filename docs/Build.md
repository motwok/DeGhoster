# DeGhoster — Build & Packaging

How to build DeGhoster and produce the ZIP and MSI artifacts.

## Prerequisites

| Tool | Needed for | Notes |
|---|---|---|
| **Visual Studio 2026** with the C++ workload (MSVC for **x64 and x86**) | compiling | includes CMake ≥ 3.25 and Ninja |
| **Windows SDK** (`muirct.exe`) | MUI language files | ships with the VS C++ workload |
| **.NET SDK** + **GitVersion** | version stamping | `dotnet tool restore` (pinned in `.config/dotnet-tools.json`) |
| **WiX CLI v4+** + UI/Util extensions | the MSI | see [Packaging](#packaging); not needed for the ZIP |

No .NET runtime is required to *run* DeGhoster — .NET is only a build-time tool for
GitVersion.

One-time WiX setup:

```powershell
dotnet tool install --global wix
wix extension add -g WixToolset.UI.wixext
wix extension add -g WixToolset.Util.wixext
```

## Repository layout (build-relevant)

```
CMakeLists.txt            CMake root
CMakePresets.json         presets/workflows x86 + x64
GitVersion.yml            versioning config
.config/                  dotnet-tools.json (pinned GitVersion)
tools/build.ps1           full build + packaging → dist\
tools/                    coverage, source checks, MSI smoke test
cmake/Languages.cmake     language list (culture=LANGID=rc) — single source of truth
cmake/Version.cmake       GitVersion → src/Version.h + build/version.json
src/Version.h.in          template for the version resource (generates Version.h)
src/version.rc            shared VERSIONINFO for every binary
src/DeGhoster/            Win32 host (C++)
src/DeGhoster.Hook/       hook DLL (x64 + x86)
src/DeGhoster.Helper/     injector helper (x64 + x86)
src/DeGhoster.Lang/       per-language resource sources (muirct inputs)
packaging/                WiX MSI source + ZIP/MSI scripts
tests/unit/               native unit tests
tests/integration/        xUnit integration tests
tests/simulators/         GhostSim, CursorSim, FailingHelper
tests/coverage-data/      committed coverage of the local and manual runs
build/                    all build artifacts (gitignored)
dist/                     finished ZIP/MSI artifacts (gitignored)
```

## Versioning

The version is derived from git via **GitVersion**. `cmake/Version.cmake` runs at
every configure, generates `src/Version.h` from `src/Version.h.in`, and stamps a
`VERSIONINFO` resource (via `src/version.rc`) into **all four** binaries. It also
writes `build/version.json`, the single source of truth for artifact names and the
MSI `ProductVersion`.

- Between tags the version is `<major>.<minor>.<patch>-<commits>`; before any tag it
  starts at `0.0.1-<n>`.
- Cut a release by tagging the commit, e.g. `git tag v1.0.0` → GitVersion reports
  `1.0.0`.
- Without GitVersion the build still succeeds with a `0.0.0` fallback and a warning.

## Building

### One command (recommended)

```powershell
.\tools\build.ps1               # version-stamp, build x86 + x64, then ZIP + MSI → dist\
.\tools\build.ps1 -NoMsi        # skip the MSI (e.g. WiX not installed)
.\tools\build.ps1 -NoZip        # skip the ZIP
.\tools\build.ps1 -PackageOnly  # re-package from an existing build\ (no recompile)
```

`tools\build.ps1` finds CMake (PATH or a VS install) and restores the GitVersion tool.

### CMake directly

```bat
cmake --workflow --preset x86   REM 32-bit hook + helper  -> build\
cmake --workflow --preset x64   REM host + MUI + 64-bit hook -> build\
```

Both workflows write centrally to `build\`. The self-contained runtime set:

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

## Packaging

Both artifacts are built from one staged payload (`build\stage\`) so they stay in
sync, and are named after the version (e.g. `DeGhoster-1.0.0-win-x64.{zip,msi}`) into
`dist\`.

- **ZIP** — `packaging\build-zip.ps1`: portable; unzip and run `DeGhoster.exe`. No
  install, no Start-menu entry, no autostart.
- **MSI** — `packaging\build-msi.ps1` (needs the WiX CLI + UI/Util extensions):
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

The per-language WiX fragment (`build\Languages.generated.wxs`) and the EULA
(`build\stage\License.rtf`) are generated by `packaging\Common.ps1` from the staged
payload; the main authoring lives in `packaging\wix\DeGhoster.wxs`.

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

Integration tests live in `tests/` and prove the actual neutralization end to end:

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
  logs every launch next to itself and exits like the real helper does. A test copies
  it over `DeGhoster.Helper64.exe` to prove a target that cannot be hooked is retried
  on the cooldown, not on every tick.
- **`tests/integration`** (xUnit, .NET) launches GhostSim + DeGhoster and asserts
  the window becomes `DWMWA_CLOAKED`. The `[Theory]` runs both bitnesses, so it covers
  the x64 (Helper64 → Hook64) and x86 (Helper32 → Hook32) injection paths.
  `CursorOverlayTests` drive DeGhoster against CursorSim and move the real mouse
  cursor: overlay size and hotspot alignment, every cursor kind, no overlay over
  system cursors or other windows, click-through, live settings and `--quit`, and the
  same for a simulated RDP host (wrong class chains, AnyDesk and RDP switched
  independently, an animated cursor followed frame by frame). On a
  desktop without a visible cursor (no mouse attached) those tests are skipped.
- **`tests/unit`** (native) test the host modules in-process, including the
  cursor image pipeline, the slider control, the settings window and the engine's
  tracking of AnyDesk and RDP windows and hidden ghosts.

Build first, then run the tests:

```powershell
.\tools\build.ps1 -NoZip -NoMsi     # or the two cmake workflow presets
dotnet test tests\integration\DeGhoster.Tests.csproj -c Release
```

They need an **interactive desktop with DWM** (they inject across processes and read
DWM state), so they run reliably locally and in the CI Windows job, but not in a
headless/session-0 context. GhostSim, CursorSim and FailingHelper are test-only
binaries and are **not** shipped in the ZIP/MSI. Disable building them with
`-DDEGHOSTER_BUILD_TESTS=OFF`.

### Code coverage

Native coverage uses **[OpenCppCoverage](https://github.com/OpenCppCoverage/OpenCppCoverage)**,
which measures the native processes the tests launch (`--cover_children`) using the
binaries' **PDBs**. The build emits PDBs for every configuration (see the `MSVC`
block in the root `CMakeLists.txt`); they are not shipped.

```powershell
choco install opencppcoverage   # one-time
.\tools\coverage.ps1            # builds Debug (x86+x64) + runs tests under coverage
```

The script makes three measured runs - `build\UnitTests.exe`, the integration
suite the build server runs too, and the **interactive** tests it cannot run - and
merges them, because OpenCppCoverage drives exactly one command per invocation.
Measuring only the integration tests used to leave everything the native unit
tests cover out of the numbers.

Coverage counts the C++ code in `src\` executed across DeGhoster, the hooks and
the helpers.

The goal is **100 %** of the lines, with every run merged line by line (both
bitnesses, the CI's tests, the local and the manual run). Lines that hold only
closing brackets do not count: the compiler attributes function epilogues and
cleanup to them, there is nothing to test. There are no other exceptions. A failure
path Windows cannot be made to take on demand goes through `src\DeGhoster\Sys.h`:
the unit tests swap in failing functions there, and the integration tests start
the app with `DEGHOSTER_TEST_FAULTS` (names of steps to fail, see `sys::Fault`).

#### Two reports: CI only, and combined with the local and manual tests

Some tests cannot run on the build server: the ones in the **`InteractiveInput`**
category need real clicks or a visible mouse cursor (the click-through proof and
the AnyDesk cursor overlay tests; the runner has no mouse), and the "manual" run of
`coverage-manual.ps1` takes over mouse and display scaling. Their coverage is recorded **locally** and
committed, so the CI can count it too:

- `tools\coverage.ps1` writes its whole result (parts of the unit tests need a
  visible mouse cursor too) to `tests\coverage-data\local.cobertura.xml`, `coverage-manual.ps1` the manual
  run's to `manual.cobertura.xml`. `tools\coverage-normalize.ps1` makes them
  mergeable (repo-relative paths, covered lines only) and stores a
  `*.fingerprint.json` next to each: the git blob id of every file under `src\` at
  the time of the run.
- `tools\coverage-report.ps1` builds **two reports** with ReportGenerator (a
  `dotnet tool`, see `.config/dotnet-tools.json`): `report-ci` (the CI's own
  tests) and `report-combined` (CI + local + manual). Committed results for a file
  whose code has **changed since** they were recorded are left out, since their line
  numbers no longer fit; the script lists those files. A file that only changed in
  comments or formatting keeps its results, moved to the new line numbers.
- The *Coverage* job of the [Build](../.github/workflows/build.yml) workflow runs it after its own
  measurement, puts both totals in the **job summary**, and uploads both reports
  as the `coverage` artifact. Locally, `coverage.ps1` does the same in `coverage\`.
- With `-Gate` (the *Coverage* job) it also merges all of them per line and fails
  below 100 %, listing every line not covered.

After changing code that the interactive tests exercise, run `tools\coverage.ps1`
again and commit the updated files under `tests\coverage-data`. A pull request that
changes anything under `src\` also needs a new manual run (see
[below](#unattended-manual-coverage--required-for-code-changes)). `coverage.ps1` drives the real cursor
(interactive tests), so run it in the VM as well.

At the time of writing: CI only ≈ 94 %, combined ≈ 96 % of `src\`.

What is deliberately left uncovered needs a fault injector or is not worth the fragility:
defensive branches that only run when a Win32 call fails (`OpenProcess`,
`CreateProcess`, the registry writes in `Autostart`), owner-draw states that
depend on hover and press, timing windows (a helper that never signals, a cloak
request a hung target never answers), and the About window's links, which would
open a browser. Chasing those would cost more in test fragility than the lines
are worth.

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
checked; a failed check stops the run before anything is stored. The result is
**merged** with the automated `coverage\auto.cov` into `coverage\merged-html`:

```powershell
.\tools\coverage.ps1          # automated run (writes coverage\auto.cov)
.\tools\coverage-manual.ps1   # unattended; hands off mouse and keyboard
```

The run takes over the mouse and the display scaling, so it belongs in a
throwaway Windows VM with an automatic logon, not on a desktop someone works on:
the script refuses to run outside a virtual machine unless `-OnThisDesktop` is
given. Both scripts take `-NoBuild` to use the binaries already in `build\`, for
example a Debug build copied into the VM.
Like the integration tests, it uses a throwaway settings root
(`HKCU\Software\DeGhoster_Manual_<id>`, removed afterwards), so switching windows on
and off during the run never changes your own DeGhoster settings.
The CI does check that it was done: a pull request that changes code under
`src\` can only merge once the committed manual run matches that code. The
*Manual test is current* job of the [Build](../.github/workflows/build.yml) workflow
runs `tools\check-manual-coverage.ps1`, which compares `manual.fingerprint.json` with
every file under `src\` of the PR merged into `master`; a changed, new or removed file
fails it and is listed in the job summary. A PR that leaves `src\` alone passes, and so
does a change to comments or formatting only: the check compares the code's tokens
(`tools\CodeTokens.psm1`), and the coverage reports map the committed line numbers of
such a file onto its new lines instead of leaving it out.

Because the branch must also be up to date with `master` before it merges, the order
for a PR with code changes is:

1. Merge `master` into the branch (only needed if `master` has moved).
2. Run `.\tools\coverage.ps1` and `.\tools\coverage-manual.ps1` on that state in
   the VM. The script refuses to start while DeGhoster runs: the measured copy
   would hand off to the running one and exit at once, recording nothing but
   startup code.
3. Commit `tests\coverage-data` and push.

If `master` gets new code before the merge, the branch has to merge it and the manual
run has to be repeated. Check locally before pushing with
`.\tools\check-manual-coverage.ps1 -Base origin/master`.

## Continuous integration

[`.github/workflows/build.yml`](../.github/workflows/build.yml) holds every check; its
Windows jobs share the set-up and build steps of
[`.github/actions/setup`](../.github/actions/setup/action.yml):

- **Checks** (`ubuntu-latest`) → `tools\check-sources.ps1` (license header, no raw
  non-ASCII characters in code, string catalogs with the same ids) and `clang-format`
  (version pinned in the workflow, style in `.clang-format`) on every C++ file.

- **Pull requests to `master`** and **pushes to `master`** → full x86 + x64 build, the
  ZIP + MSI, **and the integration tests**, with the ZIP/MSI uploaded as workflow
  **artifacts**. Make the *Build & package* job a **required status check** in the
  branch protection of `master` so a PR can't merge without a green build, passing tests
  and working deployments. After the tests it installs the MSI per user, starts and
  quits DeGhoster and uninstalls it again (`tools\smoke-msi.ps1`).
- **Pull requests to `master`** → the *Manual test is current* job checks that the
  committed manual run
  matches the code (see [Unattended "manual" coverage](#unattended-manual-coverage--required-for-code-changes)).
  It is a required status check too, and the branch protection also requires the branch
  to be **up to date with `master`**, so the tested code is the code that lands.
- **A published GitHub Release** → the same build, and the ZIP + MSI are attached to
  the release as assets (the release tag drives the GitVersion version).

The workflow lets CMake pick the runner's default Visual Studio generator (so it isn't
pinned to a specific VS version) and installs the WiX CLI + UI/Util extensions for the
MSI. Release notes for that release are drafted separately by
[Release Drafter](../.github/workflows/release-drafter.yml).

The *Coverage* job builds Debug and publishes two coverage reports as an artifact on
pushes and PRs — the CI's own
tests, and combined with the committed local and manual results (see
[Code coverage](#code-coverage)); both totals appear in the job summary
(below 100 % merged, the job fails).

## Troubleshooting

- **`muirct.exe not found`** — install the Windows SDK (VS C++ workload).
- **`GitVersion not available` warning / version is `0.0.0`** — run
  `dotnet tool restore`, or install GitVersion globally.
- **MSI build fails on missing extension** — add `WixToolset.UI.wixext` and
  `WixToolset.Util.wixext` (see [Prerequisites](#prerequisites)).
- **"Source file is type MUI and cannot be split"** on an incremental build — this
  is the idempotency case the build already guards against; a clean reconfigure
  (`cmake --workflow --preset x64`) resolves any stale state.
