# Repository Guidelines

## Project Structure & Module Organization

Sportmesh is ESP32 Arduino firmware for a LoRa mesh used at sports checkpoints. The repository root is one level above this file. `src/main.cpp` configures hardware and starts the station controller; the other `src/*.cpp` files implement station networking, RFID reading, buttons, and control logic. Public declarations and board/radio settings live in `include/`, especially `include/config.hpp`. `test/` is reserved for PlatformIO tests and currently has no suites. `lib/` is available for private libraries. `img/` contains the README diagram, `docs/` contains project documents, and `sportmesh_pcb/` contains KiCad hardware files. Treat `.pio/`, `compile_commands.json`, and generated Doxygen HTML as build output.

## Build, Test, and Development Commands

Run these from the repository root (`cd ..` from this directory) after installing PlatformIO Core:

- `pio run -e release`: build the default production firmware for `nodemcu-32s`.
- `pio run -e debug`: build with diagnostic logging enabled.
- `pio run -e release -t upload`: flash a connected ESP32 board.
- `pio device monitor -b 115200`: inspect serial output.
- `pio test -e debug`: run PlatformIO tests once suites exist.
- `pio run -e debug -t compiledb`: generate `compile_commands.json` for editor tooling.
- `doxygen Doxyfile`: generate API documentation under `docs/html/`.

## Coding Style & Naming Conventions

Follow the surrounding C++ style: two-space indentation, descriptive names, `k`-prefixed constants, and `m_`-prefixed members. Keep hardware pins and LoRa parameters in `include/config.hpp`; use the existing `SM` namespace helpers for new modules. Match nearby brace placement and avoid unrelated formatting changes. No formatter or linter is configured. Keep radio callbacks short and move blocking work into FreeRTOS tasks or queues.

## Testing Guidelines

No test framework beyond PlatformIO's test runner or coverage target is configured. Add suites under `test/test_<feature>/` and state whether each requires hardware. Build both relevant environments after firmware changes. On compatible boards, verify station discovery, RFID reads, message delivery, and controller behavior; record board models, radio settings, and useful serial logs in the pull request.

## Commit & Pull Request Guidelines

Recent commits use short subjects with mixed conventions; there is no enforced format. Prefer an imperative subject such as `Fix station discovery timeout`. Pull requests should describe the behavior change, link relevant issues, and report build and hardware checks. Call out changes to pin mappings, radio settings, dependencies, or KiCad files; include screenshots or serial output when they clarify the result.
