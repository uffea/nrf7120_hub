#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#
# nRF7120 DK: Zephyr OpenThread Border Router (Wi-Fi backbone) with an
# on-device Matter controller (commissioner) built from the nRF Connect SDK
# Matter add-on.

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(otbr_matter_controller)

# Shared with the plain Border Router application in the parent directory.
set(OTBR_APP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)

# NCS replaces Zephyr's OpenThread module CMake (nrf/modules/openthread), and
# its platform library does not (yet) build the Zephyr Border Router platform
# glue. Add it here, mirroring zephyr/modules/openthread/platform/CMakeLists.txt.
if(CONFIG_OPENTHREAD_ZEPHYR_BORDER_ROUTER AND DEFINED ZEPHYR_NRF_MODULE_DIR)
  set(ot_zephyr_platform ${ZEPHYR_BASE}/modules/openthread/platform)

  target_sources(openthread_platform PRIVATE
    # Adapted to the otPlatInfraIf* API of the OpenThread revision in NCS
    ${OTBR_APP_DIR}/src/ot_platform/infra_if.c
    ${ot_zephyr_platform}/udp.c
    ${ot_zephyr_platform}/mdns_socket.c
    ${ot_zephyr_platform}/border_agent.c
    ${ot_zephyr_platform}/trel.c
    ${ot_zephyr_platform}/dhcp6_pd.c
    ${ot_zephyr_platform}/dns_upstream_resolver.c
  )
  target_include_directories(openthread_platform PRIVATE
    ${ZEPHYR_BASE}/subsys/net/l2/openthread
    ${ZEPHYR_BASE}/subsys/net/ip
    ${ZEPHYR_BASE}/subsys/net/lib/sockets
    ${ZEPHYR_BASE}/subsys/net/lib/dns
    ${ZEPHYR_OPENTHREAD_MODULE_DIR}/src/include
    ${ZEPHYR_OPENTHREAD_MODULE_DIR}/src/core
  )
  zephyr_include_directories(${ZEPHYR_BASE}/subsys/net/l2/openthread)
endif()

# Matter add-on helpers (ZAP data model generation)
include(${ZEPHYR_NCS_MATTER_MODULE_DIR}/cmake/sample.cmake)
ncs_get_zap_parent_dir(ZAP_PARENT_DIR)

target_include_directories(app PRIVATE
  src
  ${ZAP_PARENT_DIR}
)

target_sources(app PRIVATE
  src/main.cpp
  src/border_router.c
  src/controller_shell.cpp
  src/mbedtls_strerror_shim.c
)

if(CONFIG_MATTER_BR_STANDALONE_COMMISSIONER)
  target_sources(app PRIVATE src/matter_controller.cpp)
else()
  target_sources(app PRIVATE
    src/matter_node.cpp
    # Thread Border Router Management cluster: CHIP's OpenThread delegate is
    # not built by the nrfconnect platform, so build it with the application.
    src/thread_br_management.cpp
    ${ZEPHYR_CONNECTEDHOMEIP_MODULE_DIR}/src/platform/OpenThread/GenericThreadBorderRouterDelegate.cpp
  )
endif()

ncs_configure_data_model()
