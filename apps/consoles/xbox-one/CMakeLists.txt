cmake_minimum_required(VERSION 3.22)
project(multiplex_xbox_one C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

get_filename_component(MPX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(MPX_CORE "${MPX_ROOT}/packages/mpx-core")

option(MPX_XBOX_ONE_X "Target Xbox One X 4K60 HDR10 profile" OFF)
# The app a retail console runs in Developer Mode. Without it this is a desktop
# program for a PC, which a console cannot start. One package serves Xbox One,
# One S and One X, and finds out at run time which it is on.
option(MPX_XBOX_UWP "Build the Universal Windows app for the console" OFF)

add_executable(multiplex
  main.c
  xbox_one_hal.c
  "${MPX_CORE}/src/mpx_syncplay.c"
  "${MPX_CORE}/src/mpx_drawlist.c"
  "${MPX_CORE}/src/mpx_http.c"
  "${MPX_CORE}/src/mpx_hls.c"
  "${MPX_CORE}/src/mpx_ws.c"
  "${MPX_CORE}/src/mpx_ts.c"
  "${MPX_CORE}/src/mpx_sock_hal.c"
  "${MPX_CORE}/src/mpx_console_io.c"
  "${MPX_CORE}/src/mpx_player.c"
  "${MPX_CORE}/src/mpx_stretch.c"
  "${MPX_CORE}/src/mpx_jpeg.c"
  "${MPX_CORE}/src/mpx_plex.c"
  "${MPX_CORE}/src/mpx_succession.c"
  "${MPX_CORE}/src/mpx_standstill.c"
  "${MPX_CORE}/src/mpx_plex_items.c"
  "${MPX_CORE}/src/mpx_plex_live.c"
  "${MPX_CORE}/src/mpx_plex_account.c"
  "${MPX_CORE}/src/mpx_plex_info.c"
  "${MPX_CORE}/src/mpx_plex_playlists.c"
  "${MPX_CORE}/src/mpx_plex_filters.c"
  "${MPX_CORE}/src/mpx_settings.c"
  "${MPX_CORE}/src/mpx_places.c"
  "${MPX_CORE}/src/mpx_recall.c"
  "${MPX_CORE}/src/mpx_known.c"
  "${MPX_CORE}/src/mpx_cjk.c"
  "${MPX_CORE}/src/mpx_loader.c"
  "${MPX_CORE}/src/mpx_format.c"
  "${MPX_CORE}/src/mpx_app.c"
  "${MPX_CORE}/src/mpx_nav.c"
  "${MPX_CORE}/src/mpx_play_list.c"
  "${MPX_CORE}/src/mpx_fb_prims.c"
  "${MPX_CORE}/src/mpx_panel.c"
  "${MPX_CORE}/src/mpx_touch.c"
  "${MPX_CORE}/src/mpx_png.c"
  "${MPX_CORE}/src/mpx_draw_ui.c"
  "${MPX_CORE}/src/mpx_page_browse.c"
  "${MPX_CORE}/src/mpx_page_item.c"
  "${MPX_CORE}/src/mpx_page_music.c"
  "${MPX_CORE}/src/mpx_page_idle.c"
  "${MPX_CORE}/src/mpx_page_photo.c"
  "${MPX_CORE}/src/mpx_page_search.c"
  "${MPX_CORE}/src/mpx_hangul.c"
  "${MPX_CORE}/src/mpx_page_guide.c"
  "${MPX_CORE}/src/mpx_page_room.c"
  "${MPX_CORE}/src/mpx_page_player.c"
  "${MPX_CORE}/src/mpx_page_pin.c"
  "${MPX_CORE}/src/mpx_page_reach.c"
  "${MPX_CORE}/src/mpx_fb_render.c"
)

target_include_directories(multiplex PRIVATE
  "${MPX_CORE}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

# Optional live endpoints: -DPLEX_SERVER_URL=http://192.168.1.10:32400
foreach(var PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL)
  if(DEFINED ${var})
    target_compile_definitions(multiplex PRIVATE MPX_${var}="${${var}}")
  endif()
endforeach()

# A test build's own certificate authority, as a C string literal in a header.
if(DEFINED MPX_CA_HEADER)
  target_compile_definitions(multiplex PRIVATE MPX_CONSOLE_CA_HEADER="${MPX_CA_HEADER}")
endif()

# Optional Mbed TLS for https:// and wss://: -DMPX_ENABLE_TLS=ON. Finds the
# MbedTLS CMake package (3.6 or 4.x); MbedTLS::mbedtls pulls in X.509/crypto.
# The console app always has it, built here, because plex.tv takes nothing else.
option(MPX_ENABLE_TLS "Link Mbed TLS for https:// and wss://" OFF)
if(MPX_XBOX_UWP)
  include(FetchContent)
  set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
  set(MBEDTLS_USER_CONFIG_FILE "${CMAKE_CURRENT_SOURCE_DIR}/mbedtls_xbox_one_config.h" CACHE STRING "" FORCE)
  FetchContent_Declare(mbedtls
    URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.3/mbedtls-3.6.3.tar.bz2
    URL_HASH SHA256=64cd73842cdc05e101172f7b437c65e7312e476206e1dbfd644433d11bc56327)
  FetchContent_MakeAvailable(mbedtls)
  target_sources(multiplex PRIVATE "${MPX_CORE}/src/mpx_tls_mbedtls.c")
  target_compile_definitions(multiplex PRIVATE MPX_ENABLE_TLS=1)
  target_link_libraries(multiplex PRIVATE mbedtls)
elseif(MPX_ENABLE_TLS)
  find_package(MbedTLS REQUIRED)
  target_sources(multiplex PRIVATE "${MPX_CORE}/src/mpx_tls_mbedtls.c")
  target_compile_definitions(multiplex PRIVATE MPX_ENABLE_TLS=1)
  target_link_libraries(multiplex PRIVATE MbedTLS::mbedtls)
endif()

if(MPX_XBOX_ONE_X)
  target_compile_definitions(multiplex PRIVATE _XBOX_ONE_X=1)
endif()

if(MSVC)
  # MSVC cannot include a file as bytes, so it gets the letters as arrays.
  foreach(name CJK LETTERS)
    set(file "${MPX_CORE}/src/mpx_cjk.c.bin")
    if(name STREQUAL "LETTERS")
      set(file "${MPX_CORE}/src/mpx_cjk.c.letters.bin")
    endif()
    file(READ "${file}" MPX_HEX HEX)
    string(REGEX REPLACE "(................)" "\\1\n" MPX_HEX "${MPX_HEX}")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," MPX_HEX "${MPX_HEX}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/mpx_${name}_bytes.h" "${MPX_HEX}")
    target_compile_definitions(multiplex PRIVATE
      MPX_${name}_ARRAY="${CMAKE_CURRENT_BINARY_DIR}/mpx_${name}_bytes.h")
  endforeach()
  # C4996 wants Microsoft's own fopen and strcpy.
  target_compile_definitions(multiplex PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(multiplex PRIVATE /W3 /WX /utf-8
    /experimental:c11atomics)
else()
  target_compile_options(multiplex PRIVATE -Wall -Wextra -Werror -pedantic)
endif()

if(MPX_XBOX_UWP)
  enable_language(CXX)
  # Of its own, since the options for C above are not for C++.
  add_library(multiplex_uwp OBJECT xbox_one_uwp.cpp xbox_one_screen.cpp
    shaders/screen_vs.hlsl shaders/video_ps.hlsl shaders/interface_ps.hlsl)
  foreach(shader screen_vs video_ps interface_ps)
    set(stage Pixel)
    if(shader STREQUAL "screen_vs")
      set(stage Vertex)
    endif()
    set_source_files_properties(shaders/${shader}.hlsl PROPERTIES
      VS_SHADER_TYPE ${stage} VS_SHADER_MODEL 4.0 VS_SHADER_ENTRYPOINT main
      VS_SHADER_VARIABLE_NAME g_${shader}
      VS_SHADER_OUTPUT_HEADER_FILE "${CMAKE_CURRENT_BINARY_DIR}/${shader}.h")
  endforeach()
  target_include_directories(multiplex_uwp PRIVATE "${MPX_CORE}/include"
    "${CMAKE_CURRENT_BINARY_DIR}")

  # ffmpeg.sh builds it.
  set(MPX_FFMPEG "${MPX_ROOT}/build/ffmpeg-uwp" CACHE PATH "Where ffmpeg.sh installed FFmpeg")
  if(NOT EXISTS "${MPX_FFMPEG}/lib/libavcodec.a")
    message(FATAL_ERROR "No FFmpeg in ${MPX_FFMPEG}. Build it with apps/consoles/xbox-one/ffmpeg.sh.")
  endif()
  target_sources(multiplex PRIVATE ../shared/mpx_console_codec.c)
  target_include_directories(multiplex SYSTEM PRIVATE "${MPX_FFMPEG}/include")
  # A segment of 12 Mbps and the end of the last one fit in 32 MB.
  target_compile_definitions(multiplex PRIVATE MPX_ENABLE_CODECS=1
    MPX_CODEC_MAX_W=1920 MPX_CODEC_MAX_H=1080
    MPX_CODEC_VIDEO_FIFO_BYTES=33554432 MPX_CODEC_THREADS=4)
  target_link_libraries(multiplex PRIVATE "${MPX_FFMPEG}/lib/libavcodec.a"
    "${MPX_FFMPEG}/lib/libavutil.a")
  set_target_properties(multiplex_uwp PROPERTIES CXX_STANDARD 17)
  target_compile_options(multiplex_uwp PRIVATE /W3 /WX /utf-8 /EHsc /permissive-)
  target_link_libraries(multiplex PRIVATE multiplex_uwp)
  set_target_properties(multiplex PROPERTIES WIN32_EXECUTABLE ON)
  foreach(target multiplex multiplex_uwp mbedtls mbedx509 mbedcrypto everest p256m)
    # The C library goes in the program: a console may lack the package for it.
    set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded)
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS
      WINAPI_FAMILY=WINAPI_FAMILY_APP)
  endforeach()
  target_compile_definitions(multiplex PRIVATE MPX_X1_PACKAGED=1)
  set_source_files_properties(main.c PROPERTIES COMPILE_DEFINITIONS main=mpx_x1_main)
  target_link_options(multiplex PRIVATE /APPCONTAINER)
  # WindowsApp.lib names only what the platform has on every device.
  target_link_options(multiplex PRIVATE /NODEFAULTLIB:kernel32.lib /NODEFAULTLIB:ole32.lib)
  set(CMAKE_C_STANDARD_LIBRARIES "")
  set(CMAKE_CXX_STANDARD_LIBRARIES "")
  target_link_libraries(multiplex PRIVATE WindowsApp ws2_32 bcrypt d3d11 dxgi xaudio2)
elseif(WIN32)
  # Desktop window (GDI StretchDIBits), XInput, waveOut, Winsock2, BCrypt.
  target_link_libraries(multiplex PRIVATE gdi32 user32 winmm xinput9_1_0
                                          ws2_32 bcrypt)
endif()
