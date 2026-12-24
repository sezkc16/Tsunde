// offsets.h — game-specific constants for Tsunde.
// Every number here is a FILL until the Powersoft decompile (Powersoft_ps.i64)
// yields it. Zero / empty means the dependent path stays disabled (fail closed).
#ifndef TS_OFFSETS_H
#define TS_OFFSETS_H

namespace ts {
namespace off {

// Image that holds the MLBB game code (observed in Powersoft strings: "UnityFramework").
static const char* kGameImage = "UnityFramework";

// IDA patterns (see core/ps_pattern.h for syntax).
static const char* kPatViewMatrix = "";   // FILL: view-projection / view matrix accessor
static const char* kPatEntityList = "";   // FILL: entity/hero list accessor
static const char* kPatLocalPlayer = "";  // FILL: local player pawn accessor
static const char* kPatAntiCheat = "";    // FILL: startAntiCheat gate (see Powersoft string 0x2c13715)

// Raw offsets (bytes from image base or from a base pointer).
static const unsigned long long kOffViewMatrix = 0;   // FILL
static const unsigned long long kOffEntityList = 0;   // FILL
static const unsigned long long kOffLocalHero = 0;    // FILL

} // namespace off
} // namespace ts

#endif
