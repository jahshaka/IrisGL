# The persistent shader cache's container, attacked (SHADER_CACHE_SPEC.md §4.5).
#
# Engine-level, no Qt, no app: it drives Engine::create/saveShaderCache/
# shaderCacheStats directly and mangles the files on disk between cycles. The
# whole test is sequential Engine create/destroy in one process, which only
# works because of fork d014b064f (was 0002) (see test_engine_recreate).
#
# TIMEOUT is 6x the measured run with a 60 s floor, like every other row since
# TEST_GATE_AUDIT.md §3: the corruption cases restore a byte snapshot of the
# seeded cache before each attack instead of re-seeding with another engine
# cycle, which took the plain run from 36 s to ~25 s and the sanitised twin
# (which additionally runs --corruption-only) from 572 s to ~215 s.
# A pipeline the engine builds lazily reaches the disk (PIPELINE-CACHE-1 fix round):
# three engine processes against one directory, the driver's own disk cache off so
# the pipeline layer is the only thing that can make the third one warm.

# The application-level contract: the verbs, --clear-shader-cache, and the
# owner's rule that the startup shader build happens behind the launch screen.
# Spawns the REAL binary into a scratch HOME (the import.shutdown pattern) and reads
# app.shaderCache() from its output. ONE ROW A LAUNCH (TESTING-SPEED-B3 made two of one row of five launches; HARNESS-4 split
# the first BY PROOF, 2026-10-29: three launches priced 48.36 s, over a row's 45-s law, timed out at 60.09 s on 8B's loaded
# check; URGENT #136, 2026-11-02: its cold + warm row, 32.08 s quiet, timed out at 60.11 s (10-30) and 60.02 s (11-02) on
# loaded master checks - a row at the cap with no margin, #96's class); ONE SESSION SINCE TEST-COST-1 B2 on .cold's home:
#   shadercache.app.cold      `--cold`: run 1 on a wiped data root (enabled, located, the startup build before the window,
#                          save writes files, clear keeps only the lock); its numbers kept for run 2 (cold-run.json) -
#                          its own row (COLD, call 10), FIXTURES_SETUP shadercacheAppCold;
#   shadercache.app           the session (app_session.sh, its verdicts by the split rows' names): .cold_gate_gap; .warm
#                          `--warm`, run 2 on that home (the steady state's compiled == 0 is its bar, the first warm launch IS
#                          the steady state since WARMUPSET-2; its laws read run 1's numbers: a fraction of its compiles, the
#                          same fingerprint; it refuses a home with no cold run) - its home left WARM; .warm_gate_gap;
#                          .warm_saved `--warm-saved`, run 2b on the home run 2 saved (its pass's record holds the key);
#                          .cleared `--cleared`, one launch with --clear-shader-cache on that warm home (it refuses a home
#                          with no cache) - cold again, no layer loaded;
#   shadercache.app.clean     `--clean`: the FIXTURES_CLEANUP of .cold's fixture, the home removed after every row that ran
#                          (no launch, no card; URGENT #133's rule: no DEPENDS chain).
#   shadercache.app.churn (archived: archive/tests/shadercache)  `--churn`, stage-close, its own home: a seeding cold launch, then the save
#                          under churn (the SMOKE-ENGINE-1 crash: the pass-cache delta < 8 across 300 sky
#                          captures, the capacity >= 8192), unchanged.
# WHAT MOVED WITH THE SPLIT, ON RECORD (the read's F2, accepted by the lead 2026-10-12): the old run 3 loaded a cache
# that a WARM launch had saved (run 2's clean-quit save). The merge row no longer has that warm-save -> next-load
# round trip; shadercache.app.churn (archived: archive/tests/shadercache) covers it at the sprint close — its churn launch loads the cache its seeding cold
# launch saved at its clean quit.
find_package(Qt6 REQUIRED COMPONENTS Core)

# THE SHIPPED MICROCODE SEED (COLD-BOOT-1 S1; EngineConfig::shaderCacheSeedDir, <exe dir>/shadercache-seed): a build's
# own warm microcode layer, read only when a launch's cache holds none at this build's key, never written.
# shadercache.seed — the CONTRACT at the engine, every branch an engine cycle on real directories (test_shader_seed.cpp's
# header): off / made by irisgl/scripts/shadercache/make-seed.sh / loaded (0 compiled) / unused / stale / corrupt / absent, the
# seed byte-identical after them all. 6 cycles x 3 frames.
add_executable(test_shader_seed test_shader_seed.cpp)
set_target_properties(test_shader_seed PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH "${OGRE_NEXT_PREFIX}/lib" INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_shader_seed PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/"
    JAHSHAKA_TEST_IRISGL_DIR="${JAH_IRISGL_DIR}")
