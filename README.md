# Tsunde — own MLBB iOS mod dylib

Clean-room rebuild of the Powersoft MLBB mod as "Tsunde", in our own source.

- `core/` — freestanding C++17 core: math, ESP projection, pattern scan, runtime
  state, 16-hero combo table (`ps_heroes.h`), combo timing scheduler (`ps_combo.h`)
- `ios/` — ObjC++ dylib glue: entry, Neverlose-Pro style UIKit overlay
  (`overlay.mm`), live il2cpp reflection bridge (`il2cpp_bridge.cpp`),
  memory/patch hooks (`hooks.cpp`), touch injection (`touch.mm`), license client
  (`license.mm`, `TS_DEV_UNLOCK=1` dev build)
- `tests/` — wasm test rig (`build_tests.ps1`, `test_api.cpp`, `runner.mjs`)
- `.github/workflows/ios-build.yml` — macOS runner builds arm64 iOS dylib
  `Tsunde.dylib` from our source, `ldid -S` signs, verifies, uploads artifact.

Push to main -> Actions -> `ios-dylib` -> download `Tsunde.dylib` artifact.
