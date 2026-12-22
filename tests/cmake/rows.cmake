# rows.cmake - THE REGISTRATION FAMILY (WORKSPACE-CLEANUP 4B.5; STEP-4B-DESIGN-4B.2 § 4.2): the one CMake file both suites
# include - the engine suite (irisgl/tests) and Studio's (its tests/CMakeLists.txt). It declares how a row is registered: its class,
# its card slots, its test tier, its warm home, its data, its sanitizer lane, its labels.
#
# Included FIRST by whichever suite is configured first; the functions are global, the variables are inherited by the
# directories below it. THE ROW HARNESS (the card's lock, the display guard, the warm-up) is Studio's scripts/: its directory is
# JAH_HARNESS_DIR, set by the includer before this file (D7); irisgl configured alone has none: the suite builds, no row is registered.
include_guard(GLOBAL)
# THE ONE ROOT (D1): every path of the engine suite is spelled from it or from CMAKE_CURRENT_*
get_filename_component(JAH_IRISGL_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT JAH_HARNESS_DIR)
    message(STATUS "irisgl/tests: no row harness (JAH_HARNESS_DIR): the engine suite builds, ctest lists no row")
endif()
set(JAH_GPU_EXCLUSIVE "${JAH_HARNESS_DIR}/gpu-exclusive.sh")
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# THE ASan ENGINE SUITES' OPTIONS, in one place (PHOTON_SPEC §7 R1).
#
# `protect_shadow_gap=0` is LOAD-BEARING and was MEASURED, not guessed. With the
# hardware ray-query tier enabled (fork d014b064f+b028638c1 (was 0038/0039)), `vkCreateDevice`
# returns VK_ERROR_INITIALIZATION_FAILED under AddressSanitizer on NVIDIA
# 595.84 — on the very GPU where the same call succeeds without ASan, and with
# no validation error: the driver simply refuses. The cause is not the tier but
# ASan's SHADOW GAP: the driver's ray-tracing library maps at fixed addresses
# that fall inside the range ASan protects, exactly as CUDA does (the documented
# CUDA-under-ASan workaround is the same option). Turning the gap protection off
# lets the device come up and every ASan engine suite passes WITH the tier live,
# which is what gives the ray TU its sanitizer coverage.
#
# The cost is a real but narrow loss of coverage: ASan no longer traps a wild
# pointer that happens to land in the shadow gap. Every other check is unchanged.
set(JAH_ASAN_ENGINE_OPTIONS "ASAN_OPTIONS=detect_leaks=0:protect_shadow_gap=0")

# THE SANITIZER LANES (deep audit 2026-09, area 3 finding 4: "no sanitizer has
# ever seen the app"). Two ctest LABELS, no duplicate test registrations and no
# second copy of any suite — `scripts/sanitize.sh <lsan|tsan>` supplies the
# sanitizer, the label says which suites the lane runs. A plain `ctest` is
# completely unaffected; neither lane is part of the default gate.
#
#   jah_lsan_lane(<test>...)   LeakSanitizer, over the ORDINARY Debug build.
#       No rebuild is involved: sanitize.sh LD_PRELOADs the standalone LSan
#       runtime, which intercepts malloc/free process-wide whether or not the
#       code was compiled with -fsanitize=address (CTest's ENVIRONMENT property
#       adds to the inherited environment rather than replacing it, so the
#       preload reaches every test process). The binaries under test are
#       therefore bit-identical to the ones the normal gate runs.
#       MEMBERSHIP RULE: the suites that never initialise Vulkan, and (eligible)
#       the app-spawning suites whose harness reads how the child ended
#       (tests/support/mcpharness.h quitAndReap: the preload reaches the child,
#       and a green row under this lane means the APP leaked nothing — LEAK-1).
#       The four ASan-built engine fixtures run with detect_leaks=0 and stay
#       out. The app's third-party floor (the NVIDIA driver, Qt's xcb event
#       queue, fontconfig) is named in scripts/lsan.supp, each with its reason.
#
#   jah_tsan_lane(<test>...)   ThreadSanitizer, in its OWN build directory
#       (TSan cannot combine with ASan and instruments every TU):
#       scripts/sanitize.sh tsan (build-tsan-clang, clang required). MEMBERSHIP RULE: the suites
#       whose subject is an async contract — a runner, a heartbeat, a watchdog,
#       a shutdown order.
#
#   The LEAK lane has NO quarantine (LEAK-1, 2026-10-19): the five blockers it
#   held — the material's rows, the light's shadow map, the session asset
#   registry, the materials module's library / graph / undo nodes, the
#   keyframes — and the app's own exit-time allocations each have one owner,
#   and every row it held is in jah_lsan_lane. A row that leaks under the lane
#   is a red: an owner is found for the allocation (a parent, a smart pointer,
#   a destructor), or — a third party's own, never ours — its library frame and
#   reason go in scripts/lsan.supp.
function(jah_lsan_lane)
    foreach(_t IN LISTS ARGV)
        set_property(TEST ${_t} APPEND PROPERTY LABELS lsan)
    endforeach()
endfunction()

function(jah_tsan_lane)
    foreach(_t IN LISTS ARGV)
        set_property(TEST ${_t} APPEND PROPERTY LABELS tsan)
    endforeach()
endfunction()
#   jah_tsan_render(<test>...)   THE RENDER THREAD'S TSan ARM (ENGINE-UPGRADE-U3 decision 47): label tsan-render, run by
#   hand (JAH_TSAN_LABEL=tsan-render scripts/sanitize.sh tsan) — green = zero reports. Never the shipped lane.
function(jah_tsan_render)   # called in the directory that registers the row (a TEST property is per directory)
    foreach(_t IN LISTS ARGV)
        set_property(TEST ${_t} APPEND PROPERTY LABELS tsan-render)
    endforeach()
endfunction()

#   jah_tsan_blocked(<test>...)   the race lane's quarantine: a suite eligible
#       for the TSan lane that cannot run under it today, for a reason that is
#       not the suite's fault; label `tsan-blocked`, one command away
#       (`ctest -L '^tsan-blocked$'`), named at the end of every sanitize.sh tsan
#       run, and each call says WHAT blocks it. As of 2026-09-04 it holds every suite that drives the
#       REAL Jahshaka binary, for a reason that is not ours: GCC 15's libtsan
#       aborts the app during startup with
#           ThreadSanitizer: CHECK failed: sanitizer_thread_registry.cpp:186
#           "((live_.try_emplace(user_id, tid).second)) != (0)"
#       from the pthread_create interceptor under QThreadPool::start, reached
#       from QImage::convertToFormat_helper while ProjectManager's setupUi loads
#       a pixmap (src/ui/pages/projectmanager.cpp:71). It is TSan's own thread
#       registry rejecting a recycled pthread_t, it happens before the app ever
#       reaches its event loop, and nothing in our code can work around it.
#       MEASURED WITH CLANG 2026-10-16 (ENGINE-UPGRADE-U3 decision 49: clang 21's own libtsan, build-tsan with
#       CMAKE_CXX_COMPILER=clang++, lavapipe): the app BOOTS — and after ~14 minutes of its first boot the same
#       registry CHECK fires from the same interceptor (QThreadPool::start under QPixmap::scaled for a QLabel icon):
#       the recycled pthread_t is Qt's, uninstrumented, and both runtimes reject it. host.sync_getters and
#       host.error_door (archived: archive/tests/host) stay quarantined; the render thread's proofs run as ENGINE FIXTURES under TSan (label
#       tsan-render: frame.record_determinism, engine.message_order, frame.drag_latency, frame.interpolation,
#       view.window_on_render_thread, engine.error_door, frame.monitor_pop).
#       MEASURED AGAIN 2026-10-11 (RUNNER-A7A, every row run once in build-tsan with lavapipe): the registry CHECK
#       now fires in 4 of the 27 rows only; the app boots in the rest, and every boot reports a race in OUR
#       engine's LOD update (irisgl/engine/src/OgreMesh.cpp lodUpdateImpl on the updateAllLodsThread workers), and
#       none finishes inside its harness's boot wait or its TIMEOUT under TSan. Registered: TSAN-LOD-UPDATE-RACE,
#       TSAN-GCC15-THREAD-REGISTRY, TSAN-BOOT-TOO-SLOW (the registry file testing/defects.json went with TESTING-SIMPLE;
#       the ids are the ledger's); each call below names its ids.
#       TSAN-LOD-UPDATE-RACE FIXED 2026-10-12 (LOD-RACE-1): the race was lodSet writing the object memory
#       manager's shared padding dummy from two workers; the fork's lodSet skips padding slots (row
#       lod.padding_untouched), the race line is gone from open.frames under TSan, and the calls below name
#       the blockers that remain.
function(jah_tsan_blocked)
    foreach(_t IN LISTS ARGV)
        set_property(TEST ${_t} APPEND PROPERTY LABELS tsan-blocked)
    endforeach()