target_link_libraries(test_shader_seed PRIVATE JahshakaEngine libzstd_static)   # (zstd: irisgl/tests/support/shadercache_layer.h)
add_dependencies(test_shader_seed JahshakaEngineMedia)
jah_gpu_row(shadercache.seed CLASS engine FRAMES 18
         COLD "the seed and the cache are the subject — the suite states its own directories and attacks them"
         COMMAND test_shader_seed WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadercache.seed PROPERTIES TIMEOUT 60 LABELS "shadercache")
# shadercache.merge (WARM-SHARE-1 call 7, SHADER-SYSTEM-1 H2's case) - THE PROMOTION MERGES, live (test_shader_cache_merge.cpp
# says the law): each engine its own process - two warm disjoint sets on copies of one base cache, `jahlab
# --merge-shader-cache` joins them, a third boot of both sets on the merge compiles 0 in its frames; the control (the same
# boot on the unmerged cache) reads above zero. COLD: the caches are the subject.
add_executable(test_shader_cache_merge test_shader_cache_merge.cpp)
set_target_properties(test_shader_cache_merge PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH "${OGRE_NEXT_PREFIX}/lib" INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_shader_cache_merge PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_shader_cache_merge PRIVATE JahshakaEngine)
add_dependencies(test_shader_cache_merge JahshakaEngineMedia jahlab)
jah_gpu_row(shadercache.merge CLASS engine FRAMES 15
         COLD "the caches are the subject - two warm disjoint sets, the merge, a third boot and its control on their own"
         COMMAND test_shader_cache_merge $<TARGET_FILE:jahlab> WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadercache.merge PROPERTIES TIMEOUT 60 LABELS "shadercache")
# shadercache.property_regenerates (TEST-COST-1 stage A, the warm-up key's guard; test_property_regenerates.cpp says the law):
# two boots on one cache directory, each its own process - the kArms row atom.discriminate 0 then 1 (an Hlms PASS property
# of the same datablock); the second compiles in its frames and reads the discriminator's closed-form code, the first (the
# control) the shaded face. COLD: the cache is the subject.
add_executable(test_property_regenerates test_property_regenerates.cpp)
set_target_properties(test_property_regenerates PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH "${OGRE_NEXT_PREFIX}/lib" INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_property_regenerates PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_property_regenerates PRIVATE JahshakaEngine)
add_dependencies(test_property_regenerates JahshakaEngineMedia)
jah_gpu_row(shadercache.property_regenerates CLASS engine FRAMES 8
         COLD "the cache is the subject - a decision's two boots on one directory of their own"
         COMMAND test_property_regenerates WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadercache.property_regenerates PROPERTIES TIMEOUT 60 LABELS "shadercache")
# shadercache.pipeline_guard (SHADER-SYSTEM-1 7.9) - THE PIPELINE CACHE's CRASH GUARD, live (test_pipeline_guard.cpp says
# the law): four boots on one cache directory, each its own process - prime, the control (nothing planted: accepted), a
# planted empty marker (guard, the microcode stood, the marker gone), the next boot (accepted). Its display is the one that
# wrote its blob (the driver's pipelineCacheUUID differs without one): never jah_no_display. COLD: the cache is the subject.
add_executable(test_pipeline_guard test_pipeline_guard.cpp)
set_target_properties(test_pipeline_guard PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH "${OGRE_NEXT_PREFIX}/lib" INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_pipeline_guard PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_pipeline_guard PRIVATE JahshakaEngine)
add_dependencies(test_pipeline_guard JahshakaEngineMedia)
jah_gpu_row(shadercache.pipeline_guard CLASS engine FRAMES 12
         COLD "the cache is the subject - a marker planted beside its blob, four boots on its own directory"
         COMMAND test_pipeline_guard WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadercache.pipeline_guard PROPERTIES TIMEOUT 60 LABELS "shadercache")
# shadercache.merge_refusals (CPU: no card, no display) - the merge's union at the CLI and its REFUSALS: a corrupt input, a
# foreign identity, no cache, a layer that does not parse whole, the target's writer lock held - each leaving the target
# byte-identical (merge_refusals.py says the laws).
add_test(NAME shadercache.merge_refusals
         COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/merge_refusals.py" "$<TARGET_FILE:jahlab>"
                 "${JAH_IRISGL_DIR}/tests/support/shadercache_check.py"
                 "${JAH_IRISGL_DIR}/tests/support/shadercache_read.py")
