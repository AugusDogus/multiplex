cmake_minimum_required(VERSION 3.22)
project(multiplex_xbox_one C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

get_filename_component(MPX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(MPX_CORE "${MPX_ROOT}/packages/mpx-core")

option(MPX_XBOX_ONE_X "Target Xbox One X 4K60 HDR10 profile" OFF)

add_executable(multiplex-xbox-one
  main.c
  xbox_one_hal.c
  "${MPX_CORE}/src/mpx_syncplay.c"
  "${MPX_CORE}/src/mpx_social.c"
  "${MPX_CORE}/src/mpx_drawlist.c"
  "${MPX_CORE}/src/mpx_http.c"
  "${MPX_CORE}/src/mpx_hls.c"
  "${MPX_CORE}/src/mpx_ws.c"
  "${MPX_CORE}/src/mpx_ts.c"
  "${MPX_CORE}/src/mpx_sock_hal.c"
  "${MPX_CORE}/src/mpx_console_io.c"
  "${MPX_CORE}/src/mpx_player.c"
  "${MPX_CORE}/src/mpx_plex.c"
  "${MPX_CORE}/src/mpx_app.c"
)

target_include_directories(multiplex-xbox-one PRIVATE
  "${MPX_CORE}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

# Optional live endpoints: -DPLEX_SERVER_URL=http://192.168.1.10:32400
foreach(var PLEX_SERVER_URL PLEX_AUTH_URL PLEX_SYNCPLAY_URL)
  if(DEFINED ${var})
    target_compile_definitions(multiplex-xbox-one PRIVATE MPX_${var}="${${var}}")
  endif()
endforeach()

# Optional Mbed TLS for https:// and wss://: -DMPX_ENABLE_TLS=ON. Finds the
# MbedTLS CMake package (3.6 or 4.x); MbedTLS::mbedtls pulls in X.509/crypto.
option(MPX_ENABLE_TLS "Link Mbed TLS for https:// and wss://" OFF)
if(MPX_ENABLE_TLS)
  find_package(MbedTLS REQUIRED)
  target_sources(multiplex-xbox-one PRIVATE "${MPX_CORE}/src/mpx_tls_mbedtls.c")
  target_compile_definitions(multiplex-xbox-one PRIVATE MPX_ENABLE_TLS=1)
  target_link_libraries(multiplex-xbox-one PRIVATE MbedTLS::mbedtls)
endif()

if(MPX_XBOX_ONE_X)
  target_compile_definitions(multiplex-xbox-one PRIVATE _XBOX_ONE_X=1)
endif()

if(MSVC)
  target_compile_options(multiplex-xbox-one PRIVATE /W4 /WX)
  target_link_libraries(multiplex-xbox-one PRIVATE d3d12 dxgi mfplat mfuuid ws2_32 bcrypt)
else()
  target_compile_options(multiplex-xbox-one PRIVATE -Wall -Wextra -Werror -pedantic)
endif()