endfunction()

# THE DOCUMENT GRAPH'S ENGINE (SPECS/SCENEGRAPH_SPEC.md D2 / §3b v2).
#
# Since the scene-graph swap, an iris:: document node IS an Ogre scene node, so
# a suite that builds a document needs an ENGINE — even when it renders nothing.
# That engine is HEADLESS: RenderSystem_NULL, no display, no driver, no window
# (irisgl/tests/support/documentgraph.h). It was a surfaceless VULKAN engine for one
# release — the v1 interim, which made every document suite need a reachable X
# server and a GPU; jah_no_display() below is the proof that it no longer does.
#
# What it takes: link JahshakaEngine, know where the plugins and Hlms media are,
# find Ogre's shared libraries at run time, and wait for the media staging.
# irisgl/tests/support/documentgraph.h is the one line each suite's main() adds.
function(jah_document_graph _t)
    target_compile_definitions(${_t} PRIVATE
        JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
        JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
    target_link_libraries(${_t} PRIVATE JahshakaEngine)
    set_target_properties(${_t} PROPERTIES
        BUILD_RPATH "${OGRE_NEXT_PREFIX}/lib" INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
    add_dependencies(${_t} JahshakaEngineMedia)
endfunction()

# THE CARD'S SLOTS (TESTING-SIMPLE): the boot declaration and the width per class (irisgl/tests/cmake/test_boot.cmake), the
# resource spec ctest schedules the GPU rows on (irisgl/tests/cmake/vram_rows.cmake). No admission wraps a row: one ctest at a
# time holds the card (scripts/gpu-exclusive.sh), and inside it ctest keeps each class to its width.
include(${CMAKE_CURRENT_LIST_DIR}/test_boot.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/vram_rows.cmake)
jah_vram_resource_spec()
# THE DISPLAY GUARD (DEV_ERRORS 37 + 38): every test executable links it - the walk after the subdirectories of Studio's tests/.
include(${CMAKE_CURRENT_LIST_DIR}/display_guard.cmake)
jah_display_guard_library()

# THE BOOT DECLARATION ON THE ROW (TEST-NEEDS-1): JAHSHAKA_TEST_TIER / JAHSHAKA_TEST_NEEDS as
# `set:` ENVIRONMENT_MODIFICATION entries, appended at the end of the row's directory (after the
# site's own set_tests_properties, which would replace a list set now) — ctest's listing then
# shows exactly what the process boots, and source.row_declares_needs reads it there.
function(_jah_test_boot_register _row _tier _why _window)
    jah_test_boot_env(_env "${_tier}" ${ARGN})
    # TEST_WINDOW — the process boots its window at 1280x720 (services/testtier.h). Its OWN
    # declaration (TEST-NEEDS-1 fix round F6): a tier never implies it, so a row that gained a
    # tier keeps the screen-sized window its bars were measured at. The rows TEST-TIER-1 measured
    # at Low with the small window carry it.
    if(_window)
        list(APPEND _env "JAHSHAKA_TEST_WINDOW=set:1280x720")
    else()
        list(APPEND _env "JAHSHAKA_TEST_WINDOW=unset:")
    endif()
    # NEEDS_WHY "<claim>" — the one way a row that READS THE PICTURE declares NONE: its claim is
    # the picture with every switchable feature off (a "GI off" claim). Only beside NONE; the
    # lint (source.row_declares_needs) refuses NONE on a picture row without it, and records it.
    if(_why)
        if(NOT "NONE" IN_LIST ARGN)
            message(FATAL_ERROR "${_row}: NEEDS_WHY stands only beside NEEDS NONE")
        endif()
        list(APPEND _env "JAHSHAKA_TEST_NEEDS_WHY=set:${_why}")
    endif()
    set_property(GLOBAL PROPERTY JAH_TEST_BOOT_${_row} "${_env}")
    cmake_language(EVAL CODE "cmake_language(DEFER CALL _jah_test_boot_apply [[${_row}]])")
    # THE ROWS' BOOT SETS, for the warm-up (HARNESS-1): <tier>|<needs>, written at the end of Studio's tests/CMakeLists.txt to
    # <build>/tests/test-boot-sets.txt; scripts/warm-app-cache.sh's app-off boot boots the app once at each
    if(NOT _tier STREQUAL "document")
        list(GET _env 1 _needs)
        string(REPLACE "JAHSHAKA_TEST_NEEDS=set:" "" _needs "${_needs}")
        set_property(GLOBAL APPEND PROPERTY JAH_TEST_BOOT_SETS "${_tier}|${_needs}")
    endif()
endfunction()
function(_jah_test_boot_apply _row)
    get_property(_env GLOBAL PROPERTY JAH_TEST_BOOT_${_row})
    set_property(TEST ${_row} APPEND PROPERTY ENVIRONMENT_MODIFICATION ${_env})
endfunction()
# A row that starts the APP declares TIER + NEEDS: every CLASS app row (the app, or a harness that
# spawns it), and a CLASS vr row whose command names the app target (a VR engine suite such as
# vr.session (archived: archive/tests/vr) is an engine binary in the vr class). Every other row declares neither: an engine
# binary sets its GI in C++, and the selftest route binds no editor scene.
function(_jah_test_boot_declared _who _class _tier _cmd _out)
    set(_needs ${ARGN})
    set(_runs_app FALSE)
    if(_class STREQUAL "vr")
        foreach(_w IN LISTS _cmd)
            if(_w STREQUAL "${CMAKE_PROJECT_NAME}" OR _w MATCHES "TARGET_FILE:${CMAKE_PROJECT_NAME}>")
                set(_runs_app TRUE)
            endif()
        endforeach()
    endif()
    if(_class STREQUAL "app" OR _runs_app)
        jah_test_boot_check("${_who}" "${_tier}" ${_needs})
        set(${_out} TRUE PARENT_SCOPE)
    else()
        if(_tier OR _needs)
            message(FATAL_ERROR "${_who}: this row starts no app (CLASS ${_class}) and takes no "
                                "TIER/NEEDS — only a row that starts the app declares what it boots")
        endif()
        set(${_out} FALSE PARENT_SCOPE)
    endif()
endfunction()

# THE MEASURE LABEL (TESTING-SIMPLE): every measuring row carries the label `measure`, appended at the end of its directory
# (after the site's own set_tests_properties(... LABELS ...), which replaces the list) — it runs at the sprint's ship only
# (sprint.sh ship), alone on the card, and is never served or selected for a spec.
function(_jah_measure_label _row)
    get_test_property(${_row} LABELS _l)
    if(NOT _l)
        set(_l "")
    endif()
    list(APPEND _l measure)
    list(REMOVE_DUPLICATES _l)
    set_tests_properties(${_row} PROPERTIES LABELS "${_l}")
endfunction()
# THE DATA EDGES (RUNNER-A2B; scripts/gate_graph.py data_set): every row's JAH_DATA test property names the data sets it
# reads beside its executable — `engine-media` (irisgl/engine/media: what every RENDERING row resolves from beside its
# binary), `library-template` (app/content + app/templates: what an APP row's library starts from), `samples` (scenes/)
# or `samples/<name>` (one sample), `fixtures/<tests dir>` (tests/<dir>/fixtures), or `NONE` (a row that reads nothing).
# Declared ONCE per family: the row macros by CLASS (_jah_data: rendering classes -> engine-media; app/vr/headless ->
# library-template), their `DATA` clause for what a row adds, and jah_data_pass (Studio's tests/CMakeLists.txt) by directory.
# A row that names no data file and declares nothing has UNKNOWN data: the runner never serves its green (rule 2).
function(_jah_data _row _class)
    set(_d ${ARGN})
    if(_class MATCHES "^(app|selftest|engine|vr)$")
        list(APPEND _d engine-media)
    endif()
    if(_class MATCHES "^(app|vr|headless)$")
        list(APPEND _d library-template)
    endif()
    if(_d)
        list(REMOVE_DUPLICATES _d)
        set_property(TEST ${_row} APPEND PROPERTY JAH_DATA ${_d})
    endif()
endfunction()

# jah_gpu_row(<row> CLASS app|selftest|engine|vr [TIER <tier> NEEDS <features…>|NONE [NEEDS_WHY "<claim>"] [TEST_WINDOW]] [TOKENS <k>]
#             [FRAMES <n>] [SHIP] COMMAND <exe-or-target> [args...] [WORKING_DIRECTORY <dir>] [DATA <sets…>])
# SHIP (TEST-CUT-1): the row is one of THE SHIP SET (jah_ship_row below).
# FRAMES <n> (TESTING-SPEED-A item 7; SPECS/TESTING_SPEED_SPEC.md §2 A8): THE FRAMES THE ROW RENDERS, stated — the test
# property JAHSHAKA_TEST_FRAMES (a row declared by add_test / jah_gpu_exclusive_test sets the same property with
# set_tests_properties). source.testing_rules reads the PROPERTY (ctest --show-only=json-v1) and reds a kept GPU row
# without it beyond tests/hygiene/frames_pending.txt (the ratchet Part B empties); a row renders seconds, never minutes.
# CLASS app|vr REQUIRES TIER + NEEDS (irisgl/tests/cmake/test_boot.cmake): the row's process boots that
# World Mode with only the named features on.
# add_test() on the card's slots — the ONE way a row that boots Vulkan is registered (source.gpu_rows_closure fails a
# Vulkan row that is not): its class (JAH_CLASS) and its slots (RESOURCE_GROUPS, irisgl/tests/cmake/vram_rows.cmake). A TARGET
# name as the first COMMAND word becomes $<TARGET_FILE:...>. A pool is registered by jah_add_pool.
# CLASS engine BOOTS WARM (ENGINE-UPGRADE-1 stage 1, BOOT; DOCS/PROCESS.md: "every engine fixture boots on the shared warm
# shader cache"): the row runs as `fresh_home.sh --warm --cache engine <this dir's build>/homes/<row> -- env
# JAHSHAKA_SHADER_CACHE_DIR=<home>/.local/share/Jahshaka/shadercache JAH_TEXTURE_CACHE=0 <exe> …` — the fixtures' one
# shared cache (<build>/tests/.shadercache-engine, keyed apart from the app rows' .shadercache: measured, the app rows'
# union reached 268 MB = the engine's 256 MB cap and its replay cost a fixture 0.4-0.8 s a boot) hard-linked in, a green
# run that grew it promoted, the home wiped after (a red one moved to the evidence); the fixture helper's hook (irisgl/tests/support/enginetesthelpers.h applyHarnessDefaults) copies the
# variable into the config, and a fixture that states its own cache (shaderCacheDir / shaderCacheOff) still wins. The
# texture sidecar is OFF on engine rows (its key is a file's path; a shared one could serve a stale channel count). The
# variables ride the COMMAND, never ENVIRONMENT: a later set_tests_properties(… ENVIRONMENT …) replaces that property.
# COLD "<why>" — a row whose SUBJECT is the cold compile (a count of compiles a warm cache would hide, the cache itself):
# no wrapper, no cache, the reason stated where the row is.
# WARM_HOME <home> — the row is a WARM fixture's consumer (jah_fresh_home_fixture(... <home> WARM)): it runs as
# `${JAH_WARM_CONSUMER} <home> -- <exe> …`, and its green run promotes what it compiled (HARNESS-1; R14).
# NO_PROMOTE "<why>" (with WARM_HOME) - the row's SUBJECT is a compile of permutations no other row draws: its fixture
# still seeds the home warm, but the row runs bare (no --promote) and carries JAHSHAKA_NO_PROMOTE <why>, which R14 reads;
# a promoted run would put its permutations in the shared cache and the next run would request none (app.build_progress).
# _jah_cold_row(<row> <exe> <working dir or ""> [args...]) - A COLD ROW's COMMAND, FOR THE WARM-UP (URGENT #119 + #122,
# HARNESS-4). A row declared COLD makes its own cache, so nothing the warm-up warms reaches it:
#   - a CLASS engine row boots on no shared engine cache, so every pipeline it creates - the ray tier's included, ~2 min
#     of NVIDIA's compiler for rq_reflect alone - is the driver's, served only from the driver's disk cache, keyed PER
#     EXECUTABLE (#119: frame.streaming_picture and frame.monitor_pop, 2 s of test then ~4 min in the teardown's wait on
#     the ahead reflect build, killed at the cap and red at every run). A row on the shared cache needs none of this:
#     measured, rtreflect.sphere_glint on an EMPTY driver cache built all 13 ray pipelines through the shared
#     VkPipelineCache in 1.04 s and passed in 1.34 s;
#   - a CLASS app row keeps a cache of its own keyed on the shaders (#122: shader.async_after_open.seed's startup seed,
#     stamped with its tree key - a boot of the epic World Mode that compiles the whole startup set, 64 s cold, and the
#     seed MUST be its own boot's: the row's law is that the open's tier change to low compiles in the background, and
#     the shared app cache holds tier low).
# The warm-up's cold-on boot runs each command listed here once, UNCAPPED, the driver's cache on, with the row's test
# tier (scripts/warm-app-cache.sh): the seed row makes its seed there and finds it fresh in the run (0.03 s). The list
# is <build>/tests/test-cold-rows.txt, one row a line: <row> TAB <working dir> TAB <env: VAR=value, or -VAR to unset,
# joined by the unit separator 0x1F> TAB <exe> [TAB <arg>]... - written at generate time from the registrations (never a hand list).
function(_jah_cold_row _row _exe _wd)
    if(NOT _wd)
        set(_wd "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    string(ASCII 31 _us)
    get_property(_boot GLOBAL PROPERTY JAH_TEST_BOOT_${_row})   # the row's test tier (_jah_test_boot_register), if any
    set(_env "")
    foreach(_e IN LISTS _boot)
        string(REGEX REPLACE "^([A-Za-z_0-9]+)=unset:.*$" "-\\1" _e "${_e}")   # unset -> -VAR
        string(REGEX REPLACE "^([A-Za-z_0-9]+)=set:" "\\1=" _e "${_e}")
        if(_env)
            string(APPEND _env "${_us}")
        endif()
        string(APPEND _env "${_e}")
    endforeach()
    set(_line "${_row}\t${_wd}\t${_env}\t${_exe}")
    foreach(_a IN LISTS ARGN)
        string(APPEND _line "\t${_a}")
    endforeach()
    set_property(GLOBAL APPEND PROPERTY JAH_COLD_ROWS "${_line}")
endfunction()
# _jah_cold_driver_cache(<exe name> <class> <out var>) - A COLD ENGINE ROW's PRIVATE DRIVER CACHE, ONE PER EXECUTABLE (REDS-C5,
# the lead's rulings 2026-12-03): <out> = `env __GL_SHADER_DISK_CACHE_PATH=<build>/tests/driver-cache/<exe name>
# __GL_SHADER_DISK_CACHE_SIZE=8589934592` (the driver appends GLCache/; the cap gpu-exclusive.sh sets), the words the row's
# command AND its cold-rows line start with; empty for any other row. The box's SHARED cache (~/.cache/nvidia/GLCache,
# gpu-exclusive.sh's default) is no home for a prime: every process outside a hold writes it at the driver's default 1 GiB cap
# and EVICTS other exes' files (measured: a run with the variable unset took a copy of the box cache from 1,078,146,132 to
# 1,020,011,693 B, six files of other exes removed - spikes/reds-c5/repro-route-landing/), while the row's cold stamp still said
# primed: after the box's reboot of 2026-12-01 the session's trim took test_gi_card_build_late's file and
# gi.route_landing.{gather,capture,order} were red at a "warm" cache. ONE directory per executable, not per row: the driver
# keys its file on the exe's name, so the rows of one exe share what one prime compiled (the reflection's ~74-s cold build
# paid once, not once per row: per row, 19 of the 31 primes took 743 s). The warm-up publishes the directory into the box's
# state and a tree takes it back (scripts/warm-app-cache.sh row_state: a *CACHE*PATH* value under the build).
function(_jah_cold_driver_cache _exename _class _out)
    set(${_out} "" PARENT_SCOPE)
    if(_class STREQUAL "engine")
        set(_dc "${CMAKE_BINARY_DIR}/tests/driver-cache/${_exename}")
        file(MAKE_DIRECTORY "${_dc}")
        set(${_out} env "__GL_SHADER_DISK_CACHE_PATH=${_dc}" __GL_SHADER_DISK_CACHE_SIZE=8589934592 PARENT_SCOPE)
    endif()
endfunction()

# THE ON-DEMAND TARGETS (ENGINE-HEADERS-1 stage 0): the engine's sanitizer twin (JahshakaEngineAsan) and every `*_asan`
# executable that links it are OUT OF THE DEFAULT BUILD - they were 53 of the 376 objects one edit of Types.h recompiled (the
# ground read, spikes/engine-headers/GROUND.md § 4), and their rows run only at a feature's end and in LONG (CODING_RULES § 5;
# skeletal.share_asan, a code row, when a diff reaches it). NO ROW IS LOST: every row stays registered and selected as before;
# `jah_on_demand(<exe>)` makes <exe> EXCLUDE_FROM_ALL; a row of <exe> (jah_gpu_row, or `_jah_on_demand_run` at an add_test
# site) runs through irisgl/tests/support/on_demand.sh - an unbuilt binary, or one the build's stamp does not claim at its state
# (BUILT_FROM's `targets=`, cmake/BuiltFrom.cmake), is a FAILED row by name, never a skip - and carries the property
# JAH_BUILD_TARGETS <exe>, which the lead tools build before they run it (spec.sh test, --code, sprint.sh ship: a `--target`
# pass, then the stamp naming it). source.on_demand_rows holds every row whose binary is outside the default build to it.
set(JAH_ON_DEMAND_SH "${JAH_IRISGL_DIR}/tests/support/on_demand.sh")
function(jah_on_demand _exe)
    set_target_properties(${_exe} PROPERTIES EXCLUDE_FROM_ALL TRUE JAH_ON_DEMAND ${_exe})
endfunction()
# jah_builds(<target>... | none | all  ROWS <row>...): WHAT A SCRIPT ROW NEEDS BUILT (ENGINE-HEADERS-1 stage 0, build by reach;
# CODING_RULES § 4 "WHICH BUILD"). `spec.sh test --code` builds only the targets of the rows it runs (scripts/row_targets.py):
# a row's command's artefacts (its executable, a binary it is handed) plus this property, JAH_BUILD_TARGETS. A row whose command
# is a SCRIPT (python3, sh, bash) says here what its script runs or reads of the build beyond its command line: CMake target
# names, `none` (sources, toys, ctest's listing, configure outputs: nothing the build makes), or `all` (it reads every binary
# of the default build). An undeclared code row is red at source.on_demand_rows (and costs its call the whole build).
function(jah_builds)
    cmake_parse_arguments(B "" "" "ROWS" ${ARGN})
    if(NOT B_UNPARSED_ARGUMENTS OR NOT B_ROWS)
        message(FATAL_ERROR "jah_builds(<target>... | none | all ROWS <row>...): both are required")
    endif()
    foreach(_r IN LISTS B_ROWS)
        if(NOT TEST ${_r})
            message(FATAL_ERROR "jah_builds: ${_r} is no row of ${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
        set_property(TEST ${_r} PROPERTY JAH_BUILD_TARGETS ${B_UNPARSED_ARGUMENTS})
    endforeach()
endfunction()
# _jah_on_demand_run(<exe target> <out var>): the command words that run <exe> - through on_demand.sh when it is built on demand
# (its target named), else the bare $<TARGET_FILE:...>; <out var>_TARGET is the on-demand target ("" when none).
function(_jah_on_demand_run _exe _out)
    get_target_property(_od ${_exe} JAH_ON_DEMAND)
    if(_od)
        set(${_out} sh "${JAH_ON_DEMAND_SH}" "${CMAKE_BINARY_DIR}" ${_od} "$<TARGET_FILE:${_exe}>" PARENT_SCOPE)
        set(${_out}_TARGET ${_od} PARENT_SCOPE)
    else()
        set(${_out} "$<TARGET_FILE:${_exe}>" PARENT_SCOPE)
        set(${_out}_TARGET "" PARENT_SCOPE)
    endif()
endfunction()

function(jah_gpu_row _row)
    cmake_parse_arguments(G "TEST_WINDOW;SHIP" "CLASS;TIER;TOKENS;WORKING_DIRECTORY;NEEDS_WHY;FRAMES;COLD;WARM_HOME;NO_PROMOTE" "NEEDS;COMMAND;DATA;VERDICTS" ${ARGN})
    if(NOT G_CLASS OR NOT G_COMMAND)
        message(FATAL_ERROR "jah_gpu_row(${_row}): CLASS and COMMAND are required")
    endif()
    if(("NO_PROMOTE" IN_LIST ARGN AND NOT G_NO_PROMOTE) OR (G_NO_PROMOTE AND NOT G_WARM_HOME))
        message(FATAL_ERROR "jah_gpu_row(${_row}): NO_PROMOTE \"<why>\" goes with WARM_HOME, its reason stated")
    endif()
    if(G_WARM_HOME AND G_CLASS STREQUAL "engine")
        message(FATAL_ERROR "jah_gpu_row(${_row}): WARM_HOME is a WARM fixture's consumer; an engine row promotes in-row")
    endif()
    if(DEFINED G_FRAMES AND NOT G_FRAMES MATCHES "^[0-9]+$")
        message(FATAL_ERROR "jah_gpu_row(${_row}): FRAMES '${G_FRAMES}' is not a whole number of frames")
    endif()
    if(G_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "jah_gpu_row(${_row}): unexpected arguments '${G_UNPARSED_ARGUMENTS}'")
    endif()
    _jah_test_boot_declared("jah_gpu_row(${_row})" "${G_CLASS}" "${G_TIER}" "${G_COMMAND}" _declared ${G_NEEDS})
    jah_card_slots(${G_CLASS} _k TIER "${G_TIER}" NEEDS ${G_NEEDS})
    if(G_TOKENS AND G_CLASS STREQUAL "app")
        message(FATAL_ERROR "jah_gpu_row(${_row}): an app row's slots are its class's (irisgl/tests/cmake/test_boot.cmake)")
    endif()
    # TOKENS makes a row HEAVIER than its class, never lighter (urgent #44: every GPU class takes all the slots, so a
    # row's TOKENS below that would let it overlap the others)
    if(G_TOKENS AND G_TOKENS GREATER _k)
        set(_k ${G_TOKENS})
    endif()
    if(_k EQUAL 0)
        message(FATAL_ERROR "jah_gpu_row(${_row}): CLASS none — a row that boots no Vulkan is a plain "
                            "add_test() with jah_no_display()")
    endif()
    list(POP_FRONT G_COMMAND _exe)
    get_filename_component(_exename "${_exe}" NAME)   # (a cold engine row's driver cache is its exe's)
    set(_run_TARGET "")
    if(TARGET ${_exe})
        _jah_on_demand_run(${_exe} _run)
        set(_exe "$<TARGET_FILE:${_exe}>")
    else()
        set(_run "${_exe}")
    endif()
    set(_wd)
    if(G_WORKING_DIRECTORY)
        set(_wd WORKING_DIRECTORY "${G_WORKING_DIRECTORY}")
    endif()
    if(DEFINED G_COLD AND NOT G_CLASS MATCHES "^(engine|app)$")
        message(FATAL_ERROR "jah_gpu_row(${_row}): COLD declares an engine row cold, or an app row that keeps its own cache")
    endif()
    if("COLD" IN_LIST ARGN AND NOT G_COLD)
        message(FATAL_ERROR "jah_gpu_row(${_row}): COLD needs its reason (COLD \"<why the row must compile cold>\")")
    endif()
    if(G_CLASS STREQUAL "engine" AND NOT G_COLD)
        set(_home "${CMAKE_CURRENT_BINARY_DIR}/homes/${_row}")
        add_test(NAME ${_row} COMMAND sh "${JAH_FRESH_HOME}" --warm --cache engine "${_home}" --
                 env "JAHSHAKA_SHADER_CACHE_DIR=${_home}/.local/share/Jahshaka/shadercache" JAH_TEXTURE_CACHE=0
                 ${_run} ${G_COMMAND} ${_wd})
    elseif(G_COLD AND G_CLASS STREQUAL "engine")
        _jah_cold_driver_cache(${_exename} ${G_CLASS} _dcenv)
        add_test(NAME ${_row} COMMAND ${_dcenv} ${_run} ${G_COMMAND} ${_wd})
    elseif(G_NO_PROMOTE)
        add_test(NAME ${_row} COMMAND ${_run} ${G_COMMAND} ${_wd})
        set_property(TEST ${_row} PROPERTY JAHSHAKA_NO_PROMOTE "${G_NO_PROMOTE}")
    elseif(G_WARM_HOME)
        add_test(NAME ${_row} COMMAND ${JAH_WARM_CONSUMER} "${G_WARM_HOME}" -- ${_run} ${G_COMMAND} ${_wd})
    else()
        add_test(NAME ${_row} COMMAND ${_run} ${G_COMMAND} ${_wd})
    endif()
    if(_run_TARGET)
        set_property(TEST ${_row} PROPERTY JAH_BUILD_TARGETS ${_run_TARGET})
    endif()
    if(DEFINED G_FRAMES)
        set_property(TEST ${_row} PROPERTY JAHSHAKA_TEST_FRAMES ${G_FRAMES})
    endif()
    # A SESSION (TEST-COST-1 B2, tests/support/session.sh): VERDICTS <v>... declares its proofs in their order, each reported
    # as `<row>.<v>` (the old split row's name, call 8) - JAH_VERDICTS for the run log (scripts/gate_runlog.py: a declared
    # verdict never printed is recorded NOTRUN), JAH_SESSION_VERDICTS for the script (a declared verdict it never reached fails)
    if("VERDICTS" IN_LIST ARGN AND NOT G_VERDICTS)
        message(FATAL_ERROR "jah_gpu_row(${_row}): VERDICTS names the session's verdicts")
    endif()
    if(G_VERDICTS)
        set_property(TEST ${_row} PROPERTY JAH_VERDICTS ${G_VERDICTS})
        list(JOIN G_VERDICTS "," _vj)
        set_property(TEST ${_row} APPEND PROPERTY ENVIRONMENT "JAH_SESSION_VERDICTS=${_vj}")
    endif()
    _jah_data(${_row} ${G_CLASS} ${G_DATA})
    _jah_vram_register(${_row} ${G_CLASS} ${_k})
    if(_declared)
        _jah_test_boot_register(${_row} "${G_TIER}" "${G_NEEDS_WHY}" "${G_TEST_WINDOW}" ${G_NEEDS})
    endif()
    if(G_COLD)   # after the test tier is registered: the cold list carries it (an engine row: its own driver cache first)
        _jah_cold_driver_cache(${_exename} ${G_CLASS} _dcenv)
        if(_dcenv)
            list(POP_FRONT _dcenv _dcexe)
            _jah_cold_row(${_row} ${_dcexe} "${G_WORKING_DIRECTORY}" ${_dcenv} "${_exe}" ${G_COMMAND})
        else()
            _jah_cold_row(${_row} "${_exe}" "${G_WORKING_DIRECTORY}" ${G_COMMAND})
        endif()
    endif()
    if(G_SHIP)
        jah_ship_row(${_row})
    endif()
endfunction()

# jah_gpu_exclusive_test(NAME <suite> CLASS <class> [TIER <tier> NEEDS <features…>|NONE] RUN_TIMEOUT <s> [SHIP]
#                        COMMAND <exe-or-target> [args...] [WORKING_DIRECTORY <dir>])
# add_test() through the card's lock (scripts/gpu-exclusive.sh) on ALL the card's slots, labelled `measure`, whatever
# the row's class (JAH_CLASS keeps it). `set_tests_properties` cannot change a registered COMMAND, so the wrapper is
# applied at registration: a TARGET name as the first COMMAND word becomes $<TARGET_FILE:...> (it
# is an argument of the wrapper now, and add_test resolves target names only in the command
# position). A name outside JAH_GPU_EXCLUSIVE_SUITES is a configure error.
function(jah_gpu_exclusive_test)
    cmake_parse_arguments(G "TEST_WINDOW;SHIP" "NAME;CLASS;TIER;RUN_TIMEOUT;WORKING_DIRECTORY;NEEDS_WHY;COLD;WARM_HOME" "NEEDS;COMMAND;DATA" ${ARGN})
    if(NOT G_NAME IN_LIST JAH_GPU_EXCLUSIVE_SUITES)
        message(FATAL_ERROR "jah_gpu_exclusive_test(${G_NAME}): not in JAH_GPU_EXCLUSIVE_SUITES "
                            "(tests/CMakeLists.txt) — the measuring list changes by a verdict only")
    endif()
    if(NOT G_RUN_TIMEOUT OR NOT G_COMMAND OR NOT G_CLASS)
        message(FATAL_ERROR "jah_gpu_exclusive_test(${G_NAME}): CLASS, RUN_TIMEOUT and COMMAND are required")
    endif()
    # EVERY TEST IS CAPPED AT 60 s (the owner's law, 2026-10-20; URGENT #48): a longer row is rebuilt to the fewest frames
    # its law needs or archived, never registered (source.timeout_cap guards the registered set)
    if(G_RUN_TIMEOUT GREATER 60)
        message(FATAL_ERROR "jah_gpu_exclusive_test(${G_NAME}): RUN_TIMEOUT ${G_RUN_TIMEOUT} is over the 60 s cap")
    endif()
    if(G_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "jah_gpu_exclusive_test(${G_NAME}): unexpected arguments '${G_UNPARSED_ARGUMENTS}' "
                            "(a measuring row takes ALL the card's slots: there is no TOKENS)")
    endif()
    _jah_test_boot_declared("jah_gpu_exclusive_test(${G_NAME})" "${G_CLASS}" "${G_TIER}" "${G_COMMAND}" _declared ${G_NEEDS})
    jah_card_slots(${G_CLASS} _k TIER "${G_TIER}" NEEDS ${G_NEEDS})   # validates the class; the row takes ALL slots
    list(POP_FRONT G_COMMAND _exe)
    get_filename_component(_exename "${_exe}" NAME)   # (a cold engine row's driver cache is its exe's)
    if(TARGET ${_exe})
        set(_exe "$<TARGET_FILE:${_exe}>")
    endif()
    set(_wd)
    if(G_WORKING_DIRECTORY)
        set(_wd WORKING_DIRECTORY "${G_WORKING_DIRECTORY}")
    endif()
    # --run-timeout: the row's own budget, enforced by the wrapper from AFTER the lock's wait (a holder of the lock runs
    # it at once); ctest's TIMEOUT is the backstop: the budget + 30 s (timeout(1)'s kill grace).
    # A CLASS engine measure boots warm like every engine row (jah_gpu_row's CLASS engine paragraph; COLD "<why>" opts out)
    set(_warm)
    if(DEFINED G_COLD AND NOT G_CLASS MATCHES "^(engine|app)$")
        message(FATAL_ERROR "jah_gpu_exclusive_test(${G_NAME}): COLD declares an engine row cold, or an app row that keeps its own cache")
    endif()
    if("COLD" IN_LIST ARGN AND NOT G_COLD)
        message(FATAL_ERROR "jah_gpu_exclusive_test(${G_NAME}): COLD needs its reason (COLD \"<why the row must compile cold>\")")
    endif()
    if(G_CLASS STREQUAL "engine" AND NOT G_COLD)
        set(_home "${CMAKE_CURRENT_BINARY_DIR}/homes/${G_NAME}")
        set(_warm sh "${JAH_FRESH_HOME}" --warm --cache engine "${_home}" --
                  env "JAHSHAKA_SHADER_CACHE_DIR=${_home}/.local/share/Jahshaka/shadercache" JAH_TEXTURE_CACHE=0)
    elseif(G_COLD AND G_CLASS STREQUAL "engine")   # its exe's private driver cache, as jah_gpu_row's COLD engine rows (REDS-C5)
        _jah_cold_driver_cache(${_exename} ${G_CLASS} _warm)
    elseif(G_WARM_HOME)
        set(_warm ${JAH_WARM_CONSUMER} "${G_WARM_HOME}" --)
    endif()
    add_test(NAME ${G_NAME} COMMAND "${JAH_GPU_EXCLUSIVE}" --run-timeout ${G_RUN_TIMEOUT}
             --label ${G_NAME}:${G_CLASS} ${_warm} "${_exe}" ${G_COMMAND} ${_wd})
    # (the lock's wait on top of the run's own bound, within the cap: under spec.sh / gpu-exclusive.sh the lock is held
    # and the wait is 0)
    math(EXPR _timeout "${G_RUN_TIMEOUT} + 30")
    if(_timeout GREATER 60)
        set(_timeout 60)
    endif()
    set_tests_properties(${G_NAME} PROPERTIES TIMEOUT ${_timeout})
    _jah_data(${G_NAME} ${G_CLASS} ${G_DATA})
    set_property(GLOBAL APPEND PROPERTY JAH_GPU_EXCLUSIVE_REGISTERED ${G_NAME})
    _jah_vram_register(${G_NAME} ${G_CLASS} all)
    if(_declared)
        _jah_test_boot_register(${G_NAME} "${G_TIER}" "${G_NEEDS_WHY}" "${G_TEST_WINDOW}" ${G_NEEDS})
    endif()
    if(G_COLD)   # after the test tier is registered: the cold list carries it (an engine row: its exe's driver cache first)
        _jah_cold_driver_cache(${_exename} ${G_CLASS} _dcenv)
        if(_dcenv)
            list(POP_FRONT _dcenv _dcexe)
            _jah_cold_row(${G_NAME} ${_dcexe} "${G_WORKING_DIRECTORY}" ${_dcenv} "${_exe}" ${G_COMMAND})
        else()
            _jah_cold_row(${G_NAME} "${_exe}" "${G_WORKING_DIRECTORY}" ${G_COMMAND})
        endif()
    endif()
    cmake_language(EVAL CODE "cmake_language(DEFER CALL _jah_measure_label [[${G_NAME}]])")
    if(G_SHIP)
        jah_ship_row(${G_NAME})
    endif()
endfunction()

# THE SHIP SET (TEST-CUT-1; CLAUDE.md Testing, the owner's LAW of 2026-10-20): the rows `sprint.sh ship` runs, and
# nothing else — one end-to-end row per subsystem, the six hashes, the sample boots, the sanitizers, the hygiene
# rows. A row of the set carries the ctest LABEL `ship`: jah_gpu_row(… SHIP) and jah_gpu_exclusive_test(… SHIP) mark
# their row, jah_ship_row(<row>…) marks a plain add_test() row. The label is appended at the END of the row's
# directory (a site's own set_tests_properties(… LABELS …) replaces the list; the measure label waits the same way),
# and jah_ship_closure_pass (Studio's tests/CMakeLists.txt) gives it to every fixture setup and DEPENDS parent a ship row needs.
# A ship row is priced at most 60 s in the box's price table (sprint.sh ship refuses one over it or unpriced). A spec's own rows are NOT marked: `spec.sh merge` archives them (archive/tests/<spec>/).
function(jah_ship_row)
    foreach(_t IN LISTS ARGV)
        cmake_language(EVAL CODE "cmake_language(DEFER CALL _jah_ship_label [[${_t}]])")
    endforeach()
endfunction()
function(_jah_ship_label _row)
    get_test_property(${_row} LABELS _l)
    if(NOT _l)
        set(_l "")
    endif()
    list(APPEND _l ship)
    list(REMOVE_DUPLICATES _l)
    set_tests_properties(${_row} PROPERTIES LABELS "${_l}")
endfunction()

# THE SERIAL FAMILIES (lane D6B-GATE-SHAPE; SPECS/audits/GATE_SUITES_AUDIT_2026-09-26.md §4
# R1/R2). RUN_SERIAL stops EVERY other suite of the gate while one runs: 54 rows carried it,
# 1,487 s of a 3,125 s gate at -j4, and 48 % of that gate's wall had ONE suite running with three
# slots idle. A group of suites that must not overlap EACH OTHER takes a ctest RESOURCE_LOCK
# instead: its members still run one at a time, and the other slots keep working through them.
# Like RUN_SERIAL, a RESOURCE_LOCK reaches only inside one ctest process — which is all these
# claims ever needed (neither is a timing claim; timing suites take the GPU lock above).
#   monado   — every suite that starts a Monado runtime (tests/vr). Each runner gives its
#              runtime a PRIVATE XDG_RUNTIME_DIR (run_vr_*.sh: mktemp -d /tmp/jahvr.XXXXXX), so
#              the old "one IPC socket" reason was void; two runtimes at once is unmeasured,
#              so the family stays mutually exclusive.
#   gi_chain — the cascade-chain suites (tests/gi, engine.gi_scan (archived: archive/tests/engine)). Their reason was VRAM ("the
#              chain holds four voxel volumes"), which DEVPROCESS-1 measured false (2.3 of 16 GB
#              with three GPU processes live); they stay exclusive among themselves.
# THE COST PUTS A FAMILY FIRST. A locked family is a CHAIN (the monado one is ~12 min end to
# end), and a chain that starts late is the gate's tail: ctest starts rows in descending COST,
# so a family's cost sits above every measured suite's and the longest chain's highest of all.
set(JAH_COST_MONADO 100000)
set(JAH_COST_GI_CHAIN 90000)

# THE FRESH HOME (lane D6B-GATE-SHAPE; audit §9 H1): irisgl/tests/support/fresh_home.sh is the ONE
# implementation of "this suite's home is virgin every run" — it replaced 27 hand-copied
# `sh -c "rm -rf …"` fixtures and tests/samples/freshhome.cmake. Two ways in:
#   * jah_fresh_home_fixture(<row> <fixture> <home> [WARM] [ARGS <flags…>] [THEN <cmd…>]
#                            [LABELS <labels>]) — a FIXTURES_SETUP row, for a home shared by a
#     sequence of suites (A writes, B reads) or a suite that is not a plain `--script` run.
#     Without WARM it wipes the caches too (a suite that asserts on a COLD shader cache);
#     ARGS are fresh_home.sh's --reset/--rm/--mkdir; THEN runs after the wipe.
#   * `${JAH_FRESH_HOME} --warm <home> -- <command…>` as a row's COMMAND — a one-script
#     row's default: the wipe happens inside the row (no extra ctest row), keeping the shader caches.
set(JAH_FRESH_HOME "${JAH_IRISGL_DIR}/tests/support/fresh_home.sh")
# A WARM FIXTURE's CONSUMER PROMOTES ON GREEN (HARNESS-1, 2026-10-29): the row a jah_fresh_home_fixture(... WARM) seeds
# runs as `${JAH_WARM_CONSUMER} <the fixture's home> -- <command…>` (fresh_home.sh --promote: the home untouched, a green
# run's grown cache promoted through hard links) - jah_gpu_row / jah_gpu_exclusive_test take it as WARM_HOME <home>, an
# add_test site writes it before its command ($<TARGET_FILE:…>: a target name resolves only in the command position).
# WHY: a --setup home has no exit to judge, so the 33 consumers never promoted and rebuilt their own content every run
# (log.engine: 146,859 bytes of pipelines a run). source.testing_rules R14 holds every WARM fixture's consumers to it.
set(JAH_WARM_CONSUMER sh "${JAH_FRESH_HOME}" --promote)
function(jah_fresh_home_fixture row fixture home)
    cmake_parse_arguments(F "WARM" "" "ARGS;THEN;LABELS" ${ARGN})
    set(_flags)
    if(F_WARM)
        list(APPEND _flags --warm)
    endif()
    set(_then)
    if(F_THEN)
        set(_then -- ${F_THEN})
    endif()
    # --setup: the wipe BEFORE and the THEN only — the wipe after is the consumer's exit (round 14 addendum 2)
    add_test(NAME ${row} COMMAND sh "${JAH_FRESH_HOME}" --setup ${_flags} ${F_ARGS} "${home}" ${_then})
    set_tests_properties(${row} PROPERTIES FIXTURES_SETUP ${fixture} TIMEOUT 60)
    # the wrapper runs nothing the build makes; a THEN's binary is on its command line (jah_builds above)
    jah_builds(none ROWS ${row})
    # a home WIPE reads no data (fresh_home.sh is the harness, never data): DATA NONE (RUNNER-A2B)
    set_property(TEST ${row} APPEND PROPERTY JAH_DATA NONE)
    if(F_LABELS)
        set_tests_properties(${row} PROPERTIES LABELS "${F_LABELS}")
    endif()
    # A WARM fixture SEEDS FROM A WARM-UP's PRODUCT (the shared cache): it names the boots (JAH_BOOTS, the warm-up's own
    # property), so neither it nor any row requiring it is a `code` row (TEST-STREAMLINE-1 1b: a NULL headless row on a WARM
    # fixture redded at an unwarmed tree's --code call - its fixture is cold now)
    if(F_WARM)
        if(F_ARGS MATCHES "--cache;engine")
            set_property(TEST ${row} PROPERTY JAH_BOOTS "engine-off;engine-on")
        else()
            set_property(TEST ${row} PROPERTY JAH_BOOTS "app-off;app-on")
        endif()
    endif()
endfunction()

# jah_timing_script(<in.js> <out.js>) — THE MILLISECOND BARS OF AN E2E SCRIPT, ARMED (lane
# D6B-GATE-SHAPE; irisgl/tests/support/timingbars.h is the C++ half). A `--script` run cannot read its
# environment, so the stage-close `<suite>.timing` row runs a generated copy of the script whose
# first line defines JAH_TIMING_BARS; the push-tier row runs the script itself, where the
# variable is undefined and a millisecond bar only PRINTS its reading. The copy is rewritten at
# configure time and the source is a configure dependency, so the two never drift.
function(jah_timing_script _in _out)
    file(READ "${_in}" _body)
    file(WRITE "${_out}" "var JAH_TIMING_BARS = true;   // generated by jah_timing_script() from ${_in}\n${_body}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_in}")
endfunction()

# jah_no_warm_store(<row>...) - THE ROW REACHES NO BOX's WARM STORE (URGENT #193's own red, 2026-11-21): a row that drives
# scripts/warm-app-cache.sh runs with JAH_SHADER_CACHE_ROOT unset - a toy under an inherited box store published toy caches at the real key
# (the script also refuses a toy-shaped call itself; this is the registration's half: a hand-run ctest is safe too).
# source.no_box_paths's census holds every such row to it.
function(jah_no_warm_store)
    foreach(_t IN LISTS ARGV)
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "JAH_SHADER_CACHE_ROOT=unset:")
    endforeach()
endfunction()
# DISPLAY-FREE, ENFORCED (SPECS/SCENEGRAPH_SPEC.md §3b). Strips DISPLAY and
# WAYLAND_DISPLAY from the test's environment, so a suite that claims to need no
# graphics stack is RUN without one on every single ctest invocation — including
# on this box, where a display is always reachable and the claim would otherwise
# be untested. Apply it to every document/headless suite; never to a suite that
# renders (they need a display, honestly and permanently).
function(jah_no_display)
    foreach(_t IN LISTS ARGV)
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION
                     "DISPLAY=unset:;WAYLAND_DISPLAY=unset:")
    endforeach()
endfunction()

# THE ONE-BOOT SESSION FIXTURES (TEST-COST-1 B2, the lead's rulings 2026-12-08): an engine fixture that runs a session's
# verdicts on one boot (irisgl/tests/support/session.h) runs as `${JAH_SESSION_RUN} --row <row> --class <its CLASS> -- <fixture...>
# -- <verdict>...` (irisgl/tests/support/session_run.py: a verdict that crashes or hangs past its GUARD - twice its class budget - is
# recorded so, and the process RESTARTS for the verdicts after it).
set(JAH_SESSION_RUN ${Python3_EXECUTABLE} -I "${JAH_IRISGL_DIR}/tests/support/session_run.py")

# jah_scope_path_defines — AN ABSOLUTE PATH IN A -D LIVES ON THE SUITE'S OWN SOURCES
# (SPEED-CPU, perf audit B2). A suite's target compiles its own test_*.cpp AND the
# Studio/irisgl sources it lists (243 of them, 2,278 copies), and a target-wide
# definition reached all of them: JAHSHAKA_TEST_MEDIA_DIR and _PLUGIN_DIR alone sat
# on 1,927 TUs that never read them. ccache's base_dir rewrites path ARGUMENTS but
# not -D values, so each of those TUs missed the direct mode in every other tree.
# This pass moves every target-wide definition whose value is an absolute path onto
# the target's sources under tests/ (where every reader is — src/ and irisgl/ read
# none of them), and drops Qt's QT_TESTCASE_{BUILD,SOURCE}DIR (nothing here calls
# QFINDTESTDATA). Two suites of one directory that share a source must agree on a
# moved value; they are told so at configure rather than compiled with whichever
# definition came last.
function(jah_scope_path_defines _dir)
    get_property(_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t IN LISTS _targets)
        get_target_property(_type ${_t} TYPE)
        if(NOT _type MATCHES "EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY")
            continue()
        endif()
        set_target_properties(${_t} PROPERTIES QT_SKIP_DEFAULT_TESTCASE_DIRS ON)
        get_target_property(_defs ${_t} COMPILE_DEFINITIONS)
        if(NOT _defs)
            continue()
        endif()
        set(_keep)
        set(_move)
        foreach(_d IN LISTS _defs)
            if(_d MATCHES "^[A-Za-z_][A-Za-z_0-9]*=\"?/")
                list(APPEND _move "${_d}")
            else()
                list(APPEND _keep "${_d}")
            endif()
        endforeach()
        if(NOT _move)
            continue()
        endif()
        set_property(TARGET ${_t} PROPERTY COMPILE_DEFINITIONS "${_keep}")
        get_target_property(_srcs ${_t} SOURCES)
        get_target_property(_sdir ${_t} SOURCE_DIR)
        foreach(_src IN LISTS _srcs)
            if(_src MATCHES "^\\$<")
                continue()
            endif()
            if(NOT IS_ABSOLUTE "${_src}")
                set(_src "${_sdir}/${_src}")
            endif()
            if(NOT _src MATCHES "^(${PROJECT_SOURCE_DIR}|${JAH_IRISGL_DIR})/tests/")
                continue()
            endif()
            get_property(_have SOURCE "${_src}" DIRECTORY "${_sdir}" PROPERTY COMPILE_DEFINITIONS)
            foreach(_d IN LISTS _move)
                string(REGEX MATCH "^[A-Za-z_][A-Za-z_0-9]*" _name "${_d}")
                set(_clash FALSE)
                set(_same FALSE)
                foreach(_h IN LISTS _have)
                    if(_h STREQUAL _d)
                        set(_same TRUE)
                    elseif(_h MATCHES "^${_name}=")
                        set(_clash TRUE)
                    endif()
                endforeach()
                if(_clash)
                    message(FATAL_ERROR "jah_scope_path_defines: ${_src} is compiled by ${_t} with "
                                        "${_d} and by another target of its directory with another "
                                        "value of ${_name} — give the two suites one value")
                endif()
                if(NOT _same)
                    set_property(SOURCE "${_src}" DIRECTORY "${_sdir}" APPEND PROPERTY
                                 COMPILE_DEFINITIONS "${_d}")
                    list(APPEND _have "${_d}")
                endif()
            endforeach()
        endforeach()
    endforeach()
    get_property(_subs DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
    foreach(_sub IN LISTS _subs)
        jah_scope_path_defines("${_sub}")
    endforeach()
endfunction()

# jah_engine_suite_close() - THE END OF THE ENGINE SUITE's CMakeLists: every row registered under irisgl/tests carries the
# label engine_suite (D11), after every row directory's own list and its deferred labels; and THE TARGET GROUP engine_suite
# builds what the suite needs, nothing of the app (THE ENGINE GATE: `card --targets engine_suite -- ctest -L engine_suite
# -LE '^(measure|long)$'`): every executable and library under irisgl/tests in the default build, jahlab, jahengine and the
# staged media. The on-demand targets (jah_on_demand) are the job's rows step's. A row that declares no target (jah_builds)
# declares this group: a script of the suite may run any binary of the suite and none of the app's - undeclared, it would cost
# its call the whole default build (scripts/row_targets.py). The group's artefacts are its targets' own files (JAH_ARTEFACT).
function(_jah_engine_suite_label _dir)
    get_property(_tests DIRECTORY "${_dir}" PROPERTY TESTS)
    foreach(_t IN LISTS _tests)
        set_property(TEST ${_t} DIRECTORY "${_dir}" APPEND PROPERTY LABELS engine_suite)
        get_property(_declared TEST ${_t} DIRECTORY "${_dir}" PROPERTY JAH_BUILD_TARGETS SET)
        if(NOT _declared)
            set_property(TEST ${_t} DIRECTORY "${_dir}" PROPERTY JAH_BUILD_TARGETS engine_suite)
        endif()
    endforeach()
    get_property(_subs DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
    foreach(_sub IN LISTS _subs)
        _jah_engine_suite_label("${_sub}")
    endforeach()
endfunction()
function(_jah_engine_suite_targets _dir)
    get_property(_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t IN LISTS _targets)
        get_target_property(_type ${_t} TYPE)
        get_target_property(_out ${_t} EXCLUDE_FROM_ALL)
        if(_type MATCHES "^(EXECUTABLE|(STATIC|SHARED|MODULE|OBJECT)_LIBRARY)$" AND NOT _out)
            add_dependencies(engine_suite ${_t})
            if(NOT _type STREQUAL "OBJECT_LIBRARY")
                set_property(TARGET engine_suite APPEND PROPERTY JAH_ARTEFACT "$<TARGET_FILE:${_t}>")
            endif()
        endif()
    endforeach()
    get_property(_subs DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
    foreach(_sub IN LISTS _subs)
        _jah_engine_suite_targets("${_sub}")
    endforeach()
endfunction()
function(jah_engine_suite_close)
    _jah_engine_suite_label("${CMAKE_CURRENT_SOURCE_DIR}")
    add_custom_target(engine_suite ALL)   # (in the default build, whose stamp then covers a row that names it)
    add_dependencies(engine_suite jahlab jahengine JahshakaEngineMedia)
    get_target_property(_media JahshakaEngineMedia JAH_ARTEFACT)
    set_property(TARGET engine_suite PROPERTY JAH_ARTEFACT "$<TARGET_FILE:jahlab>" "$<TARGET_FILE:jahengine>" "${_media}")
    _jah_engine_suite_targets("${CMAKE_CURRENT_SOURCE_DIR}")
endfunction()
