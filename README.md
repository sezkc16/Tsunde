# Tsunde — own MLBB iOS mod dylib

Clean-room rebuild of the Powersoft MLBB mod as "Tsunde", in our own source.

## Layout
- `core/` — freestanding C++17 logic: math, world-to-screen, aim, ESP, pattern scan, JSON, config, license client, combo scheduler
- `tests/` — wasm32 build of `core/` run in Node (no device, no game)
- `ios/` — ObjC++ dylib glue: entry, ImGui/Metal overlay, hooks, license UI
- `.github/workflows/ios-build.yml` — macOS runner builds arm64 iOS dylib `Tsunde.dylib` + ldid sign + verify + artifact

## Local tests (no downloads)
```
powershell -File tests\build_tests.ps1
```

## CI build
Push to main -> Actions -> ios-dylib -> download `Tsunde.dylib` artifact.
