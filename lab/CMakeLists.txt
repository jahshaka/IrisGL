# jahlab — THE ENGINE-ONLY HARNESS (LAB-1; SPECS/LAB_1_SPEC.md, DOCS/LAB.md). A second binary beside Jahshaka in
# build-linux/bin (media resolves from the binary's directory, the app's rule), linking the engine, irisgl's document /
# import / mirror (the mirror is compiled in, as every host of it does) and Qt Core/Gui — nothing of Studio's src/.
# Added by irisgl/CMakeLists.txt (WORKSPACE-CLEANUP 4B.4); every path spelled from irisgl's root (STEP-4B-DESIGN D1).
get_filename_component(JAH_IRISGL_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT UNIX OR APPLE)
    return()   # the window is Xlib's (labwindow.cpp); the Mac's lab is a later port
endif()
find_package(X11 REQUIRED)
add_executable(jahlab
    main.cpp
    labcamera.cpp
    labclasses.cpp
    labcommands.cpp
    laboverlay.cpp
    labreference.cpp
    labscene.cpp
    labscripts.cpp
    labsession.cpp
    labwindow.cpp
    envs/envbuild.cpp
    envs/catalogue.cpp
    envs/atom_street.cpp
    envs/atom_arcade.cpp
    envs/atom_forest.cpp
    envs/atom_occlusion.cpp
    envs/atom_small.cpp
    envs/atom_flat.cpp
    envs/photon_room.cpp
    envs/photon_rough.cpp
    envs/photon_area.cpp
    envs/photon_court.cpp
    envs/photon_seam.cpp
    envs/photon_shells.cpp
    envs/flat_mirror.cpp
    envs/mirror_hold.cpp
    ${JAH_IRISGL_DIR}/mirror/scenemirror.cpp)
set_target_properties(jahlab PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    BUILD_RPATH "${OGRE_NEXT_PREFIX}/lib"
    INSTALL_RPATH "$ORIGIN")
target_include_directories(jahlab PRIVATE
    ${JAH_IRISGL_DIR}
    ${JAH_IRISGL_DIR}/..   # the mirror spells its includes "irisgl/..." from irisgl's parent (mirror/scenemirror.h:33); removed by 4B.6
    ${JAH_IRISGL_DIR}/thirdparty/bullet3/src)
target_compile_definitions(jahlab PRIVATE
    JAHLAB_OGRE_PLUGIN_DIR_DEFAULT="${OGRE_NEXT_PLUGIN_DIR}"
    JAHLAB_OGRE_MEDIA_DIR_DEFAULT="${JAHSHAKA_MEDIA_DIR}/")
# the engine's script host is an archive of its own (SCRIPT-IN-ENGINE-1 2b): jahlab is a client of it, as jahengine is
target_link_libraries(jahlab PRIVATE IrisGL JahshakaEngine JahshakaScript Qt6::Gui ${X11_LIBRARIES})
# THE STILLNESS DOOR'S CLASS IMAGE AT -O2 IN DEBUG (PHOTON-2 stage 0; labclasses.h says why).
set_source_files_properties(labclasses.cpp PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>")
add_dependencies(jahlab JahshakaEngineMedia)

# THE BASIC WORLD's CONTENT, THE LAB's OWN (WORKSPACE-CLEANUP 4B.6; labscene.cpp addBasicWorld): the floor cube and its tile, staged
# beside the binary. Cut byte-identical from the app's shipped pair on 2026-12-22, and free to change apart from it since:
#   cube.obj  sha256 6216002d1f152b15db0aba43c85e05489756ce1580ffdc7d1999918e027801ea
#   tile.png  sha256 0eea2048730b00e891757b3d7808fa243f741224f7437cbd7d95ba8281c8e871
set(_lab_content)
foreach(_f cube.obj tile.png)
    set(_out "${CMAKE_BINARY_DIR}/bin/lab/content/${_f}")
    add_custom_command(OUTPUT "${_out}"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/content/${_f}" "${_out}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/content/${_f}" VERBATIM)
    list(APPEND _lab_content "${_out}")
endforeach()
add_custom_target(JahlabContent DEPENDS ${_lab_content})
add_dependencies(jahlab JahlabContent)