set_tests_properties(shadercache.merge_refusals PROPERTIES TIMEOUT 60 LABELS "shadercache")
jah_no_display(shadercache.merge_refusals)
jah_builds(jahlab ROWS shadercache.merge_refusals)
# shadercache.replay_use (SHADER-SYSTEM-1, the use defect) — A REPLAY IS NO USE; A DRAW's FIRST FIND IS (replay_use.py says
# the laws): four jahengine boots - a Pbs floor and the voxel GI drawn, the same cache replayed with no frame, the same idle
# boot on an empty cache (what the view alone uses), the draw again - read engine.shaderCacheStats().microcodeUsedThisRun:
# the idle boot uses exactly what the empty-cache boot does, the second draw exactly what the first did.
jah_gpu_row(shadercache.replay_use CLASS engine FRAMES 18   # 2 x 8 drawn + each idle boot's 1 (its replay resolved)
         COLD "the cache is the subject - four boots on caches of its own, the first on an empty one compiles every program"
         COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/replay_use.py" $<TARGET_FILE:jahengine>
                 "${CMAKE_CURRENT_SOURCE_DIR}/script_replay_use_draw.js"
                 "${CMAKE_CURRENT_SOURCE_DIR}/script_replay_use_idle.js"
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadercache.replay_use PROPERTIES TIMEOUT 60 LABELS "shadercache")
jah_builds(jahengine ROWS shadercache.replay_use)
# shadercache.compressed (SHADER-SYSTEM-1 7.10) — OUR SHADER CACHE FILES ARE STORED COMPRESSED AND READ BACK WHOLE
# (compressed.py says the laws): three jahengine boots on one empty cache of the row's own - cold (it saves), warm (the
# round trip: microcode, hlms and compute loaded, nothing compiled; every compressed layer stored smaller than its raw
# size), and after one flipped byte in the stored microcode.cache (refused by name, cold once, its save whole again).
jah_gpu_row(shadercache.compressed CLASS engine FRAMES 24   # 3 boots x 8 drawn
         COLD "the cache is the subject - three boots on a cache of its own, the first on an empty one compiles every program"
         COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/compressed.py" $<TARGET_FILE:jahengine>
                 "${CMAKE_CURRENT_SOURCE_DIR}/script_compressed.js"
                 "${JAH_IRISGL_DIR}/tests/support/shadercache_read.py" "${JAH_IRISGL_DIR}/tests/support/shadercache_check.py"
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadercache.compressed PROPERTIES TIMEOUT 60 LABELS "shadercache")
jah_builds(jahengine ROWS shadercache.compressed)
# shadercache.corrupt_layer (SHADER-SYSTEM-1 7.10's red once) — A LAYER WHOSE COUNTS DISAGREE WITH ITS BYTES IS REFUSED,
# NEVER A HANG OR A CRASH (corrupt_layer.py says the laws): jahengine boots, each bounded, ONE SESSION on one cache's bytes,
# A VERDICT PER BOOT (TEST-COST-1 B2, the lead's ruling 2026-12-08: an engine verdict's class budget 10 s, by its own ARM ms):
# cold (boots cold on an empty cache of its own and keeps it), then microcode_count, microcode_truncated, hlms_count,
# compute_count (the split chain's .count, whose four boots read 10.69 s), enum and ceiling - each on a copy of it with ONE
# valid stored layer whose content lies: refused, the generation cold, each save whole again; NOT RUN behind cold. The
# chain's fixture and its .clean went with the split (the session removes its caches itself). RENAMED:
# shadercache.corrupt_layer.count -> .microcode_count, .microcode_truncated, .hlms_count, .compute_count.
jah_gpu_row(shadercache.corrupt_layer CLASS engine FRAMES 56   # 7 boots x 8 drawn
         COLD "the cache is the subject - boots on caches of the session's own, the first on an empty one compiles every program"
         VERDICTS cold microcode_count microcode_truncated hlms_count compute_count enum ceiling
         COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/corrupt_layer.py" $<TARGET_FILE:jahengine>
                 "${CMAKE_CURRENT_SOURCE_DIR}/script_compressed.js"
                 "${JAH_IRISGL_DIR}/tests/support/shadercache_read.py" "${JAH_IRISGL_DIR}/tests/support/shadercache_check.py"
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadercache.corrupt_layer PROPERTIES TIMEOUT 60 LABELS "shadercache")
jah_builds(jahengine ROWS shadercache.corrupt_layer)
