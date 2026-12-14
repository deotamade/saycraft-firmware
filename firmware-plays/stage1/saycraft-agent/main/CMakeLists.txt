# SPDX-License-Identifier: Apache-2.0
idf_build_get_property(quickjs_component SAYCRAFT_QUICKJS_COMPONENT)
if(quickjs_component)
    set(scene_sources scene_js.c scene_physics.c js_view.c js_runtime.c js_physics.c js_sound.c js_maze.c scene_canvas.c js_3d.c scene_mesh.c reminders.c reminder_time.c standby.c standby_gaze.c)
    set(scene_requires "${quickjs_component}" sugarat_imu esp_netif esp_pm)
else()
    set(scene_sources scene.c scene_draw.c)
    set(scene_requires lua)
endif()
idf_component_register(SRCS main.c key.c plan.c creds.c decide.c minimax.c speech.c opus_ogg.c ${scene_sources} lookup.c cover_panel.c typewriter.c caption_font.c voice_font.c orb/orb.c
    PRIV_INCLUDE_DIRS "." "orb"
    EMBED_FILES orb/orb_texture.bin
    EMBED_TXTFILES cover_panel.html
    PRIV_REQUIRES sdgoods_board sdgoods_launcher sugarat_audio sugarat_wifi
                  sugarat_wifi_ui ${scene_requires} esp_http_client esp_timer nvs_flash
                  mbedtls json esp_audio_codec esp_http_server)

if(quickjs_component)
    if(CONFIG_ESP_MAIN_TASK_STACK_SIZE LESS 16384)
        message(FATAL_ERROR "Saycraft QuickJS requires CONFIG_ESP_MAIN_TASK_STACK_SIZE >= 16384")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SAYCRAFT_JS_FIRMWARE=1)
    if(SAYCRAFT_MINIMAX_REGION STREQUAL "cn")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE SAYCRAFT_MINIMAX_CN=1)
    endif()
    idf_build_get_property(python PYTHON)
    set(play_text "${CMAKE_CURRENT_BINARY_DIR}/play_text.h")
    set(play_apps "${PROJECT_DIR}/js-apps")
    set(packer "${PROJECT_DIR}/tools/pack_play_text.py")
    add_custom_command(OUTPUT "${play_text}"
        COMMAND "${python}" "${packer}" "${play_text}"
            "QUICKJS_PROMPT=${CMAKE_CURRENT_SOURCE_DIR}/quickjs-prompt.txt"
            "CHOICE_WHEEL=${play_apps}/choice-wheel.js"
            "PIXEL_CAT=${play_apps}/pixel-cat.js"
            "FIRE_RAIN=${play_apps}/fire-rain.js"
            "POMODORO=${play_apps}/pomodoro.js"
            "RABBIT=${play_apps}/rabbit.js"
            "LANTERN_FLIGHT=${play_apps}/lantern-flight.js"
        DEPENDS "${packer}" quickjs-prompt.txt "${play_apps}/choice-wheel.js"
            "${play_apps}/pixel-cat.js" "${play_apps}/fire-rain.js"
            "${play_apps}/pomodoro.js" "${play_apps}/rabbit.js" "${play_apps}/lantern-flight.js"
        VERBATIM)
    target_sources(${COMPONENT_LIB} PRIVATE "${play_text}")
    set(arcade_text "${CMAKE_CURRENT_BINARY_DIR}/arcade_ui.h")
    add_custom_command(OUTPUT "${arcade_text}"
        COMMAND "${python}" "${packer}" --raw "${arcade_text}"
            "ARCADE_UI=${play_apps}/arcade-ui.js"
        DEPENDS "${packer}" "${play_apps}/arcade-ui.js"
        VERBATIM)
    target_sources(${COMPONENT_LIB} PRIVATE "${arcade_text}")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    set_source_files_properties(js_3d.c scene_mesh.c PROPERTIES COMPILE_OPTIONS "-O2")
    if(SAYCRAFT_JS_TIMER_SMOKE)
        target_add_binary_data(${COMPONENT_LIB} "${PROJECT_DIR}/js-apps/pomodoro.js" TEXT)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE SAYCRAFT_JS_TIMER_SMOKE=1)
    endif()
