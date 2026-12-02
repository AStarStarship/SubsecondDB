// Copyright AStarship <https://astarship.net>.
// Precompiled Header File
#pragma once
//
// The seam table (the _Crabs* base macros, the _SubsecondDb* macros, and
// _SeamN) is defined directly in _Seams.cpp — the single-TU entrypoint —
// before _Config.h is included. Per-seam debug builds set _Seam on the
// command line.
