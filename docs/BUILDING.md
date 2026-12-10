# Building and contributing

[Back to the README](../README.md)

- [Requirements](#requirements)
- [Build](#build)
- [How it works](#how-it-works)
- [Making a release](#making-a-release)

## Requirements

- Windows 11
- Visual Studio 2026 with the *Desktop development with C++* workload, which
  includes CMake, Ninja and the Windows SDK

## Build

From a *Developer PowerShell for VS*, in the project folder:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

```powershell
cmake --build build
```

This produces one file, `build\TaskbarMedia.exe`. The C++ runtime is linked
in, so it runs on any Windows 11 PC without the Visual C++ Redistributable.
Copy it to any folder you like and run it from there.

To run the tests:

```powershell
ctest --test-dir build --output-on-failure
```

If a build fails with "is not a full path to an existing compiler tool", a
Visual Studio update has replaced the compiler that `build\` was set up with.
Set it up again from scratch, keeping nothing from the old cache:

```powershell
cmake --fresh -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

## How it works

The widget is an ordinary child window of the taskbar (`Shell_TrayWnd`).
Nothing is injected into Explorer and no system files are changed.

The app is event-driven: it wakes up only when Windows reports a change. The
only repeating timers are the seekbar, which redraws once each time the bar
grows by a pixel, and scrolling text, which only copies a pre-drawn strip of
pixels while the text moves. Both run only while something plays and the
widget is visible, so an idle widget uses no CPU. The one exception is the
once-a-day update check, which can be turned off.

| File | What it does |
|---|---|
| `src/main.cpp` | The widget window: layout, drawing (Direct2D in software mode), menu and tooltip. A hidden window listens for Windows broadcasts such as Explorer restarts and theme changes. |
| `src/popup.*` | The pop-up player: its own window with Windows 11 acrylic, created on open and destroyed on close. |
| `src/settings_window.*` | The settings window: four pages drawn with Direct2D, with Windows' own text boxes for typing. It saves through the same `settings.*` code as the menu. |
| `src/taskbar_watcher.*` | Finds the Start and Widgets buttons, the icon strip and the system tray with UI Automation, on its own thread, to learn where the free space is. |
| `src/placement.*` | Decides which side of the icons the widget goes on (or the side chosen in settings), where, and how wide, from plain numbers, so `tests/` can check it. |
| `src/media_watcher.*` | Follows the Windows media sessions (`GlobalSystemMediaTransportControls`) on one worker thread, and decodes cover art and app icons. |
| `src/app_filter.*` | The rules for which app to show, kept free of Windows objects so `tests/` can check them. |
| `src/app_info.*` | The app behind a media session: its name, exe and windows (to bring it forward). |
| `src/settings.*` | Reading and writing `settings.ini`, and the Start with Windows entry. |
| `src/hotkey.*` | Reading and writing hotkeys such as `Ctrl+Alt+Up`, for the settings file and the window's key capture. |
| `src/list_text.*` | The `;`-separated lists in `settings.ini`. |
| `src/volume.*` | Changing one app's volume through the Windows audio session API. |
| `src/updater.*` | The update check: asks GitHub's API for the latest release with WinHTTP, on a thread of its own, and reads the JSON reply. |
| `src/version_compare.*` | Reading and comparing version numbers such as `v1.10.0`, part by part as numbers, so `tests/` can check them. |
| `src/version.h.in`, `src/version.rc` | The version, set once in `CMakeLists.txt` (`project(... VERSION ...)`). CMake fills it into `version.h`, which the update check and `version.rc` both read. `version.rc` is the name and version Windows shows for the exe, in Task Manager and the Startup apps list. |

## Making a release

Releases are built by GitHub, not on your PC, by the workflow in
[`.github/workflows/build.yml`](../.github/workflows/build.yml). It builds
twice, on an x64 machine and on an ARM64 machine, and runs the tests on each.

Every push to `main` is built the same way. To try a change before it's
released, open the run on the **Actions** tab and download the exe from its
**Artifacts**.

1. Raise the version in `CMakeLists.txt`, in
   `project(TaskbarMedia VERSION 1.1.0 ...)`. It's the only place the version
   is written. Commit and push.
2. Tag that commit with the same version and a leading `v`, and push the tag:

   ```powershell
   git tag v1.1.0
   ```

   ```powershell
   git push origin v1.1.0
   ```

3. The workflow builds `TaskbarMedia.exe` (x64) and `TaskbarMedia-arm64.exe`,
   runs the tests on each, checks that the tag matches the version in
   `CMakeLists.txt`, and publishes a release with both exes and their SHA-256
   checksums. If any step fails on either machine, nothing is published.
4. Edit the release on GitHub to describe what changed. That text is what the
   app shows users in its update message.

Copies of the app already out there find the new release at their next update
check.
