#pragma once
// THE ENGINE's VERSION (WORKSPACE-CLEANUP 4B.3). NOTHING here may reference Ogre, Qt or GL.
//
// THE LAW: MINOR rises with every change to a public header's interface; MAJOR at a break the app must be changed for (from
// V2's release on); PATCH otherwise. Studio names the MAJOR.MINOR it is built for in ONE place, its root CMakeLists.txt's
// JAHSHAKA_ENGINE_REQUIRED, and its configure stops on a mismatch; source.engine_version holds the three spellings equal.

#define JAHSHAKA_ENGINE_VERSION_MAJOR 0
#define JAHSHAKA_ENGINE_VERSION_MINOR 1
#define JAHSHAKA_ENGINE_VERSION_PATCH 0

namespace jahshaka { namespace engine {

/// "MAJOR.MINOR.PATCH" of the macros above.
constexpr const char* version() { return "0.1.0"; }

}}  // namespace jahshaka::engine
