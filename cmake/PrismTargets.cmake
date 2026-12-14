# SPDX-License-Identifier: MPL-2.0

include_guard(GLOBAL)
include(PrismGuards)
prism_require_vars(PRISM_SOURCE_ROOT PRISM_ARCH_CLASS PRISM_USE_IPO
                   PRISM_SHARED)
prism_require_targets(prism::dep_iface::fmt prism::dep_iface::simdutf
                      prism::dep_iface::concurrentqueue)
configure_file("${PRISM_SOURCE_ROOT}/include/prism_version.h.in"
               "${CMAKE_BINARY_DIR}/generated/include/prism_version.h" @ONLY)
add_library(prism_common INTERFACE)
target_compile_features(prism_common INTERFACE cxx_std_23 c_std_17)
target_include_directories(
  prism_common
  INTERFACE "$<BUILD_INTERFACE:${PRISM_SOURCE_ROOT}/include>"
            "$<BUILD_INTERFACE:${PRISM_SOURCE_ROOT}/source>"
            "$<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/generated/include>"
            "$<BUILD_INTERFACE:${PRISM_SOURCE_ROOT}/source/backends>")
target_link_libraries(
  prism_common
  INTERFACE prism::dep_iface::fmt prism::dep_iface::simdutf
            prism::dep_iface::concurrentqueue prism::dep_iface::moderncom
            prism::dep_iface::highway)
set(PRISM_PUBLIC_DEFINES
    NOMINMAX
    $<$<STREQUAL:$<TARGET_PROPERTY:prism,TYPE>,STATIC_LIBRARY>:PRISM_STATIC>)
target_compile_definitions(prism_common INTERFACE PRISM_BUILDING
                                                  ${PRISM_PUBLIC_DEFINES})
if(PRISM_USE_IPO AND PRISM_IPO_FAT_OBJECTS)
  target_compile_options(
    prism_common INTERFACE $<$<COMPILE_LANGUAGE:C,CXX>:-ffat-lto-objects>)
endif()
if(NOT MSVC AND NOT PRISM_HAS_JTHREAD_NATIVE)
  target_compile_options(
    prism_common INTERFACE $<$<COMPILE_LANGUAGE:C,CXX>:-fexperimental-library>)
  target_link_options(prism_common INTERFACE -fexperimental-library)
endif()
set(_prism_sources
    source/backend_catalog.cpp
    source/backend_check.cpp
    source/backend_enumerator.cpp
    source/simd_kernels.cpp
    source/frozen_registry.cpp
    source/logging.cpp
    source/poll_waiter.cpp
    source/power_notifier.cpp
    source/prism.cpp
    source/utils.cpp
    source/wav.cpp
    source/backends/custom_backend.cpp)
if(PRISM_CONSOLE)
  list(APPEND _prism_sources source/plugin_loader_stub.cpp)
else()
  list(APPEND _prism_sources source/plugin_loader.cpp)
endif()
if(WIN32)
  list(APPEND _prism_sources source/speech_player.cpp)
endif()
if(WIN32 AND NOT PRISM_XBOX)
  list(APPEND _prism_sources source/backends/raw/fsapi.c
       source/backends/raw/wineyes.c source/optional_library.cpp)
endif()
if(ANDROID)
  file(GLOB_RECURSE _android_srcs CONFIGURE_DEPENDS
       "${PRISM_SOURCE_ROOT}/source/backends/android/*.cpp")
  # jni_module.cpp builds it, so a static link keeps it.
  list(FILTER _android_srcs EXCLUDE REGEX "/jni/TtsBackendModule\\.cpp$")
  list(APPEND _prism_sources ${_android_srcs})
endif()
file(GLOB_RECURSE _prism_headers CONFIGURE_DEPENDS
     "${PRISM_SOURCE_ROOT}/include/*.h" "${PRISM_SOURCE_ROOT}/source/*.h"
     "${PRISM_SOURCE_ROOT}/source/*.hpp")
if(NOT ANDROID)
  list(FILTER _prism_headers EXCLUDE REGEX "/source/backends/android/")
endif()
if(PRISM_SHARED)
  add_library(prism SHARED ${_prism_sources} ${_prism_headers})
else()
  add_library(prism STATIC ${_prism_sources} ${_prism_headers})
endif()
target_link_libraries(prism PRIVATE "$<BUILD_INTERFACE:prism_common>")
if(NOT WIN32 AND NOT PRISM_CONSOLE)
  target_link_libraries(prism PRIVATE ${CMAKE_DL_LIBS})
endif()
foreach(_cd IN LISTS PRISM_COMPILED_DEP_TARGETS)
  target_sources(prism PRIVATE $<TARGET_OBJECTS:${_cd}>)
endforeach()
if(PRISM_SYSTEM_DEP_TARGETS)
  target_link_libraries(prism PRIVATE ${PRISM_SYSTEM_DEP_TARGETS})
endif()
target_include_directories(
  prism
  PUBLIC "$<BUILD_INTERFACE:${PRISM_SOURCE_ROOT}/include>"
         "$<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/generated/include>"
         "$<INSTALL_INTERFACE:include>")
target_compile_definitions(
  prism
  PRIVATE PRISM_BUILDING
  PUBLIC ${PRISM_PUBLIC_DEFINES})
set_target_properties(
  prism
  PROPERTIES OUTPUT_NAME prism
             POSITION_INDEPENDENT_CODE ON
             CXX_VISIBILITY_PRESET hidden
             C_VISIBILITY_PRESET hidden
             VISIBILITY_INLINES_HIDDEN ON
             INTERPROCEDURAL_OPTIMIZATION ${PRISM_USE_IPO})
get_target_property(PRISM_LIB_TYPE prism TYPE)
if(PRISM_HAS_NO_UNDEFINED_LINK_FLAG AND PRISM_LIB_TYPE STREQUAL
                                        "SHARED_LIBRARY")
  target_link_options(prism PRIVATE "LINKER:--no-undefined")
endif()
if(PRISM_LIB_TYPE STREQUAL "STATIC_LIBRARY")
  set(PRISM_LINK_VIS INTERFACE)
else()
  set(PRISM_LINK_VIS PRIVATE)
endif()
# A static Prism is linked like any other archive. Objects that nothing calls
# into, such as each backend's self-registration, are kept by the anchors
# source/prism.cpp references (see PrismBackends.cmake), so the linker takes
# only the bundled dependency code Prism uses.
add_library(prism_iface INTERFACE)
target_link_libraries(
  prism_iface INTERFACE "$<BUILD_INTERFACE:prism>"
                        "$<INSTALL_INTERFACE:prism::_prism_lib>")
set_target_properties(prism PROPERTIES EXPORT_NAME _prism_lib)
set_target_properties(prism_iface PROPERTIES EXPORT_NAME prism)
add_library(prism::_prism_lib ALIAS prism)
add_library(prism::prism ALIAS prism_iface)
