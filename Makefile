# Tsunde — Theos cross-compile (Linux/WSL2/macOS). `make` -> Tsunde.dylib (arm64, ldid-signed).
# One-time: install theos (see BUILD.md), then: make -j$(nproc)
TARGET := iphone:clang:latest:14.0

LIBRARY_NAME = Tsunde

Tsunde_FILES = core/ps_core_impl.cpp \
               ios/hooks.cpp \
               ios/il2cpp_bridge.cpp \
               ios/touch.mm \
               ios/license.mm \
               ios/control.mm \
               ios/harvest.mm \
               ios/killapi.mm \
               ios/overlay.mm \
               ios/entry.mm

Tsunde_CFLAGS = -std=c++17 -O2 -fobjc-arc -fblocks -fno-exceptions -fno-rtti \
                -Icore -Iios -Wall -Wextra
Tsunde_CXXFLAGS = $(Tsunde_CFLAGS)
Tsunde_FRAMEWORKS = Foundation UIKit QuartzCore CoreGraphics

# Plain dylib output (no .deb packaging/entitlements needed for sideload injection)
FINALPACKAGE = 1

include $(THEOS)/makefiles/common.mk
include $(THEOS)/makefiles/library.mk