endif()

# Use the launcher's compact digit subset for the metric role.
set(launcher_brand "${PROJECT_DIR}/../../sugarat-launcher/main/brand")
target_sources(${COMPONENT_LIB} PRIVATE "${launcher_brand}/ink_type.c")
target_include_directories(${COMPONENT_LIB} PRIVATE "${launcher_brand}")

# Build the JPEG decoder without registering LVGL's file-system image plugin.
idf_component_get_property(lvgl_dir lvgl COMPONENT_DIR)
set(photo_decoder "${lvgl_dir}/src/extra/libs/sjpg/tjpgd.c")
target_sources(${COMPONENT_LIB} PRIVATE "${photo_decoder}")
set_source_files_properties(lookup.c "${photo_decoder}" PROPERTIES COMPILE_DEFINITIONS LV_USE_SJPG=1)

# Keep credentials in the local, ignored header so source checkouts can be shared.
option(SAYCRAFT_PRIVATE_TEST_KEY "Compile a fallback MiniMax credential into the Lua image" OFF)
if(SAYCRAFT_JS_FIRMWARE OR SAYCRAFT_PRIVATE_TEST_KEY)
    set(key_dir "${PROJECT_DIR}/.runtime")
    if(SAYCRAFT_JS_FIRMWARE AND SAYCRAFT_MINIMAX_REGION STREQUAL "cn")
        string(APPEND key_dir "/cn")
    endif()
    set(SAYCRAFT_MINIMAX_KEY_DIR "" CACHE PATH "Override directory for this build's private MiniMax key header")
    if(SAYCRAFT_MINIMAX_KEY_DIR)
        set(key_dir "${SAYCRAFT_MINIMAX_KEY_DIR}")
    endif()
    if(NOT EXISTS "${key_dir}/minimax_private.h")
        message(FATAL_ERROR "Create ${key_dir}/minimax_private.h with the MiniMax key for this build.")
    endif()
    target_include_directories(${COMPONENT_LIB} PRIVATE "${key_dir}")
endif()
if(SAYCRAFT_PRIVATE_TEST_KEY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SAYCRAFT_PRIVATE_TEST_KEY=1)
endif()

# The wrap must reach the application link itself, not only this component's archive.
idf_build_set_property(LINK_OPTIONS "-Wl,--wrap=sdgoods_power_key_poll" APPEND)

option(SAYCRAFT_ORB_BENCH "Run on-device orb comparison at startup" OFF)
if(SAYCRAFT_ORB_BENCH)
    target_sources(${COMPONENT_LIB} PRIVATE orb_bench.c)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SAYCRAFT_ORB_BENCH=1)
endif()

# Match the Agent Beta renderer's arithmetic optimization without changing the rest of the firmware.
set_source_files_properties(orb/orb.c PROPERTIES COMPILE_OPTIONS "-O2;-ffast-math")

option(SAYCRAFT_VOICE_BENCH "Allow synthetic recordings over USB for latency tests" OFF)
option(SAYCRAFT_SERVICE_BENCH "Limit the voice bench to web search and reminder verification" OFF)
if(SAYCRAFT_SERVICE_BENCH AND (NOT SAYCRAFT_VOICE_BENCH OR NOT quickjs_component))
    message(FATAL_ERROR "SAYCRAFT_SERVICE_BENCH requires the QuickJS voice bench")
endif()
if(SAYCRAFT_VOICE_BENCH)
    idf_component_get_property(board_lib sdgoods_board COMPONENT_LIB)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SAYCRAFT_VOICE_BENCH=1)
    if(SAYCRAFT_SERVICE_BENCH)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE SAYCRAFT_SERVICE_BENCH=1)
    elseif(quickjs_component)
        target_add_binary_data(${COMPONENT_LIB} "${PROJECT_DIR}/js-apps/low-poly-car.js" TEXT)
    endif()
    target_compile_definitions(${board_lib} PRIVATE SAYCRAFT_VOICE_BENCH=1)
endif()
