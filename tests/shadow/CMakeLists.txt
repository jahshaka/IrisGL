

# shadow.second_directional (PHOTON-7 10-4, R8 (3); L9) — A SECOND DIRECTIONAL CASTS ITS SHADOW AND THE SUN KEEPS THE
# CASCADES: a post on a ground slab in a black world under the sun A and a secondary B (created first); each light's shadow
# reads 0 under it alone, the two lights add on every square, slot 0 holds A and a focused slot B
# (test_shadow_second_directional.cpp says the laws; red on the base: B cast nothing). A fixture.
add_executable(test_shadow_second_directional test_shadow_second_directional.cpp)
set_target_properties(test_shadow_second_directional PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_shadow_second_directional PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_shadow_second_directional PRIVATE JahshakaEngine)
add_dependencies(test_shadow_second_directional JahshakaEngineMedia)
jah_gpu_row(shadow.second_directional CLASS engine COMMAND test_shadow_second_directional
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadow.second_directional PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 13)

# shadow.pane_lamp (PHOTON-7 10-4, R8 (2); L9) — A LAMP'S SHADOW THROUGH A PANE IS THE PANE'S TRANSMITTANCE: a point lamp and a
# spot above a floor, a horizontal pane between; the floor under a glass pane at alpha 0.5 reads (1 - alpha) x the hole's,
# under an opaque one 0 (test_shadow_pane_lamp.cpp says the laws; before R8 (2) every caster pass drew a pane solid). A fixture.
add_executable(test_shadow_pane_lamp test_shadow_pane_lamp.cpp)
set_target_properties(test_shadow_pane_lamp PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
target_compile_definitions(test_shadow_pane_lamp PRIVATE
    JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
    JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
target_link_libraries(test_shadow_pane_lamp PRIVATE JahshakaEngine)
add_dependencies(test_shadow_pane_lamp JahshakaEngineMedia)
jah_gpu_row(shadow.pane_lamp CLASS engine COMMAND test_shadow_pane_lamp
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadow.pane_lamp PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine" JAHSHAKA_TEST_FRAMES 89)

# shadow.lamp_still_caster (LAMP-SHADOW-1) — A POINT LAMP's RASTER SHADOW BESIDE A CASTING SUN, IN A PASS THAT READS THE
# PREPASS: the chain on (ssr 1), a sun's PSSM block, a cached point lamp over a baked box and the flat-mirror env's baked
# torus, never edited; the floor under each reads 0, the lit control its closed form through the shipped lobe
# (test_shadow_lamp_still_caster.cpp says the laws; red before the fork's prepass branch counted the sun's maps). A
# fixture: the casters baked by the product's bake (tests/atom/cluster_fixtures), the lobe the fork's JahBrdf as C++.
include(${JAH_IRISGL_DIR}/tests/support/glsl_as_cpp.cmake)
find_package(Qt6 REQUIRED COMPONENTS Gui)
add_executable(test_shadow_lamp_still_caster test_shadow_lamp_still_caster.cpp
    ${JAH_IRISGL_DIR}/tests/atom/cluster_fixtures.cpp ${JAH_IRISGL_DIR}/mirror/scenemirror.cpp)
set_target_properties(test_shadow_lamp_still_caster PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(test_shadow_lamp_still_caster PRIVATE ${JAH_IRISGL_DIR}/.. ${JAH_IRISGL_DIR}/thirdparty/bullet3/src ${JAH_IRISGL_DIR}/engine/src)
jah_glsl_as_cpp(test_shadow_lamp_still_caster OUT jah_lobe_pieces.h
    PIECES "${OGRE_NEXT_HLMS_SOURCE_DIR}/Pbs/Any/JahBrdf_piece_all.any"
           "${OGRE_NEXT_HLMS_SOURCE_DIR}/Pbs/Any/JahSpecularAlbedo_piece_all.any"
    OUT_PARAMS 12 ARRAYS 0)
target_link_libraries(test_shadow_lamp_still_caster PRIVATE IrisGL Qt6::Gui)
jah_document_graph(test_shadow_lamp_still_caster)
jah_gpu_row(shadow.lamp_still_caster CLASS engine FRAMES 21 COMMAND test_shadow_lamp_still_caster
         WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(shadow.lamp_still_caster PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                     TIMEOUT 60 LABELS "engine")
