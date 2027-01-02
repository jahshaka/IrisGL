

# gi.coalesce (archived: archive/tests/gi) — the drag-a-light gate (spec §5 / P2). Links the MIRROR as well
# as the engine (like tests/mirror) because the coalescing gate is mirror-side
# and the cheap light-only path is engine-side; the contract is the pair.
find_package(Qt6 REQUIRED COMPONENTS Gui)

# PHOTON's tier table, pins and migration (GI_UNIFIED_SPEC.md §2 / P2).
#
# The odd one out in this directory, deliberately: it links no engine of its
# own and renders nothing. Photon's phase-2 subject is RESOLUTION — which
# technique, quality and irradiance-field state a tier and its pins produce —
# and the renderer's half of that is already gated by gi.modes (archived: archive/tests/gi), gi.pcc_mirror (archived: archive/tests/gi)
# and gi.ddgi (archived: archive/tests/gi), none of which this phase touches. Keeping the resolution suite
# beside them is what makes "gi.* is green" mean the whole GI surface.
#
# It compiles the registry straight in (the services layer is not a library),
# exactly like services.memory compiles the two registries it tests, and runs
# with no display at all.
find_package(Qt6 REQUIRED COMPONENTS Gui)

# photon.tiers — THE SETTINGS TRUTH FOR PHOTON (D4-PHOTON-TIERS): every row x tier
# has a value, the sentences are generated from the one table, the SSR row reads
# "Traced" at a ray tier, the gather row, the tri-state resolved one way, Epic as a
# quality row, the probe grid's VRAM budget arithmetic and the declared offscreen
# picture table. Pure tables: no display.
add_executable(test_photon_tiers test_photon_tiers.cpp)
set_target_properties(test_photon_tiers PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(test_photon_tiers PRIVATE ${JAH_IRISGL_DIR}/thirdparty/bullet3/src ${JAH_IRISGL_DIR}/engine/include)
target_link_libraries(test_photon_tiers PRIVATE IrisGL Qt6::Gui)
jah_document_graph(test_photon_tiers)
add_test(NAME photon.tiers COMMAND test_photon_tiers
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(photon.tiers PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    LABELS "document" TIMEOUT 60)
set_tests_properties(photon.tiers PROPERTIES JAHSHAKA_TEST_FRAMES 0)
jah_no_display(photon.tiers)

# gi.rayquery — THE HARDWARE RAY-QUERY TIER (PHOTON_SPEC §7 R1; restored by TEST-COST-1 stage C from archive/tests/gi): the
# plain row every landing runs; its sanitised twin below runs the same laws at the stage close. Its fixture declares its
# views' routes (R16).
add_executable(test_gi_rayquery test_gi_rayquery.cpp)
set_target_properties(test_gi_rayquery PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_rayquery PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/"
    JAH_RQ_LOG_TAG="plain")
target_link_libraries(test_gi_rayquery PRIVATE JahshakaEngine)
add_dependencies(test_gi_rayquery JahshakaEngineMedia)
jah_gpu_row(gi.rayquery CLASS engine COMMAND test_gi_rayquery
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.rayquery PROPERTIES TIMEOUT 60 LABELS "engine"
    RESOURCE_LOCK gi_chain COST ${JAH_COST_GI_CHAIN})
# 180 + case 10's control: at most 30 frames (its settle's bound)
set_tests_properties(gi.rayquery PROPERTIES JAHSHAKA_TEST_FRAMES 210)

# THE SANITISED TWIN, WITH THE RAYS ON (PHOTON_SPEC §7 R1). The tier is the
# newest code in the engine and it hand-manages Vulkan memory, so it is exactly
# what a sanitizer is for. It runs at all only because `protect_shadow_gap=0`
# (tests/CMakeLists.txt) lets the driver create a ray-tracing device under ASan;
# the first cut of this lane booted every ASan suite with the tier OFF, which
# bought a green gate by never sanitising the new code.
if(JAHSHAKA_ASAN)
    add_executable(test_gi_rayquery_asan test_gi_rayquery.cpp)
    set_target_properties(test_gi_rayquery_asan PROPERTIES
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
        INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
    target_compile_definitions(test_gi_rayquery_asan PRIVATE
        JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
        JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/"
        JAH_RQ_LOG_TAG="asan")
    target_link_libraries(test_gi_rayquery_asan PRIVATE JahshakaEngineAsan)
    jah_on_demand(test_gi_rayquery_asan)   # out of the default build: built by the rows that run it (tests/CMakeLists.txt)
    add_dependencies(test_gi_rayquery_asan JahshakaEngineMedia)
    target_compile_options(test_gi_rayquery_asan PRIVATE -fsanitize=address -fno-omit-frame-pointer)
    target_link_options(test_gi_rayquery_asan PRIVATE -fsanitize=address)
    jah_gpu_row(gi.rayquery_asan CLASS engine COMMAND test_gi_rayquery_asan
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    # `long` (TEST-COST-1 stage C): the stage-close full job runs it; gi.rayquery at every landing
    set_tests_properties(gi.rayquery_asan PROPERTIES TIMEOUT 60 LABELS "engine;long"
        RESOURCE_LOCK gi_chain COST ${JAH_COST_GI_CHAIN}
        ENVIRONMENT "${JAH_ASAN_ENGINE_OPTIONS}")
    # 180 + case 10's control: at most 30 frames (its settle's bound)
    set_tests_properties(gi.rayquery_asan PROPERTIES JAHSHAKA_TEST_FRAMES 210)
endif()

# VRAM (GATE-ADMIT-1): test_gi_voxel_coverage peaked 2.8 GB -> 3 tokens.


# gi.ray_level_fixed — ONE RAY LEVEL PER MESH (PHOTON-7 stage 6): a 4 m camera walk builds no bottom-level structure
# and re-points no near copy, every near copy is level 0, and walk vs a teleport 150 m away: every slot's near copy the
# same structure by its device address (READ_A W5; test_ray_level_fixed.cpp states the law and the base's red). 105 frames.
add_executable(test_ray_level_fixed test_ray_level_fixed.cpp)
set_target_properties(test_ray_level_fixed PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_ray_level_fixed PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_ray_level_fixed PRIVATE JahshakaEngine)
add_dependencies(test_ray_level_fixed JahshakaEngineMedia)
jah_gpu_row(gi.ray_level_fixed CLASS engine COMMAND test_ray_level_fixed
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.ray_level_fixed PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.ray_level_fixed PROPERTIES JAHSHAKA_TEST_FRAMES 105)

# gi.card_sun_lift — A CARD'S SUN RAY STARTS OUTSIDE THE LEVEL IT TRACES (PHOTON-7 stage 6, READ_A finding 3): a
# convex 10.3 m cylinder cap carded at its coarse level (split 4 x 2, 2 cm texels; the level 5.4 cm inside the arc), the
# sun overhead - every texel's sun ray lifted past the captured level's measured bound, none self-shadowed
# (test_card_sun_lift.cpp states the law and the base's red). 49 frames.
# gi.sun_contact_acne — THE SUN CONTACT NEVER SHADOWS A SURFACE BY ITSELF, AND ITS LIFT IS NO SMALLER THAN THE LAW
# (PHOTON-7 stage 6, READ_A W1, READ_B F5): a two-level sphere drawn at its coarse level, whose facets' sag is 1.8x the
# level's STORED bound (a drift inside the bake's 2x law), seen where half the law's lift is under the sag and the law
# over it: the lit hemisphere with the contact job on equals it off; HALF the drawn term (rays.originCut 0.5) and none
# of it (0) both red (test_sun_contact_acne.cpp). 65 frames.
add_executable(test_card_sun_lift test_card_sun_lift.cpp)
set_target_properties(test_card_sun_lift PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_card_sun_lift PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_card_sun_lift PRIVATE JahshakaEngine)
add_dependencies(test_card_sun_lift JahshakaEngineMedia)
jah_gpu_row(gi.card_sun_lift CLASS engine COMMAND test_card_sun_lift
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_sun_lift PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.card_sun_lift PROPERTIES JAHSHAKA_TEST_FRAMES 49)
# ...and in the new module's picture, where the card's sun ray starts on its own true line (`photon`)
jah_gpu_row(gi.card_sun_lift_photon CLASS engine FRAMES 49 COMMAND test_card_sun_lift photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_sun_lift_photon PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.card_contact_lift — A CARD'S SUN RAY STARTS ON ITS SURFACE (PHOTON-7 stage 10-3, R10 / B1): a 10-cm slab on a
# carded 16 m floor under a 12-degree sun - its whole analytic contact shadow on the floor's card, nothing past its
# edge shadowed, the planar floor's lift its depth quantum alone (test_card_contact_lift.cpp states the laws and the
# base's red: 39 of 129 umbra points lit while the lift carried a card texel).
add_executable(test_card_contact_lift test_card_contact_lift.cpp)
set_target_properties(test_card_contact_lift PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_card_contact_lift PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_card_contact_lift PRIVATE JahshakaEngine)
add_dependencies(test_card_contact_lift JahshakaEngineMedia)
jah_gpu_row(gi.card_contact_lift CLASS engine COMMAND test_card_contact_lift
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_contact_lift PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.card_contact_lift PROPERTIES JAHSHAKA_TEST_FRAMES 108)
# gi.card_truth - WHAT A CARD GATHERS OF A LAMP-LIT WALL AGAINST THE WALL'S EXACT RADIANCE (photon.module): each texel of a small patch's card
# against a dense hemisphere traced on the CPU over the analytic fixture, and their mean (test_gi_card_truth.cpp says the laws).
add_executable(test_gi_card_truth test_gi_card_truth.cpp)
set_target_properties(test_gi_card_truth PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_truth PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_truth PRIVATE JahshakaEngine)
target_include_directories(test_gi_card_truth PRIVATE ${JAH_IRISGL_DIR}/engine/src)
add_dependencies(test_gi_card_truth JahshakaEngineMedia)
jah_gpu_row(gi.card_truth CLASS engine COMMAND test_gi_card_truth photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_truth PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.card_truth PROPERTIES JAHSHAKA_TEST_FRAMES 440)
# gi.card_bounce_fixed_point - THE CARDS' STORED BOUNCE IS THE RADIOSITY SOLUTION OF A SEALED ROOM, AND NOTHING OF IT REACHES
# THE OUTSIDE (photon.module; it replaces gi.card_closed_form): a small emitting room after the visits the closed form needs,
# counted. A SESSION, a verdict a room: `matte` (every texel holds E / (1 - rho)), `lobe` (the area's mean, the specular layer
# on). test_gi_card_bounce_fixed_point.cpp says the laws.
add_executable(test_gi_card_bounce_fixed_point test_gi_card_bounce_fixed_point.cpp)
set_target_properties(test_gi_card_bounce_fixed_point PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_bounce_fixed_point PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_bounce_fixed_point PRIVATE JahshakaEngine)
target_include_directories(test_gi_card_bounce_fixed_point PRIVATE ${JAH_IRISGL_DIR}/engine/src)
add_dependencies(test_gi_card_bounce_fixed_point JahshakaEngineMedia)
jah_gpu_row(gi.card_bounce_fixed_point CLASS engine FRAMES 1060 VERDICTS matte lobe
         COMMAND ${JAH_SESSION_RUN} --row gi.card_bounce_fixed_point --class engine
                 -- $<TARGET_FILE:test_gi_card_bounce_fixed_point> gi.card_bounce_fixed_point -- matte lobe
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
jah_builds(test_gi_card_bounce_fixed_point ROWS gi.card_bounce_fixed_point)
set_tests_properties(gi.card_bounce_fixed_point PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
# gi.card_scene - THE CARDS' LIGHT IS THE SCENE's OWN (photon.module): what casts, the lamps' order, a door opened in play, the
# open fraction beside a moved still block, a budget under work that never ends, a polished wall's image, a one-sided surface's back - the cards' twins of gi.voxel_casters.*, gi.light_order and gi.soft_mover_ghost. THREE
# SESSIONS under the row budget (what casts and in what order; what follows a change; what a surface sends on), a verdict a scene (test_gi_card_scene.cpp says the laws).
add_executable(test_gi_card_scene test_gi_card_scene.cpp)
set_target_properties(test_gi_card_scene PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_scene PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_scene PRIVATE JahshakaEngine)
# (reference/lobe.h's own spelling of ggx_albedo.h: test_gi_reference, below, writes the header that forwards it)
target_include_directories(test_gi_card_scene PRIVATE ${JAH_IRISGL_DIR}/engine/src ${CMAKE_CURRENT_BINARY_DIR}/lobe_spelling)
add_dependencies(test_gi_card_scene JahshakaEngineMedia)
set(_verdicts_gi.card_scene.casts object light order ghost)
set(_verdicts_gi.card_scene.follows open_lamp open_sun buried)
set(_verdicts_gi.card_scene.sends image back area area_narrow areas legs)
# (gi.feedback_facing_pair: two carded planes that light each other, at the pair's fixed point)
set(_verdicts_gi.feedback_facing_pair pair)
foreach(_row gi.card_scene.casts gi.card_scene.follows gi.card_scene.sends gi.feedback_facing_pair)
  jah_gpu_row(${_row} CLASS engine FRAMES 700 VERDICTS ${_verdicts_${_row}}
           COMMAND ${JAH_SESSION_RUN} --row ${_row} --class engine
                   -- $<TARGET_FILE:test_gi_card_scene> ${_row} -- ${_verdicts_${_row}}
           WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  jah_builds(test_gi_card_scene ROWS ${_row})
  set_tests_properties(${_row} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                       TIMEOUT 60 LABELS "engine")
endforeach()
# gi.mirror_closed_form - A MIRROR WALL CONSERVES ENERGY IN THE CARDS' BOUNCE (photon.module): a small emitting room twice, all
# matte and with one wall a near-mirror; the matte faces' mean ratio is a seeded path-traced reference's within 3 SE
# (test_gi_mirror_closed_form.cpp states the law).
add_executable(test_gi_mirror_closed_form test_gi_mirror_closed_form.cpp)
set_target_properties(test_gi_mirror_closed_form PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_mirror_closed_form PRIVATE
    JAH_GI_REFERENCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/reference/"
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_mirror_closed_form PRIVATE JahshakaEngine)
target_include_directories(test_gi_mirror_closed_form PRIVATE ${JAH_IRISGL_DIR}/engine/src)
# (the reference path trace is the row's CPU half: optimised, so the row keeps its 10 s budget in a Debug tree)
target_compile_options(test_gi_mirror_closed_form PRIVATE -O2)
add_dependencies(test_gi_mirror_closed_form JahshakaEngineMedia)
jah_gpu_row(gi.mirror_closed_form CLASS engine COMMAND test_gi_mirror_closed_form
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.mirror_closed_form PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.mirror_closed_form PROPERTIES JAHSHAKA_TEST_FRAMES 1138)
add_executable(test_sun_contact_acne test_sun_contact_acne.cpp)
set_target_properties(test_sun_contact_acne PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_sun_contact_acne PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_sun_contact_acne PRIVATE JahshakaEngine)
add_dependencies(test_sun_contact_acne JahshakaEngineMedia)
jah_gpu_row(gi.sun_contact_acne CLASS engine COMMAND test_sun_contact_acne
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.sun_contact_acne PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.sun_contact_acne PROPERTIES JAHSHAKA_TEST_FRAMES 65)
# gi.sun_contact_eyes - the contact in a view of two eyes: an eye reads its own layer, its own camera's.
jah_gpu_row(gi.sun_contact_eyes CLASS engine FRAMES 48 COMMAND test_sun_contact_acne eyes
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.sun_contact_eyes PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.tiers_one_reflection — ONE REFLECTION AT EVERY TIER (OLDWAYS-O4; it re-states gi.probe_court, whose subject - which
# probes of Ogre's cubemap grid a placement keeps - no tier has any more): at each tier's technique (VCT) with the SSR
# row on, at each of the four tiers the view runs the ray reflection from frame 1 (declared through
# engine.view.declareRoutes, judged on the first frame) on gi.probe_court's sealed room. (Its grid counters went with the
# grid's bodies, OLDWAYS-O5.) tiers_one_reflection.js run by jahengine (the engine's own script host). 4 scenes x 10 frames.
jah_gpu_row(gi.tiers_one_reflection CLASS engine FRAMES 40
         COMMAND jahengine --script "${CMAKE_CURRENT_SOURCE_DIR}/tiers_one_reflection.js" --name gi.tiers_one_reflection
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.tiers_one_reflection PROPERTIES TIMEOUT 60 LABELS "engine")

# gi.tiers_reflection_mean — THE REFLECTION's MEAN DOES NOT DEPEND ON THE TIER (OLDWAYS-O4, the design's O4 test's second
# half): a mirror ball's reflected radiance (the rays alone, the rest's unfiltered reference) averaged over the ball reads
# at Low and Medium (the half-resolution trace) what it reads at Epic, within max(4 x the paired SE, 1 % of the mean);
# CONTROL: Epic with the wall only the rays see turned white differs by more than 4 SE (tiers_reflection_mean.js says the derivation and the
# red-once). Four views, 600 frames.
jah_gpu_row(gi.tiers_reflection_mean CLASS engine FRAMES 600
         COMMAND jahengine --script "${CMAKE_CURRENT_SOURCE_DIR}/tiers_reflection_mean.js" --test-doors --name gi.tiers_reflection_mean
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.tiers_reflection_mean PROPERTIES TIMEOUT 60 LABELS "engine")
jah_builds(jahengine ROWS gi.tiers_one_reflection gi.tiers_reflection_mean)   # jahengine --script <row>.js (the scripts read from the source tree)

# gi.back_face_blocks (GATHER-TRUTH-1 stage 9b; the architect's back-face law) — THE BACK OF A ONE-SIDED SURFACE IS THE
# INSIDE OF A SOLID: it blocks and answers no light in every reader (jah_rq_hit_radiance.glsl jahHitIsBack, one test). A
# closed room whose +z wall is one emissive one-sided quad facing OUT: (1) the room reads the codes of the same room with
# the quad's emission 0 at every pixel (the screen gather on the matte floor, the reflection's rays on the mirror floor);
# (2) CONTROL: its two-sided twin lights both; (3) a FAR hit (93 m, past the near length) on a one-sided back reads its
# two-sided twin's codes, above zero (back_face_blocks.js says the fixture and the red-once). Five views, 40 frames + 5
# read frames.
jah_gpu_row(gi.back_face_blocks CLASS engine FRAMES 45
         COMMAND jahengine --script "${CMAKE_CURRENT_SOURCE_DIR}/back_face_blocks.js" --test-doors --name gi.back_face_blocks
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.back_face_blocks PROPERTIES TIMEOUT 60 LABELS "engine")
jah_builds(jahengine ROWS gi.back_face_blocks)   # jahengine --script back_face_blocks.js (the script read from the source tree)

# gi.light_order (PHOTON-7 stage 1's read F3, F4) — THE SCENE'S LIGHT ORDER IS THE WORLD'S: twenty lamps of one key (more
# than a voxel's sixteen) created in two orders leave cascade 0's direct term bit-equal (ties by the world, never by
# creation order); 132 lamps in range of both boxes count the box over its 128 light slots. A fixture.
add_executable(test_gi_light_order test_gi_light_order.cpp)
set_target_properties(test_gi_light_order PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_light_order PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_light_order PRIVATE JahshakaEngine)
add_dependencies(test_gi_light_order JahshakaEngineMedia)
jah_gpu_row(gi.light_order CLASS engine COMMAND test_gi_light_order
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.light_order PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.light_order PROPERTIES JAHSHAKA_TEST_FRAMES 45)

# gi.changed_regions (PHOTON-7 stage 3, AB S1; L2) — ONE CHANGED-REGION LIST A FRAME SAYS WHERE THE WORLD CHANGED: a
# settled scene lists nothing for 600 frames; a lamp step lists exactly its old sphere joined with its new; a mover its
# swept box, its sun shadow (the box and the header's direction) and its lamp's sphere; a script move its old and new
# box and a material edit its wearer's box, re-voxelising only the cascades that hold it (A19 deleted); a sun change is
# the sun's overflow and a > 4x sun or sky step restarts; 129 movers merge at the cap and never overflow; a scroll's
# commit lists its injection boxes; the light passes' brick mask marks a lamp step's change only inside its spheres'
# cover (test_gi_changed_regions.cpp says the laws). A fixture.
add_executable(test_gi_changed_regions test_gi_changed_regions.cpp)
set_target_properties(test_gi_changed_regions PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_changed_regions PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_changed_regions PRIVATE JahshakaEngine)
add_dependencies(test_gi_changed_regions JahshakaEngineMedia)
jah_gpu_row(gi.changed_regions CLASS engine COMMAND test_gi_changed_regions
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.changed_regions PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.changed_regions PROPERTIES JAHSHAKA_TEST_FRAMES 1071)

# gi.card_oracle (PHOTON-7 stage 5, 5-1) — THE CARDS REFINE ONLY WHAT CHANGED, AND WHAT THEY KEEP IS STILL RIGHT: a lamp
# step on a carded court against an ORACLE (the same final state solved whole: the GI torn down and built again) - every
# lit texel of every resident card within one code of the oracle, the relit and the kept alike; the step relit the
# lamp's props and not every card; the far prop's direct half, outside the lamp's range, untouched
# (test_gi_card_oracle.cpp says the laws). A fixture.
add_executable(test_gi_card_oracle test_gi_card_oracle.cpp)
set_target_properties(test_gi_card_oracle PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_oracle PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_oracle PRIVATE JahshakaEngine)
add_dependencies(test_gi_card_oracle JahshakaEngineMedia)
jah_gpu_row(gi.card_oracle CLASS engine COMMAND test_gi_card_oracle
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_oracle PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.card_oracle PROPERTIES JAHSHAKA_TEST_FRAMES 355)

# gi.card_residency (PHOTON-7 stage 5, 5-2) — THE CARDS RESIDENT ARE THE ONES THE READERS READ, AND A WALK EQUALS A
# TELEPORT ON THEM: two sealed carded rooms that do not both fit the atlas, the gather's hits the readers; a walk from one
# to the other and a teleport compared at the second - its pillars carded, no outer face read, the first room's unread
# cards evicted, the read set resident in both runs (the values of the cards resident in both PRINTED, not yet a law:
# the cascades' placements are path-dependent until STORE-PLACEMENT-1), and the atlas compacting on a crowded
# room's arrivals (test_gi_card_residency.cpp says the laws). A fixture.
add_executable(test_gi_card_residency test_gi_card_residency.cpp)
set_target_properties(test_gi_card_residency PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_residency PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_residency PRIVATE JahshakaEngine)
add_dependencies(test_gi_card_residency JahshakaEngineMedia)
# TWO SESSIONS THAT SHARE A BOOT, A VERDICT A RUN (TEST-COST-1 B2, the lead's ruling (b) 2026-12-08; the fixture's header
# says each run's laws; irisgl/tests/support/session.h prints each verdict's ARM lines, session_run.py restarts the process after
# a verdict that crashed or timed out): the runs were one process before PHOTON-7
# stage 10's split (V2 plan 0.2: 12.4-16.9 s a row then; each its own row since, 4.7-10.6 s, each on its own boot):
#   gi.card_residency       walk (writes walk.snapshot), teleport ((1) (2) (3) against it; writes teleport.snapshot), pinned
#                           ((6) against walk.snapshot), late ((5) against teleport.snapshot)
#   gi.card_residency_held  in (writes held_in.snapshot), out ((8) L1 against it), crowded ((4))
# A verdict that reads another's snapshot is NOT RUN behind it when that one did not pass; each verdict holds the fixture's
# 10 s by its own ARM ms (call 9). RENAMED: gi.card_residency_pinned -> gi.card_residency.pinned, gi.card_residency_late ->
# gi.card_residency.late, gi.card_residency_crowded -> gi.card_residency_held.crowded. FRAMES: the split rows' own counts
# (2026-12-03, ROW-BUDGET-2's tip) summed: walk 333 + teleport 239 + pinned 239 + late 239; in 265 + out 258 + crowded 327.
set(_snaps "${CMAKE_CURRENT_BINARY_DIR}/work/card_residency")
file(MAKE_DIRECTORY "${_snaps}")
jah_gpu_row(gi.card_residency CLASS engine FRAMES 1050 VERDICTS walk teleport pinned late
         COMMAND ${JAH_SESSION_RUN} --row gi.card_residency --class engine
                 -- $<TARGET_FILE:test_gi_card_residency> gi.card_residency "${_snaps}" -- walk teleport pinned late
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
jah_gpu_row(gi.card_residency_held CLASS engine FRAMES 850 VERDICTS in out crowded
         COMMAND ${JAH_SESSION_RUN} --row gi.card_residency_held --class engine
                 -- $<TARGET_FILE:test_gi_card_residency> gi.card_residency_held "${_snaps}" -- in out crowded
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
jah_builds(test_gi_card_residency ROWS gi.card_residency gi.card_residency_held)
set_tests_properties(gi.card_residency gi.card_residency_held PROPERTIES TIMEOUT 60 LABELS "engine")
set_property(TEST gi.card_residency gi.card_residency_held APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# gi.gather_sliver (PHOTON-7 stage 10) — THE GRID ANSWERS EVERY PIXEL: a 1-px sliver of a wall seen past two black
# plates (between them, and at the view's edge) is answered by a probe on every settling frame, its noise within the
# open wall's, and held within a code of the plate-free view's; the placement's ms printed at 1080p, High and Epic
# (test_gi_gather_sliver.cpp says the laws). A fixture.
add_executable(test_gi_gather_sliver test_gi_gather_sliver.cpp)
set_target_properties(test_gi_gather_sliver PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_gather_sliver PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_gather_sliver PRIVATE JahshakaEngine)
add_dependencies(test_gi_gather_sliver JahshakaEngineMedia)
jah_gpu_row(gi.gather_sliver CLASS engine COMMAND test_gi_gather_sliver
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.gather_sliver PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.gather_sliver PROPERTIES JAHSHAKA_TEST_FRAMES 833)

# gi.card_lamp_shadow (PHOTON-7 stage 5, 5-3) — THE CARDS SEE LAMP SHADOWS, TRACED: a blocker between a lamp and a
# carded floor - the card's direct half 0 in the umbra and the lamp's closed form past it (R12), and
# the shadow following the moved MOVER (the movable channel: its LampShadow region, inside the lamp's range) within a
# code of a whole re-solve
# (test_gi_card_lamp_shadow.cpp says the laws). A fixture.
add_executable(test_gi_card_lamp_shadow test_gi_card_lamp_shadow.cpp)
set_target_properties(test_gi_card_lamp_shadow PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_lamp_shadow PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_lamp_shadow PRIVATE JahshakaEngine)
add_dependencies(test_gi_card_lamp_shadow JahshakaEngineMedia)
# (TWO ROWS, PHOTON-7 stage 7: whole past a fixture's 10 s budget - each part its own fixture: the lamp's two shadows
# (1), (2); `_area` the area light's form factor, penumbra and pixel arms (3), (4), (6)-(8) (the no-ray route's (9), (10) archived
# by NO-RAY-CUT-1, 2026-10-30);
# every bar unchanged.)
jah_gpu_row(gi.card_lamp_shadow CLASS engine COMMAND test_gi_card_lamp_shadow lamp
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
jah_gpu_row(gi.card_lamp_shadow_area CLASS engine COMMAND test_gi_card_lamp_shadow area photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_lamp_shadow gi.card_lamp_shadow_area PROPERTIES
                     ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.card_lamp_shadow PROPERTIES JAHSHAKA_TEST_FRAMES 283)
set_tests_properties(gi.card_lamp_shadow_area PROPERTIES JAHSHAKA_TEST_FRAMES 557)
# ...and the lamp's two shadows on the new module's cards, whose rays start on their own true lines
jah_gpu_row(gi.card_lamp_shadow_photon CLASS engine FRAMES 283 COMMAND test_gi_card_lamp_shadow lamp photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_lamp_shadow_photon PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.area_follow (PHOTON-7 stage 8B, B2; a builder's row, archived at the merge) — THE AREA LIGHT'S VISIBILITY RESTS
# PER TEXEL: a movable block slides under an area light; the far penumbra of a still plate keeps its rest bit for bit
# through the move, the block's shadow follows it, the view holds again within n^2 + 8 frames
# (test_gi_area_follow.cpp says the laws). A fixture.
add_executable(test_gi_area_follow test_gi_area_follow.cpp)
set_target_properties(test_gi_area_follow PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_area_follow PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_area_follow PRIVATE JahshakaEngine)
add_dependencies(test_gi_area_follow JahshakaEngineMedia)
jah_gpu_row(gi.area_follow CLASS engine COMMAND test_gi_area_follow
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.area_follow PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.area_follow PROPERTIES JAHSHAKA_TEST_FRAMES 420)

# gi.area_bits_still - THE AREA LIGHTS' VISIBILITY IS STILL IN BOTH EYES: a bit a stratum, nothing averaged (test_gi_area_bits.cpp says the
# law). A fixture.
add_executable(test_gi_area_bits test_gi_area_bits.cpp)
set_target_properties(test_gi_area_bits PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_area_bits PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_area_bits PRIVATE JahshakaEngine)
add_dependencies(test_gi_area_bits JahshakaEngineMedia)
jah_gpu_row(gi.area_bits_still CLASS engine COMMAND test_gi_area_bits
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.area_bits_still PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.area_bits_still PROPERTIES JAHSHAKA_TEST_FRAMES 313)

# gi.soft_mover_ghost / gi.mover_bus_sky (PHOTON-7 stage 8A, A1; ONE_PICTURE B2) — A MOVER IS GI GEOMETRY, by region:
# a door opened in play leaves no closed-door voxel or bounce (the store at rest is a fresh build's - geometry bit for
# bit, light within a code), and a bus 10 m away occludes the floor's sky share (the store took it where it stopped,
# the floor beside it darker than the empty court's), the region's price printed; and a mover removed with GI off is
# owed to no chain (gi.mover_gi_off_removal, NONDET-1 1a)
# (test_gi_mover_geometry.cpp says the laws). A fixture, five rows (one proof each, each under the fixture's 10 s).
add_executable(test_gi_mover_geometry test_gi_mover_geometry.cpp)
set_target_properties(test_gi_mover_geometry PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_mover_geometry PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_mover_geometry PRIVATE JahshakaEngine)
add_dependencies(test_gi_mover_geometry JahshakaEngineMedia)
jah_gpu_row(gi.soft_mover_ghost CLASS engine COMMAND test_gi_mover_geometry ghost
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
jah_gpu_row(gi.mover_bus_sky CLASS engine COMMAND test_gi_mover_geometry bus
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.soft_mover_ghost gi.mover_bus_sky PROPERTIES
                     ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.soft_mover_ghost PROPERTIES JAHSHAKA_TEST_FRAMES 249)
set_tests_properties(gi.mover_bus_sky PROPERTIES JAHSHAKA_TEST_FRAMES 234)

# gi.feedback_closed_box.* (BISTRO-REST-1, the owner's order 2026-11-02: "create a real test
# and test it with that first") - PHOTON'S FEEDBACK AGAINST CLOSED FORMS AT THE RAY TIER, the voxel store read directly;
# test_gi_feedback_closed_box.cpp derives each law. One step a row (the fixture's 10 s budget). Fixtures.
#   (i)   THE FIXED POINT IS THE OPERATOR's (rows .fixed of the box and the pair; GATHER-TRUTH-1 stage 0): at the first
#         rest, the Jacobi door on cascade 0 with the write hold lifted inside it, N traced passes (a tenth of a code of
#         truncation), every surface voxel within the lobe-true reference's bound + a code + the orbit floor
#         0.5 / (1 - rho) steps of its reference cell (tests/gi/reference/box_feedback.ref, pair_feedback.ref).
#   (ii') MONOTONE TO THE NEW FIXED POINT, per voxel - after a step up the old fixed point is a sub-solution of a positive
#         operator, so every update in any order keeps each voxel non-decreasing and at most its new fixed point (a step
#         down the mirror), within one store step. The box's and the pair's steps are material swaps (setNodeMaterial),
#         the lamp's relights. The pair's up and down parts at an outer albedo 0.7 (their frames' derivation in the fixture).
#   (iii) A REST IS A REST - for 2 x lightWorkFrames + 2 frames nothing owed, no brick resumed or passed, the half store the
#         same word for word (Scene::giHalfStoreWords). Every row; green everywhere.
#   THE PICTURE after the lamp's step up, judged by tests/support/rise_law.py (gi.hold_after_stop (f)'s law) in the wrapper
#         feedback_lamp.sh, on the real gather (StillPicture): .lamp.up at 64 x 64 and .room at gi.hold_after_stop's
#         960 x 540 with the cards - green (guards).
#   .room_geom: the room part in photon-room's shell (gi.hold_after_stop (f)'s reproduction, BISTRO-REST-1): 8 m tall, its
#         ceiling in cascade 1 alone at Epic; the picture's rise law after the lamp step. DECLARED RED to FEEDBACK-ORDER-1
#         (the lead, 2026-11-02): the brick scheduler - an outer cascade budget-starved and passed in cursor order
#         (cascade 1 at 113 bricks a frame over ~3000 active: a sweep of ~28 frames) delivers its input to cascade 0 in
#         waves, and the picture bursts as each lands; photon-7's own (red there too, (ii') with it), shown here because
#         the level-0 hit read reads the ceiling's own cascade-1 half (B's footprint read hid it). gi.hold_after_stop (f)
#         is the same red on photon-room. The set-aside first fix and its numbers: spikes/feedback-order-1/.
#   ROUTES (declared in the fixture, asserted on the first frame - URGENT #146): the picture parts (.lamp.*, .room,
#         .room_geom) StillPicture - the screen-probe gather, the store, the field (and .room's the cards); the store parts
#         (.up, .down, .scroll, the pair) Live - the screen-probe gather (since ROUTE-ROWS-1 stage 0) and the store
#         (store laws only; the view exists to tick the frame). GI live at the shipped default updateBudget 1 everywhere.
#   (iv)  A HALF IS HIDDEN ONLY WHERE ITS START LIES INSIDE CLOSED GEOMETRY (row .open, GATHER-TRUTH-1 stage 1's control):
#         the emitting floor slab under a one-sided open quad whose BACK it sees - every floor-top half under the quad keeps
#         at least its emission (0 halves lost); red under a back-face rule ("any ray met a back face": 4096 of 4096 lost).
#   (v)   A RELIGHT KEEPS THE MARK (row .relight, GATHER-TRUTH-1 stage 1): a lamp switched on in the sealed box at its first
#         rest (a whole injection of both stores) - every half hidden before it holds nothing in either store on the first
#         frame the relight lands (the light injection reads the mark; red without it: 8,101 halves back).
#   (i')  THE MARK in .fixed: every inner-skin half holds its light; the slabs' hidden halves (above zero) hold nothing in
#         either store.
#   .scroll: gi.scroll_slab G's two-cascade chain at High, a pinned cascade-0 scroll bringing an emissive panel in - it comes
#         to rest and (iii) holds after it.
add_executable(test_gi_feedback_closed_box test_gi_feedback_closed_box.cpp)
set_target_properties(test_gi_feedback_closed_box PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_feedback_closed_box PRIVATE
    JAH_GI_REFERENCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/reference/"
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_feedback_closed_box PRIVATE JahshakaEngine)
add_dependencies(test_gi_feedback_closed_box JahshakaEngineMedia)

# gi.reference_lambert_limit / gi.reference_separable / gi.reference_lookup (GATHER-TRUTH-1 stage 0) - THE LOBE-TRUE
# REFERENCE's OWN LAWS on the CPU (test_gi_reference.cpp states them): the generator's Lambertian mode is the closed forms
# (the box's E / (1 - a') within a tenth of a store step, the pair's two-surface form to 1e-12); Form B's separable mode
# is its exact lobe, diffuse only (1e-12 pointwise, 1e-9 through the pair's solve); every inner-skin voxel of the
# fixtures' lattice has its data file's row and every data file carries the sources' sha. The generator's code
# (tests/gi/reference/, run by hand by run.sh) compiled into one row a part. Pure arithmetic: no display.
add_executable(test_gi_reference test_gi_reference.cpp)
set_target_properties(test_gi_reference PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
# (reference/lobe.h spells "irisgl/lab/ggx_albedo.h", and its bytes are the references' law: a header of that name forwards it)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lobe_spelling/irisgl/lab/ggx_albedo.h" CONTENT "#include \"lab/ggx_albedo.h\"\n")
target_include_directories(test_gi_reference PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/lobe_spelling ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_gi_reference PRIVATE JAH_SOURCE_DIR="${JAH_IRISGL_DIR}")
# (the generator's solves at -O2, so the row keeps its budget in a Debug tree; its OpenMP pragmas run single-threaded)
target_compile_options(test_gi_reference PRIVATE -O2 -Wno-unknown-pragmas)
foreach(_part lambert_limit separable lookup)
    add_test(NAME gi.reference_${_part} COMMAND test_gi_reference ${_part} WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(gi.reference_${_part} PROPERTIES LABELS "gi" TIMEOUT 60 JAHSHAKA_TEST_FRAMES 0)
    jah_no_display(gi.reference_${_part})
endforeach()

# gi.card_law (BISTRO-REST-1) - A CARD TEXEL NEVER SENDS NEGATIVE LIGHT, AND ITS MOVE RULE READS EVERY VALID REFERENCE AS
# ONE: the shipped stored terms, read and move (jah_card_view.glsl, through Engine::giLaw's test-only job) - the read never
# negative, the cut's residual within F's one rounding, no 3e38 from a finite reference, an unchanged re-march silent
# (test_gi_card_law.cpp says the laws). An engine fixture: one dispatch.
add_executable(test_gi_card_law test_gi_card_law.cpp)
set_target_properties(test_gi_card_law PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_law PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_law PRIVATE JahshakaEngine)
add_dependencies(test_gi_card_law JahshakaEngineMedia)
jah_gpu_row(gi.card_law CLASS engine FRAMES 2 COMMAND test_gi_card_law
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_law PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.hit_reads_table (PHOTON-REBUILD P3) - A RAY's HIT READS THE MATERIAL THE RASTER SHADES WITH: the material table's row
# decoded on the card as the host decodes it, a 1024-texel map's exact texel, the cone's level, the normal map's frame, an
# Unlit surface, a map not written refused and counted, a cut-out's texel from both sides (test_gi_hit_reads_table.cpp says
# the laws). An engine fixture: rays through Scene::hitMaterials's test-only job.
add_executable(test_gi_hit_reads_table test_gi_hit_reads_table.cpp)
set_target_properties(test_gi_hit_reads_table PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_hit_reads_table PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_hit_reads_table PRIVATE JahshakaEngine)
add_dependencies(test_gi_hit_reads_table JahshakaEngineMedia)
jah_gpu_row(gi.hit_reads_table CLASS engine FRAMES 24 COMMAND test_gi_hit_reads_table
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.hit_reads_table PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.lobe_parity (MATERIAL-ENERGY-1 stage 4) - THE COUPLED DIFFUSE LOBE THE RAY JOBS COMPILE IS THE PIXEL'S: the fork's
# JahBrdf / JahSpecularAlbedo as the build unwraps them for the ray jobs and the card's read (jah_card_view.glsl), on the
# GPU through Engine::giLaw's test-only job, against the same fork text compiled as C++ (irisgl/tests/support/lobe_energy.h) and
# the card's store-and-read route against the pixel's lobe (test_gi_lobe_parity.cpp says the laws). An engine fixture: one
# dispatch.
include(${JAH_IRISGL_DIR}/tests/support/glsl_as_cpp.cmake)
add_executable(test_gi_lobe_parity test_gi_lobe_parity.cpp)
set_target_properties(test_gi_lobe_parity PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_lobe_parity PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_include_directories(test_gi_lobe_parity PRIVATE ${JAH_IRISGL_DIR}/engine/src)
jah_glsl_as_cpp(test_gi_lobe_parity OUT jah_lobe_pieces.h
    PIECES "${OGRE_NEXT_HLMS_SOURCE_DIR}/Pbs/Any/JahBrdf_piece_all.any"
           "${OGRE_NEXT_HLMS_SOURCE_DIR}/Pbs/Any/JahSpecularAlbedo_piece_all.any"
    OUT_PARAMS 12 ARRAYS 0)
target_link_libraries(test_gi_lobe_parity PRIVATE JahshakaEngine)
add_dependencies(test_gi_lobe_parity JahshakaEngineMedia)
jah_gpu_row(gi.lobe_parity CLASS engine FRAMES 2 COMMAND test_gi_lobe_parity
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.lobe_parity PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.leak_room (restored for PHOTON-7 stage 5, 5-3; held at 163d90223 in archive/tests/gi) — THE LEAK THROUGH A WALL,
# the field's and THE CARDS': a sealed room with a lamp inside and a red one outside, the red that reaches the inside
# is the leak (test_gi_leak_room.cpp says the laws). A fixture.
add_executable(test_gi_leak_room test_gi_leak_room.cpp)
set_target_properties(test_gi_leak_room PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_leak_room PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_leak_room PRIVATE JahshakaEngine)
add_dependencies(test_gi_leak_room JahshakaEngineMedia)
# ONE ROW A PROOF (V2 plan 0.2, the lead's ruling 2026-11-21: the three proofs in one process ran 10.4 s): .bars (the leak
# through a wall at four thicknesses, the field on the chain), .seam (the fold's seam: a curved single-sided surface is one
# surface), .cards (the leak on a carded wall, card against the store). Each part builds its own scenes from nothing: none
# REQUIRES another. FRAMES each part's own count (its fixture prints it).
foreach(_pf "cards|248")
    string(REPLACE "|" ";" _p "${_pf}")
    list(GET _p 0 _part)
    list(GET _p 1 _f)
    jah_gpu_row(gi.leak_room.${_part} CLASS engine FRAMES ${_f} COMMAND test_gi_leak_room ${_part}
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(gi.leak_room.${_part} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
endforeach()

# gi.relight_credit (stage 5's read B1) — A LAMP'S RELIGHT AFTER A SHADER WAIT SPENDS ONE FRAME'S COUNT: the test door
# gi.relightShaderHold holds every cascade's relight 40 frames over a lamp step; then no frame relights more than the
# count plus the spending cascades' credit caps (test_gi_relight_credit.cpp says the laws). A fixture.
add_executable(test_gi_relight_credit test_gi_relight_credit.cpp)
set_target_properties(test_gi_relight_credit PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_relight_credit PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_relight_credit PRIVATE JahshakaEngine)
add_dependencies(test_gi_relight_credit JahshakaEngineMedia)
jah_gpu_row(gi.relight_credit CLASS engine FRAMES 410 COMMAND test_gi_relight_credit
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.relight_credit PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.opaque_bindings (PHOTON-7 stage 7, 7-1) — THE OPAQUE PASSES READ ONLY SCREEN-SPACE GI (L4): the door
# (PhotonStatus.h photonPassBindings) lists every Photon texture each named colour pass binds; at every tier on a ray
# chain and a live offscreen chain (the no-ray chain's arm archived by NO-RAY-CUT-1, 2026-10-30) the opaque passes list
# only the five screen products, and the refractives pass (the
# control) a world cache (test_gi_opaque_bindings.cpp says the laws). Red on the base; the ray arms green at 7-5, the
# live arms at 7-6. A fixture.
add_executable(test_gi_opaque_bindings test_gi_opaque_bindings.cpp)
set_target_properties(test_gi_opaque_bindings PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_opaque_bindings PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_opaque_bindings PRIVATE JahshakaEngine)
add_dependencies(test_gi_opaque_bindings JahshakaEngineMedia)
jah_gpu_row(gi.opaque_bindings CLASS engine FRAMES 249 COMMAND test_gi_opaque_bindings
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.opaque_bindings PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# ...and ITS TWIN on the new Photon: the one world cache a pass binds is the far cache.
jah_gpu_row(gi.opaque_bindings_photon CLASS engine FRAMES 250 COMMAND test_gi_opaque_bindings photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.opaque_bindings_photon PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.emitter_energy (energy is conserved) - AN EMITTER KEEPS ITS LIGHT AT ANY E, in the new Photon (photon.module): a sealed
# room with every slab emitting E = 100 and 1000; the cards' emissive capture holds E and the light the probes bring the
# pixels, over E, is the same in both (test_gi_emitter_energy.cpp says the laws). A fixture.
add_executable(test_gi_emitter_energy test_gi_emitter_energy.cpp)
set_target_properties(test_gi_emitter_energy PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_emitter_energy PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_emitter_energy PRIVATE JahshakaEngine)
add_dependencies(test_gi_emitter_energy JahshakaEngineMedia)
jah_gpu_row(gi.emitter_energy CLASS engine FRAMES 250 COMMAND test_gi_emitter_energy
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.emitter_energy PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.sealed_hall (PHOTON-7 stage 10-3, R3; L9: a sky read with no visibility is light through a
# wall) - A SEALED HALL WIDER THAN THE FIELD'S WINDOW IS DARK INSIDE in every frame from the GI's build to rest, an area
# light over its roof and the sky outside (test_gi_sealed_hall.cpp says the laws). RED before: the ray tier's integrate
# fell back to the environment's diffuse past the field's window. The ray tier (its no-ray row archived by NO-RAY-CUT-1,
# 2026-10-30). A fixture.
add_executable(test_gi_sealed_hall test_gi_sealed_hall.cpp)
set_target_properties(test_gi_sealed_hall PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_sealed_hall PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_sealed_hall PRIVATE JahshakaEngine)
add_dependencies(test_gi_sealed_hall JahshakaEngineMedia)
jah_gpu_row(gi.sealed_hall CLASS engine FRAMES 430 COMMAND test_gi_sealed_hall ray
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.sealed_hall PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.long_hall (PHOTON-7 stage 10-3, R4; L9: "ran out of distance" is not a miss) - A SEALED HALL LONGER THAN THE
# CASCADES' REACH IS DARK IN ITS SURFACE CACHE: no inner-face card texel holds one code of the roof's (the cards' rays
# run to the world's exit; test_gi_long_hall.cpp says the law). RED before: a ray that reached the outermost cascade's
# radius read the sky. A fixture.
add_executable(test_gi_long_hall test_gi_long_hall.cpp)
set_target_properties(test_gi_long_hall PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_long_hall PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_long_hall PRIVATE JahshakaEngine)
add_dependencies(test_gi_long_hall JahshakaEngineMedia)
jah_gpu_row(gi.long_hall CLASS engine FRAMES 510 COMMAND test_gi_long_hall
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.long_hall PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.sealed_sky, gi.sealed_sky_epic (L9) - THE SKY CANNOT LIGHT A SEALED ROOM, on every store of the new Photon that carries it (photon.module): a
# closed box under a uniform sky at High and at Epic (there the captured cube too), its control the roof; the cards, the pixel's diffuse and
# specular (two metal panels), every frame of a teleport into the box (test_gi_sealed_sky_photon.cpp says the laws).
add_executable(test_gi_sealed_sky_photon test_gi_sealed_sky_photon.cpp)
# the old module's row gi.sealed_sky_shift runs this one (tests/gi/CMakeLists.txt); it leaves with that module
add_executable(test_gi_sealed_sky test_gi_sealed_sky.cpp)
foreach(_t test_gi_sealed_sky_photon test_gi_sealed_sky)
    set_target_properties(${_t} PROPERTIES
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
        INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
    target_compile_definitions(${_t} PRIVATE
        JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
        JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
    target_link_libraries(${_t} PRIVATE JahshakaEngine)
    add_dependencies(${_t} JahshakaEngineMedia)
endforeach()
jah_gpu_row(gi.sealed_sky CLASS engine COMMAND test_gi_sealed_sky_photon ray photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
jah_gpu_row(gi.sealed_sky_epic CLASS engine COMMAND test_gi_sealed_sky_photon epic photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.sealed_sky gi.sealed_sky_epic PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.sealed_sky PROPERTIES JAHSHAKA_TEST_FRAMES 3520)
set_tests_properties(gi.sealed_sky_epic PROPERTIES JAHSHAKA_TEST_FRAMES 7380)

# gi.card_trace_calls - THE CARDS' BOUNCE COUNTS ITS TRACE CALLS AND THE COUNT IS CONSERVED (photon.module): in a roofless matte
# room every call is a ray's near query or its far one, every texel sends the schedule's rays, every ray is answered once, all
# exact. Prints the GPU time a call (test_gi_card_trace_calls.cpp).
add_executable(test_gi_card_trace_calls test_gi_card_trace_calls.cpp)
set_target_properties(test_gi_card_trace_calls PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_trace_calls PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_trace_calls PRIVATE JahshakaEngine)
target_include_directories(test_gi_card_trace_calls PRIVATE ${JAH_IRISGL_DIR}/engine/src)
add_dependencies(test_gi_card_trace_calls JahshakaEngineMedia)
jah_gpu_row(gi.card_trace_calls CLASS engine FRAMES 76 COMMAND test_gi_card_trace_calls
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_trace_calls PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.card_trace_calls.area - ...BESIDE FOUR AREA LIGHTS: no frame's hits ask more lights than the schedule's header charges, and a still
# frame's charge is the header's for its texels, exact.
jah_gpu_row(gi.card_trace_calls.area CLASS engine FRAMES 120 COMMAND test_gi_card_trace_calls area
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_trace_calls.area PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.uncarded_calls - A HIT NO CARD ANSWERS SENDS ONE SHADOW RAY AT MOST (photon.module): a carded room, a block with no cards, four
# lamps; exact, for the cards' rays and the screen's (test_gi_uncarded_calls.cpp).
add_executable(test_gi_uncarded_calls test_gi_uncarded_calls.cpp)
set_target_properties(test_gi_uncarded_calls PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_uncarded_calls PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_uncarded_calls PRIVATE JahshakaEngine)
target_include_directories(test_gi_uncarded_calls PRIVATE ${JAH_IRISGL_DIR}/engine/src)
add_dependencies(test_gi_uncarded_calls JahshakaEngineMedia)
jah_gpu_row(gi.uncarded_calls CLASS engine FRAMES 76 COMMAND test_gi_uncarded_calls
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.uncarded_calls PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.origin_on_line - a ray leaves a two-sided sheet on its own line and meets the strips 5 mm above it, in both eyes (photon.module;
# test_gi_origin_on_line.cpp says the law).
add_executable(test_gi_origin_on_line test_gi_origin_on_line.cpp)
set_target_properties(test_gi_origin_on_line PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_origin_on_line PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_origin_on_line PRIVATE JahshakaEngine)
target_include_directories(test_gi_origin_on_line PRIVATE ${JAH_IRISGL_DIR}/engine/src)
add_dependencies(test_gi_origin_on_line JahshakaEngineMedia)
jah_gpu_row(gi.origin_on_line CLASS engine FRAMES 156 COMMAND test_gi_origin_on_line
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.origin_on_line PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.origin_past_back - a ray from a level drawn inside the traced body begins past the face it leaves by, in both eyes (photon.module;
# test_gi_origin_past_back.cpp says the laws; the bodies are baked by the product's bake, the document graph's).
add_executable(test_gi_origin_past_back test_gi_origin_past_back.cpp ../atom/cluster_fixtures.cpp
    ${JAH_IRISGL_DIR}/mirror/scenemirror.cpp)
set_target_properties(test_gi_origin_past_back PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(test_gi_origin_past_back PRIVATE ${JAH_IRISGL_DIR}/engine/src ${JAH_IRISGL_DIR}/thirdparty/bullet3/src)
target_link_libraries(test_gi_origin_past_back PRIVATE IrisGL Qt6::Gui)
target_compile_options(test_gi_origin_past_back PRIVATE -O2)
jah_document_graph(test_gi_origin_past_back)
jah_gpu_row(gi.origin_past_back CLASS engine FRAMES 526 COMMAND test_gi_origin_past_back
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.origin_past_back PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.far_shut_box - no light enters a shut box the far cache's coarse probes hardly see (photon.module; test_gi_far_shut_box.cpp says the law).
add_executable(test_gi_far_shut_box test_gi_far_shut_box.cpp)
set_target_properties(test_gi_far_shut_box PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_far_shut_box PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_far_shut_box PRIVATE JahshakaEngine)
target_include_directories(test_gi_far_shut_box PRIVATE ${JAH_IRISGL_DIR}/engine/src)
add_dependencies(test_gi_far_shut_box JahshakaEngineMedia)
jah_gpu_row(gi.far_shut_box CLASS engine FRAMES 305 COMMAND test_gi_far_shut_box
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.far_shut_box PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.far_pane - a blended pane reads the far cache, still and as the head moves (photon.module; test_gi_far_pane.cpp says the law).
add_executable(test_gi_far_pane test_gi_far_pane.cpp)
set_target_properties(test_gi_far_pane PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_far_pane PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_far_pane PRIVATE JahshakaEngine)
target_include_directories(test_gi_far_pane PRIVATE ${JAH_IRISGL_DIR}/engine/src)
add_dependencies(test_gi_far_pane JahshakaEngineMedia)
jah_gpu_row(gi.far_pane CLASS engine FRAMES 325 COMMAND test_gi_far_pane
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.far_pane PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.far_pane_eyes - the pane's reflection by the ray, by the cache and by both, in the two eyes of a stereo view.
jah_gpu_row(gi.far_pane_eyes CLASS engine FRAMES 445 COMMAND test_gi_far_pane mirror
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.far_pane_eyes PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.far_no_pop - the pane half: a pane never pops as the head walks over a level's edge, nor falls after a lamp's step up.
jah_gpu_row(gi.far_no_pop CLASS engine FRAMES 423 COMMAND test_gi_far_pane step
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.far_no_pop PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.far_no_pop_opaque - its opaque half, on the screen probes' own published error: a PRINT (`measure`), the noise at rest passes the
# same bar (the view's mean error against the largest pixel), so a pop cannot be told from it. Its control alone is judged.
jah_gpu_row(gi.far_no_pop_opaque CLASS engine FRAMES 484 COMMAND test_gi_far_pane opaque
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.far_no_pop_opaque PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "measure;engine")

# gi.mover_sky - THE TWIN of gi.mover_bus_sky on the new Photon (photon.module): a mover with no card takes its share of the floor's
# sky and gives it back (test_gi_photon_twins.cpp says the laws).
# gi.refused_hits - THE TWIN of gi.hit_list_demand: a ray whose hit cannot be read is no sample, on the cards and in the picture.
add_executable(test_gi_photon_twins test_gi_photon_twins.cpp)
set_target_properties(test_gi_photon_twins PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_photon_twins PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_photon_twins PRIVATE JahshakaEngine)
target_include_directories(test_gi_photon_twins PRIVATE ${JAH_IRISGL_DIR}/engine/src)
add_dependencies(test_gi_photon_twins JahshakaEngineMedia)
jah_gpu_row(gi.mover_sky CLASS engine FRAMES 1811 COMMAND test_gi_photon_twins bus
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.mover_sky PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.cardless_scene - a scene where nothing has a card has its far light: a wall lit by the floor alone, as where every card is refused.
jah_gpu_row(gi.cardless_scene CLASS engine FRAMES 3150 COMMAND test_gi_photon_twins cardless
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.cardless_scene PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.mirror_far_copy - a mirror shows the far copy past the near ray, never the sky: a floor's light, the wall at 260 m and at 130.
jah_gpu_row(gi.mirror_far_copy CLASS engine FRAMES 3550 COMMAND test_gi_photon_twins far_copy
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.mirror_far_copy PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.rigged_bounce - a skinned mesh held at one pose lights a floor as the same static triangles do.
jah_gpu_row(gi.rigged_bounce CLASS engine FRAMES 4150 COMMAND test_gi_photon_twins rigged
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.rigged_bounce PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.far_world_anchored - the far cache's light at a wall is the same from two places of the head.
jah_gpu_row(gi.far_world_anchored CLASS engine FRAMES 7500 COMMAND test_gi_photon_twins anchored
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.far_world_anchored PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.window_light - THE TWIN of gi.photon_window: a room lit through a pane holds what the pane passes of the open room's light.
jah_gpu_row(gi.window_light CLASS engine FRAMES 2841 COMMAND test_gi_photon_twins window
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.window_light PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
jah_gpu_row(gi.refused_hits CLASS engine FRAMES 2958 COMMAND test_gi_photon_twins refused
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.refused_hits PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")

# gi.glass_pass (PHOTON-7 10-4, R6; L9) — A PANE IS SHADED BY THE LIGHT THAT REACHES IT, NEVER BY THE SURFACE BEHIND IT: a
# pane before a lamp-lit niche in a black world, its four blending modes against the hole (test_gi_glass_pass.cpp says the
# laws; red on the base: Glass, Additive and Modulate drew in the opaque pass and read the screen products of the wall
# behind them). A fixture, the ray tier (its no-ray row archived by NO-RAY-CUT-1, 2026-10-30).
add_executable(test_gi_glass_pass test_gi_glass_pass.cpp)
set_target_properties(test_gi_glass_pass PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_glass_pass PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_glass_pass PRIVATE JahshakaEngine)
add_dependencies(test_gi_glass_pass JahshakaEngineMedia)
jah_gpu_row(gi.glass_pass CLASS engine COMMAND test_gi_glass_pass ray photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.glass_pass PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.glass_pass PROPERTIES JAHSHAKA_TEST_FRAMES 2709)

# gi.glass_escape (PHOTON-7 10-4, the R4 carry, design (D); L9) — A BLENDED PANE'S REFLECTION OF WHAT LIES BEYOND THE VOXEL
# CHAIN IS WHAT IS THERE: a metal mirror pane in a black world turned onto an emissive wall 120 m out (past the outermost
# cascade); Blend, Glass and Refractive at alpha 1 against the same pane opaque (the traced reflection's answer), and the
# stacked-glass limit measured (test_gi_glass_escape.cpp says the laws; red before (D): the blended pane's escapes read the
# black environment). A fixture, the ray tier.
add_executable(test_gi_glass_escape test_gi_glass_escape.cpp)
set_target_properties(test_gi_glass_escape PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_glass_escape PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_glass_escape PRIVATE JahshakaEngine)
add_dependencies(test_gi_glass_escape JahshakaEngineMedia)
jah_gpu_row(gi.glass_escape CLASS engine COMMAND test_gi_glass_escape trace
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.glass_escape PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 548)
# ...and its WEIGHT half (a row of its own: each fixture under the 10 s budget): the record's weight against the fragment's
# own environment term, the bright sky and the sky past the fixed point's top (the fix round's F11)
jah_gpu_row(gi.glass_escape_weight CLASS engine COMMAND test_gi_glass_escape weight
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.glass_escape_weight PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 422)
# ...and THEIR TWINS on the new Photon (photon.module): the pane's whole narrow lobe by one ray from its surface.
jah_gpu_row(gi.photon_glass CLASS engine FRAMES 663 COMMAND test_gi_glass_escape trace photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
jah_gpu_row(gi.photon_glass_weight CLASS engine FRAMES 692 COMMAND test_gi_glass_escape weight photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.photon_glass gi.photon_glass_weight PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")

# gi.photon_window (PHOTON-7 10-4, item 2; L9) — A WINDOW PASSES THE LIGHT ITS MATERIAL PASSES, ON EVERY PATH: gi.sealed_sky's
# room with a 1 m pane in its roof (Glass / Blend / Refractive at alpha 0.1) against a hole, under a white sky and a sun
# through the opening; every reader (the sun patch, the room's diffuse and the mirror's specular in the pixel, the cards, the
# voxels, the field) = (1 - alpha) x the hole's within the paired readings' 2 SE + a code (test_gi_photon_window.cpp says the
# laws; red on the base on every traced path: the caches, the shadow maps and the traced sun hold the pane opaque). A
# fixture, the ray tier.
add_executable(test_gi_photon_window test_gi_photon_window.cpp)
set_target_properties(test_gi_photon_window PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_photon_window PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_photon_window PRIVATE JahshakaEngine)
add_dependencies(test_gi_photon_window JahshakaEngineMedia)
# One row a light: gi.photon_window the sky and the sun (R8's sun patch), gi.photon_window_sky the sky alone (R7's
# transmission of the sky's light), gi.photon_window_wall the sky alone through the window turned into the +z wall (the
# pane's faces along z: GT-1 stage 7's voxel-ray z-face misread, NONDET-1's class); the ray tier (the no-ray rows archived
# by NO-RAY-CUT-1, 2026-10-30).
foreach(_light sun sky wall)
    set(_name gi.photon_window)
    if(NOT _light STREQUAL "sun")
        string(APPEND _name "_${_light}")
    endif()
    jah_gpu_row(${_name} CLASS engine COMMAND test_gi_photon_window ray ${_light}
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(${_name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                         TIMEOUT 60 LABELS "engine")
endforeach()
set_tests_properties(gi.photon_window PROPERTIES JAHSHAKA_TEST_FRAMES 368)
set_tests_properties(gi.photon_window_sky PROPERTIES JAHSHAKA_TEST_FRAMES 329)
set_tests_properties(gi.photon_window_wall PROPERTIES JAHSHAKA_TEST_FRAMES 243)

# gi.voxel_casters.object / .light (GATHER-TRUTH-1 stage 7, the lead's ruling (b) and the owner's word 2026-11-30) — WHAT
# CASTS IN THE RASTER SUN CASTS IN THE VOXELS' DIRECT: "object": a castShadows=false slab leaves the floor under it at the
# open floor's direct (>= 0.98), a casting one shadows it (<= 0.02; the control) - the light injection's shadow ray
# (jah_voxel_ray.glsl under JAH_VOX_RAY_CASTERS) reads the caster share; "light": a sun whose castShadows is off leaves
# both floors unshadowed (>= 0.98) - the injection takes no shadow ray for it (test_gi_voxel_casters.cpp says the law).
# A fixture.
add_executable(test_gi_voxel_casters test_gi_voxel_casters.cpp)
set_target_properties(test_gi_voxel_casters PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_voxel_casters PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_voxel_casters PRIVATE JahshakaEngine)
add_dependencies(test_gi_voxel_casters JahshakaEngineMedia)
foreach(_arm object light)
    jah_gpu_row(gi.voxel_casters.${_arm} CLASS engine COMMAND test_gi_voxel_casters ${_arm}
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(gi.voxel_casters.${_arm} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                         TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 32)
endforeach()

# gi.pane_stack (PHOTON-7 10-4 fix round, the one read's F4; L9) — A RAY THROUGH MORE PANES THAN A LIST HOLDS IS NEVER
# BLOCKED BY THEIR COUNT: twelve glass slabs over a floor, a Forward+ lamp above them - the floor reads T^12 of the hole
# (test_gi_pane_stack.cpp says the laws; red on the base: the ninth pane was confirmed opaque, the floor read 0); the GI on,
# a reading ray through them is counted past its list (rayQuery.panesOverflow). A fixture.
# ITS PRICE (GATHER-HANG-1, the final re-read's (c)): each run compiles four VCT/LightVctBounceInject compute permutations in its
# frames (its GI-on arm's; the warm-up's scenes never instance them and a row's own compiles are not promoted to the shared
# cache), so its ~2.6 s solo is its honest warm price, not a cold one.
add_executable(test_gi_pane_stack test_gi_pane_stack.cpp)
set_target_properties(test_gi_pane_stack PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_pane_stack PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_pane_stack PRIVATE JahshakaEngine)
add_dependencies(test_gi_pane_stack JahshakaEngineMedia)
jah_gpu_row(gi.pane_stack CLASS engine COMMAND test_gi_pane_stack ray
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.pane_stack PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 19)
# ...and its CARDS arm (the one read's F3): the cards' direct half through the stack (T^12) and through one pane at 0.3
# (0.7) - red on the base: a table lamp through glass read 1 above T 0.5 and 0 below it
jah_gpu_row(gi.pane_stack_cards CLASS engine COMMAND test_gi_pane_stack cards photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.pane_stack_cards PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 2610)
# ...and its CUT arm (GATHER-HANG-1 stage 2, the lead's ruling (B): a cut ray answers as occluded; test_gi_pane_cut.cpp, its
# own file: its view declares its route): a mirror floor under four
# slabs and an emissive ceiling, the reflection's rays alone - uncut the floor reads T^4 of the hole; the door
# rayquery.stepBound 2 cuts every reflection ray: every texel finite, the floor exactly 0, the counter 2. Red on the base:
# the status field (rayQuery.proceedStepsMax) and the door do not exist.
add_executable(test_gi_pane_cut test_gi_pane_cut.cpp)
set_target_properties(test_gi_pane_cut PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_pane_cut PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_pane_cut PRIVATE JahshakaEngine)
add_dependencies(test_gi_pane_cut JahshakaEngineMedia)
jah_gpu_row(gi.pane_stack_cut CLASS engine COMMAND test_gi_pane_cut cut
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.pane_stack_cut PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 55)
# gi.ray_nan_refused (GATHER-HANG-1 stage 2; jah_rq_alpha.glsl JAH_RQ_INIT): the same scene - a healthy scene refuses no
# ray (rayQuery.raysRefused 0); the door rayquery.nanRay traces invocation 0's rays from a NaN origin: the frames end,
# every such ray is refused and counted, every texel finite. Red on the base: the status field and the door do not exist.
jah_gpu_row(gi.ray_nan_refused CLASS engine COMMAND test_gi_pane_cut nanray
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.ray_nan_refused PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 39)
# gi.lamps_outside (PHOTON-7 10-4, R9; L9) — SEVENTEEN LAMPS OUTSIDE A SEALED BOX LIGHT NOTHING INSIDE IT: a closed box in a
# black world, seventeen casting point lamps around it, the shadow-map budget at 2 (fifteen Forward+ lamps); through an
# opening they light the inside (the control), sealed every pixel inside reads 0 within a code (test_gi_lamps_outside.cpp
# says the laws; red on the base: a Forward+ lamp had no visibility). A fixture, the ray tier and its cards arm.
add_executable(test_gi_lamps_outside test_gi_lamps_outside.cpp)
set_target_properties(test_gi_lamps_outside PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_lamps_outside PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_lamps_outside PRIVATE JahshakaEngine)
add_dependencies(test_gi_lamps_outside JahshakaEngineMedia)
jah_gpu_row(gi.lamps_outside CLASS engine COMMAND test_gi_lamps_outside ray
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.lamps_outside PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 17)
# ...and its CARDS arm (R9 (3)): twelve green lamps inside beside the seventeen red outside - more than sixteen lamps reach
# the floor's cards, each its own traced bit in the 48-lamp table: no red reaches the floor's card texels
jah_gpu_row(gi.lamps_outside_cards CLASS engine COMMAND test_gi_lamps_outside cards
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.lamps_outside_cards PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 120)

# gi.card_build_late (COLD-BOOT-1 item 3) - THE REST LAW's INPUT IS A COMPLETE FRAME: a closed room on the Streaming pace,
# its view asynchronous. .late / .pso / .texture hold a card reader's build, every object's permutation, the floor's texture
# past the cache's demand window - no rest decision and giAtRest false while held, then the SAME resident set as a control;
# .unasked holds a build no reader asks for - the room rests and its landing changes nothing; .psofail / .buildfail /
# .corrupt force a FAILURE - final, never pending: the room comes to rest on the picture it can draw
# (test_gi_card_build_late.cpp says the laws). A fixture, one row a law.
add_executable(test_gi_card_build_late test_gi_card_build_late.cpp)
set_target_properties(test_gi_card_build_late PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_card_build_late PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_card_build_late PRIVATE JahshakaEngine)
add_dependencies(test_gi_card_build_late JahshakaEngineMedia)
jah_gpu_row(gi.card_build_late.late CLASS engine COMMAND test_gi_card_build_late late photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.late PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 4655)
jah_gpu_row(gi.card_build_late.unasked CLASS engine COMMAND test_gi_card_build_late unasked photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.unasked PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 2911)
jah_gpu_row(gi.card_build_late.pso CLASS engine COMMAND test_gi_card_build_late pso photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
         COLD "its subject is a permutation still compiling: the room's must be cold in the process (the fixture's shaderCacheOff)")
set_tests_properties(gi.card_build_late.pso PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 4124)
jah_gpu_row(gi.card_build_late.texture CLASS engine COMMAND test_gi_card_build_late texture photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.texture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 3740)
# .texture_lands (REDS-C2, the lead's red at 1.6): a map that lands after its wearer's cards were captured re-captures them.
# A new row: priced from its solo run, never SHIP.
jah_gpu_row(gi.card_build_late.texture_lands CLASS engine COMMAND test_gi_card_build_late texture_lands photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.texture_lands PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 4644)
jah_gpu_row(gi.card_build_late.psofail CLASS engine COMMAND test_gi_card_build_late psofail photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.psofail PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 3555)
jah_gpu_row(gi.card_build_late.buildfail CLASS engine COMMAND test_gi_card_build_late buildfail photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.buildfail PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 1004)
jah_gpu_row(gi.card_build_late.corrupt CLASS engine COMMAND test_gi_card_build_late corrupt photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.corrupt PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 4644)
# .failwait (COLD-BOOT-1's leftover L1, built by SHADER-SYSTEM-1): an object whose own permutation FAILED while its
# placeholder still compiles is a pending skip - the frame is incomplete until its answer lands. A new row: never SHIP.
jah_gpu_row(gi.card_build_late.failwait CLASS engine COMMAND test_gi_card_build_late failwait photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
         COLD "its subject is a placeholder still compiling: the room's must be cold in the process (the fixture's shaderCacheOff)")
set_tests_properties(gi.card_build_late.failwait PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 1795)

# .silent (SHADER-SYSTEM-1 stage 7, the lead's ruling P1): EVERY ray consumer refused by its build in flight marks its
# scene's frame incomplete (bit 2) - the card gather, the card movers and the voxel sides refused silently before. A new
# row: priced from its solo run, never SHIP.
jah_gpu_row(gi.card_build_late.silent CLASS engine COMMAND test_gi_card_build_late silent photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.silent PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 2931)

# .complete (SHADER-SYSTEM-1 stage 7, call 3; the lead's ruling P1): a ray build in flight is never joined on a COMPLETE
# frame of an asynchronous room (its frames incomplete by bit 2); a synchronous room joins it, on purpose (the control).
# A new row: priced from its solo run, never SHIP.
jah_gpu_row(gi.card_build_late.complete CLASS engine COMMAND test_gi_card_build_late complete photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_build_late.complete PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 60)

# gi.route_landing.gather (SHADER-SYSTEM-1 stage 7, P3; the lead's ruling): A RAY ROUTE JOINS A FRAME ONLY WHEN ITS
# PIPELINE AND ITS LANDED SET ARE BOTH BUILT - the gather's build held while the room draws, then released: its landing and
# the frames after it build nothing in a frame, draw no placeholder, skip nothing (RED before P3: 30 pending skips, the
# picture cut to black); at rest 0 ahead passes (the arm shaders.aheadPassOff's picture compare is OWED: no verdict in this
# room). COLD: its subject is permutations still unbuilt. A new row: priced from its solo run, never SHIP.
jah_gpu_row(gi.route_landing.gather CLASS engine COMMAND test_gi_card_build_late landing_gather photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
         COLD "its subject is the landed pass's permutations still unbuilt: the room's must be cold in the process (the fixture's shaderCacheOff)")
set_tests_properties(gi.route_landing.gather PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 2881)

# gi.route_landing.order (SHADER-SYSTEM-1 stage 7; the owner 2026-11-23: "faster loading over correctness when loading in
# shaders"): THE FRAME's OWN REQUESTS ARE SERVED FIRST - a cold room with both ray routes held (the ahead pass and the
# request-only hit decode running), two engines in one process. THREE LAWS: (1) THE ORDER, a count: with P3 ON, 0
# ahead-class jobs taken by the service while the frame's own queue held a job (the fork's count in its take, exact; 0 by
# the take's construction, so it guards those lines against an edit), its control ON's ahead class ran jobs (> 0) and
# OFF's none; (2) the two held pictures the same code for code: 0 pixels differ (the derivation in the test); (3) THE OWNER's LAW, the time: the room's
# held picture with P3 ON no later than OFF + 132 frames (twice the OFF spread of five solo runs). RED with the take
# serving the ahead class first (the count > 0), on a flipped input ((2): the OFF floor's albedo, 4,096 pixels up to 7
# codes) and with the ahead class removed (ON 763 against OFF 505: the time). COLD: its subject is the room's
# permutations still unbuilt. A new row: priced from its solo run, never SHIP.
jah_gpu_row(gi.route_landing.order CLASS engine COMMAND test_gi_card_build_late landing_order
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
         COLD "its subject is the order the room's permutations are built in, from unbuilt: cold in the process (the fixture's shaderCacheOff)")
set_tests_properties(gi.route_landing.order PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 1350)

# gi.route_landing.capture (SHADER-SYSTEM-1 stage 7, item 2 (A)): THE CARD CAPTURE's PERMUTATIONS ARE ASKED BEFORE THE
# LANDING THAT COMPLETES THE FRAME - the first cards are captured only then (an arrival needs an open demand window, opened
# by the completion serial's edge; a held route keeps the frame incomplete). Both ray routes held until the service is
# empty, the reflection released and drawn, the service empty again, then the gather released: its landing completes the
# frame, and over it and 30 frames the service is asked for 0 GRAPHICS permutations (compute printed beside); controls: the
# gather drawn within 4 frames, the cards captured (> 0); at rest 0 slot passes. RED without the slot: the capture pass's
# PBS pair first asked at the landing. COLD. A new row: priced from its solo run, never SHIP.
jah_gpu_row(gi.route_landing.capture CLASS engine COMMAND test_gi_card_build_late landing_capture photon
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
         COLD "its subject is the capture pass's permutations still unbuilt: the room's must be cold in the process (the fixture's shaderCacheOff)")
set_tests_properties(gi.route_landing.capture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 3004)

# gi.route_landing.ahead_picture (SHADER-SYSTEM-1 stage 7, item 3): THE AHEAD PASS CHANGES NO PICTURE - the room with a Sky
# Light, World fog and a blended pane in view (a leaked stand-in is invisible in a closed grey room and visible where users
# build: the blended pass's fog sky-visibility stand-in); both ray routes held (the gather owed: its ahead pass runs every
# frame) until the service is empty and the picture still; frame A with the ahead pass running, B with the measuring arm
# shaders.aheadPassOff on, A' with it off again, ONE process: A == B == A' exactly. RED with the ahead pass's stand-ins
# left bound for the real pass.
# COLD by design (the fixture owns its state). A new row: priced from its solo run, never SHIP.
jah_gpu_row(gi.route_landing.ahead_picture CLASS engine COMMAND test_gi_card_build_late ahead_picture
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
         COLD "the fixture owns its state: the room's permutations unbuilt in the process (shaderCacheOff), no warm-up boot holds them")
set_tests_properties(gi.route_landing.ahead_picture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 1054)

# gi.fog_shaft / gi.fog_sealed (PHOTON-7 10-4, R11; L9) - A MEDIUM IS LIT BY WHAT REACHES IT: a black room, the World
# fog the picture's only light, a sun through a roof opening - the opening lights the fog, the roof closed leaves it dark,
# a pane passes (1 - alpha) of the shaft; and the sealed room with the sun and a Sky Light dark at the ray tier, its control
# (the sky alone through the opening) lit (test_gi_fog_inscatter.cpp says the laws; red on the base: the fog scattered its
# colour with no visibility). A fixture, one row a law.
add_executable(test_gi_fog_inscatter test_gi_fog_inscatter.cpp)
set_target_properties(test_gi_fog_inscatter PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_fog_inscatter PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_fog_inscatter PRIVATE JahshakaEngine)
add_dependencies(test_gi_fog_inscatter JahshakaEngineMedia)
jah_gpu_row(gi.fog_shaft CLASS engine COMMAND test_gi_fog_inscatter shaft
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.fog_shaft PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 25)
jah_gpu_row(gi.fog_sealed CLASS engine COMMAND test_gi_fog_inscatter sealed
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.fog_sealed PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 118)
# ...and THE SEALED HALL PAST THE SHADOW DISTANCE (the one read's F9): its far fog is dark - the march past its last split
# takes the sun's TLAS ray (red on the base: the sun read open past 500 m)
jah_gpu_row(gi.fog_far_hall CLASS engine COMMAND test_gi_fog_inscatter far
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.fog_far_hall PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 17)

# gi.hit_list_demand (PHOTON-2 stage 2's tail, 1.6 A2; PHOTON-7 stage 0: its forced-overflow arm only) — A DROPPED HIT
# RECORD IS NO SAMPLE: jahlab on photon-room with every gather ray a record (gather.decodeHits); the overflow arm
# rq.hitListCap holding the records to a third FORCES drops and the floor stays within one code (the picture's
# quantum) of the undropped session (hit_list_demand.sh says the law and the base). 960x540; two sessions of 151 frames.
if(TARGET jahlab)
    jah_gpu_row(gi.hit_list_demand CLASS engine FRAMES 302
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/hit_list_demand.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/hit_list_demand
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.hit_list_demand PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.light_is_world (PHOTON-7 stage 1, L1: LIGHT IS A WORLD FUNCTION) — the direct term of a world voxel is the same at two
# placements of its cascade (the occluders in cascade 1's and 2's shells, a cut-out partial plane, a lamp in range of one
# placement only), a pinned chain neither aborts nor moves when the eye or the pin moves, and the floor under an 8 m
# plate is dark at every tier (the march through the chain to the last cascade's exit). jahlab's `pin` and `voxels`
# doors on photon-shells and photon-roof (light_is_world.sh says the arms, the band and the base). 960x540; two sessions,
# 125 + 67 frames (LAB END, 2026-10-23).
if(TARGET jahlab)
    jah_gpu_row(gi.light_is_world CLASS engine FRAMES 192
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/light_is_world.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/light_is_world
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.light_is_world PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.sealed_store_sky (SKY-LEAK-1 stage 3, the lead's P9 D3) — A SEALED ROOM's STORE IS THE SAME UNDER ANY SKY INSIDE THE
# ROOM: every level-0 half of cascades 1-3 in a cell whose centre lies inside photon-sealed's room holds the same light
# under two skies (its control: the shell's outer halves move). jahlab's `voxels <c> halves` door, three sessions (the
# first sky twice: the store's first-frames noise) - sealed_store_sky.sh says the law, the bar and the base. 960x540;
# FRAMES counted from the runs (LAB END 49 + 49 + 48, 2026-12-04).
if(TARGET jahlab)
    jah_gpu_row(gi.sealed_store_sky CLASS engine FRAMES 146
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/sealed_store_sky.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/sealed_store_sky
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.sealed_store_sky PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.first_frames (FIRST-FRAMES-FIX; plan 1.6) — TWO PROCESSES AT AN EQUAL INPUT DRAW EQUAL CODES FROM THE FIRST FRAME:
# jahlab twice on photon-sealed, frames 1..8 shot from the first frame (before the GI arm exists and while it builds), every
# shot EXACT; its control: a third process with the camera 1 cm aside differs at every frame (first_frames.sh says the law
# and the base: a full hit list kept its records in the GPU's order). 960x540; FRAMES counted from the runs (LAB END 9 x 3).
if(TARGET jahlab)
    jah_gpu_row(gi.first_frames CLASS engine FRAMES 27
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/first_frames.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/first_frames
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.first_frames PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.card_edge_furnace (GATHER-TRUTH-1 stage 9f item 2) — A CARD's TEXEL AT A CONTACT EDGE HOLDS THE OPEN SURFACE's
# RADIANCE: jahlab on photon-furnace (a closed box of pure emitters on one Lambert floor, two contact edges placed inside
# a card texel), the floor's card read at 1 mm .. 10 texels from each edge at rho E within one code; its controls: a hit
# in a straddling texel, the interior at the law; and its SEALED CASE (one wall overlapped through the floor, a sky of
# radiance 4 outside): every texel of the floor's top face holds rho E or nothing (card_edge_furnace.sh says the law,
# the controls and the base).
if(TARGET jahlab)
    jah_gpu_row(gi.card_edge_furnace CLASS engine FRAMES 131
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/card_edge_furnace.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/card_edge_furnace
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.card_edge_furnace PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.walk_court / gi.walk_glass (PHOTON-7 stage 0, L6: THE WALK IS THE PRODUCT) — THE WALKING ROWS, ONE A SCENE (ONE ROW
# PER PROOF, the lead's ruling 2026-10-28: the combined gi.walk's frames were already the fewest its laws need and its
# wall reached 70-87 s on a loaded box): jahlab's stillness door on photon-court's 15 m crossing and on photon-glass's
# 2.4 m walk, each a LIVE and two GI-FROZEN walks on one warm cache (a prime session first); M1 per class (live less
# frozen per pixel: mean / p99 / share over one code) and the hitch law on the wall and the GPU clock PRINTED - the bars
# are the later stages'; each asserts only its instrument's laws: frozen = frozen, the arms start equal, the classes
# cover the counted pixels (walk.sh says the laws and the base). 960x540; four sessions each: the prime's 7 frames and
# three walks of the hold + teleport + hold:1 + the 60-frame walk + the 8-frame window + 1 (LAB END: the court 231; the
# glass: its chain below). ALL THE CARD'S SLOTS (TOKENS 8): their GPU clocks are read alone.
if(TARGET jahlab)
    jah_gpu_row(gi.walk_court CLASS engine TOKENS 8 SHIP FRAMES 700
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/walk.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/walk_court
                --court
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.walk_court PROPERTIES TIMEOUT 60 LABELS "engine")
    # gi.walk_glass ONE SESSION, A VERDICT PER PROOF (TEST-COST-1 B2; walk.sh --glass, tests/support/session.sh): live (the
    # prime + the live walk; its clocks alone) -> frozen (the frozen walk + M1; NOT RUN behind live) -> frozen2 (the second
    # frozen walk + L1; NOT RUN behind frozen), each by its split row's name (call 8). Each walk from `rest 1200 held` (every reader held - the glass holds ~1,000 rest
    # frames in since 11-2 (8)); the walks boot on ONE cache's bytes (the live walk's primed cache, restored before each
    # frozen walk); EACH WALKS FROM ITS OWN HOLD and L1 / L2 compare two holds by the two-holds law (TESTS-TRUE: the held
    # picture is a function of its sample history; walk.sh, walk_m1.py --two-holds) - never byte for byte.
    # Not SHIP (draft B keeps gi.walk_court as gi's row). Frames at photon-7 188268ffc: the rest 828, each walk 903 (the live
    # one + the prime's 7) - the whole row was 2,020 then (HARNESS-3 (f) split it at 600-frame holds).
    jah_gpu_row(gi.walk_glass CLASS engine TOKENS 8 FRAMES 2716 VERDICTS live frozen frozen2
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/walk.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/walk_glass
                --glass
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.walk_glass PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.walk_rough (PHOTON-7 stage 7, 7-3; R12) — THE ROUGH SPECULAR'S WALK LAGS ITS CONVERGED PICTURE BY NO MORE THAN ITS
# MEMORY AND ITS NOISE: rough_lag.sh on photon-rough (its four rough metal strips, the lobe alone): at walk frame k per rough
# pixel |walk - conv| <= (1 - 1/n_eff)(|conv(k) - conv(k - h)| + 1) + 3 sd + 1, breaking <= 1 % (the lag law, RE-DERIVED in
# ROUGH-LOBE-HISTORY-1 stage 2C: the EMA's own lag from the slope h frames behind, n_eff = min(n + 1/2, h); sd the spread
# of walk - conv, sigma sqrt(V(n) + 1/R); h and R read from the walk's record; derived in rough_lag.sh's header, its
# arithmetic checked by gi.walk_rough.law); and THE SEAM LAW (ROUGH-LOBE-HISTORY-1 2A: the seam pixels break that law
# no more often than the interior's, 3 SE of two proportions - a seam remembers its own surface; RED-ONCE (RLH1-S4, the
# pictures read before SMAA): the own-surface pick off, 4.80 / 4.55 %, spikes/rlh1-s4/red-once/; the strip corner's residue
# (stage 3: 0.106 / 0.115 %) was SMAA's, not the history's: read before it, 0.0000 / 0.0000 %). ONE SESSION, A VERDICT PER
# PROOF (TEST-COST-1 B2; tests/support/session.sh; the verdicts by the names its split rows had, call 8): walk (the walk
# session, its dump kept at frames 14 / 28 / 59), then ONE converged session for k = 14 and 28 (the poses k - h and k, the
# twelve raw frames at k), k14 / k28 (the law at each k; NOT RUN behind walk), seam (on k14's and k28's kept law.npz; NOT
# RUN behind either); gi.walk_rough.k59 its OWN ROW (its own walk, then its law: the three k in one session read 49.52 s,
# over the 45-s quiet cap - the lead's ruling). The walk's arm door: ROUGH_LAG_WALK_ARM (rough_lag.sh's header).
# CONVERGED is the lab's `rest 600` (GiStatus::giAtRest). 960x540; FRAMES the split rows' (stage 2C's run): 350 + 454 + 438;
# k59's 350 + 420.
if(TARGET jahlab)
    jah_gpu_row(gi.walk_rough CLASS engine TOKENS 8 FRAMES 1242 VERDICTS walk k14 k28 seam
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/rough_lag.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/walk_rough
                session
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.walk_rough PROPERTIES TIMEOUT 60 LABELS "engine")
    jah_gpu_row(gi.walk_rough.k59 CLASS engine TOKENS 8 FRAMES 770
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/rough_lag.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/walk_rough_k59
                k59 ${CMAKE_CURRENT_BINARY_DIR}/work/walk_rough_k59_law
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.walk_rough.k59 PROPERTIES TIMEOUT 60 LABELS "engine")
    # gi.walk_rough.nm (RLH1-S4, the lead's rulings 8 / 13 / 15) — THE SAME LAG LAW ON A NORMAL-MAPPED WALK (photon-rough-nm:
    # the strips' strong normal map): the walk and its k = 14 law in one row, its own dirs. It holds only where the lobe's
    # history is transported to this pixel's normal and widened roughness (rough_lag.sh's header); RED on the R8 key alone
    # (spikes/rlh1-s4/red-once/gi.walk_rough.nm.txt).
    jah_gpu_row(gi.walk_rough.nm CLASS engine TOKENS 8 FRAMES 804
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/rough_lag.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/walk_rough_nm
                nm ${CMAKE_CURRENT_BINARY_DIR}/work/walk_rough_nm_k14
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.walk_rough.nm PROPERTIES TIMEOUT 60 LABELS "engine")
    # gi.walk_rough.nm_starts (RLH1-S4, the lead's ruling 15; on the new gather) — THE RESTARTS of a normal-mapped strafe are
    # its control's, frame by frame (a normal map moves no geometry), the control in the same session (the strips' normal
    # maps taken off): rough_lag.sh's header.
    jah_gpu_row(gi.walk_rough.nm_starts CLASS engine TOKENS 8 FRAMES 700
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/rough_lag.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/walk_rough_starts
                starts
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.walk_rough.nm_starts PROPERTIES TIMEOUT 60 LABELS "engine")
endif()
# gi.walk_rough.law (ROUGH-LOBE-HISTORY-1 stage 2C) — THE LAG LAW's ARITHMETIC IS THE EMA's: `rough_lag.sh law` runs the
# k rows' own allowance (LAW_PY, derived in its header) on synthetic ramps through the shader's history rule - the closed
# form (h - 1) s exact, the bound (1 - 1/n_eff) h s under refusals and fast cuts, the allowance read from two 8-bit
# pictures h frames apart a bound at every slope and offset and no looser than their rounding (h itself is read by the k
# rows from the walk record's history_frames column, never derived). RED for the old forward-step form (granted 0 for a
# 2.7-code lag). No card, no display.
add_test(NAME gi.walk_rough.law COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/rough_lag.sh law)
set_tests_properties(gi.walk_rough.law PROPERTIES LABELS "gi" TIMEOUT 60)
set_tests_properties(gi.walk_rough.law PROPERTIES JAHSHAKA_TEST_FRAMES 0)
jah_no_display(gi.walk_rough.law)

# gi.walk_area (PHOTON-7 stage 7: the walk 7-A owed, at the stage's master check) — THE AREA LIGHT'S PENUMBRA WALK:
# walk.sh --area on photon-area (a plate's 3 m penumbra across the floor, a glossy strip through it): M1 and the live
# residual per class printed (the area visibility's history stepping while the camera moves); the walk's own laws
# asserted. 960x540; three sessions.
if(TARGET jahlab)
    jah_gpu_row(gi.walk_area CLASS engine TOKENS 8 FRAMES 1342
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/walk.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/walk_area --area
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.walk_area PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.rough_lobe_quadrature / gi.rough_reference (PHOTON-7 stage 7, 7-3) — THE ROUGH SPECULAR'S TWO LAWS (rough_spec.sh):
# the split sum's own error - the shipped read against the brute-force quadrature of the same probe map, within a code -
# and the lobe at rest against the traced reflection's 4,096-sample reference, its energy within the reference's SE + 1
# code (R12; declared red - rough_spec.sh says why).
if(TARGET jahlab)
    jah_gpu_row(gi.rough_lobe_quadrature CLASS engine TOKENS 8 FRAMES 270
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/rough_spec.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/rough_quad --quadrature
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.rough_lobe_quadrature PROPERTIES TIMEOUT 60 LABELS "engine")
    jah_gpu_row(gi.rough_reference CLASS engine TOKENS 8 FRAMES 4560
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/rough_spec.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/rough_ref --reference
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.rough_reference PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.low_gather (PHOTON-7 stage 7, 7-4) — LOW GAINS THE GATHER: low_gather.sh on photon-court, Low against Medium within
# their sampling noise (at Medium, its own gather row against Low's by the arms, each converged at two rest seeds), the Low
# tier's gather shape asserted, the gather's GPU rows over a 30-frame walk and its VRAM printed. 960x540; two sessions.
if(TARGET jahlab)
    jah_gpu_row(gi.low_gather CLASS engine TOKENS 8 FRAMES 1650
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/low_gather.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/low_gather
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.low_gather PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.fast_update - THE NEW GATHER's DIFFUSE LIGHT AFTER A MOTION (photon.module): photon-glass's mover slid 1.5 m in 60
# frames, then still: the published state sees the motion and tells the still scene as settled in twice the cap, and on the 60
# frames after the stop no pixel steps past the mean's own error (fast_update.sh says the laws). One jahlab session.
# card_follow: the cards' recursions (CardSchedule.h) for the shell rows - gi.relight_frame_budget.count's, gi.card_follow_bound's, gi.bounce_not_starved's.
add_executable(card_follow card_follow.cpp)
set_target_properties(card_follow PROPERTIES CXX_STANDARD 17 AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(card_follow PRIVATE ${JAH_IRISGL_DIR}/engine/src)
if(TARGET jahlab)
    # gi.card_follow_bound - THE BOUNCE FOLLOWS A LAMP's STEP: nine tenths of it within the header's own frames, and within half a
    # second (card_follow_bound.sh says the laws). One session.
    jah_gpu_row(gi.card_follow_bound CLASS engine FRAMES 1600
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/card_follow_bound.sh $<TARGET_FILE:jahlab> $<TARGET_FILE:card_follow>
                ${CMAKE_CURRENT_BINARY_DIR}/work/card_follow_bound
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.card_follow_bound PROPERTIES TIMEOUT 60 LABELS "engine")
    # ...its prints: the same step at Medium and at Low, and photon-area's area light at Epic (`measure`: the controls judged alone)
    set(_frames_medium 2000)
    set(_frames_low 2600)
    set(_frames_area 2600)
    foreach(_case medium low area)
      jah_gpu_row(gi.card_follow_bound.${_case} CLASS engine FRAMES ${_frames_${_case}}
          COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/card_follow_bound.sh $<TARGET_FILE:jahlab> $<TARGET_FILE:card_follow>
                  ${CMAKE_CURRENT_BINARY_DIR}/work/card_follow_bound.${_case} ${_case}
          WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
      set_tests_properties(gi.card_follow_bound.${_case} PROPERTIES TIMEOUT 60 LABELS "measure;engine")
    endforeach()
    # gi.converged_bound - A VIEW SAYS `converged` WHEN ITS PICTURE HOLDS WHAT THE SCENE IS, and in time (converged_bound.sh says the
    # laws). One session a part.
    set(_frames_control 2000)
    set(_frames_bound 3000)
    set(_frames_arrived 4500)
    set(_frames_arrived_light 7000)
    foreach(_part control bound arrived arrived_light)
      jah_gpu_row(gi.converged_bound.${_part} CLASS engine FRAMES ${_frames_${_part}}
          COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/converged_bound.sh $<TARGET_FILE:jahlab>
                  ${CMAKE_CURRENT_BINARY_DIR}/work/converged_bound.${_part} ${_part}
          WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
      set_tests_properties(gi.converged_bound.${_part} PROPERTIES TIMEOUT 60 LABELS "engine")
    endforeach()
    # gi.noise_ceiling.<scene>.<tier> - A STILL PICTURE DOES NOT MOVE, ONCE `converged` (noise_ceiling.sh says the laws): the displayed picture, both eyes, 40
    # frame pairs. photon-room GATES at every tier. mirror-hold and photon-area are PRINTS (`measure`) until the picture holds the laws there: mirror-hold's
    # 99th percentile steps 3 to 8 codes and its worst block is at 5.0 to 7.6 of its bar; photon-area's blocks are at 6.3 to 18.6 of it (the lit plate's underside),
    # its percentile 1 code, 2 at Low.
    set(_frames_room high 1490 epic 1510 medium 2960 low 3940)
    set(_frames_mirror high 1960 epic 2020 medium 3700 low 4110)
    set(_frames_area high 4100 epic 4140 medium 8660 low 8070)
    foreach(_part room mirror area)
      foreach(_tier low medium high epic)
        list(FIND _frames_${_part} ${_tier} _at)
        math(EXPR _at "${_at} + 1")
        list(GET _frames_${_part} ${_at} _frames)
        set(_mode measure)
        set(_labels "measure;engine")
        if(_part STREQUAL room)
          set(_mode)
          set(_labels "engine")
        endif()
        jah_gpu_row(gi.noise_ceiling.${_part}.${_tier} CLASS engine FRAMES ${_frames}
            COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/noise_ceiling.sh $<TARGET_FILE:jahlab>
                    ${CMAKE_CURRENT_BINARY_DIR}/work/noise_ceiling.${_part}.${_tier} ${_part} ${_tier} ${_mode}
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
        set_tests_properties(gi.noise_ceiling.${_part}.${_tier} PROPERTIES TIMEOUT 60 LABELS "${_labels}")
      endforeach()
    endforeach()
    # gi.lamp_step_no_reversal.coldopen - THE LIGHT OF A SCENE THAT OPENS COMES AND DOES NOT GO BACK (cold_open.sh): a PRINT, its largest fall is the noise at rest's.
    jah_gpu_row(gi.lamp_step_no_reversal.coldopen CLASS engine FRAMES 1900
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/cold_open.sh $<TARGET_FILE:jahlab> ${CMAKE_CURRENT_BINARY_DIR}/work/cold_open measure
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.lamp_step_no_reversal.coldopen PROPERTIES TIMEOUT 60 LABELS "measure;engine")
    # gi.relight_frame_budget.count - THE CARDS' WORK IS BOUNDED ON EVERY FRAME (relight_frame_budget.sh says the laws): the GPU's
    # count of its trace calls against the charge, the charge against the budget. One session.
    jah_gpu_row(gi.relight_frame_budget.count CLASS engine FRAMES 900
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/relight_frame_budget.sh $<TARGET_FILE:jahlab> $<TARGET_FILE:card_follow>
                ${CMAKE_CURRENT_BINARY_DIR}/work/relight_frame_budget
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.relight_frame_budget.count PROPERTIES TIMEOUT 60 LABELS "engine")
    # gi.relight_frame_budget.spread - A LAMP's STEP COSTS NO FRAME MORE THAN THE CARDS' MILLISECONDS (card_frame_spread.sh says
    # the law): the area lamp's step on the GPU monitor. One session.
    jah_gpu_row(gi.relight_frame_budget.spread CLASS engine FRAMES 1600
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/card_frame_spread.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/card_frame_spread
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.relight_frame_budget.spread PROPERTIES TIMEOUT 60 LABELS "engine")
    # ...its prints (`measure`): .budget, THE WHOLE FRAME OF A LAMP's STEP on the desktop's view (the old Photon still runs in it);
    # .stereo, the headset's frame of that step and the cards' part of it
    foreach(_case budget stereo)
      jah_gpu_row(gi.relight_frame_budget.${_case} CLASS engine FRAMES 1600
          COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/card_frame_spread.sh $<TARGET_FILE:jahlab>
                  ${CMAKE_CURRENT_BINARY_DIR}/work/card_frame_${_case} ${_case}
          WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
      set_tests_properties(gi.relight_frame_budget.${_case} PROPERTIES TIMEOUT 60 LABELS "measure;engine")
    endforeach()
    # gi.cards_every_tier - THE NEW PHOTON HAS ITS CARDS AT EVERY TIER (cards_every_tier.sh says the law). One session.
    jah_gpu_row(gi.cards_every_tier CLASS engine FRAMES 750
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/cards_every_tier.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/cards_every_tier
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.cards_every_tier PROPERTIES TIMEOUT 60 LABELS "engine")
    # gi.bounce_not_starved - A LAMP-LIT MOVER DOES NOT STOP THE CARDS' BOUNCE (bounce_not_starved.sh says the laws). One session.
    jah_gpu_row(gi.bounce_not_starved CLASS engine FRAMES 1200
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/bounce_not_starved.sh $<TARGET_FILE:jahlab> $<TARGET_FILE:card_follow>
                ${CMAKE_CURRENT_BINARY_DIR}/work/bounce_not_starved
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.bounce_not_starved PROPERTIES TIMEOUT 60 LABELS "engine")
    jah_gpu_row(gi.fast_update CLASS engine FRAMES 560
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/fast_update.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/fast_update
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.fast_update PROPERTIES TIMEOUT 60 LABELS "engine")
    # gi.fast_update.smoothed: the same session on the PRODUCT's picture (the smoothed SMAA, no pin) under the same laws.
    jah_gpu_row(gi.fast_update.smoothed CLASS engine FRAMES 560
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/fast_update.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/fast_update_smoothed smoothed
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.fast_update.smoothed PROPERTIES TIMEOUT 60 LABELS "engine")
    # gi.no_black_disocclusion - NO NEWLY SEEN PIXEL IS BLACK, over a mover's slide and a camera's turn (no_black_disocclusion.sh says
    # the law). One session.
    jah_gpu_row(gi.no_black_disocclusion CLASS engine FRAMES 900
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/no_black_disocclusion.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/no_black_disocclusion
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.no_black_disocclusion PROPERTIES TIMEOUT 60 LABELS "engine")
    # gi.far_no_leak, gi.sealed_prebuild_dark.diffuse, gi.sealed_prebuild_dark.whole - A SEALED ROOM NEVER SHOWS THE SKY (photon.module; far_sealed.sh says the laws):
    # equal under two skies when every hit reads the far cache; black on every frame from the first with its lamp off;
    # gi.sealed_two_skies: equal under two skies on the build's first eight frames, its lamp and its cards standing.
    # rtreflect.sky_invariant.first_photon, .hold_photon: the whole picture so, on those frames and at the reflection's cap (the old
    # rows' twins on the new Photon; the switch-over gives them the names), with no fog; .first_photon_fog, .hold_photon_fog: the same with
    # the fog on, a `measure` print (a reflection ray's air is unshadowed).
    foreach(_part leak dark first whole sky_first sky_hold sky_first_fog sky_hold_fog)
        set(_row gi.far_no_leak)
        if(_part STREQUAL first)
            set(_row gi.sealed_two_skies)
        endif()
        if(_part STREQUAL dark)
            set(_row gi.sealed_prebuild_dark.diffuse)
        endif()
        if(_part STREQUAL whole)
            set(_row gi.sealed_prebuild_dark.whole)
        endif()
        if(_part STREQUAL sky_first)
            set(_row rtreflect.sky_invariant.first_photon)
        endif()
        if(_part STREQUAL sky_hold)
            set(_row rtreflect.sky_invariant.hold_photon)
        endif()
        set(_call ${_part})
        if(_part STREQUAL sky_first_fog)
            set(_row rtreflect.sky_invariant.first_photon_fog)
            set(_call sky_first measure)
        endif()
        if(_part STREQUAL sky_hold_fog)
            set(_row rtreflect.sky_invariant.hold_photon_fog)
            set(_call sky_hold measure)
        endif()
        jah_gpu_row(${_row} CLASS engine FRAMES 540
            COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/far_sealed.sh $<TARGET_FILE:jahlab>
                    ${CMAKE_CURRENT_BINARY_DIR}/work/far_sealed_${_part} ${_call}
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
        set_tests_properties(${_row} PROPERTIES TIMEOUT 60 LABELS "engine")
    endforeach()
    # gi.pass_building_writes_nothing - A PASS WHOSE PIPELINE IS STILL BUILDING WRITES NOTHING AND KEEPS ITS LAST VALUE, and
    # its frame is published incomplete, for the new Photon's six jobs (the gather's four, the cards' two): photon-room in the lab's asynchronous window, the background compiler held slow while
    # they are first asked for (pass_building.sh says the laws). One session; its frames before the light are the hold's.
    jah_gpu_row(gi.pass_building_writes_nothing CLASS engine FRAMES 1200
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/pass_building.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/pass_building
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.pass_building_writes_nothing PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.hold_after_stop, .court, .firefly, .rest - AFTER ONE CHANGE OF THE LIGHT THE NEW GATHER ARRIVES AND STAYS (photon.module): photon-room's lamp
# stepped 8 -> 12; photon-court's 15 m crossing (it has no lamp); photon-firefly's walls, no change. No pixel reverses (the room), the summed
# change falls round by round, once the view says `converged` every step is inside that frame's own error, and at the mean's longest no pixel
# steps. .rest: a lamp's step after a long rest is followed no slower (two sessions). hold_after_stop.sh says the laws. One jahlab session each.
if(TARGET jahlab)
    jah_gpu_row(gi.hold_after_stop CLASS engine FRAMES 3720
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/hold_after_stop.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/hold_after_stop room
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.hold_after_stop PROPERTIES TIMEOUT 60 LABELS "engine")
    jah_gpu_row(gi.hold_after_stop.court CLASS engine FRAMES 3660
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/hold_after_stop.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/hold_after_stop_court court
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.hold_after_stop.court PROPERTIES TIMEOUT 60 LABELS "engine")
    jah_gpu_row(gi.hold_after_stop.firefly CLASS engine FRAMES 2220
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/hold_after_stop.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/hold_after_stop_firefly firefly
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    jah_gpu_row(gi.hold_after_stop.rest CLASS engine FRAMES 3000
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/hold_after_stop.sh $<TARGET_FILE:jahlab>
                ${CMAKE_CURRENT_BINARY_DIR}/work/hold_after_stop_rest rest
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(gi.hold_after_stop.firefly gi.hold_after_stop.rest PROPERTIES TIMEOUT 60 LABELS "engine")
endif()

# gi.card_face_index (GT1-CARDINDEX) — THE GRID CARD PICK IS THE FULL SCAN's, BIT FOR BIT: over generated instances and
# hits, the pick that reads only the hit's cell of each face grid and its neighbour within 1/64 cell of an edge (holes
# where a card is not held), ties to the lower card index, takes the full scan's card on every hit
# (test_gi_card_face_index.cpp says the law, its bound and its controls). Pure geometry: no display.
add_executable(test_gi_card_face_index test_gi_card_face_index.cpp)
set_target_properties(test_gi_card_face_index PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

add_test(NAME gi.card_face_index COMMAND test_gi_card_face_index WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_face_index PROPERTIES LABELS "gi" TIMEOUT 60)
set_tests_properties(gi.card_face_index PROPERTIES JAHSHAKA_TEST_FRAMES 0)
jah_no_display(gi.card_face_index)

# gi.card_light_list (GT1-LAMPS; OPEN_REDS 1.15) — A CARD'S LIGHTS ARE A FUNCTION OF THE CARD, NEVER OF ITS BATCH: over
# generated worlds (twins whose shares tie, cards 0.2-40 m, any axis), every card relit in random batches of 16 gets the
# same list and lamp table as its own top 64 of the world by (share, index) (test_gi_card_light_list.cpp says the law and
# its controls; the engine's own pick, irisgl engine/src/CardLightList.h). Pure arithmetic: no display.
add_executable(test_gi_card_light_list test_gi_card_light_list.cpp)
set_target_properties(test_gi_card_light_list PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

add_test(NAME gi.card_light_list COMMAND test_gi_card_light_list WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.card_light_list PROPERTIES LABELS "gi" TIMEOUT 60)
set_tests_properties(gi.card_light_list PROPERTIES JAHSHAKA_TEST_FRAMES 0)
jah_no_display(gi.card_light_list)

# gi.hit_specular_mobility (PHOTON-7 11-2 (3), C2: THE HIT'S OWN SPECULAR) — A SURFACE SEEN IN A REFLECTION REFLECTS THE
# WORLD THE SAME STILL AND AS A MOVER, AND CONTINUOUSLY IN ITS METALNESS: a glossy slab under an emissive ceiling panel,
# seen in a mirror; (1) still against a mover within q + 3 SE, (2) metalness 0.49 against 0.51 within 5 % + q + 3 SE
# (test_gi_hit_specular_mobility.cpp; RED before C2: the still hit's store held the indirect specular only as its lobe's
# integral, and the metal switch decoded 0.51). Four arms, a scene each, in one process; 256x144.
add_executable(test_gi_hit_specular_mobility test_gi_hit_specular_mobility.cpp)
set_target_properties(test_gi_hit_specular_mobility PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_hit_specular_mobility PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_hit_specular_mobility PRIVATE JahshakaEngine)
add_dependencies(test_gi_hit_specular_mobility JahshakaEngineMedia)
jah_gpu_row(gi.hit_specular_mobility CLASS engine COMMAND test_gi_hit_specular_mobility
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.hit_specular_mobility PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
set_tests_properties(gi.hit_specular_mobility PROPERTIES JAHSHAKA_TEST_FRAMES 895)

# WHAT A SCRIPT ROW HERE NEEDS BUILT beyond its command line (jah_builds, tests/CMakeLists.txt): the walk's law part checks
# its own arithmetic (rough_lag.sh law), nothing the build makes.
jah_builds(none ROWS gi.walk_rough.law)
# gi.async_arm_cold (SHADER-SYSTEM-1 7a, fixes B, C, D) - THE LIGHTING ARM OF AN ASYNCHRONOUS SCENE NEVER COMPILES IN A
# FRAME: no shader cache, an offscreen Live view compiling in the background on the Streaming pace, a floor, a box, a sun
# and the voxel GI; the deferred path ran, 0 compute templates parsed and 0 pipelines built in any frame, the arm lands
# once the compiler is empty (test_gi_async_arm_cold.cpp says the laws). A fixture.
add_executable(test_gi_async_arm_cold test_gi_async_arm_cold.cpp)
set_target_properties(test_gi_async_arm_cold PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_async_arm_cold PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_async_arm_cold PRIVATE JahshakaEngine)
add_dependencies(test_gi_async_arm_cold JahshakaEngineMedia)
jah_gpu_row(gi.async_arm_cold CLASS engine FRAMES 900 COMMAND test_gi_async_arm_cold
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
         COLD "its subject is the arm's permutations compiling: they must be cold in the process (the fixture's shaderCacheOff)")
set_tests_properties(gi.async_arm_cold PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# ...and ITS TWIN on the new Photon: its per-frame jobs never compile in a frame, and its gather lands.
jah_gpu_row(gi.async_arm_cold_photon CLASS engine FRAMES 900 COMMAND test_gi_async_arm_cold cold photon
         COLD "its subject is the compile a cache would serve"
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.async_arm_cold_photon PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.async_arm_warm (SHADER-SYSTEM-1 7a, fix D) - the same law on the rig's shared warm cache: every compute record a hit,
# so the arm's codes are KNOWN and their pipelines must be requested on the background compiler, never built in a frame.
jah_gpu_row(gi.async_arm_warm CLASS engine FRAMES 900 COMMAND test_gi_async_arm_cold warm
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.async_arm_warm PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
# gi.async_same_picture (SHADER-SYSTEM-1 7a, R2 (c); re-derived at 7.1, BATCH 3) - A LATE COMPUTE PERMUTATION CHANGES WHEN AN
# ASYNCHRONOUS SCENE's PICTURE ARRIVES, NEVER WHICH: an asynchronous scene with the background compiler held slow (the test
# door shaders.serviceSlow) defers (it never joins), each frame that leaves work pending waits on the service (the
# published state, an event), and it SETTLES on the picture a synchronous one settles on, within a code; its picture
# before it is complete differs (the control). On the ray tier (NO-RAY-CUT-1 stage 0; test_gi_async_same_picture.cpp).
add_executable(test_gi_async_same_picture test_gi_async_same_picture.cpp)
set_target_properties(test_gi_async_same_picture PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_gi_async_same_picture PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_gi_async_same_picture PRIVATE JahshakaEngine)
add_dependencies(test_gi_async_same_picture JahshakaEngineMedia)
jah_gpu_row(gi.async_same_picture CLASS engine FRAMES 110 COMMAND test_gi_async_same_picture
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(gi.async_same_picture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS "engine")
