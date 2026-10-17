cmake_minimum_required(VERSION 3.16)
project(nanovgx2 C)

option(NANOVGX_BUILD_EXAMPLE "Build the GLES3 examples (needs GLFW)" ${PROJECT_IS_TOP_LEVEL})
option(NANOVGX_FREETYPE "Also build nanovgx2_freetype, which renders fonts with FreeType" ON)

find_library(MATH_LIBRARY m)

# Default library: fonts rendered with the bundled stb_truetype.
add_library(nanovgx2 STATIC src/nanovgx.c)
target_include_directories(nanovgx2 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# Bundled stb/fontstash code is noisy.
target_compile_options(nanovgx2 PRIVATE -w)
if(MATH_LIBRARY)
    target_link_libraries(nanovgx2 PUBLIC ${MATH_LIBRARY})
endif()

# Same library, with fonts rendered by FreeType (hinted).
if(NANOVGX_FREETYPE)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(FREETYPE IMPORTED_TARGET freetype2)
    endif()
    if(FREETYPE_FOUND)
        add_library(nanovgx2_freetype STATIC src/nanovgx.c)
        target_include_directories(nanovgx2_freetype PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(nanovgx2_freetype PRIVATE FONS_USE_FREETYPE)
        target_compile_options(nanovgx2_freetype PRIVATE -w)
        target_link_libraries(nanovgx2_freetype PUBLIC PkgConfig::FREETYPE)
        if(MATH_LIBRARY)
            target_link_libraries(nanovgx2_freetype PUBLIC ${MATH_LIBRARY})
        endif()
    else()
        message(STATUS "nanovgx2: FreeType not found, skipping nanovgx2_freetype")
    endif()
endif()

if(NANOVGX_BUILD_EXAMPLE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GLFW REQUIRED IMPORTED_TARGET glfw3)
    pkg_check_modules(GLES REQUIRED IMPORTED_TARGET glesv2)

    add_executable(example_gradients example/example_gradients.c)
    target_include_directories(example_gradients PRIVATE example)
    target_compile_definitions(example_gradients PRIVATE EXAMPLE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/example")
    target_link_libraries(example_gradients PRIVATE nanovgx2 PkgConfig::GLFW PkgConfig::GLES)

    add_executable(example_effects example/example_effects.c)
    target_include_directories(example_effects PRIVATE example)
    target_compile_definitions(example_effects PRIVATE FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(example_effects PRIVATE nanovgx2 PkgConfig::GLFW PkgConfig::GLES)

    add_executable(example_fonts example/example_fonts.c)
    target_include_directories(example_fonts PRIVATE example)
    target_compile_definitions(example_fonts PRIVATE FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        RENDERER_NAME="stb_truetype")
    target_link_libraries(example_fonts PRIVATE nanovgx2 PkgConfig::GLFW PkgConfig::GLES)

    if(TARGET nanovgx2_freetype)
        add_executable(example_fonts_freetype example/example_fonts.c)
        target_include_directories(example_fonts_freetype PRIVATE example)
        target_compile_definitions(example_fonts_freetype PRIVATE FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            RENDERER_NAME="FreeType")
        target_link_libraries(example_fonts_freetype PRIVATE nanovgx2_freetype PkgConfig::GLFW PkgConfig::GLES)
    endif()
endif()

# Tests: ctest --test-dir build
# test_core needs no GPU. The others need a display and OpenGL; without one they are skipped.
# Reference images are in tests/reference; after an intended change in rendering, refresh them
# with: cmake --build build --target update_references
option(NANOVGX_BUILD_TESTS "Build the tests" ${PROJECT_IS_TOP_LEVEL})
if(NANOVGX_BUILD_TESTS)
    enable_testing()

    add_executable(test_core tests/test_core.c)
    target_link_libraries(test_core PRIVATE nanovgx2)
    add_test(NAME core COMMAND test_core)

    if(NANOVGX_BUILD_EXAMPLE)
        add_executable(test_render tests/test_render.c)
        target_link_libraries(test_render PRIVATE nanovgx2 PkgConfig::GLFW PkgConfig::GLES)
        add_test(NAME render_gles3 COMMAND test_render)
        set_tests_properties(render_gles3 PROPERTIES SKIP_RETURN_CODE 77)

        pkg_check_modules(GLEW IMPORTED_TARGET glew)
        find_package(OpenGL)
        if(GLEW_FOUND AND TARGET OpenGL::GL)
            add_executable(test_render_gl3 tests/test_render.c)
            target_compile_definitions(test_render_gl3 PRIVATE TEST_GL3)
            target_link_libraries(test_render_gl3 PRIVATE nanovgx2 PkgConfig::GLFW PkgConfig::GLEW OpenGL::GL)
            add_test(NAME render_gl3 COMMAND test_render_gl3)
            set_tests_properties(render_gl3 PROPERTIES SKIP_RETURN_CODE 77)
        endif()

        add_executable(imgdiff tests/imgdiff.c)
        target_include_directories(imgdiff PRIVATE example)
        target_link_libraries(imgdiff PRIVATE nanovgx2)

        set(image_tests
            "effects|example_effects|"
            "gradients|example_gradients|"
            "fonts_stb|example_fonts|"
            "fonts_slug|example_fonts|--slug"
            "fonts_lcd_stb|example_fonts|--lcd")
        if(TARGET example_fonts_freetype)
            list(APPEND image_tests
                "fonts_freetype|example_fonts_freetype|"
                "fonts_lcd_freetype|example_fonts_freetype|--lcd")
        endif()
        set(update_commands)
        foreach(entry IN LISTS image_tests)
            string(REPLACE "|" ";" parts "${entry}")
            list(GET parts 0 name)
            list(GET parts 1 exe)
            list(GET parts 2 args)
            set(script_args -DEXE=$<TARGET_FILE:${exe}> "-DARGS=${args}" -DNAME=${name}
                -DREF_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/reference
                -DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/test_images -DDIFF=$<TARGET_FILE:imgdiff>)
            add_test(NAME image_${name} COMMAND ${CMAKE_COMMAND} ${script_args}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/image_test.cmake)
            list(APPEND update_commands COMMAND ${CMAKE_COMMAND} ${script_args} -DUPDATE=1
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/image_test.cmake)
        endforeach()
        add_custom_target(update_references ${update_commands}
                          DEPENDS imgdiff example_effects example_gradients example_fonts)
    endif()
endif()
