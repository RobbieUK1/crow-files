#pragma once

// crow-files: the freeze check (spec: "Never freeze": a slow mount must
// never block the window for more than 100 ms).
//
// With CROW_STALL_LOG=FILE set, a timer on the main thread ticks every
// 10 ms; whenever a tick arrives over CROW_STALL_MS (default 100) late, the
// gap is appended to FILE as "<ms>\t<what the window was doing>". Off
// otherwise: no timer, no cost.

namespace crow {

void installStallWatch();

} // namespace crow
