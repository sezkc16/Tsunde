# Tsunde — MLBB iOS mod dylib

Artifacts from Actions → `ios-dylib`:

- **`Tsunde.dylib`** — exact Powersoft copy, made ours: source is
  `vendor/Powersoft.cracked.dylib.gz` (sha256 in `vendor/Powersoft.cracked.sha256`),
  `tools/rebrand.py` rewrites its own install name `LC_ID_DYLIB`
  `@executable_path/Frameworks/Powersoft.dylib` →
  `@executable_path/Frameworks/Tsunde.dylib` (15 bytes differ, everything else
  byte-identical), then `ldid -S` re-signs. Same menu, ESP, aim assist, hero
  combo, skins, anti-cheat bypass — all of it.
- **`Tsunde-src.dylib`** — our own clean-room ObjC++/C++ build (Tsunde Pro
  Neverlose-style menu, il2cpp bridge, combo engine, touch injection).
  Source in `core/` and `ios/`.

Push to main -> Actions -> `ios-dylib` -> download artifact.
