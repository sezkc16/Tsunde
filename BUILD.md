# Build Tsunde locally (WSL2 + Theos) — instant, no GitHub queue

Tested flow on Windows laptop: WSL2 Ubuntu + Theos cross-compile to arm64 iOS.

## One-time setup (inside Ubuntu WSL)

```bash
sudo apt update && sudo apt install -y clang make git perl rsync fakeroot xz-utils
# ldid (signing) — procursus package or build from source:
#   sudo apt install -y ldid  (if available) or see https://github.com/ProcursusTeam/ldid

export THEOS=~/theos
git clone --recursive https://github.com/theos/theos.git $THEOS
echo 'export THEOS=~/theos' >> ~/.bashrc
echo 'export PATH=$THEOS/bin:$PATH' >> ~/.bashrc
source ~/.bashrc
```

## Build

```bash
cd Tsunde
make -j$(nproc)
# output: .theos/lib/*/Tsunde.dylib (ldid -S signed by theos)
cp .theos/lib/*/Tsunde.dylib ~/Tsunde.dylib
```

Output dylib: arm64, iOS 14+, ad-hoc signed — inject with your usual sideload tool.

## Notes
- No macOS needed: Theos bundles iOS SDKs under `$THEOS/sdks`.
- `FINALPACKAGE=1` in the Makefile keeps output a plain signed dylib.
- Logic tests (Windows/Node, no device): `powershell tests/build_tests.ps1`
- GitHub Actions (`.github/workflows/ios-build.yml`) still builds the same
  source on macos-latest as a backup.
