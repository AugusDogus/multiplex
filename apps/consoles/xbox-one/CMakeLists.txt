cmake_minimum_required(VERSION 3.22)
project(multiplex_xbox_one C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

get_filename_component(MPX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(MPX_CORE "${MPX_ROOT}/packages/mpx-core")

option(MPX_XBOX_ONE_X "Target Xbox One X 4K60 HDR10 profile" OFF)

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
  "${MPX_CORE}/src/mpx_jpeg.c"
  "${MPX_CORE}/src/mpx_plex.c"
  "${MPX_CORE}/src/mpx_plex_items.c"
  "${MPX_CORE}/src/mpx_plex_live.c"
  "${MPX_CORE}/src/mpx_plex_account.c"
  "${MPX_CORE}/src/mpx_cjk.c"
  "${MPX_CORE}/src/mpx_loader.c"
  "${MPX_CORE}/src/mpx_format.c"
  "${MPX_CORE}/src/mpx_app.c"
  "${MPX_CORE}/src/mpx_nav.c"
  "${MPX_CORE}/src/mpx_fb_prims.c"
  "${MPX_CORE}/src/mpx_panel.c"
  "${MPX_CORE}/src/mpx_touch.c"
  "${MPX_CORE}/src/mpx_draw_ui.c"
  "${MPX_CORE}/src/mpx_page_browse.c"
  "${MPX_CORE}/src/mpx_page_item.c"
  "${MPX_CORE}/src/mpx_page_search.c"
  "${MPX_CORE}/src/mpx_page_guide.c"
  "${MPX_CORE}/src/mpx_page_room.c"
  "${MPX_CORE}/src/mpx_page_player.c"
  "${MPX_CORE}/src/mpx_page_pin.c"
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

# Optional Mbed TLS for https:// and wss://: -DMPX_ENABLE_TLS=ON. Finds the
# MbedTLS CMake package (3.6 or 4.x); MbedTLS::mbedtls pulls in X.509/crypto.
option(MPX_ENABLE_TLS "Link Mbed TLS for https:// and wss://" OFF)
if(MPX_ENABLE_TLS)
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
  target_compile_options(multiplex PRIVATE /W4 /WX)
  target_link_libraries(multiplex PRIVATE d3d12 dxgi mfplat mfuuid)
else()
  target_compile_options(multiplex PRIVATE -Wall -Wextra -Werror -pedantic)
endif()

# Win32/GDK window (GDI StretchDIBits), XInput, waveOut, Winsock2, BCrypt.
if(WIN32)
  target_link_libraries(multiplex PRIVATE gdi32 user32 winmm xinput9_1_0
                                          ws2_32 bcrypt)
endif()
