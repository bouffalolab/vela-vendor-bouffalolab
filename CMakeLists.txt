# SPDX-License-Identifier: Apache-2.0 vendor/bouffalolab/CMakeLists.txt
#
# Bouffalo Lab vendor top-level.
#
# nuttx_add_subdirectory() globs ONLY the immediate "*/CMakeLists.txt" (one
# level, non-recursive), so it pulls in components/. The drivers
# release repo uses Bouffalo SDK build files, so OpenVela selects supported
# sources through parent-owned wrappers. Tools are host-only, while boards/ and
# chips/ are included through the custom board/chip configuration.
#
# Order matters: add subdirectories first (so their Kconfig menus are generated)
# then generate this menu which sources them.

include(${CMAKE_CURRENT_LIST_DIR}/cmake/bl_include_directories.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/bl_component.cmake)

set(BL_USE_LIB_COMPONENTS
    "${BL_USE_LIB_COMPONENTS}"
    CACHE STRING "Bouffalo components forced to prebuilt library mode")

set(BL_BOUFFALO_DRIVERS_DIR
    "${CMAKE_CURRENT_LIST_DIR}/drivers"
    CACHE INTERNAL "BouffaloLab drivers directory")

if(CONFIG_BL_COMPONENT_MACSW
   OR CONFIG_BL_COMPONENT_WL80211
   OR CONFIG_BL_COMPONENT_WPA_SUPPLICANT)
  include(${CMAKE_CURRENT_LIST_DIR}/cmake/bl_wifi.cmake)
endif()

# Custom chips leave CONFIG_ARCH_CHIP empty, so take the custom chip name
# first. The board path is only a last resort: customer boards may live
# outside boards/<chip>/.
if(NOT DEFINED CHIP OR "${CHIP}" STREQUAL "")
  set(CHIP "${CONFIG_ARCH_CHIP_CUSTOM_NAME}")
endif()

if(NOT DEFINED CHIP OR "${CHIP}" STREQUAL "")
  set(CHIP "${CONFIG_ARCH_CHIP}")
endif()

if((NOT DEFINED CHIP OR "${CHIP}" STREQUAL "") AND DEFINED BOARD_CONFIG)
  string(REGEX MATCH "(^|/)boards/([^/]+)/" _chip_match "${BOARD_CONFIG}")
  set(CHIP "${CMAKE_MATCH_2}")
endif()

string(TOLOWER "${CHIP}" CHIP)

if("${CHIP}" STREQUAL "bl618dg")
  set(BL_CORE_INCLUDE_DIR
      "${CMAKE_CURRENT_LIST_DIR}/drivers/lhal/include/arch/risc-v/n900")
else()
  set(BL_CORE_INCLUDE_DIR
      "${CMAKE_CURRENT_LIST_DIR}/drivers/lhal/include/arch/risc-v/t-head")
endif()

bl_include_directories(
  SCOPE
  CHIP_BOARD
  DIRECTORIES
  ${CMAKE_CURRENT_LIST_DIR}/drivers/lhal/include
  ${CMAKE_CURRENT_LIST_DIR}/drivers/lhal/include/arch
  ${BL_CORE_INCLUDE_DIR}
  ${BL_CORE_INCLUDE_DIR}/Core/Include
  ${CMAKE_CURRENT_LIST_DIR}/drivers/lhal/config/${CHIP}
  ${CMAKE_CURRENT_LIST_DIR}/drivers/lhal/src/flash
  ${CMAKE_CURRENT_LIST_DIR}/drivers/soc/${CHIP}/std/include
  ${CMAKE_CURRENT_LIST_DIR}/drivers/soc/${CHIP}/std/include/hardware
  ${CMAKE_CURRENT_LIST_DIR}/drivers/sys
  ${CMAKE_CURRENT_LIST_DIR}/drivers/sys/${CHIP})

if(COMMAND nuttx_add_kernel_library AND "${CHIP}" STREQUAL "bl616cl")
  include(${CMAKE_CURRENT_LIST_DIR}/cmake/bl616cl_lhal.cmake)
  include(${CMAKE_CURRENT_LIST_DIR}/cmake/bl616cl_std.cmake)

  target_compile_options(
    bl_lhal PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wno-strict-prototypes>)
  target_compile_options(
    bl_std PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wno-strict-prototypes>)

  # The upstream critical-section monitor shadows its caller parameter. Keep
  # the exemption on that source instead of weakening the sched target.
  if(TARGET sched AND CONFIG_SCHED_CRITMONITOR)
    set_property(
      SOURCE ${NUTTX_DIR}/sched/sched/sched_critmonitor.c
      TARGET_DIRECTORY sched
      APPEND
      PROPERTY COMPILE_OPTIONS -Wno-shadow)
  endif()

  # The upstream cpuload command keeps its CPU selector unused in a UP build.
  # Keep the exemption on that source instead of weakening the app target.
  if(TARGET apps_cpuload)
    set_property(
      SOURCE ${NUTTX_APPS_DIR}/system/cpuload/cpuload_main.c
      TARGET_DIRECTORY apps_cpuload
      APPEND
      PROPERTY COMPILE_OPTIONS -Wno-unused-but-set-variable)
  endif()
endif()

if(COMMAND nuttx_add_kernel_library AND "${CHIP}" STREQUAL "bl618dg")
  include(${CMAKE_CURRENT_LIST_DIR}/cmake/bl618dg_lhal.cmake)
  include(${CMAKE_CURRENT_LIST_DIR}/cmake/bl618dg_std.cmake)
endif()

nuttx_add_subdirectory()
nuttx_generate_kconfig(MENUDESC "Bouffalo Lab")
