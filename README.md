# TimeZoneApp

A minimal C++17 application using the native Windows API. Running the executable
opens a fixed-size window with a black background, white text, and a 600 × 400 physical pixel client
area. The title bar and borders add to the total outer size. No GUI framework or
third-party libraries are required.

## Clocks

The local clock is always visible on the left, with the time zone name reported
by Windows above it (or "Local time" if the time zone cannot be identified).
Select a country and regional location from the dropdown on the right to display
a second clock with that choice above it. For example, the United States has
separate choices for New York, Los Angeles, Honolulu, and other locations. Both clocks show 24-hour time with seconds
and a date, so differences across midnight are visible.

The application samples the system clock once at startup, then calculates the
current time by adding elapsed milliseconds from Windows' monotonic uptime
counter. This includes time spent asleep or hibernating. The display refreshes
about four times per second; refreshes and time zone selections do not fetch
system time again. If Windows sends a system time change notification, the app
takes a new sample. Settings notifications refresh the local time zone without
resampling the clock. There are no network requests.

Accuracy depends on the initial system time and elapsed timer drift. The app
does not periodically resync, so gradual system clock corrections without a
notification are not followed until the next sample. Time zone conversions
use Windows' installed time zone and daylight saving rules. Zone names may
contain "Standard Time" even when daylight saving time is currently active;
the displayed times still use the applicable rules. Changes to the computer's
clock or local time zone are reflected while the app runs. Restart the app after
installing Windows time zone rule updates to reload the selectable zones.

The bundled list covers 249 ISO countries and territories with 420 choices.
Entries with no matching Windows rule are marked unavailable. Bouvet Island and
Heard Island & McDonald Islands have no mapping and display no clock. Countries
with multiple locations can have several choices even when their current times
match. Names are in English. See [data sources and licensing](THIRD_PARTY_NOTICES.md).

## Build on Windows 11

Install Visual Studio Build Tools with **Desktop development with C++**, the
Windows SDK, and CMake. A full Visual Studio installation with the same workload
also works.

All commands below are intended to be entered directly in PowerShell. No
PowerShell scripts or execution policy changes are needed.

Open PowerShell and change to the project directory:

```powershell
Set-Location C:\Projects\TimeZoneApp
```

Configure, build, and run the application:

```powershell
cmake -S . -B build
cmake --build build --config Release
.\build\Release\TimeZoneApp.exe
```

These commands assume CMake selects a Visual Studio generator. The executable
location can differ with other generators.

Close the window using its close button or Alt+F4.

## Rebuild after editing

Close the running application before rebuilding. For normal development, use an
incremental build, which rebuilds changed files and their dependencies:

```powershell
cmake --build build --config Release
```

Routine compiler errors usually only require fixing the code and rebuilding.
Cleaning is useful when troubleshooting suspected stale outputs or configuration
problems.

## Clean compiled output

To remove compiled output for the Release configuration while keeping CMake's
cache and generated project files:

```powershell
cmake --build build --config Release --target clean
```

To clean and immediately rebuild in one command:

```powershell
cmake --build build --config Release --clean-first
```

## Rebuild from zero

For a complete reset, close the application and run these commands from
`C:\Projects\TimeZoneApp`. This deletes the entire `build` directory, including all
build configurations, CMake's cache, and generated project files, then configures
and builds again:

```powershell
Remove-Item -LiteralPath .\build -Recurse -Force
cmake -S . -B build
cmake --build build --config Release
```

Use this complete reset after moving or renaming the project folder, because
CMake caches absolute paths. If `build` does not exist, skip the removal command. Keep source files outside
`build`; everything inside that directory is deleted during a complete reset.

## Source

- `main.cpp` creates the black window with white text, draws the clocks, and handles time zone selection.
- `country_zones.h` contains the bundled offline country and time zone mappings.
- `CMakeLists.txt` defines the Windows executable and its system libraries.

Builds and tests are left for manual execution.
