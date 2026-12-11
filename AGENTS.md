# AGENTS.md

## Repository and Access
- Repository: https://github.com/purrrock/purrgo
- Always read the up-to-date files in the local workspace (or from the repository if running without a local checkout) before proposing changes.
- Do not push changes to remote; deliver modifications as requested below.

## Architecture and Constraints
- Keep the portable C core (`GNSS/NMEA`, `map`, `track`, `geo`, `graphics`, `navigation`) strictly independent of the platform layer (`STM32U5`, `SDL2`, host tests) — no HAL/CMSIS or OS-specific headers in core modules.
- Account for STM32U5 RAM, power consumption, and sleep-mode constraints, as well as peripheral behavior (`LPUART1/DMA`, `SPI` microSD, `ADC`) and `epd4g` (4-gray partial/full refresh e-Paper).
- Prefer static/bounded memory allocation; avoid unbounded dynamic allocation in firmware paths.

## Build and Verification
- Firmware is built via CMake presets; check `CMakePresets.json`, `CMakeLists.txt`, and `scripts/` for exact targets.

## Applying Changes and CubeMX
- Provide changes as a unified diff (`git diff` patch) or as a complete modified file.
- If STM32CubeMX configuration (pins, clocks, DMA, peripherals) needs changes, list the exact required settings — I will apply them and regenerate the code.
- In CubeMX-generated files, place user code strictly inside `USER CODE BEGIN` / `USER CODE END` blocks or move logic into separate modules.
