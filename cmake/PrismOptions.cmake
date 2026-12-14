# SPDX-License-Identifier: MPL-2.0

include_guard(GLOBAL)
include(PrismGuards)
option(PRISM_ENABLE_TESTS "Enable tests" OFF)
option(PRISM_ENABLE_DEMOS "Enable demo applications" OFF)
option(PRISM_ENABLE_GDEXTENSION "Enable building of the Godot GDExtension" OFF)
option(
  PRISM_ENABLE_SHIMS
  "Enable shim shared libraries for compatibility with older screen reader libraries"
  OFF)
option(PRISM_ENABLE_TOLK_SHIM "Enable the Tolk compatibility shim"
       ${PRISM_ENABLE_SHIMS})
option(PRISM_ENABLE_UNIVERSAL_SPEECH_SHIM
       "Enable the UniversalSpeech compatibility shim" ${PRISM_ENABLE_SHIMS})
option(PRISM_ENABLE_SPEECH_CORE_SHIM "Enable the SpeechCore compatibility shim"
       ${PRISM_ENABLE_SHIMS})
option(PRISM_ENABLE_SRAL_SHIM "Enable the SRAL compatibility shim"
       ${PRISM_ENABLE_SHIMS})
option(PRISM_ENABLE_LEGACY_BACKENDS
       "Build backends for discontinued screen readers" OFF)
option(PRISM_ENABLE_POWER_MANAGEMENT
       "Enable OS power-state-aware availability polling where supported" ON)
option(PRISM_ENABLE_LINTING
       "Run available linters as part of the build (implies warnings as errors)"
       OFF)
option(PRISM_DIAGNOSE_VECTORIZATION
       "Emit vectorization reports for optimized builds" OFF)
option(PRISM_MSVC_ANALYSIS
       "Run MSVC code analysis (/W4 and /analyze) on Prism's own code (slow)"
       OFF)

option(PRISM_REGENERATE_DJINNI
       "Re-derive the committed Djinni bindings from the IDL (MAINTAINER ONLY)"
       OFF)
option(PRISM_BUILD_WINELIBS
       "Build Winelib bridges so Wine-hosted Prism can reach Linux TTS hosts"
       OFF)
set(PRISM_DEPENDENCY_PROVIDER
    "BUNDLED"
    CACHE
      STRING
      "Default provider for vendorable third-party dependencies (BUNDLED or SYSTEM)"
)
set_property(CACHE PRISM_DEPENDENCY_PROVIDER PROPERTY STRINGS BUNDLED SYSTEM)
prism_require_enum(PRISM_DEPENDENCY_PROVIDER BUNDLED SYSTEM)
set(PRISM_BACKEND_DEFAULT
    "AUTO"
    CACHE STRING "Default state for every backend (AUTO, ON or OFF)")
set_property(CACHE PRISM_BACKEND_DEFAULT PROPERTY STRINGS AUTO ON OFF)
prism_require_enum(PRISM_BACKEND_DEFAULT AUTO ON OFF)
set(PRISM_SCREEN_READER_BACKEND_DEFAULT
    "INHERIT"
    CACHE STRING
          "Default state for screen reader backends (INHERIT, AUTO, ON or OFF)")
set_property(CACHE PRISM_SCREEN_READER_BACKEND_DEFAULT PROPERTY STRINGS INHERIT
                                                                AUTO ON OFF)
prism_require_enum(PRISM_SCREEN_READER_BACKEND_DEFAULT INHERIT AUTO ON OFF)
set(PRISM_SPEECH_ENGINE_BACKEND_DEFAULT
    "INHERIT"
    CACHE STRING
          "Default state for speech engine backends (INHERIT, AUTO, ON or OFF)")
set_property(CACHE PRISM_SPEECH_ENGINE_BACKEND_DEFAULT PROPERTY STRINGS INHERIT
                                                                AUTO ON OFF)
prism_require_enum(PRISM_SPEECH_ENGINE_BACKEND_DEFAULT INHERIT AUTO ON OFF)
set(PRISM_CONSOLE_TARGET
    "AUTO"
    CACHE STRING "Console target override (AUTO, NONE or XBOX)")
set_property(CACHE PRISM_CONSOLE_TARGET PROPERTY STRINGS AUTO NONE XBOX)
prism_require_enum(PRISM_CONSOLE_TARGET AUTO NONE XBOX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
# Don't set BUILD_SHARED_LIBS here, as it would leak into parent projects.
set(PRISM_BUILD_SHARED
    "AUTO"
    CACHE STRING "Build Prism as a shared library (AUTO, ON or OFF)")
set_property(CACHE PRISM_BUILD_SHARED PROPERTY STRINGS AUTO ON OFF)
prism_require_enum(PRISM_BUILD_SHARED AUTO ON OFF)
if(EMSCRIPTEN)
  if(PRISM_BUILD_SHARED STREQUAL "ON")
    message(FATAL_ERROR "PRISM_BUILD_SHARED=ON is not supported on Emscripten")
  endif()
  set(PRISM_SHARED OFF)
elseif(NOT PRISM_BUILD_SHARED STREQUAL "AUTO")
  set(PRISM_SHARED ${PRISM_BUILD_SHARED})
elseif(DEFINED BUILD_SHARED_LIBS)
  if(BUILD_SHARED_LIBS)
    set(PRISM_SHARED ON)
  else()
    set(PRISM_SHARED OFF)
  endif()
else()
  set(PRISM_SHARED ON)
endif()
set(PRISM_IPO
    "AUTO"
    CACHE STRING "Interprocedural (link-time) optimization (AUTO, ON or OFF)")
set_property(CACHE PRISM_IPO PROPERTY STRINGS AUTO ON OFF)
prism_require_enum(PRISM_IPO AUTO ON OFF)
set(_prism_xbox_requested OFF)
if(PRISM_CONSOLE_TARGET STREQUAL "XBOX"
   OR (DEFINED XBOX_CONSOLE_TARGET AND NOT XBOX_CONSOLE_TARGET STREQUAL ""))
  set(_prism_xbox_requested ON)
endif()
# Not cached, so that parent projects keep their own CRT, which Prism then uses.
if(WIN32
   AND NOT _prism_xbox_requested
   AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
  if(PRISM_ENABLE_GDEXTENSION)
    # Match godot-cpp non-debug CRT.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
  elseif(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  endif()
endif()
unset(_prism_xbox_requested)
if(PRISM_BUILD_WINELIBS
   AND (WIN32
        OR APPLE
        OR ANDROID
        OR EMSCRIPTEN
       ))
  message(FATAL_ERROR "PRISM_BUILD_WINELIBS requires a Linux/BSD host")
endif()
if(PRISM_BUILD_WINELIBS AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES
                            "^(x86_64|amd64|AMD64|i[3-6]86)$")
  message(
    FATAL_ERROR
      "PRISM_BUILD_WINELIBS requires an x86 host; winegcc cannot build "
      "Winelib objects on ${CMAKE_SYSTEM_PROCESSOR}")
endif()
