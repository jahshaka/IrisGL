# ui.material_panel (archived: archive/tests/ui) — the material properties panel edits the MATERIAL, not
# just its Property list (the dead-panel regression, 2026-08-31). Compiles the
# panel slice with link stubs for Database/MaterialReader/SceneWriter
# (tests/ui/test_stubs.cpp) so the suite stays free of Sql and the io/ layer.
find_package(Qt6 REQUIRED COMPONENTS Widgets Test)

# view.window_on_render_thread — THE WINDOW SPIKE (ENGINE-UPGRADE-U3 stage 4's premise): every engine call on a
# second thread — create on Qt's Display + a view on a winId, three resizes, a float + re-dock (the native window
# replaced), an MSAA change, ~Engine on that thread — under the validation layer; 0 X errors, 0 validation errors.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(test_window_render_thread test_window_render_thread.cpp xerrorcounter.cpp)
    set_target_properties(test_window_render_thread PROPERTIES
        CXX_STANDARD 17
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        BUILD_RPATH   "${OGRE_NEXT_PREFIX}/lib"
        INSTALL_RPATH "${OGRE_NEXT_PREFIX}/lib")
    target_compile_definitions(test_window_render_thread PRIVATE
        JAHSHAKA_TEST_PLUGIN_DIR="${OGRE_NEXT_PLUGIN_DIR}"
        JAHSHAKA_TEST_MEDIA_DIR="${JAHSHAKA_MEDIA_DIR}/")
    target_include_directories(test_window_render_thread PRIVATE ${JAH_IRISGL_DIR}/engine/include)
    target_link_libraries(test_window_render_thread PRIVATE JahshakaEngine Qt6::Widgets X11)
    add_dependencies(test_window_render_thread JahshakaEngineMedia)
    jah_gpu_row(view.window_on_render_thread CLASS engine FRAMES 120 COMMAND test_window_render_thread
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(view.window_on_render_thread PROPERTIES
        ENVIRONMENT "${JAH_TEST_DISPLAY_ENV}QT_QPA_PLATFORM=xcb;VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation"
        FAIL_REGULAR_EXPRESSION "Validation Error;X ERROR"
        TIMEOUT 60 LABELS "ui")
    jah_tsan_render(view.window_on_render_thread)   # the render thread's TSan arm (U3 decision 47)
endif()
# (Its HOME and data root are temporary directories of its own: no scratch root under the build dir.)
