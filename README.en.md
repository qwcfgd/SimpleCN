<div align="center">

# SimpleCN

**CAN / LIN signals, messages and diagnostics in one workbench**

[简体中文](README.md) · English · [GitHub: SimpleCN](https://github.com/qwcfgd/SimpleCN)

![Version](https://img.shields.io/badge/version-1.70-2563eb)
![Platform](https://img.shields.io/badge/platform-Windows_x64-475569)
![Qt](https://img.shields.io/badge/Qt-5_%7C_6-41cd52)
[![License](https://img.shields.io/badge/license-LGPL--3.0--only-blue)](LICENSE)

Developed with assistance from OpenAI Codex.

[Quick start](#quick-start) · [User guide (Chinese)](docs/User-Guide.md)

</div>

Physical LIN downloads at 19,200 bit/s use a fixed 10 ms slot shared by request headers (0x3C) and response polling headers (0x3D). Each slot submits one frame. Transmit confirmation, protocol waits, and host scheduling can extend the observed interval. Manual diagnostics and other baud rates still use their diagnostic scheduling settings.

## V1.70

- FlashDriver, Boot, App and Calib accept 1, 2, 4, 8 and 16 KiB headers and verify the marker and body CRC32. The Driver marker starts at byte zero. For the other roles, the marker starts at `+0xC00` in a 4 KiB header and occupies the last 64 bytes of the other header sizes.
- BIN and Intel HEX transfers use the configured destination. Erase requests carry the configured erase length. Download requests carry the selected member's actual byte count. The ECU reports the outcome.
- GD32MBMS hardware 1 / PT1 supports a FlashDriver with App A/B or a FlashDriver with standalone Calib over CAN. Each runs in its own transaction. BMS Boot uses the factory workflow. The four-byte date code is retained for traceability. Hardware validation is pending.

## V1.69

- Restores the T010 channel defaults. CAN defaults to 715/795. LIN uses NAD 5F and a 10 ms diagnostic slot.
- After receiving a positive ECU reset response, CAN waits for the controller to be ready before starting post-reset requests.
- Download preflight groups package and metadata issues. A readable App or Boot image can be sent as a single package after confirmation.

## V1.68

- Uses CRC32 package verification. Supports T010 dual App and single Boot, plus T008/T009 dual Boot and single App. Boot and App pairs use the actual lengths declared in each member’s leading descriptor page. The two member lengths may differ. An unrecognized layout is handled as one member using the selected file role and destination.

## V1.67

- Physical LIN downloads at 19,200 bit/s share a single 10 ms slot for requests and response polling.
- Each CAN and LIN download step now has an Error frame checkbox. It defaults to cleared for 10 02 (programming session) and 11 01 (ECU reset), and to checked for all other steps. Missing settings use these defaults, while explicitly saved values still apply. The checkbox is disabled when the step is disabled.
- When checked, a frame error on the selected channel stops the download and identifies the active step in the log. When cleared, the monitor still records bad frames and the host continues waiting for a valid response on the existing schedule. Negative responses and timeouts follow their own settings. Driver failures, disconnections, and independent channel faults still stop downloads.

## V1.66

- Each automatic LIN download starts with a bus wake-up. The PEAK master waits at least 100 ms after confirming the separate 0x3D header slot before sending the first diagnostic request. A failed or cancelled wake-up stops the download.
- The monitor shows one final result per actual LIN slot. Relative time and intervals between adjacent physical reads in the same PEAK clock segment use device microseconds. The local computer time remains available separately.
- Export the full, unfiltered capture to save PEAK frames and status events. CSV includes the original fields in the file. ASC and BLF each include a companion `.peak.jsonl` file with the standard file’s SHA-256.

## V1.65

- SimpleCN detects the download type when possible and offers manual selection for unrecognized files. BIN downloads use the entered address. The ECU decides which destination ranges it accepts. Review the displayed erase and transfer ranges before starting. Entering another valid partition can erase it.
- Intel HEX retains its absolute addresses. A conflict with the configured start stops the download and displays both sets of parameters.
- T010 CRC32 page packages use each member's declared length for A/B selection, with integrity checks for the marker and body. Earlier T008, T009 and T010 formats remain supported. The ECU does not verify publisher signatures for this T010 format.
- Removed the App version comparison and its download gate. F189 version reading and display remain available.

## V1.64

- DBC imports retain multiple definitions of the same CAN ID. Select a definition in the message tree to resolve ambiguity. Correct an unrepresentable initial signal value before enabling that frame for transmission.
- Use the context menu or Delete to remove selected queue entries. Adding messages preserves the source tree position. On the signal transmission tab, the frame monitor can occupy about 85% of the available height.

## V1.60

- CAN transmission and LIN scheduling start and stop from the same button. Signal analysis opens above the control row.
- The monitor resolves frame names per channel and retains the initial row colors while scrolling.
- A manual send attempts one reconnect when the connected CAN channel reports a fault.

## V1.45: CAN / LIN accent color differentiation and UI refinements

- **CAN / LIN channel visual differentiation**: CAN channels use soft azure accent tones (`#E6EEF6` / `#2B6CB0`), while LIN channels use soft sage green tones (`#E7F2EB` / `#2D7A5A`). Channel tabs, task tabs, disabled backgrounds, table selections, and primary action buttons automatically match the active bus type with an elegant, non-glaring appearance.
- **LIN signal page title synchronization**: Synchronized the LIN channel task tab title to "信号发送" (Signal Transmit), consistent with CAN channels.
- **Empty tooltip elimination**: Hovering over pending messages without comments or diagnostics in the signal transmission table no longer triggers empty tooltip popups.
- **MVVM compliance and test verification**: Verified strict MVVM boundary compliance and achieved 100% test pass rate across both Qt 5 and Qt 6 environments. See [V1.45 release notes (Chinese)](docs/Release-1.45.md).

## V1.44: download controls and bundled communication sources

- Once connected with the required images selected, online LIN download stays clickable without a 27 DLL. Clicking shows a red **27 DLL not loaded** task status and prevents the download from starting when the DLL is missing.
- The first row of download settings contains the 27 DLL path and a native Windows file picker. The task pane explains connection, image and runtime dependency requirements. Simulated CAN / LIN downloads use the simulation algorithm.
- Communication sources, PEAK API headers and x64 DLLs now live in this repository's `resource/` directory. No sibling project is required. See [V1.44 release notes (Chinese)](docs/Release-1.44.md).

## V1.4.3: SimpleCN and message monitor updates

The window title is SimpleCN. The home page displays SimpleCN V1.4.3 and SIMPLE CONTROLLER FOR CAN/LIN.

- Relative and delta time now use seconds, with trailing fractional zeros omitted.
- Keep and export all frames since startup or the last clear. Only the table window is limited to 10,000 records.
- Pause updates defaults to off. While paused, recording continues and a left history scrollbar can load any window from the full cache. Resume returns to current data. New controls, counters and tooltips support 简中 / Eng. See the [monitor guide](docs/Trace-and-Graphics.md).
- All 16 suites ultimately passed on each Qt version, including complete exports of over 30,000 records, paused browsing and bilingual UI checks. Physical hardware testing was omitted for this follow-up at the user's request.

## New in V1.4.2: native Windows file dialogs

- Use modern native Windows open/save dialogs for firmware, DBC / LDF, CDD, replay and channel configuration imports, and message / runtime log exports.
- Remove the V1.4.1 custom top address bar. Use the system address bar and file-name field, retaining initial paths, filters, cancellation and file processing.
- Application-provided dialog titles and the rest of the UI retain 简中 / Eng support. Windows controls the language of native buttons, navigation and system prompts.
- The current follow-up uses seconds as requested: `1000000 μs → 1 s`, `1001250 μs → 1.00125 s`. Significant fractional precision is retained.

## Fixes in V1.4.1

- Preserve in-progress raw, physical and enum edits during transmission, incoming frames, status updates and language changes; committed values update subsequent payloads.
- Keep physical coordinates for enum signals. Defined positions show enum labels; other ticks show integers, with matching grid lines.
- Unify all three work-area backgrounds. The custom address bar introduced in this version was removed in V1.4.2 in favor of native Windows path input.
- Clarify rt milliseconds: one second corresponds to about 1000 ms. V1.4.1 hardware acceptance was pending when the device was removed; V1.4.2 also removes trailing fractional zeros.

## New in V1.4

- Switch the application UI between **简中 / Eng** beside the main title. The selection is remembered. Database names, enum labels and user input retain their original text.
- Resize and drag columns in CAN message, LIN frame and signal tables. Layouts are saved per software channel in project configuration.
- Single-click a transmit raw/physical value to edit. Enum editors accept text, provide completion and accept it with Tab. Raw values outside the enum table remain valid; undefined enum labels display `-`.
- Arrange plots within the available height without a vertical scrollbar. Enum axes and grids adapt to zoom; tick labels appear only for defined enum values. The signal list’s y column displays matching enum labels; cursor differences remain numeric.
- Display rt in seconds, omitting trailing fractional zeros, including fractional-microsecond input: `1200123.674 μs → 1.200123674 s`. Recording starts at zero.

## Features

| Area | Capabilities |
| --- | --- |
| Channels | Multiple CAN / LIN software channels, simulation and hardware modes, independent tasks, project saving and unsaved-change prompts. |
| Signal transmission | Import DBC / LDF; edit raw, physical and enum values; create messages, schedules and frames without a database; repeated and periodic transmission. |
| Message monitor | t / rt / dt columns, filtering, follow mode, in-place updates by ID, nibble change colors and decoded signal expansion. Complete session cache, pause and history browsing; up to 10,000 records per display window. |
| Logs and replay | Export ASC / BLF / CSV; replay ASC / BLF with channel mapping, enabled-message overrides and additional messages. |
| Graphics | Signal groups, drag ordering, All / Marked / GrayNoMarked, Fit / arrange / All axes, cursor differences, grids and zoom. Up to 1,000 rendered points per signal, resampled for the viewport. Gaps longer than 5 seconds are not connected. |
| UDS and download | Import CDD, select ECU / variant, generate service requests and parameters, simulated CAN / LIN download, configurable online LIN download and external security-access integration. |

DBC / LDF support UTF-8 and Windows GBK / GB18030. CDD has been verified through CANdela 16.x. Newer versions are attempted using the available parser, with a warning on success and an error on failure. See [database validation](docs/Database-Import.md).

## Screenshots

These V1.3 screenshots use simulated channels and synthetic signals; they are not evidence of real ECU testing.

![Signal workbench](docs/screenshots/signal-workbench.png)
![Graphics and dual cursors](docs/screenshots/signal-plot.png)
![Message monitor](docs/screenshots/message-monitor.png)

## Hardware and scope

- **Simulation:** no hardware required; replay runs as fast as possible and retains Sim Tx / Sim Rx directions.
- **PEAK:** PCAN / PLIN backends require compatible vendor drivers and APIs.
- **Vector VN16xx:** XL Driver Library backend enumerates classic CAN/LIN ports by hardware capability. Physical-bus acceptance is still required; see [Vector hardware](docs/Vector-Hardware.md).
- **Runtime packaging:** CMake copies the project `driver/` tree beside the executable, including PEAK, TOSUN and Vector user-mode APIs. Windows device drivers still require official installation. Staged local runtimes do not imply external redistribution permission; see [deployment and licensing](docs/Driver-Packaging.md).
- **TOSUN:** classic CAN and LIN for TC1016 / TC1016P with TSMaster / libTSCAN runtimes. CAN1 / CAN2 external loopback was verified previously; real LIN ECU acceptance remains outstanding.
- **Hardware replay:** original 1× timing, manually mapped channels, excluding only IDs explicitly published by the current database node.
- **CAN FD:** supported in relevant log handling and simulated replay, but real CAN FD transmission/reception is not enabled.
- **ECU download:** CAN download currently supports simulation only. Online LIN download requires target-specific settings and an authorized security-access implementation.

V1.4.2 Release builds and all 16 CTest suites ultimately passed with both Qt 5.15.19 and Qt 6.8.4. Native open/save dialogs, Unicode/space paths and cancellation were checked on the Windows desktop. Both builds received real frames on TOSUN CAN1 at 500 kbit/s and verified the initial millisecond rt values without trailing fractional zeros; the current follow-up switches display to seconds as requested. This release did not validate live transmit editing, LIN ECU traffic or physical downloads. See the [release notes](docs/Release-1.4.2.md) for details and reruns.

## Quick start

1. Run `SimpleCN.exe`. CAN01 and LIN01 are created initially without automatic hardware connection.
2. Select simulation or installed hardware, configure the channel and bitrate, then connect.
3. Import a DBC / LDF on the signal transmission page, select a message or schedule, edit values and enable entries.
4. Use repeated or periodic transmission. Open Graphics to add database signals.
5. To replay, import an ASC / BLF file in communication settings and map its channels. Save project configuration to persist the setup.

Python is not required at runtime. Public fixtures and profiles are for simulation. Private security algorithms, real seed/key vectors and target ECU configurations are not included.

## Build from source

Windows x64, CMake / Ninja and matching Qt / MinGW are required. CMake uses this repository's `resource/communication`; drivers, common types, SDK headers and x64 DLLs are bundled under `resource/`. External `COMMUNICATION_SOURCE_DIR` settings are no longer used. See [communication module documentation](docs/Communication-Module.md).

```powershell
cmake --preset qt6
cmake --build --preset qt6
ctest --preset qt6
# Use qt5 for Qt 5.
```

Presets use Release builds and fixed toolchain/output paths based on `C:/Documents/0_Qt/Qt-SimpleCN`. Adjust paths for another machine. First configuration fetches pinned dbcppp / Boost versions; see [build documentation](docs/Signal-Transmission-Implementation.md) for offline dependencies.

```text
../build/
├── Qt-SimpleCN-qt5/     # Application and runtime dependencies
├── Qt-SimpleCN-qt6/     # Application and runtime dependencies
└── qttemp/
    ├── Qt-SimpleCN-qt5/ # Build cache, tests, debug tools and logs
    └── Qt-SimpleCN-qt6/ # Separate Qt 6 build and test output
```

Paths remain fixed across worktrees. Do not share a build directory between simultaneous checkouts or create build output in the source directory. Use `-DBUILD_TESTING=OFF` for application-only builds; `HOST_RUNTIME_OUTPUT_DIR` controls runtime deployment, while CMake `-B` belongs under `../build/qttemp`.

Keep required Qt / MinGW DLLs, plugins and hardware APIs with the executable. The optional 32-bit security bridge requires `BUILD_SEEDKEY_BRIDGE=ON` and `SEEDKEY_CXX32`; users supply their own algorithm.

### Packaging

```powershell
cmake --build --preset qt6 --target package_release
ctest --preset qt6 -R release_runtime
```

Release copies, ZIPs and SHA256 files are written under `qttemp/Qt-SimpleCN-qtN/release/`. Existing release directories are not overwritten; set `HOST_RELEASE_OUTPUT` to a new path. `VerifyRelease.exe` stays in the tests directory; `HOST_RELEASE_DIR` selects an alternative release copy for verification.

## Documentation

Most detailed documentation is currently in Chinese: [user guide](docs/User-Guide.md), [trace and graphics](docs/Trace-and-Graphics.md), [workbench and replay](docs/Signal-Workbench-Replay.md), [CDD / UDS](docs/CDD-UDS.md), [V1.4.2 changes](docs/Release-1.4.2.md), [MVVM review](docs/MVVM-Audit.md), [hardware scope](docs/Tosun-Hardware.md).

## License

Project-owned code is licensed under **LGPL-3.0-only**. See [LICENSE](LICENSE) and the referenced GPL v3 terms in [LICENSE.GPL](LICENSE.GPL). Third-party components and vendor SDKs retain their own licenses; see [licensing and third-party components](docs/Licensing.md).
