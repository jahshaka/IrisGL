cmake_minimum_required(VERSION 3.16 FATAL_ERROR)
add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/MP>)
foreach(p CMP0071) # 3.10: Let AUTOMOC and AUTOUIC process GENERATED files
    if(POLICY ${p})
        cmake_policy(SET ${p} NEW)
    endif()
endforeach()
project(IrisGL)

# https://stackoverflow.com/a/45176243/996468
function(get_all_targets _result _dir)
    get_property(_subdirs DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
    foreach(_subdir IN LISTS _subdirs)
        get_all_targets(${_result} "${_subdir}")
    endforeach()
    get_property(_sub_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
    set(${_result} ${${_result}} ${_sub_targets} PARENT_SCOPE)
endfunction()

function(add_subdirectory_with_folder _folder_name _folder)
    add_subdirectory(${_folder} ${ARGN})
    get_all_targets(_targets "${_folder}")
    foreach(_target IN LISTS _targets)
        set_target_properties(
            ${_target}
            PROPERTIES FOLDER "${_folder_name}"
        )
    endforeach()
endfunction()

#find_package(Qt6 COMPONENTS Core)

find_package(Qt6 COMPONENTS Core Gui Network Concurrent)
message(STATUS "Qt6_VERSION: ${Qt6_VERSION}")
message(STATUS "Qt6_INSTALL_PREFIX: ${Qt6_INSTALL_PREFIX}")

set_property(GLOBAL PROPERTY USE_FOLDERS TRUE)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTORCC ON)
# The document library is QObject-free (audit §3.5) and the vendored trees have
# zero Q_OBJECT - moc has nothing to do anywhere under irisgl/ (audit §5.4.7).
set(CMAKE_AUTOMOC OFF)

set_property(GLOBAL PROPERTY AUTOGEN_TARGETS_FOLDER AutoMocFolder)

# BUILD_SHARED_LIBS must be decided BEFORE the first vendored add_subdirectory
# (assimp bakes it at configure time) - audit §5.4.5.
if (WIN32)
    set(BUILD_SHARED_LIBS 0)
    option(USE_MSVC_RUNTIME_LIBRARY_DLL         "" ON)
    # set(USE_MSVC_RUNTIME_LIBRARY_DLL 1)
else()
  set(BUILD_SHARED_LIBS 1)   # shared libs doesn't work with msvc (there aren't any dllexports defined)
endif()

# ONE COMPILER CACHE CALL, Studio's (TOOLING-2, the reader's third round, measured): assimp's own ccache switch sets the
# GLOBAL RULE_LAUNCH_COMPILE / RULE_LAUNCH_LINK properties, which prefix EVERY compile and link rule of the whole build —
# in front of Studio's CMAKE_<LANG>_COMPILER_LAUNCHER (`env PWD=<build dir> ccache`), giving `ccache env PWD=… ccache c++`:
# the outer ccache sees a compiler of type "other" (multiple_source_files), the inner one is disabled, and NOTHING is
# cached (4,163 "multiple source files" on the box for a 4,150-object rebuild). A normal variable, not option(): the cache
# of an older tree holds ON, and assimp's option() honours a normal variable (its CMP0077 is NEW, cmake 3.22). So the
# CACHE may still read ASSIMP_BUILD_USE_CCACHE:BOOL=ON (an older configure wrote it, nothing removes it): that entry
# is cosmetic — this normal variable wins in every configure, and no rule of build.ninja carries assimp's launcher.
set(ASSIMP_BUILD_USE_CCACHE OFF)
option(ASSIMP_BUILD_ASSIMP_TOOLS                "" OFF)
option(ASSIMP_BUILD_TESTS                       "" OFF)
option(ASSIMP_NO_EXPORT                         "" ON)
option(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT    "" OFF)

# The importer ALLOWLIST. ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT is OFF above,
# so an importer that is not named here is not compiled at all (assimp's
# ADD_ASSIMP_IMPORTER macro -DASSIMP_BUILD_NO_<name>_IMPORTER's it away) and its
# extension is simply not readable — silently, at runtime. Adding a format is
# therefore a THREE-part change: the option here, the extension in
# Constants (MODEL_EXTS / ANIMATION_EXTS, which drive the sniffers and every
# file dialog), and a suite that proves the format loads through our paths.
option(ASSIMP_BUILD_OBJ_IMPORTER                "" ON)
option(ASSIMP_BUILD_FBX_IMPORTER                "" ON)
option(ASSIMP_BUILD_GLTF_IMPORTER               "" ON)
option(ASSIMP_BUILD_COLLADA_IMPORTER            "" ON)
# BVH is MOCAP: animation-only files with zero meshes, for the Avatar module's
# cross-file clip path (Studio tests/avatar). PLY and STL are mesh formats
# (scanners, photogrammetry, every 3D printer on earth) with no materials and,
# for STL, no UVs and no vertex normals worth trusting — the canonical preset's
# GenSmoothNormals is what makes them shadeable.
option(ASSIMP_BUILD_BVH_IMPORTER                "" ON)
option(ASSIMP_BUILD_PLY_IMPORTER                "" ON)
option(ASSIMP_BUILD_STL_IMPORTER                "" ON)
if(APPLE)
    # assimp's bundled zlib #defines fdopen on Mac (ancient upstream zlib bug),
    # which breaks the macOS SDK's stdio.h. The SDK always ships zlib: use it.
    option(ASSIMP_BUILD_ZLIB                    "" OFF)
else()
    option(ASSIMP_BUILD_ZLIB                    "" ON)
endif()

# Vendored trees are never edited in place: our changes to assimp live as patch
# files in thirdparty/assimp-patches/ and are applied HERE, before the tree is
# added, so a fresh clone cannot silently build unpatched sources.  Idempotent;
# a patch that no longer applies is a hard error.  See that directory's
# README.md (and irisgl/cmake/ApplyVendorPatches.cmake) for the whole law.
execute_process(
    COMMAND ${CMAKE_COMMAND}
            -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/assimp
            -DPATCHES=${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/assimp-patches
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyVendorPatches.cmake
    RESULT_VARIABLE _assimp_patch_result
    OUTPUT_VARIABLE _assimp_patch_output
    ERROR_VARIABLE  _assimp_patch_output)
string(REGEX REPLACE "(^|\n)-- " "\\1" _assimp_patch_output "${_assimp_patch_output}")
string(STRIP "${_assimp_patch_output}" _assimp_patch_output)
if(_assimp_patch_output)
    message(STATUS "${_assimp_patch_output}")
endif()
if(NOT _assimp_patch_result EQUAL 0)
    message(FATAL_ERROR "assimp patches could not be applied — see above")
endif()
# THE PATCH FILES ARE A CONFIGURE INPUT (STAGE-CLOSE-TRIAGE-1 round 6, read 6 I2): the stack is
# applied by the execute_process above, which only runs at configure — so a pin bump that changes
# ONLY a patch file (or adds one) must re-run CMake, or a configured tree keeps building the
# previously applied assimp. CONFIGURE_DEPENDS re-globs the directory at every build (a new or
# removed patch), and each listed file's edit re-runs the configure.
file(GLOB _assimp_patch_files CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/assimp-patches/*.patch")
# ...and the script that applies them: it runs through `cmake -P`, so CMake does not see it as an input
# either (read 7 I2).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_assimp_patch_files}
             "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyVendorPatches.cmake")

add_subdirectory_with_folder("Dependencies/Assimp" thirdparty/assimp)

# assimp's ~1,900 internal ai_assert()s are its OWN bounds/invariant checks on
# parsed FILE CONTENT, and ai_assert expands to NOTHING unless ASSIMP_BUILD_DEBUG
# is defined (include/assimp/ai_assert.h) — assimp's build never defines it, so
# until 2026-09-04 every Jahshaka build, Debug included, compiled them all away.
# That is how CVE-2025-70067's "guarded" strcpy shipped live (see
# thirdparty/assimp-patches/0002). Turn them on in DEBUG BUILDS ONLY, and only
# for assimp's own objects (PRIVATE): a malformed model then aborts loudly on a
# developer's machine — which is the point — while release builds keep upstream's
# shipping configuration. Multi-config safe via the generator expression.
target_compile_definitions(assimp PRIVATE $<$<CONFIG:Debug>:ASSIMP_BUILD_DEBUG>)

option(BUILD_BULLET2_DEMOS                      "" OFF)
option(BUILD_OPENGL3_DEMOS                      "" OFF)
option(BUILD_CPU_DEMOS                          "" OFF)
option(BUILD_EXTRAS                             "" OFF)
option(BUILD_UNIT_TESTS                         "" OFF)

# VENDORED-DEPENDENCY LINK POLICY (ENGINEERING_DEBT L4, lead 2026-09-09): bullet3
# and zip are STATIC, always, and position-independent (they link into the shared
# libIrisGL). Why it has to be said: bullet's own `OPTION(BUILD_SHARED_LIBS ... OFF)`
# runs under CMP0077 OLD (its cmake_minimum_required is 2.4.3). On a CLEAN configure
# that option() discarded our normal variable (bullet came out .a); on a RE-configure
# the cache entry already existed, the normal variable survived, and bullet came out
# .so — the link type flipped with configure HISTORY, libIrisGL silently gained three
# runtime .so deps, and the macOS bundle contents depended on how the tree had been
# configured (ADDENDUM 4). Pinning CMP0077 to NEW for the vendored subtrees means a
# normal variable is never clobbered by a vendored option(); saying OFF here means
# the answer is the same on every configure. assimp stays SHARED (decided above,
# baked at its add_subdirectory): it is the one vendored library the app loads as a
# runtime dependency by design.
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(_jah_outer_shared_libs "${BUILD_SHARED_LIBS}")
set(_jah_outer_pic "${CMAKE_POSITION_INDEPENDENT_CODE}")
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# BULLET'S PATCH STACK (BULLET-BATCHING-1): the vendored bullet3 is a release tag we track, like assimp, so our
# changes to it are numbered patches in thirdparty/bullet-patches/ (its README.md), applied HERE by the same
# applier before the tree is added — a fresh clone cannot build unpatched Bullet. Idempotent; a patch that neither
# applies nor reverse-applies is a hard error. The patch files and the script are configure inputs (the assimp
# block's reason: an edited or added patch must re-run CMake).
execute_process(
    COMMAND ${CMAKE_COMMAND}
            -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/bullet3
            -DPATCHES=${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/bullet-patches
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyVendorPatches.cmake
    RESULT_VARIABLE _bullet_patch_result
    OUTPUT_VARIABLE _bullet_patch_output
    ERROR_VARIABLE  _bullet_patch_output)
string(REGEX REPLACE "(^|\n)-- " "\\1" _bullet_patch_output "${_bullet_patch_output}")
string(STRIP "${_bullet_patch_output}" _bullet_patch_output)
if(_bullet_patch_output)
    message(STATUS "${_bullet_patch_output}")
endif()
if(NOT _bullet_patch_result EQUAL 0)
    message(FATAL_ERROR "Bullet patches could not be applied — see above")
endif()
file(GLOB _bullet_patch_files CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/bullet-patches/*.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_bullet_patch_files}
             "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyVendorPatches.cmake")
# BULLET'S MULTI-THREADED WORLD (ENGINE-UPGRADE-U4 stage 6, the owner's word): Bullet built thread-safe (its own
# -DBT_THREADSAFE=1, its std::thread task scheduler); the define is PUBLIC on IrisGL below, because Bullet's headers
# change shape under it (btDbvtBroadphase's per-thread ray stacks) and every TU that includes them must agree.
set(BULLET2_MULTITHREADING ON)
add_subdirectory_with_folder("Dependencies/Bullet" thirdparty/bullet3)
add_subdirectory_with_folder("Dependencies/Zip" thirdparty/zip)
# THE ZIP LIBRARY IS OPTIMISED IN DEBUG TOO (TEST-STREAMLINE-1 5c), Bullet's and meshoptimizer's reason below: Debug is the
# daily driver and a share file's deflate is the zip library's own loop - at -O0 one ~70 MB payload took 4.3 s to write,
# at -O2 ~2.2 s (bundle.writer: 12.59 -> 7.33 s). The same bytes at any level (integer code). Set from OUR CMake, never
# the vendored tree's; source.debug_hot_loops holds every such target at -O2 in a Debug build.
target_compile_options(zip PRIVATE $<$<CONFIG:Debug>:-O2>)
# meshoptimizer (ATOM stage 1, SPECS/NANITE_SPEC.md §7): the simplifier that
# builds a mesh's LOD chain at IMPORT time, inside MeshBake. Same policy as
# bullet3 and zip — STATIC and position-independent, because it links into the
# shared libIrisGL — and its own install rules are OFF: it is an implementation
# detail of the bake, not something a consumer of IrisGL links or includes.
# MESHOPT_BUILD_DEMO stays OFF (its demo/clusterlod.h is read by one test arm only:
# test_mesh_bake --cut-curve --arm stock, the upstream reference; the cluster DAG is
# our own builder, import/atomdag/).
option(MESHOPT_INSTALL "" OFF)
option(MESHOPT_BUILD_DEMO "" OFF)
option(MESHOPT_BUILD_GLTFPACK "" OFF)
option(MESHOPT_BUILD_SHARED_LIBS "" OFF)
add_subdirectory_with_folder("Dependencies/MeshOptimizer" thirdparty/meshoptimizer)
set_target_properties(meshoptimizer PROPERTIES POSITION_INDEPENDENT_CODE ON)
# quickjs-ng (SCRIPT-IN-ENGINE-1; MIT, its LICENSE at the submodule's root; pinned at tag v0.18.0): the JavaScript engine
# of the ENGINE's script host, linked PRIVATE into JahshakaEngine and named in ONE engine file (src/script/js_quickjs.cpp,
# source.script_neutral). Vendored, never edited (its patches ride as a stack, below): its own CMake as it ships, EXCLUDE_FROM_ALL so only the library its
# link needs is built (none of its tools, tests or examples), and STATIC (BUILD_SHARED_LIBS off around it, PIC for the
# shared libraries that link the engine). Its option(BUILD_SHARED_LIBS) honours the variable only under CMP0077 NEW (its
# own minimum, 3.10, leaves it unset, and the cache holds BUILD_SHARED_LIBS=ON): the default is set for its directory.
# ITS PATCH STACK (MCP-ON-HOST-1; thirdparty/quickjs-ng-patches/README.md): the same applier as assimp's and Bullet's,
# HERE before the tree is added - a fresh clone cannot build an unpatched JS engine; idempotent; a patch that neither
# applies nor reverse-applies is a hard error; the patch files and the script are configure inputs (assimp's reason).
execute_process(
    COMMAND ${CMAKE_COMMAND}
            -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/quickjs-ng
            -DPATCHES=${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/quickjs-ng-patches
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyVendorPatches.cmake
    RESULT_VARIABLE _qjs_patch_result
    OUTPUT_VARIABLE _qjs_patch_output
    ERROR_VARIABLE  _qjs_patch_output)
string(REGEX REPLACE "(^|\n)-- " "\\1" _qjs_patch_output "${_qjs_patch_output}")
string(STRIP "${_qjs_patch_output}" _qjs_patch_output)
if(_qjs_patch_output)
    message(STATUS "${_qjs_patch_output}")
endif()
if(NOT _qjs_patch_result EQUAL 0)
    message(FATAL_ERROR "quickjs-ng patches could not be applied - see above")
endif()
file(GLOB _qjs_patch_files CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/quickjs-ng-patches/*.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_qjs_patch_files}
             "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyVendorPatches.cmake")
set(_jah_shared_libs ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(QJS_ENABLE_INSTALL OFF)   # its default ON would put its headers, qjs, qjsc and man pages into any install: none of ours
add_subdirectory(thirdparty/quickjs-ng EXCLUDE_FROM_ALL)
unset(CMAKE_POLICY_DEFAULT_CMP0077)
set(BUILD_SHARED_LIBS ${_jah_shared_libs})
set_target_properties(qjs PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER "Dependencies/QuickJS")
# zstd (SHADER-SYSTEM-1 7.10; BSD-3-Clause, its LICENSE at the submodule's root; pinned at tag v1.5.7, commit
# f8745da6ff1a; thirdparty/zstd-PROVENANCE.md): the codec of the engine's shader cache layers, linked PRIVATE by
# JahshakaEngine alone. Vendored, never edited (a change would ride a patch stack as quickjs-ng's does): upstream's own
# build/cmake as it ships, EXCLUDE_FROM_ALL so only the static library the link needs is built. Its programs, tests and
# shared library OFF; LEGACY OFF (forward-only: no reader of an older zstd frame format); MULTITHREAD OFF (no thread
# outside the engine's thread budget). Its static library is position-independent by upstream's own property (it links
# into the shared libraries that link the engine). Its options honour these variables: its directory sets policy 3.13
# (CMP0077 NEW). BUILD_SHARED_LIBS off around it (the cache holds it ON: its lib/CMakeLists.txt warns at a static-only
# build under ON), restored after.
set(_jah_shared_libs ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(ZSTD_BUILD_PROGRAMS OFF)
set(ZSTD_BUILD_TESTS OFF)
set(ZSTD_BUILD_SHARED OFF)
set(ZSTD_BUILD_STATIC ON)
set(ZSTD_LEGACY_SUPPORT OFF)
set(ZSTD_MULTITHREAD_SUPPORT OFF)
add_subdirectory(thirdparty/zstd/build/cmake EXCLUDE_FROM_ALL)
set(BUILD_SHARED_LIBS ${_jah_shared_libs})
set_target_properties(libzstd_static PROPERTIES FOLDER "Dependencies/zstd")
# ...AT -O2 IN DEBUG (the zip library's reason above; source.debug_hot_loops holds it): a layer's compress on the writer
# thread and its decompress on the boot's load are zstd's own loops.
target_compile_options(libzstd_static PRIVATE $<$<CONFIG:Debug>:-O2>)
# THE BAKE IS OPTIMISED IN DEBUG TOO (IMPORT-SPEED-1). Debug is the daily driver,
# and at -O0 the bake's inner loops (the nearest-surface query, the simplifier)
# call Vec3::operator-, length() and hypot() as real functions: measured on the
# owner's 233k-triangle scan, the same bake on the same 20 threads is several
# times faster at -O2 (spikes/import-speed-1/). So the three bake TUs —
# meshoptimizer (the target below), import/meshbake.cpp and import/atomdag/*.cpp
# (set on their sources after the SRCS list) — take -O2 in Debug; -g stays, and
# every other configuration keeps its own level. The OUTPUT is the same bytes:
# x86-64 baseline code has no FMA to contract into and GCC does not reassociate
# float reductions without -ffast-math, so -O2 computes what -O0 computes —
# which bake.determinism and the scan's blob hash A/B prove (the spike).
#
# AND -ffp-contract=off IN EVERY CONFIGURATION (F3), so that equality holds by
# construction rather than by x86-64's luck: on a target WITH fused multiply-add
# (arm64 — the Mac — or an x86 build with -march=native) the compiler may fuse
# a*b+c into one rounding at -O2 and not at -O0 (clang contracts within an
# expression by default), and a bake's bytes would then depend on the build type
# and the machine. With contraction off every a*b+c rounds twice everywhere, so
# Debug = Release on every platform by construction. (Across platforms the libm
# calls the bake makes — acos, pow — are the platform's; that is not this rule.)
set(_jah_bake_fp $<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>)
target_compile_options(meshoptimizer PRIVATE $<$<CONFIG:Debug>:-O2> ${_jah_bake_fp})   # all C++ sources
get_directory_property(_jah_has_parent PARENT_DIRECTORY)
if(_jah_has_parent)
    set(_jah_bake_fp "${_jah_bake_fp}" PARENT_SCOPE)   # the Studio tests that inline Bullet's math (physics.step_cost)
endif()
# BULLET IS OPTIMISED IN DEBUG TOO (BULLET-BATCHING-1 stage 3), for the bake's reason: Debug is the daily driver and
# the physics step is Bullet's own solve (U4's profile) — at -O0 its btVector3 arithmetic runs as real calls, measured
# 279 ms a step single-threaded at 10,000 bodies against 79 at -O2. So Bullet's four targets take -O2 in Debug (-g
# stays; Bullet's btAssert stays live — it keys on _DEBUG, not the level) and every other configuration keeps its own
# level; and -ffp-contract=off in EVERY configuration (F3 above): Bullet's own TUs then compute the same a*b+c at every
# level and on every machine. Our TUs that inline Bullet's header math (btVector3, btTransform: COMDAT copies the
# compiler would otherwise be free to fuse — on the arm64 Mac, say) are the physics TUs, document/physics/*.cpp, and
# physics.step_cost's test: they never contract either (the set_source_files_properties below, and the test's own
# target, which reads _jah_bake_fp from the parent scope). Set from OUR CMake, never Bullet's. The physics TUs stay at
# the configuration's optimisation level: they are not the hot loop.
foreach(_bt BulletDynamics BulletCollision LinearMath Bullet3Common)
    target_compile_options(${_bt} PRIVATE $<$<CONFIG:Debug>:-O2> ${_jah_bake_fp})
endforeach()
set(BUILD_SHARED_LIBS "${_jah_outer_shared_libs}")
set(CMAKE_POSITION_INDEPENDENT_CODE "${_jah_outer_pic}")

# THE Qt-FREE CORE (NOQT-CORE-1): irisgl/core's sources that no longer need Qt build into IrisCore (core/CMakeLists.txt)
add_subdirectory(core)
# THE Qt-FREE DOCUMENT (NOQT-DOCUMENT-1 stage 6): the scene graph and its assets build into IrisDocument
# (document/CMakeLists.txt), after _jah_bake_fp above (its physics TUs read it); IrisGL links it PUBLIC.
add_subdirectory(document)

set(SRCS
    import/meshprewarm.cpp
    import/parsecensus.cpp
    import/meshbake.cpp
    import/scenebuilder.cpp
    import/meshmaterial.cpp
    # ATOM-2: the cluster DAG's builder (build.h states the design)
    import/atomdag/adjacency.cpp
    import/atomdag/leaves.cpp
    import/atomdag/groups.cpp
    import/atomdag/simplify.cpp
    import/atomdag/measure.cpp
    import/atomdag/ladder.cpp
    import/atomdag/cards.cpp
    import/atomdag/build.cpp
    import/importflags.cpp
    import/importsettings.cpp
    import/scenesource.cpp
    import/scenelights.cpp
    import/nodeclips.cpp
    import/modelsceneinfo.cpp
    import/clipfileinfo.cpp
    import/materialhelper.cpp

)

set (HEADERS
    core/viewport.h
    core/threadbudget.h
    import/meshprewarm.h
    import/parsecensus.h
    import/meshbake.h
    import/scenebuilder.h
    import/meshmaterial.h
    import/bakeshared.h
    import/atomdag/adjacency.h
    import/atomdag/leaves.h
    import/atomdag/groups.h
    import/atomdag/simplify.h
    import/atomdag/measure.h
    import/atomdag/ladder.h
    import/atomdag/cards.h
    import/atomdag/build.h
    import/importflags.h
    import/clipnaming.h
    import/importsettings.h
    import/scenesource.h
    import/scenelights.h
    import/nodeclips.h
    import/modelsceneinfo.h
    import/clipfileinfo.h
    core/math/mathhelper.h
    irisglfwd.h
    irisgl.h
    core/math/intersectionhelper.h
    core/math/bezierhelper.h
    import/materialhelper.h
    core/math/trs.h
    core/geometry/boundingsphere.h
)

set(QRCS assets.qrc)

source_group("Resources" FILES ${QRCS})

# This will allow a .lib to be built alongside the dll, ((needed)) for MSVC
if(WIN32 AND MSVC)
    set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS 1)
    set(USE_MSVC_RUNTIME_LIBRARY_DLL 1)
endif()

# --- Mesh-bake producer key (MESH_BAKE_SPEC.md phase 1; REDEFINED 2026-09-15) -
# The same mechanism the engine uses for its shader-cache fingerprint
# (irisgl/engine/CMakeLists.txt): a configure-time SHA256 over the source files
# that PRODUCE a bake. A bake is derived data whose validity depends on the code
# that built it, and nothing inside the blob can see a source edit — so the
# producer hash is a term of the bake's fingerprint, exactly as
# JAHSHAKA_ENGINE_BUILD_ID is a term of the shader cache's.
#
# Deliberately NOT the engine build id: a bake carries no engine-produced
# bytes (see the rationale at the top of import/meshbake.h), so an engine
# rebuild cannot invalidate one, and folding it in would throw the whole
# library's bakes away on every OgreEngine.cpp edit for no correctness gain.
#
# WHY THE LIST IS THREE FILES AND NOT TWELVE (BAKEKEY-1, measured 2026-09-15).
# The list used to carry the document's mesh/mesh-node/skeleton classes too.
# Those files are edited for reasons that have nothing to do with a bake's
# bytes — a getter, a render-side field, a comment — and the measurement said
# so: of the 408 irisgl commits since the bake landed (2026-09-05), 25 touched
# one of the twelve, on 10 of the 11 working days, document/scenegraph/
# meshnode.cpp alone on 12 of them. Every one of those builds produced a new
# producer id, and every new producer id stales EVERY bake in EVERY library:
# the whole point of the bake — an open is a file read — was being thrown away
# about once a day, for edits that could not change a single baked byte.
#
# So the key is now three parts, and each part answers a different question:
#
#   1. THE FORMAT VERSION (kFormatVersion in import/meshbake.cpp, the `v%1`
#      term of MeshBake::producerId) — hand-bumped. It covers the DOCUMENT-side
#      layout and MEANING of what the bake serializes: the vertex layout, the
#      skeleton, the material fields and the colour space they are recorded in.
#      A change in document/assets/mesh.{cpp,h}, document/assets/skeleton.* or
#      core/geometry/trimesh.cpp that
#      really does move a baked byte is declared by bumping that constant —
#      which is exactly what v2, v4 and v5 already were.
#   2. THIS HASH, over the files that WRITE the bake and whose text change
#      means the produced bytes can change:
#        import/meshbake.cpp    — the builder AND the serializer: every byte of
#                                 the blob is written by this file, and the
#                                 aiScene walk that decides what goes in it.
#        import/meshbake.h      — the declarations the serializer walks
#                                 (MeshBake::Model, BakedNode): a field added
#                                 or removed here changes the written record
#                                 without meshbake.cpp having to change.
#        import/materialhelper.cpp — MeshBake::buildFromScene CALLS
#                                 MaterialHelper::extractMaterialData for every
#                                 material record it writes (spec-gloss →
#                                 metallic-roughness, texture-name resolution,
#                                 embedded-texture naming). Its numbers ARE
#                                 baked bytes.
#   3. A LINT, tests/hygiene/bake_key_guard.sh (ctest: source.bake_key_guard),
#      which fails when one of the document-side files that LEFT this hash is
#      touched without either bumping the format version or saying, in the
#      commit message, `bake-output: unchanged`. The version is a hand bump, so
#      it needs a gate that makes forgetting it loud.
#
# NOT HASHED, and why — each of these was in the old twelve:
#   import/importflags.{h,cpp} — the only thing in them that reaches a bake is
#       the VALUE of ImportFlags::Canonical, and producerId already hashes that
#       value NUMERICALLY (`flags%4`). Hashing the files adds nothing the exact
#       integer misses and would stale every library on a comment edit; the
#       headers are ~90% prose. (ClipNamesOnly reaches the CLIP bake the same
#       way — as its exact integer in MeshBake::clipFingerprintFor.)
#   import/materialhelper.h — declarations only: no inline bodies, no
#       constants. A behaviour change there cannot avoid editing the .cpp.
#   document/assets/mesh.{cpp,h}, document/assets/skeleton.{cpp,h},
#   core/geometry/trimesh.cpp — the version's job (part 1), guarded by the
#       lint (part 3). document/scenegraph/meshnode.cpp is in NEITHER half
#       (NOQT-DOCUMENT-1 stage 1 moved its import builders to
#       import/scenebuilder.cpp): it does not write a bake at all, it CONSUMES
#       one (MeshBake::buildFragment builds MeshNodes).
#
# The list is exported to the compiler as well, so the suite can prove that
# what this file hashes is what MeshBake::hashedSources() reports and that the
# C++ re-implementation of this algorithm agrees with CMake's output
# (tests/meshbake, section 6). ONE list, two consumers.
#   thirdparty/meshoptimizer/src/{meshoptimizer.h,simplifier.cpp} — ADDED by
#       ATOM stage 1 (2026-09-15). meshbake.cpp now calls meshopt_simplify* and
#       WRITES ITS OUTPUT into the bake, so the simplifier's text is as much a
#       producer of baked bytes as meshbake.cpp is: a submodule bump that
#       changes the algorithm changes every LOD level in every library, and
#       nothing else in the key could notice (the version constant describes the
#       LAYOUT, and the layout would not move). Two files, not the whole
#       library: `simplifier.cpp` IS the algorithm, and the header carries
#       MESHOPTIMIZER_VERSION plus every signature we call. They are vendored,
#       so they change only when someone deliberately moves the pin — exactly
#       when a re-bake is wanted.
#   import/atomdag/*.{h,cpp} and import/bakeshared.h — ADDED by ATOM-2 stage 1
#       (2026-10-22): the cluster DAG is our own builder now (clusterlod.h and its
#       patch stack were deleted) and every DAG byte is its output; bakeshared.h is
#       the pool and the nearest-surface grid every measurement reads. Of the
#       meshoptimizer library the DAG reads spatialorder.cpp (the Morton order of
#       the locality links) and clusterizer.cpp (meshopt_computeSphereBounds, the
#       spheres) besides the simplifier; indexgenerator.cpp is NOT here: its
#       position remap is an equality test with one answer.
#   import/scenebuilder.{h,cpp} — ADDED by NOQT-DOCUMENT-1 stage 1 (2026-11-22): the import side of the document moved
#       out of document/assets/mesh.{cpp,h} (watched) and document/scenegraph/meshnode.cpp into its own files: the
#       aiMesh -> Mesh build, the skeleton and clip extraction and MeshMaterialData's fields and defaults are what
#       MeshBake::buildFromScene writes, so they are producers of baked bytes like meshbake.cpp.
#       import/meshmaterial.{h,cpp} is DELIBERATELY NOT HASHED: materialFromMeshData READS a MeshMaterialData when a
#       fragment is built (the bake stores the record itself, meshbake.cpp writeMaterial), so it writes no baked byte
#       and an edit of the material conversion must not stale every library.
set(_mesh_bake_hashed_sources
    import/meshbake.cpp
    import/meshbake.h
    import/scenebuilder.cpp
    import/scenebuilder.h
    import/materialhelper.cpp
    thirdparty/meshoptimizer/src/meshoptimizer.h
    thirdparty/meshoptimizer/src/simplifier.cpp
    import/bakeshared.h
    import/atomdag/adjacency.h
    import/atomdag/adjacency.cpp
    import/atomdag/leaves.h
    import/atomdag/leaves.cpp
    import/atomdag/groups.h
    import/atomdag/groups.cpp
    import/atomdag/simplify.h
    import/atomdag/simplify.cpp
    import/atomdag/measure.h
    import/atomdag/measure.cpp
    import/atomdag/cards.h
    import/atomdag/cards.cpp
    import/atomdag/ladder.h
    import/atomdag/ladder.cpp
    import/atomdag/build.h
    import/atomdag/build.cpp
    thirdparty/meshoptimizer/src/clusterizer.cpp
    thirdparty/meshoptimizer/src/spatialorder.cpp
    # NOQT-DOCUMENT-1 stage 5: every .jmb ends with xxHash's XXH3 of its bytes (meshbake.cpp, inlined): another
    # release of the header is another checksum, so it re-bakes like the code that writes the blob.
    thirdparty/xxhash/xxhash.h)
# A CONFIGURE-TIME hash goes STALE (found by this lane's own suite, 2026-09-15):
# editing import/meshbake.cpp does not re-run CMake, so the compiled-in term
# kept describing the PREVIOUS contents of the file until something unrelated
# triggered a reconfigure — a build could write bakes under a key that does not
# name the code that wrote them. Three files can say "re-configure when I
# change" for nothing; the old twelve could not (every mesh.cpp edit would have
# re-run CMake as well as re-baked the library).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${_mesh_bake_hashed_sources})

set(_mesh_bake_blob "")
foreach(_s ${_mesh_bake_hashed_sources})
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_s}")
        message(FATAL_ERROR "mesh-bake key: ${_s} does not exist — fix the list "
                            "in irisgl/CMakeLists.txt (and tests/hygiene/bake_key_guard.sh)")
    endif()
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${_s}" _h)
    string(APPEND _mesh_bake_blob "${_h};")
endforeach()
string(SHA256 _mesh_bake_producer_id "${_mesh_bake_blob}")
# ...AND READABLE BY THE HOST's BUILD (TEST-STREAMLINE-1 3a item 5): the test harness keys the seeded library template on it
# (Studio's tests/CMakeLists.txt writes it to <build>/tests/bake-key.txt; tests/support/seed_home.sh)
set_property(GLOBAL PROPERTY JAH_MESH_BAKE_PRODUCER_ID "${_mesh_bake_producer_id}")
# '|' separated, not ';': a semicolon inside a compile definition is a CMake
# list separator and would become three defines.
string(REPLACE ";" "|" _mesh_bake_hashed_list "${_mesh_bake_hashed_sources}")

# The bake's own TUs at -O2 in Debug, and never contracting (see the meshoptimizer
# block above for both).
set_source_files_properties(import/meshbake.cpp import/atomdag/adjacency.cpp import/atomdag/leaves.cpp
    import/atomdag/groups.cpp import/atomdag/simplify.cpp import/atomdag/measure.cpp import/atomdag/ladder.cpp
    import/atomdag/cards.cpp import/atomdag/build.cpp
    PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>;${_jah_bake_fp}")
# THE PICKING INDEX (core/geometry/trianglebvh.cpp) keeps the same -O2 / never-contract rule: it builds in IrisCore
# since NOQT-CORE-1 stage 2, so its property is set there (core/CMakeLists.txt).
add_library(IrisGL SHARED ${SRCS} ${HEADERS} ${QRCS})

# useful to move away from include_directories() - https://stackoverflow.com/a/38158071/996468
target_include_directories(IrisGL PUBLIC
    "${PROJECT_SOURCE_DIR}/"
    "${PROJECT_SOURCE_DIR}/thirdparty/bullet3/src"
    "${PROJECT_SOURCE_DIR}/thirdparty/zip/src"
)

# assimp is PRIVATE (ENGINEERING_DEBT L4 part 3, 2026-09-10): no public IrisGL
# header includes it, and no consumer of libIrisGL links or includes it. The
# import-side TUs (import/*.cpp: the importer, the bake and import/scenebuilder.cpp,
# which builds document objects from a parse) are the only ones that see its headers; everything a consumer
# needs from a parse crosses as plain data (import/modelsceneinfo.h,
# import/clipfileinfo.h) or as the opaque import/scenesource.h. A translation
# unit outside this library that includes an assimp header fails to compile —
# that is the guard. (The build-dir include is assimp's generated config.h.)
target_include_directories(IrisGL PRIVATE
    "${PROJECT_BINARY_DIR}/thirdparty/assimp/include/"
    "${PROJECT_SOURCE_DIR}/thirdparty/assimp/include/"
)
# THE ONE NODE-ID SPACE (ENGINE-UPGRADE-U3 stage 3, F6): the document takes its node ids from the engine's Ogre-free
# Ids.h (reserveNodeId), the counter every Scene::createNode draws from too. PRIVATE, and Ids.h only.
target_include_directories(IrisGL PRIVATE "${PROJECT_SOURCE_DIR}/engine/include")

target_link_libraries (IrisGL PUBLIC zip Qt6::Core Qt6::Gui Qt6::Network Qt6::Concurrent)
target_link_libraries (IrisGL PUBLIC IrisCore)   # the Qt-free core (NOQT-CORE-1)
# The Qt-free document (NOQT-DOCUMENT-1 stage 6), and with it Bullet: Bullet's archives are linked into libIrisDocument
# ALONE (document/CMakeLists.txt) - a second link here would give libIrisGL its own copy of Bullet's state (btThreads.cpp's
# file-static thread counter) the first time the importer or the mirror named a Bullet symbol.
target_link_libraries (IrisGL PUBLIC IrisDocument)
target_compile_definitions(IrisGL PUBLIC BT_THREADSAFE=1)   # Bullet's multi-threaded build (above)
target_link_libraries (IrisGL PRIVATE assimp)
# meshoptimizer is PRIVATE for the same reason assimp is: the LOD chain it builds
# crosses to the engine as plain data (iris::Mesh::lodIndices), never as one of
# its types, and no public IrisGL header includes it. import/meshbake.cpp and the
# DAG builder's TUs (import/atomdag/*.cpp) are the only ones that do.
target_link_libraries (IrisGL PRIVATE meshoptimizer)
target_include_directories(IrisGL PRIVATE
    "${PROJECT_SOURCE_DIR}/thirdparty/meshoptimizer/src")

# NO OGRE. Since ENGINE-UPGRADE-U2 the document's scene graph is its own store
# (document/scenegraph/nodegraph.h) and the engine owns its own nodes, so this
# library links no engine and includes no Ogre header: a document builds with no
# Ogre::Root, on any thread. (SCENEGRAPH_SPEC D2 had linked Ogre-Next here.)
target_compile_options(IrisGL PUBLIC)
target_compile_definitions(IrisGL PRIVATE
    JAHSHAKA_MESH_BAKE_PRODUCER_ID="${_mesh_bake_producer_id}"
    JAHSHAKA_MESH_BAKE_HASHED_SOURCES="${_mesh_bake_hashed_list}")

# A6: these two warning classes are undefined behaviour, not style - keep them fixed.
if (NOT MSVC)
    target_compile_options(IrisGL PRIVATE -Werror=return-type -Werror=delete-incomplete)
endif()

# --- install (audit §5.4.8: IrisGL used to have no install story at all) ----
# Minimal but real: the shared document library plus its public headers, laid
# out exactly as the build consumes them (repo-root-relative includes).
include(GNUInstallDirs)
install(TARGETS IrisGL
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY core document import DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/irisgl
        FILES_MATCHING PATTERN "*.h")
install(FILES irisgl.h irisglfwd.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/irisgl)

# THE ENGINE (owner decision 2026-08-30: Studio = the app; IrisGL = document + engine). A library of its own, the document never
# links it; its binary dir is <build>/engine, the one the tools name. ALONE (WORKSPACE-CLEANUP 4B.6: `cmake -S irisgl`) irisgl
# resolves Ogre-Next itself; under Studio its root has, in the scope tests/ reads.
if(NOT _jah_has_parent)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/IncludeOgre.cmake)
endif()
add_subdirectory(engine ${CMAKE_BINARY_DIR}/engine)
if(_jah_has_parent)   # what the engine's configure found, for Studio's tests/
    set(JAHSHAKA_ENGINE_SOURCES "${JAHSHAKA_ENGINE_SOURCES}" PARENT_SCOPE)
    set(JAHSHAKA_ENGINE_SCRIPT_SOURCES "${JAHSHAKA_ENGINE_SCRIPT_SOURCES}" PARENT_SCOPE)
    set(JAH_RQ_GEN_DIR "${JAH_RQ_GEN_DIR}" PARENT_SCOPE)
    set(JAH_RAY_QUERY_OK "${JAH_RAY_QUERY_OK}" PARENT_SCOPE)
    set(OGRE_NEXT_VULKAN_RS_LIB "${OGRE_NEXT_VULKAN_RS_LIB}" PARENT_SCOPE)
    set(JAH_VR_OK "${JAH_VR_OK}" PARENT_SCOPE)
    set(JAH_OPENXR_LOADER "${JAH_OPENXR_LOADER}" PARENT_SCOPE)
    set(JAH_OPENXR_INCLUDE_DIR "${JAH_OPENXR_INCLUDE_DIR}" PARENT_SCOPE)
    set(JAHSHAKA_ENGINE_BUILD_ID_DIR "${JAHSHAKA_ENGINE_BUILD_ID_DIR}" PARENT_SCOPE)
    set(JAHSHAKA_OGRE_FORK_COMMIT "${JAHSHAKA_OGRE_FORK_COMMIT}" PARENT_SCOPE)
endif()

# jahlab — the engine-only harness (LAB-1, lab/CMakeLists.txt): the engine + irisgl, nothing of Studio's src/. It links
# JahshakaEngine and JahshakaScript by name (resolved at generate time); its binary dir is the one it always had.
add_subdirectory(lab ${CMAKE_BINARY_DIR}/lab)

# THE ENGINE SUITE is Studio's tests/ to add (one build, one ctest); alone, irisgl adds it here, and it BUILDS there: its rows
# run under the row harness, which is Studio's scripts/ (tests/cmake/rows.cmake), so no enable_testing() - ctest lists none.
if(NOT _jah_has_parent)
    add_subdirectory(tests ${CMAKE_BINARY_DIR}/tests/irisgl)
endif()
