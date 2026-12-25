// il2cpp_bridge.h — live reflection bridge into UnityFramework (MLBB / Assembly-CSharp).
// Resolves il2cpp exports at runtime, discovers the game classes and fields the
// original Powersoft build reads, and fills ps::Engine each tick.
#ifndef TS_IL2CPP_BRIDGE_H
#define TS_IL2CPP_BRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

// Returns 1 when UnityFramework exports resolved and Assembly-CSharp located.
int ts_il2cpp_init(void);
int ts_il2cpp_ready(void);

// Fills local position, entity list and view-projection matrix into ps::Engine.
// Returns 1 when at least the camera projection was written this tick.
int ts_il2cpp_update(void *engine);

// Writes a human-readable capability report to Documents/tsunde_il2cpp.log.
void ts_il2cpp_report(void);

// One-line bridge state for the on-screen debug readout.
void ts_il2cpp_status(char* out, int cap);

#ifdef __cplusplus
}
#endif

#endif
