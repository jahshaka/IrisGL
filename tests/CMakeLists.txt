# THE ENGINE SUITE (WORKSPACE-CLEANUP 4B.5): the rows that need nothing of the app - the fork, the engine, the lighting, Atom, VR.
# One directory per subsystem, the same folder names as Studio's tests/; the registration family is cmake/rows.cmake, the shared
# helpers are support/. Studio's tests/CMakeLists.txt adds this directory, so one build and one ctest hold both suites.
if(CMAKE_VERSION VERSION_LESS 3.28)
    message(FATAL_ERROR "irisgl/tests: CMake 3.28+ is needed (set_property(TEST ... DIRECTORY))")
endif()
include(${CMAKE_CURRENT_LIST_DIR}/cmake/rows.cmake)
# THE SUITE's ONE INCLUDE ROOT (D10): "core/x.h", "lab/x.h", "referee/x.h"
# (a target that compiles the mirror adds ${JAH_IRISGL_DIR}/.. itself: the mirror spells "irisgl/..." (mirror/scenemirror.h:33);
# removed by 4B.6, as JAHLAB's)
include_directories(${JAH_IRISGL_DIR})

add_subdirectory(engine)
add_subdirectory(particles)
add_subdirectory(skeletal)
add_subdirectory(gi)
add_subdirectory(compute)
add_subdirectory(atom)
add_subdirectory(lab)
add_subdirectory(lights)
add_subdirectory(shadow)
add_subdirectory(ssr)
add_subdirectory(rtreflect)
add_subdirectory(reference)
add_subdirectory(hdr)
add_subdirectory(sky)
add_subdirectory(looks)
add_subdirectory(distortion)
add_subdirectory(ui)
add_subdirectory(shadercache)
add_subdirectory(threading)
add_subdirectory(lod)
add_subdirectory(benchmarks)

jah_engine_suite_close()
