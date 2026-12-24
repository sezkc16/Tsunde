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
static const unsigned long long kOffViewMatrix = 0;   // FILL: image base + this -> float[16]
static const unsigned long long kOffEntityList = 0;   // FILL: image base + this -> pointer to entity array
static const unsigned long long kOffLocalHero = 0;    // FILL: image base + this -> pointer to local hero
static const unsigned long long kOffEntityCount = 0;  // FILL: image base + this -> int32 entity count

// Entity field offsets (bytes from the entity base pointer).
static const unsigned long long kOffEntPosX = 0;      // FILL: float feet x
static const unsigned long long kOffEntPosY = 0;      // FILL: float feet y
static const unsigned long long kOffEntPosZ = 0;      // FILL: float feet z
static const unsigned long long kOffEntHeadZ = 0;     // FILL: float head height above feet (0 = use +1.8f)
static const unsigned long long kOffEntHp = 0;        // FILL: int32 hp
static const unsigned long long kOffEntMaxHp = 0;     // FILL: int32 max hp
static const unsigned long long kOffEntTeam = 0;      // FILL: int32 team (0 local, 1 enemy, 2 ally)
static const unsigned long long kOffEntHeroId = 0;    // FILL: int32 hero id
static const unsigned long long kOffEntVisible = 0;   // FILL: uint8 visibility flag
static const unsigned long long kOffEntStride = 0;    // FILL: bytes between entities in the array

// View matrix layout: ps::MAT_ROW_MAJOR_ROWVEC or MAT_COL_MAJOR_COLVEC (ps_math.h).
static const int kViewMatrixLayout = 0;               // FILL: 0 = row-major row-vector

// Local player feet (bytes from local hero pointer).
static const unsigned long long kOffLocalPosX = 0;    // FILL
static const unsigned long long kOffLocalPosY = 0;    // FILL
static const unsigned long long kOffLocalPosZ = 0;    // FILL

} // namespace off
} // namespace ts

#endif
