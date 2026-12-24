# Tsunde — MLBB iOS mod dylib

Artifacts from Actions → `ios-dylib`:

- **`Tsunde.dylib`** — exact Powersoft build (cracked binary, byte-identical to
  `Powersoft.cracked.dylib`, sha256 in `vendor/Powersoft.cracked.sha256`),
  re-signed with `ldid -S`. Same menu, ESP, aim assist, hero combo, skins,
  everything the original does. Stored gzipped in `vendor/`.
- **`Tsunde-src.dylib`** — our own clean-room ObjC++/C++ build (Tsunde Pro
  Neverlose-style menu, il2cpp bridge, combo engine, touch injection).
  Source in `core/` and `ios/`.

Push to main -> Actions -> `ios-dylib` -> download artifact.
