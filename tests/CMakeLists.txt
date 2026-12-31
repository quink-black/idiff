add_executable(idiff_tests
    test_image.cpp
    test_image_loader.cpp
    test_image_processor.cpp
    test_image_comparator.cpp
    test_media_source.cpp
    test_gif.cpp
    test_metrics_engine.cpp
    test_ruler_utils.cpp
    test_yuv_source.cpp
    test_channel_view.cpp
    test_depth_utils.cpp
    test_file_watcher.cpp
    test_logger.cpp
    test_io_interfaces.cpp
    test_image_library.cpp
    test_selection_model.cpp
    test_timeline_model.cpp
    test_diff_service.cpp
    test_comparison_config_service.cpp
    test_action_registry.cpp
    test_process_launcher.cpp
    test_group_key.cpp
    test_app_controller.cpp
    test_controller_integration.cpp
    test_pixel_sampler.cpp
    test_sar.cpp
    test_idle_policy.cpp
    test_lazy_load_cache.cpp
    # test_logging_integration.cpp  # FIXME: linking issue with ImageLibrary::upload
    ${CMAKE_SOURCE_DIR}/src/app/settings.cpp
    # Pixel sampler is exercised by test_pixel_sampler.cpp
    ${CMAKE_SOURCE_DIR}/src/app/pixel_sampler.cpp
    # Idle-CPU loop policy exercised by test_idle_policy.cpp
    ${CMAKE_SOURCE_DIR}/src/app/idle_policy.cpp
    # IO adapters under test
    ${CMAKE_SOURCE_DIR}/src/app/io/texture_uploader.cpp
    ${CMAKE_SOURCE_DIR}/src/app/io/file_dialog.cpp
    # Controller is part of app/, not idiff_domain — pull it in for
    # test_app_controller.cpp without dragging in the full app.cpp.
    ${CMAKE_SOURCE_DIR}/src/app/controller.cpp
)

# Conditionally add video decoder tests when FFmpeg is available
if(IDIFF_HAVE_FFMPEG)
    target_sources(idiff_tests PRIVATE
        test_video_decoder.cpp
        test_video_filter_graph.cpp
        test_video_sar.cpp
    )
endif()

# RPC tests.  The dispatcher is pure protocol code; the server adds the
# Asio UDS transport.  Link the idiff_rpc static library so tests cover
# the same artifact the executable consumes.
if(IDIFF_HAVE_RPC)
    target_sources(idiff_tests PRIVATE
        test_rpc_dispatcher.cpp
        test_rpc_server.cpp
        test_rpc_group_by_name.cpp
        test_rpc_selection.cpp
        test_rpc_params.cpp
        test_rpc_queries.cpp
        test_socket_paths.cpp
        ${CMAKE_SOURCE_DIR}/src/app/rpc_params.cpp
        ${CMAKE_SOURCE_DIR}/src/app/rpc_queries.cpp
    )
    target_link_libraries(idiff_tests PRIVATE idiff_rpc)
    target_compile_definitions(idiff_tests PRIVATE IDIFF_HAVE_RPC=1)
endif()

