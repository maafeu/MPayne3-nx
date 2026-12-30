// MPayne3-nx (2026-12-29): what a call to an invalid or unregistered guest function does before the stop.
//
// The generated code finds no function for a target (rex::runtime::ResolveIndirectFunction) and calls InvalidFunctionTrap
// in its place (sdk/src/system/function_dispatcher.cpp), which stops the program. An application that knows a case where
// the game's own code meets such a target and can go on sets a handler: it gets the registers as the call left them,
// changes what the function would have changed (r3) and returns true; false: the stop, as before. It runs only where the
// program would have stopped.
#pragma once

#include <cstdint>

struct PPCContext;

namespace rex::runtime {
using BadCallHandler = bool (*)(PPCContext& ctx, uint8_t* base, uint32_t target);
void SetBadCallHandler(BadCallHandler handler);
}  // namespace rex::runtime
