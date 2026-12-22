# THE ENGINE SUITE (WORKSPACE-CLEANUP 4B.5): the rows that need nothing of the app - the fork, the engine, the lighting, Atom, VR.
# One directory per subsystem, the same folder names as Studio's tests/; the registration family is cmake/rows.cmake, the shared
# helpers are support/. Studio's tests/CMakeLists.txt adds this directory, so one build and one ctest hold both suites.
if(CMAKE_VERSION VERSION_LESS 3.28)
    message(FATAL_ERROR "irisgl/tests: CMake 3.28+ is needed (set_property(TEST ... DIRECTORY))")
endif()
include(${CMAKE_CURRENT_LIST_DIR}/cmake/rows.cmake)

jah_engine_suite_close()