# App-layer sources compiled directly into the test executable need
# the project source root on the include path.
target_include_directories(idiff_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(idiff_tests PRIVATE
    idiff_domain
    imgui
    SDL2::SDL2
    nfd::nfd
    Catch2::Catch2WithMain
)

idiff_provide_sdl3_runtime(idiff_tests)

if(WIN32)
    target_compile_definitions(idiff_tests PRIVATE NOMINMAX)
    target_compile_options(idiff_tests PRIVATE /utf-8)
endif()

include(CTest)
include(Catch)

# When sanitizers are enabled, pass an LSan suppression file so that known
# third-party leaks (e.g. GPU driver singletons from OpenCL) do not cause
# test failures.
set(_test_properties SKIP_RETURN_CODE 4)
if(ENABLE_SANITIZERS)
    set(_lsan_supp "${CMAKE_CURRENT_SOURCE_DIR}/lsan_suppressions.txt")
    list(APPEND _test_properties
        ENVIRONMENT "LSAN_OPTIONS=suppressions=${_lsan_supp}")
endif()

catch_discover_tests(idiff_tests
    DISCOVERY_MODE PRE_TEST
    PROPERTIES ${_test_properties}
)

# tools/idiffctl is the Python command-line client of the RPC server; its
# tests run it against fake servers on Unix sockets.
if(IDIFF_HAVE_RPC AND NOT WIN32)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME idiffctl
            COMMAND ${Python3_EXECUTABLE} -m unittest test_idiffctl
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tools/idiffctl
        )
        set_tests_properties(idiffctl PROPERTIES
            ENVIRONMENT PYTHONDONTWRITEBYTECODE=1
        )
        # Run the real RPC handlers with SDL2's headless software renderer.
        if(TARGET idiff AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_test(NAME rpc_pairwise
                COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/test_rpc_pairwise.py $<TARGET_FILE:idiff>
            )
            set_tests_properties(rpc_pairwise PROPERTIES
                ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/tools/idiffctl"
                TIMEOUT 60
            )
        endif()
    endif()
    # adapter.toml is read with tomllib, which needs Python 3.11.
    find_package(Python3 3.11 COMPONENTS Interpreter)
    if(Python3_FOUND)
        add_test(NAME idiff_bridge
            COMMAND ${Python3_EXECUTABLE} -m unittest discover -s tests
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tools/idiff-bridge
        )
        set_tests_properties(idiff_bridge PROPERTIES
            ENVIRONMENT PYTHONDONTWRITEBYTECODE=1
        )
    endif()
endif()

# Xcode leaves arm64 binaries unsigned (no ad-hoc signature) when no
# developer identity is set, so they are killed by the kernel at launch.
# Sign the test executable right after link so it can run under ctest.
if(XCODE AND APPLE)
    add_custom_command(TARGET idiff_tests POST_BUILD
        COMMAND /usr/bin/codesign --force --sign - "$<TARGET_FILE:idiff_tests>"
        VERBATIM
    )
endif()

# --- Test video generation (FFmpeg) ---
# Generate a short test video for the video decoder unit tests:
#   - 10 frames at 64x64
#   - libx264, lossless (qp=0)
#   - testsrc lavfi source: each frame is visually distinct (a moving
#     colour bar plus a frame counter), so tests can verify that
#     read_frame(n) and read_frame(n+1) actually return different
#     pixel data
#   - GOP=1 (every frame is a keyframe), which lets read_keyframe()
#     be exercised at any index
# The video is placed in the build directory and its path is passed
# as a compile definition.

# Generate a 5-frame animated GIF shared by the GIF / multi-frame tests.
# The testsrc filter makes every frame visually distinct, so adjacent
# frames can be asserted to differ.  The fixture is generated in every
# build configuration: the FFmpeg tier, the Magick++ fallback and the
# still-image degraded path each load it through their own route.
set(TEST_GIF_DIR "${CMAKE_CURRENT_BINARY_DIR}/test_data")
set(TEST_GIF_PATH "${TEST_GIF_DIR}/test_5frames_64x64.gif")
find_program(FFMPEG_EXECUTABLE ffmpeg)
if(FFMPEG_EXECUTABLE)
    add_custom_command(
        OUTPUT "${TEST_GIF_PATH}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${TEST_GIF_DIR}"
        COMMAND ${FFMPEG_EXECUTABLE}
            -y -v error -f lavfi
            -i "testsrc=size=64x64:rate=5:duration=1,format=rgb24"
            -frames:v 5
            "${TEST_GIF_PATH}"
        COMMENT "Generating test GIF: ${TEST_GIF_PATH}"
        VERBATIM
    )
    add_custom_target(generate_test_gif DEPENDS "${TEST_GIF_PATH}")
    add_dependencies(idiff_tests generate_test_gif)
    target_compile_definitions(idiff_tests PRIVATE
        IDIFF_TEST_GIF_PATH="${TEST_GIF_PATH}"
    )
else()
    message(WARNING "ffmpeg CLI not found -- GIF tests will be skipped at runtime")
    target_compile_definitions(idiff_tests PRIVATE
        IDIFF_TEST_GIF_PATH=""
    )
endif()

if(IDIFF_HAVE_FFMPEG)
    set(TEST_VIDEO_DIR "${CMAKE_CURRENT_BINARY_DIR}/test_data")
    set(TEST_VIDEO_PATH "${TEST_VIDEO_DIR}/test_10frames_64x64.mp4")

    find_program(FFMPEG_EXECUTABLE ffmpeg)
    if(FFMPEG_EXECUTABLE)
        add_custom_command(
            OUTPUT "${TEST_VIDEO_PATH}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${TEST_VIDEO_DIR}"
            COMMAND ${FFMPEG_EXECUTABLE}
                -y -f lavfi
                -i "testsrc=size=64x64:rate=10:duration=1,format=yuv420p"
                -c:v libx264 -preset ultrafast -qp 0
                -g 1 -keyint_min 1
                -frames:v 10
                "${TEST_VIDEO_PATH}"
            COMMENT "Generating test video: ${TEST_VIDEO_PATH}"
            VERBATIM
        )
        add_custom_target(generate_test_video DEPENDS "${TEST_VIDEO_PATH}")
        add_dependencies(idiff_tests generate_test_video)

        target_compile_definitions(idiff_tests PRIVATE
            IDIFF_TEST_VIDEO_PATH="${TEST_VIDEO_PATH}"
        )

        # SAR test video: 64x64 pixels with SAR 4:3 -> display 85x64.
        # Generated by scaling 48x64 up to 64x64 with the anamorphic
        # SAR flag set, mimicking how real anamorphic video is produced.
        set(TEST_SAR_VIDEO_PATH "${TEST_VIDEO_DIR}/test_sar_4_3.mp4")
        add_custom_command(
            OUTPUT "${TEST_SAR_VIDEO_PATH}"
            COMMAND ${FFMPEG_EXECUTABLE}
                -y -f lavfi
                -i "testsrc=size=48x64:rate=10:duration=1,format=yuv420p"
                -c:v libx264 -preset ultrafast -qp 0
                -g 1 -keyint_min 1
                -aspect 4:3
                -frames:v 3
                "${TEST_SAR_VIDEO_PATH}"
            COMMENT "Generating SAR test video: ${TEST_SAR_VIDEO_PATH}"
            VERBATIM
        )
        add_custom_target(generate_sar_test_video DEPENDS "${TEST_SAR_VIDEO_PATH}")
        add_dependencies(generate_sar_test_video generate_test_video)
        add_dependencies(idiff_tests generate_sar_test_video)

        target_compile_definitions(idiff_tests PRIVATE
            IDIFF_TEST_SAR_VIDEO_PATH="${TEST_SAR_VIDEO_PATH}"
        )
    else()
        message(WARNING "ffmpeg CLI not found -- video decoder tests will be skipped at runtime")
        target_compile_definitions(idiff_tests PRIVATE
            IDIFF_TEST_VIDEO_PATH=""
            IDIFF_TEST_SAR_VIDEO_PATH=""
        )
    endif()
endif()

# --- HEIF / AVIF sample paths ---
#

# --- Launch smoke test ---
# Runs the real binary with --smoke under a headless SDL driver so the
# full App::init path (settings restore, controller construction, RPC
# bring-up) is exercised at least once in CI.  This would have caught the
# startup null-deref where App::init dereferenced controller_ before it
# was constructed.  Guarded by the executable target being built.
if(TARGET idiff)
    add_test(NAME idiff_smoke_launch
        COMMAND idiff --smoke
        # Dummy video driver needs no display; the smoke path creates a
        # window/renderer, inits, then shuts down without the event loop.
        COMMAND_EXPAND_LISTS
    )
    set_tests_properties(idiff_smoke_launch PROPERTIES
        ENVIRONMENT "SDL_VIDEODRIVER=dummy"
        # init + shutdown is fast; allow generous slack for font loading.
        TIMEOUT 60
        SKIP_RETURN_CODE 4
    )
endif()

