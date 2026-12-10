cmake_minimum_required(VERSION 3.19)

if (${TOOLCHAIN_LANGUAGE} MATCHES "MikroC")
    project(xgc LANGUAGES MikroC)
else()
    project(xgc LANGUAGES C ASM)
endif()

include(mikroeUtils)

# Build Debug. A Release build blanks the display: MikroE's prebuilt Release
# mikroSDK library lib_ssd1963.a uses a non-volatile GPIO register struct,
# so ssd1963_write_command loses its WR low and the SSD1963 never latches a
# command. LVGL, the pixel loop (lib/board/display_px.c) and the ui*.c
# screens are compiled at -O2 below while the SDK libraries stay Debug.
# lib/board/display_lvgl.c must stay at -O0: it expands the static inline
# write_command/frame_start from the SDK lvgl_common.h, which use the same
# non-volatile GPIO struct (at -O2 nothing reaches the panel). The hardware drivers stay
# at -O0 too: some bit-bang or count delay loops (spi1.c, adswio.c, dio.c,
# extflash.c, eth_hw.c), so their timing does not change; rs485.c has none
# (DMA moves its bytes).
include(${CMAKE_CURRENT_SOURCE_DIR}/lib/board/1ms_timer/TimerHeaderConfig.cmake)
set(LVGL_VERSION "9.4.0" CACHE STRING "" FORCE)
set(PROJECT_TYPE "lvgl_designer" CACHE STRING "" FORCE)

add_executable(xgc
    lib/board/1ms_Timer.h
    resource.mres
    main_screen.mscr
    main_screen.c
    main_screen.h
    xgc_config.h
    lib_config.h
    main.c
    # lib/: the libraries that do not depend on what the controller controls
    # (lib/README.md).
    lib/board/display_lvgl.h
    lib/board/display_lvgl.c
    lib/board/display_px.h
    lib/board/display_px.c
    lib/board/lv_port_indev.h
    lib/board/lv_port_indev.c
    lib/board/tick.h
    lib/board/tick.c
    lib/board/extflash.h
    lib/board/extflash.c
    lib/board/rtclock.h
    lib/board/rtclock.c
    lib/board/sysinfo.h
    lib/board/sysinfo.c
    lib/board/fixed.h
    lib/board/fixed.c
    lib/net/eth_hw.h
    lib/net/eth_hw.c
    lib/net/ethlink.h
    lib/net/ethlink.c
    lib/net/link.h
    lib/net/link.c
    lib/net/netaddr.h
    lib/net/netaddr.c
    lib/net/textport.h
    lib/net/textport.c
    lib/store/store.h
    lib/store/store.c
    lib/hours/hours.h
    lib/hours/hours.c
    lib/events/events.h
    lib/events/events.c
    lib/trend/trend.h
    lib/trend/trend.c
    lib/uikit/uikit.h
    lib/uikit/uikit.c
    lib/uikit/ui_popup.c
    lib/uikit/ui_font_12.c
    lib/uikit/ui_font_16.c
    lib/uikit/ui_font_26.c
    lib/uikit/ui_font_40.c
    # clicks/: the Click boards and the inputs and outputs read through them.
    clicks/spi1.h
    clicks/spi1.c
    clicks/adswio.h
    clicks/adswio.c
    clicks/dio.h
    clicks/dio.c
    clicks/rs485.h
    clicks/rs485.c
    clicks/rpt200.h
    clicks/rpt200.c
    clicks/io.h
    clicks/io.c
    # app/: the gauges, the valves, the modes, the settings and the commands.
    app/gauges.h
    app/gauges.c
    app/outputs.h
    app/outputs.c
    app/seq.h
    app/seq.c
    app/valvelog.h
    app/valvelog.c
    app/cfg.h
    app/cfg.c
    app/trendlog.h
    app/trendlog.c
    app/remote.h
    app/remote.c
    # screens/: the frame and the pages.
    screens/ui.h
    screens/ui.c
    screens/ui_home.c
    screens/ui_events.c
    screens/ui_settings.c
    screens/ui_valves.c
    screens/ui_font_hdr_16.c
    screens/ui_trend.c
    screens/ui_img_logo.c
)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS resource.mres)
############################ xgc GENERATED CODE START ###########################
############################ xgc GENERATED CODE END ###########################

find_package(MikroC.Core REQUIRED)
find_package_me(MikroSDK.LVGL.Common REQUIRED)
find_package_me(MikroSDK.GraphicLibrary REQUIRED)
find_package_me(MikroSDK.USB.Tiny REQUIRED)
find_package_me(MikroSDK.Ethernet.CycloneTCP REQUIRED)

lvgl_designer_generator(xgc resource.mres main_screen.mscr)

target_link_libraries(xgc
    PUBLIC
        MikroC.Core
        MikroSDK.LVGL.Common
        MikroSDK.GraphicLibrary
        MikroSDK.USB.Tiny
        MikroSDK.Ethernet.CycloneTCP
        lvgl
)

target_compile_definitions(xgc PUBLIC
    ${tim_list}
)

target_include_directories(xgc
    PUBLIC
        .
        lib/board
        lib/net
        lib/store
        lib/hours
        lib/events
        lib/trend
        lib/uikit
        clicks
        app
        screens
)

if((${MCU_FLASH} LESS 184320) OR (${MCU_RAM} LESS 24576)) ## 180KB Flash / 24KB RAM recommended.
    message(FATAL_ERROR ": ${MCU_NAME} does not have recommended memory for this example.")
endif()

if(COMPILER_REVISION)
    if(${COMPILER_REVISION} VERSION_GREATER_EQUAL "1.0")
        if(${TOOLCHAIN_LANGUAGE} STREQUAL "GNU")
            if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/.meproject)
                fetch_startup_name(${CMAKE_CURRENT_SOURCE_DIR}/.meproject startupName)
                if(startupName)
                    add_startup_all_targets(. ${CMAKE_CURRENT_SOURCE_DIR} ${startupName})
                endif()
                fetch_linker_name(${CMAKE_CURRENT_SOURCE_DIR}/.meproject linkerName)
                if(linkerName)
                    add_ld_all_targets(. ${CMAKE_CURRENT_SOURCE_DIR} ${linkerName})
                endif()
            endif()
        endif()
    endif()
endif()
add_subdirectory(lvgl_940)

set_source_files_properties(lib/board/display_px.c lib/uikit/uikit.c lib/uikit/ui_popup.c
    screens/ui.c screens/ui_home.c screens/ui_events.c screens/ui_settings.c screens/ui_valves.c screens/ui_trend.c
    PROPERTIES COMPILE_OPTIONS "-O2")
get_target_property(_lvgl_real lvgl ALIASED_TARGET)
if(NOT _lvgl_real)
    set(_lvgl_real lvgl)
endif()
target_compile_options(${_lvgl_real} PRIVATE -O2)
