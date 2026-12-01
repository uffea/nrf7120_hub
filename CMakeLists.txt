# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(openthread_border_router)

# NCS replaces Zephyr's OpenThread module CMake (nrf/modules/openthread), and
# its platform library does not (yet) build the Zephyr Border Router platform
# glue. Add it here, mirroring zephyr/modules/openthread/platform/CMakeLists.txt.
if(CONFIG_OPENTHREAD_ZEPHYR_BORDER_ROUTER AND DEFINED ZEPHYR_NRF_MODULE_DIR)
  set(ot_zephyr_platform ${ZEPHYR_BASE}/modules/openthread/platform)
  set(ot_br_private_includes
    ${ZEPHYR_BASE}/subsys/net/l2/openthread
    ${ZEPHYR_BASE}/subsys/net/ip
    ${ZEPHYR_BASE}/subsys/net/lib/sockets
    ${ZEPHYR_BASE}/subsys/net/lib/dns
    # OpenThread internal headers (common/code_utils.hpp) used by the BR glue
    ${ZEPHYR_OPENTHREAD_MODULE_DIR}/src/include
    ${ZEPHYR_OPENTHREAD_MODULE_DIR}/src/core
  )

  target_sources(openthread_platform PRIVATE
    # Adapted to the otPlatInfraIf* API of the OpenThread revision in NCS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ot_platform/infra_if.c
    ${ot_zephyr_platform}/udp.c
    ${ot_zephyr_platform}/mdns_socket.c
    ${ot_zephyr_platform}/border_agent.c
    ${ot_zephyr_platform}/trel.c
    ${ot_zephyr_platform}/dhcp6_pd.c
    ${ot_zephyr_platform}/dns_upstream_resolver.c
  )
  target_include_directories(openthread_platform PRIVATE ${ot_br_private_includes})

  # openthread.c includes openthread_border_router.h. Added globally (appended,
  # so after modules/openthread/include) like upstream does; a private include
  # would shadow the module's own openthread_utils.h with the L2 one.
  zephyr_include_directories(${ZEPHYR_BASE}/subsys/net/l2/openthread)
endif()

FILE(GLOB app_sources src/main.c)

# add Web Server source files
if(CONFIG_OTBR_WEB_SERVER)
  set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated/)

  if(${CONFIG_OPENTHREAD_NET_DIAG_VENDOR_NAME} STREQUAL "NXP")
    set(VENDOR_LOGO "nxp_logo.png")
  else()
    set(VENDOR_LOGO "zephyr_logo.png")
  endif()

  file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/web_server/static_web_resources/index.html INDEX_HTML_CONTENT)
  string(REPLACE "@BOARD_NAME@" "${CONFIG_OPENTHREAD_NET_DIAG_VENDOR_MODEL}" INDEX_HTML_CONTENT "${INDEX_HTML_CONTENT}")
  file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/index.html "${INDEX_HTML_CONTENT}")

  generate_inc_file_for_target(app
    ${CMAKE_CURRENT_BINARY_DIR}/index.html
    ${gen_dir}/index.html.gz.inc
    --gzip
  )
  generate_inc_file_for_target(app
    src/web_server/static_web_resources/images/${VENDOR_LOGO}
    ${gen_dir}/images/vendor_logo.png.gz.inc
    --gzip
  )

  foreach(web_resource
    style.css
    app.js
    images/zephyr_logo.png
  )
  generate_inc_file_for_target(app
  src/web_server/static_web_resources/${web_resource}
  ${gen_dir}/${web_resource}.gz.inc
  --gzip
  )
  endforeach()

  message(STATUS "Adding Web Server and Rest APIs source files")
  list(APPEND app_sources src/web_server/web_server.c)
  list(APPEND app_sources src/web_server/rest_api.c)

  message(STATUS "Adding HTTP resource linker sections")
  zephyr_linker_sources(SECTIONS src/web_server/sections-rom.ld)
endif()

target_sources(app PRIVATE ${app_sources})
