# SPDX-License-Identifier: MPL-2.0

include_guard(GLOBAL)
include(PrismGuards)
prism_require_vars(
  PRISM_SOURCE_ROOT PRISM_ARCH_CLASS PRISM_BACKEND_DEFAULT
  PRISM_SCREEN_READER_BACKEND_DEFAULT PRISM_SPEECH_ENGINE_BACKEND_DEFAULT
  PRISM_USE_IPO)
prism_require_targets(prism prism_common)
set(PRISM_BACKEND_TARGETS "")
set(PRISM_BACKEND_SUMMARY "")
set(PRISM_BACKEND_ANCHORS "")

# Default state for backends of KIND. An empty KIND uses PRISM_BACKEND_DEFAULT.
function(prism_backend_kind_default KIND OUT)
  if(KIND STREQUAL "" OR PRISM_${KIND}_BACKEND_DEFAULT STREQUAL "INHERIT")
    set(${OUT}
        "${PRISM_BACKEND_DEFAULT}"
        PARENT_SCOPE)
  else()
    set(${OUT}
        "${PRISM_${KIND}_BACKEND_DEFAULT}"
        PARENT_SCOPE)
  endif()
endfunction()

function(prism_declare_backend NAME)
  cmake_parse_arguments(
    PB "LEGACY" "SOURCE;DOC;DEFAULT;KIND;LANGUAGE;FEATURE"
    "PLATFORM;ARCH;PKG_CONFIG;RUNTIME_PKG_CONFIG;DEFINES" ${ARGN})
  if(PB_UNPARSED_ARGUMENTS)
    message(
      FATAL_ERROR
        "prism_declare_backend(${NAME}): unknown args: ${PB_UNPARSED_ARGUMENTS}"
    )
  endif()
  if(NOT PB_SOURCE OR NOT PB_DOC)
    message(
      FATAL_ERROR "prism_declare_backend(${NAME}): SOURCE and DOC are required")
  endif()
  if(PB_KIND AND NOT PB_KIND MATCHES "^(SCREEN_READER|SPEECH_ENGINE)$")
    message(
      FATAL_ERROR
        "prism_declare_backend(${NAME}): KIND must be SCREEN_READER or SPEECH_ENGINE"
    )
  endif()
  prism_backend_kind_default("${PB_KIND}" _kind_default)
  if(NOT DEFINED PB_DEFAULT OR PB_DEFAULT STREQUAL "")
    set(PB_DEFAULT "${_kind_default}")
  endif()
  string(TOUPPER "${NAME}" _UP)
  set(_opt PRISM_ENABLE_${_UP}_BACKEND)
  set(${_opt}
      "${PB_DEFAULT}"
      CACHE STRING "${PB_DOC} (AUTO, ON or OFF)")
  set_property(CACHE ${_opt} PROPERTY STRINGS AUTO ON OFF)
  prism_require_enum(${_opt} AUTO ON OFF)
  if(${_opt} STREQUAL "OFF")
    list(APPEND PRISM_BACKEND_SUMMARY "${NAME}=off")
    set(PRISM_BACKEND_SUMMARY
        "${PRISM_BACKEND_SUMMARY}"
        PARENT_SCOPE)
    return()
  endif()
  set(_missing "")
  set(_libs "")
  set(_headers "")
  if(PB_PLATFORM)
    set(_this "")
    if(PRISM_XBOX)
      set(_this XBOX CONSOLE)
    elseif(WIN32)
      set(_this WINDOWS)
    elseif(ANDROID)
      set(_this ANDROID)
    elseif(EMSCRIPTEN)
      set(_this EMSCRIPTEN)
    elseif(APPLE)
      # Also DARWIN, IOS, TVOS, WATCHOS or VISIONOS.
      string(TOUPPER "${CMAKE_SYSTEM_NAME}" _apple_system)
      set(_this APPLE ${_apple_system})
    elseif(UNIX)
      set(_this UNIX)
    endif()
    set(_hit OFF)
    foreach(_p IN LISTS PB_PLATFORM)
      if(_p IN_LIST _this)
        set(_hit ON)
      endif()
    endforeach()
    if(NOT _hit)
      set(PRISM_BACKEND_SUMMARY
          "${PRISM_BACKEND_SUMMARY}"
          PARENT_SCOPE)
      return()
    endif()
  endif()
  if(PB_LEGACY AND NOT PRISM_ENABLE_LEGACY_BACKENDS)
    if(${_opt} STREQUAL "ON")
      message(
        FATAL_ERROR
          "${_opt}=ON but PRISM_ENABLE_LEGACY_BACKENDS is OFF. ${NAME} is a legacy backend."
      )
    endif()
    list(APPEND PRISM_BACKEND_SUMMARY "${NAME}=legacy-off")
    set(PRISM_BACKEND_SUMMARY
        "${PRISM_BACKEND_SUMMARY}"
        PARENT_SCOPE)
    return()
  endif()
  if(PB_ARCH AND NOT PRISM_ARCH_CLASS IN_LIST PB_ARCH)
    string(REPLACE ";" "/" _a "${PB_ARCH}")
    list(APPEND _missing "${_a} target (this is ${PRISM_ARCH_CLASS})")
  endif()
  if(NOT COMMAND pkg_check_modules)
    set(PB_PKG_CONFIG "")
    set(PB_RUNTIME_PKG_CONFIG "")
  endif()
  # A RUNTIME_PKG_CONFIG module is only compiled against. The backend loads it
  # itself, so a machine without it still loads prism.
  foreach(_mod IN LISTS PB_PKG_CONFIG PB_RUNTIME_PKG_CONFIG)
    string(REGEX REPLACE "[><=].*$" "" _bare "${_mod}")
    string(MAKE_C_IDENTIFIER "${_bare}" _id)
    string(TOUPPER "${_id}" _id)
    if(NOT TARGET PkgConfig::PRISM_PC_${_id})
      pkg_check_modules(PRISM_PC_${_id} QUIET IMPORTED_TARGET "${_mod}")
    endif()
    if(PRISM_PC_${_id}_FOUND AND _mod IN_LIST PB_RUNTIME_PKG_CONFIG)
      list(APPEND _headers PkgConfig::PRISM_PC_${_id})
    elseif(PRISM_PC_${_id}_FOUND)
      list(APPEND _libs PkgConfig::PRISM_PC_${_id})
      set(_pcd "${PRISM_PKGCONFIG_FIND_DEPENDS}")
      list(
        APPEND
        _pcd
        "pkg_check_modules(PRISM_PC_${_id} REQUIRED IMPORTED_TARGET \"${_mod}\")"
      )
      set(PRISM_PKGCONFIG_FIND_DEPENDS
          "${_pcd}"
          CACHE INTERNAL "")
    else()
      list(APPEND _missing "${_mod}")
    endif()
  endforeach()
  if(_missing)
    string(REPLACE ";" ", " _m "${_missing}")
    if(${_opt} STREQUAL "ON")
      message(
        FATAL_ERROR
          "${_opt}=ON but ${NAME} cannot be built: missing ${_m}.\n"
          "Install what is missing, set -D${_opt}=AUTO to skip it, or =OFF to disable it."
      )
    endif()
    message(STATUS "Prism backend ${NAME}: skipped (missing ${_m})")
    list(APPEND PRISM_BACKEND_SUMMARY "${NAME}=skipped")
    set(PRISM_BACKEND_SUMMARY
        "${PRISM_BACKEND_SUMMARY}"
        PARENT_SCOPE)
    return()
  endif()
  set(_tgt prism_backend_${NAME})
  add_library(${_tgt} OBJECT
              "${PRISM_SOURCE_ROOT}/source/backends/${PB_SOURCE}")
  target_link_libraries(${_tgt} PRIVATE prism_common ${_libs})
  foreach(_h IN LISTS _headers)
    target_include_directories(
      ${_tgt} PRIVATE $<TARGET_PROPERTY:${_h},INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_options(
      ${_tgt} PRIVATE $<TARGET_PROPERTY:${_h},INTERFACE_COMPILE_OPTIONS>)
  endforeach()
  target_compile_definitions(${_tgt}
                             PRIVATE PRISM_BACKEND_ANCHOR=prism_anchor_${NAME})
  set_target_properties(
    ${_tgt}
    PROPERTIES POSITION_INDEPENDENT_CODE ON
               CXX_VISIBILITY_PRESET hidden
               C_VISIBILITY_PRESET hidden
               VISIBILITY_INLINES_HIDDEN ON
               INTERPROCEDURAL_OPTIMIZATION ${PRISM_USE_IPO})
  if(PB_DEFINES)
    target_compile_definitions(${_tgt} PRIVATE ${PB_DEFINES})
  endif()
  if(PB_LANGUAGE STREQUAL "OBJCXX")
    set_source_files_properties(
      "${PRISM_SOURCE_ROOT}/source/backends/${PB_SOURCE}" TARGET_DIRECTORY
      ${_tgt} PROPERTIES COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
  endif()
  target_sources(prism PRIVATE $<TARGET_OBJECTS:${_tgt}>)
  list(APPEND PRISM_BACKEND_ANCHORS "${NAME}")
  set(PRISM_BACKEND_ANCHORS
      "${PRISM_BACKEND_ANCHORS}"
      PARENT_SCOPE)
  if(_libs)
    target_link_libraries(prism PRIVATE ${_libs})
  endif()
  if(PB_FEATURE)
    target_compile_definitions(prism_common INTERFACE ${PB_FEATURE})
  endif()
  message(STATUS "Prism backend ${NAME}: enabled")
  list(APPEND PRISM_BACKEND_TARGETS ${_tgt})
  list(APPEND PRISM_BACKEND_SUMMARY "${NAME}=on")
  set(PRISM_BACKEND_TARGETS
      "${PRISM_BACKEND_TARGETS}"
      PARENT_SCOPE)
  set(PRISM_BACKEND_SUMMARY
      "${PRISM_BACKEND_SUMMARY}"
      PARENT_SCOPE)
endfunction()

if(UNIX
   AND NOT APPLE
   AND NOT ANDROID
   AND NOT EMSCRIPTEN
   AND NOT PRISM_CONSOLE)
  find_package(PkgConfig REQUIRED)
endif()
prism_declare_backend(
  nvda
  KIND
  SCREEN_READER
  SOURCE
  nvda.cpp
  PLATFORM
  WINDOWS
  DOC
  "NVDA screen reader")
prism_declare_backend(
  jaws
  KIND
  SCREEN_READER
  SOURCE
  jaws.cpp
  PLATFORM
  WINDOWS
  DOC
  "JAWS screen reader")
prism_declare_backend(
  sapi
  KIND
  SPEECH_ENGINE
  SOURCE
  sapi.cpp
  PLATFORM
  WINDOWS
  DOC
  "Microsoft SAPI 5")
prism_declare_backend(
  onecore
  KIND
  SPEECH_ENGINE
  SOURCE
  onecore.cpp
  PLATFORM
  WINDOWS
  DOC
  "Windows OneCore")
prism_declare_backend(
  uia
  KIND
  SCREEN_READER
  SOURCE
  uia.cpp
  PLATFORM
  WINDOWS
  DOC
  "UI Automation")
prism_declare_backend(
  dolphin
  KIND
  SCREEN_READER
  SOURCE
  dolphin.cpp
  PLATFORM
  WINDOWS
  DOC
  "Dolphin ScreenReader and SuperNova")
prism_declare_backend(
  zoom_text
  KIND
  SCREEN_READER
  SOURCE
  zoom_text.cpp
  PLATFORM
  WINDOWS
  DOC
  "ZoomText")
prism_declare_backend(
  sense_reader
  KIND
  SCREEN_READER
  SOURCE
  sense_reader.cpp
  PLATFORM
  WINDOWS
  DOC
  "SenseReader")
prism_declare_backend(
  pc_talker
  KIND
  SCREEN_READER
  SOURCE
  pc_talker.cpp
  PLATFORM
  WINDOWS
  DOC
  "PC-Talker")
prism_declare_backend(
  zdsr
  KIND
  SCREEN_READER
  SOURCE
  zdsr.cpp
  PLATFORM
  WINDOWS
  ARCH
  x86
  x64
  DOC
  "ZDSR")
prism_declare_backend(
  boy_pc_reader
  KIND
  SCREEN_READER
  SOURCE
  boy_pc_reader.cpp
  PLATFORM
  WINDOWS
  ARCH
  x86
  x64
  DOC
  "BoyPCReader")
prism_declare_backend(
  system_access
  KIND
  SCREEN_READER
  LEGACY
  SOURCE
  system_access.cpp
  PLATFORM
  WINDOWS
  DOC
  "System Access"
  DEFINES
  PRISM_ENABLE_LEGACY_BACKENDS
  PRISM_ENABLE_SYSTEM_ACCESS_LEGACY_BACKEND)
prism_declare_backend(
  window_eyes
  KIND
  SCREEN_READER
  LEGACY
  SOURCE
  window_eyes.cpp
  PLATFORM
  WINDOWS
  ARCH
  x86
  x64
  DOC
  "Window-Eyes"
  DEFINES
  PRISM_ENABLE_LEGACY_BACKENDS
  PRISM_ENABLE_WINDOW_EYES_LEGACY_BACKEND)
prism_declare_backend(
  avspeech
  KIND
  SPEECH_ENGINE
  SOURCE
  avspeech.cpp
  PLATFORM
  APPLE
  LANGUAGE
  OBJCXX
  DOC
  "AVSpeechSynthesizer")
prism_declare_backend(
  voiceover
  KIND
  SCREEN_READER
  SOURCE
  voiceover.cpp
  PLATFORM
  APPLE
  LANGUAGE
  OBJCXX
  DOC
  "VoiceOver")
prism_declare_backend(
  orca
  KIND
  SCREEN_READER
  SOURCE
  orca.cpp
  PLATFORM
  UNIX
  WINDOWS
  DOC
  "Orca screen reader over D-Bus"
  FEATURE
  PRISM_HAVE_ORCA
  PKG_CONFIG
  "dbus-1")
prism_declare_backend(
  speech_dispatcher
  KIND
  SPEECH_ENGINE
  SOURCE
  speech_dispatcher.cpp
  PLATFORM
  UNIX
  WINDOWS
  DOC
  "speech-dispatcher"
  FEATURE
  PRISM_HAVE_SPEECHD
  RUNTIME_PKG_CONFIG
  "speech-dispatcher")
prism_declare_backend(
  spiel
  KIND
  SPEECH_ENGINE
  SOURCE
  spiel.cpp
  PLATFORM
  UNIX
  WINDOWS
  DOC
  "Spiel speech framework"
  FEATURE
  PRISM_HAVE_SPIEL
  PKG_CONFIG
  "gio-2.0"
  RUNTIME_PKG_CONFIG
  "spiel-1.0")
# The GDK speech API is also supported by desktop Windows. Detect a usable
# development SDK without requiring GDK for other Windows backends.
if(WIN32 OR PRISM_XBOX)
  if(DEFINED PRISM_ENABLE_GDK_SPEECH_BACKEND)
    set(_prism_gdk_option "${PRISM_ENABLE_GDK_SPEECH_BACKEND}")
  else()
    prism_backend_kind_default(SPEECH_ENGINE _prism_gdk_option)
  endif()
  if(NOT _prism_gdk_option STREQUAL "OFF")
    set(PRISM_GDK_ROOT
        ""
        CACHE
          PATH
          "Root of a Microsoft GDK edition to build the GDK speech backend against"
    )
    if(PRISM_XBOX)
      # Prefer the console layout of the GDK with Xbox Extensions so that a
      # desktop GDK installed alongside it is not picked up for console builds.
      # CMake checks every suffix of a hint before moving to the next hint.
      set(_prism_gdk_hints
          "${PRISM_GDK_ROOT}"
          "$ENV{PRISM_GDK_ROOT}"
          "$ENV{GameDKXboxLatest}"
          "$ENV{GXDKLatest}"
          "$ENV{GameDKCoreLatest}"
          "$ENV{GameDKLatest}"
          "$ENV{GRDKLatest}")
      set(_prism_gdk_include_suffixes
          xbox/include GameKit/Include windows/include GRDK/GameKit/Include
          Include)
    else()
      set(_prism_gdk_hints
          "${PRISM_GDK_ROOT}" "$ENV{PRISM_GDK_ROOT}" "$ENV{GameDKCoreLatest}"
          "$ENV{GameDKLatest}" "$ENV{GRDKLatest}")
      set(_prism_gdk_include_suffixes windows/include GRDK/GameKit/Include
                                      GameKit/Include Include)
    endif()
    find_path(
      PRISM_GDK_INCLUDE_DIR XSpeechSynthesizer.h
      HINTS ${_prism_gdk_hints}
      PATH_SUFFIXES ${_prism_gdk_include_suffixes})
    if(PRISM_ARCH_CLASS STREQUAL "arm64")
      set(_prism_gdk_arch arm64)
      set(_prism_gdk_thunk_suffixes windows/bin/arm64)
    else()
      set(_prism_gdk_arch x64)
      set(_prism_gdk_thunk_suffixes windows/bin/x64 GRDK/GameKit/Lib
                                    GameKit/Lib)
    endif()
    if(PRISM_XBOX)
      find_library(
        PRISM_GDK_RUNTIME_LIBRARY
        NAMES xgameruntime
        HINTS ${_prism_gdk_hints}
        PATH_SUFFIXES
          xbox/lib/x64
          windows/lib/${_prism_gdk_arch}
          GRDK/GameKit/Lib/amd64
          GameKit/Lib/amd64
          GameKit/Lib/x64
          Lib/amd64
          Lib/x64
          Lib)
    else()
      find_file(
        PRISM_GDK_THUNKS_DLL xgameruntime.thunks.dll
        HINTS ${_prism_gdk_hints}
        PATH_SUFFIXES ${_prism_gdk_thunk_suffixes}
        NO_DEFAULT_PATH)
    endif()
    unset(PRISM_GDK_SPEECH_LINKS CACHE)
    if(PRISM_GDK_INCLUDE_DIR AND (NOT PRISM_XBOX OR PRISM_GDK_RUNTIME_LIBRARY))
      include(CheckCXXSourceCompiles)
      set(_prism_saved_required_includes "${CMAKE_REQUIRED_INCLUDES}")
      set(_prism_saved_required_libraries "${CMAKE_REQUIRED_LIBRARIES}")
      # Keep the toolchain's include directories: console headers such as
      # xaudio2.h may come from a console-generation directory it provides.
      set(CMAKE_REQUIRED_INCLUDES "${PRISM_GDK_INCLUDE_DIR}"
                                  ${_prism_saved_required_includes})
      if(PRISM_XBOX)
        set(CMAKE_REQUIRED_LIBRARIES "${PRISM_GDK_RUNTIME_LIBRARY}")
      else()
        set(CMAKE_REQUIRED_LIBRARIES "")
      endif()
      check_cxx_source_compiles(
        "#include <windows.h>
#include <XSpeechSynthesizer.h>
#include <XPackage.h>
#include <XGameRuntimeInit.h>
#include <xaudio2.h>
int main() {
  XSpeechSynthesizerHandle handle{};
  using Synth = decltype(&XSpeechSynthesizerCreate);
  using Runtime = decltype(&XGameRuntimeInitialize);
  static_assert(sizeof(Synth) == sizeof(void (*)()));
  static_assert(sizeof(Runtime) == sizeof(void (*)()));
  return 0;
}"
        PRISM_GDK_SPEECH_LINKS)
      set(CMAKE_REQUIRED_INCLUDES "${_prism_saved_required_includes}")
      set(CMAKE_REQUIRED_LIBRARIES "${_prism_saved_required_libraries}")
    endif()
    if(NOT PRISM_GDK_SPEECH_LINKS)
      if(_prism_gdk_option STREQUAL "ON")
        message(
          FATAL_ERROR
            "GDK speech backend requested but its SDK headers or required console link library are unavailable"
        )
      endif()
      message(
        STATUS
          "Prism: GDK speech backend unavailable (SDK headers or required console library)"
      )
    endif()
  endif()
endif()
if(PRISM_GDK_SPEECH_LINKS AND NOT PRISM_ENABLE_GDK_SPEECH_BACKEND STREQUAL
                              "OFF")
  prism_declare_backend(
    gdk_speech
    KIND
    SPEECH_ENGINE
    SOURCE
    gdk_speech.cpp
    PLATFORM
    WINDOWS
    XBOX
    DEFINES
    PRISM_HAVE_GDK_SPEECH=1
    UNICODE
    _UNICODE
    DOC
    "Microsoft GDK XSpeechSynthesizer")
  if(TARGET prism_backend_gdk_speech)
    target_include_directories(prism_backend_gdk_speech
                               PRIVATE "${PRISM_GDK_INCLUDE_DIR}")
    if(NOT PRISM_XBOX)
      target_link_libraries(prism PRIVATE xmllite ole32)
    endif()
    if(PRISM_XBOX)
      # Link the runtime by name, like other console SDK libraries, so that the
      # installed link interface of a static Prism names xgameruntime.lib
      # instead of a build-only target or this machine's SDK path. Consumers
      # resolve it from their own GDK library path, as the Xbox toolchains
      # provide. The directory found here is only used inside this build tree.
      get_filename_component(_prism_gdk_runtime_dir
                             "${PRISM_GDK_RUNTIME_LIBRARY}" DIRECTORY)
      target_link_directories(prism PUBLIC
                              "$<BUILD_INTERFACE:${_prism_gdk_runtime_dir}>")
      target_link_libraries(prism PRIVATE xgameruntime)
      unset(_prism_gdk_runtime_dir)
    else()
      if(PRISM_GDK_THUNKS_DLL)
        message(STATUS "Prism: GDK thunk library: ${PRISM_GDK_THUNKS_DLL}")
        add_custom_command(
          TARGET prism
          POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${PRISM_GDK_THUNKS_DLL}" "$<TARGET_FILE_DIR:prism>"
          VERBATIM)
      else()
        message(
          STATUS
            "Prism: xgameruntime.thunks.dll not found; applications using the GDK speech backend must ship it"
        )
      endif()
    endif()
  endif()
elseif(PRISM_XBOX AND PRISM_ENABLE_GDK_SPEECH_BACKEND STREQUAL "ON")
  message(
    FATAL_ERROR
      "Xbox speech backend explicitly enabled but GDK dependencies were not found"
  )
endif()
prism_declare_backend(
  android_tts
  KIND
  SPEECH_ENGINE
  SOURCE
  android_tts.cpp
  PLATFORM
  ANDROID
  DOC
  "Android TextToSpeech")
prism_declare_backend(
  android_screen_reader
  KIND
  SCREEN_READER
  SOURCE
  android_screen_reader.cpp
  PLATFORM
  ANDROID
  DOC
  "Android screen readers")
prism_declare_backend(
  web_speech_synthesis
  KIND
  SPEECH_ENGINE
  SOURCE
  web_speech_synthesis_backend.cpp
  PLATFORM
  EMSCRIPTEN
  DOC
  "Web Speech API")
# One backend, implemented once per platform. Each declaration matches only its
# own platform, so they share the name, and with it the
# PRISM_ENABLE_CLIPBOARD_BACKEND option.
prism_declare_backend(
  clipboard
  SOURCE
  clipboard_windows.cpp
  PLATFORM
  WINDOWS
  DOC
  "System clipboard")
prism_declare_backend(
  clipboard
  SOURCE
  clipboard_apple.cpp
  PLATFORM
  DARWIN
  IOS
  VISIONOS
  LANGUAGE
  OBJCXX
  DOC
  "System clipboard")
prism_declare_backend(
  clipboard
  SOURCE
  clipboard_android.cpp
  PLATFORM
  ANDROID
  DOC
  "System clipboard")
prism_declare_backend(
  clipboard
  SOURCE
  clipboard_web.cpp
  PLATFORM
  EMSCRIPTEN
  DOC
  "System clipboard")
prism_declare_backend(
  clipboard
  SOURCE
  clipboard_linux.cpp
  PLATFORM
  UNIX
  DOC
  "System clipboard"
  RUNTIME_PKG_CONFIG
  "xcb"
  "wayland-client>=1.20"
  "wayland-scanner>=1.20")
if(TARGET prism_backend_clipboard
   AND UNIX
   AND NOT APPLE
   AND NOT ANDROID
   AND NOT EMSCRIPTEN)
  # The data control protocols are generated into the backend, together with the
  # core interfaces they refer to, so that nothing but functions is taken from
  # libwayland-client, which the backend loads itself.
  pkg_get_variable(_prism_wayland_scanner wayland-scanner wayland_scanner)
  pkg_get_variable(_prism_wayland_datadir wayland-scanner pkgdatadir)
  set(_prism_wayland_out "${CMAKE_CURRENT_BINARY_DIR}/generated/wayland")
  file(MAKE_DIRECTORY "${_prism_wayland_out}")
  set(_prism_wayland_generated "")
  foreach(
    _xml IN
    ITEMS
      "${PRISM_SOURCE_ROOT}/third_party/wayland-protocols/ext-data-control-v1.xml"
      "${PRISM_SOURCE_ROOT}/third_party/wayland-protocols/wlr-data-control-unstable-v1.xml"
      "${_prism_wayland_datadir}/wayland.xml")
    get_filename_component(_base "${_xml}" NAME_WE)
    set(_code "${_prism_wayland_out}/${_base}-protocol.c")
    add_custom_command(
      OUTPUT "${_code}"
      COMMAND "${_prism_wayland_scanner}" private-code "${_xml}" "${_code}"
      DEPENDS "${_xml}"
      VERBATIM)
    list(APPEND _prism_wayland_generated "${_code}")
    # The core header comes with libwayland-client itself.
    if(NOT _base STREQUAL "wayland")
      set(_header "${_prism_wayland_out}/${_base}-client-protocol.h")
      add_custom_command(
        OUTPUT "${_header}"
        COMMAND "${_prism_wayland_scanner}" client-header "${_xml}" "${_header}"
        DEPENDS "${_xml}"
        VERBATIM)
      list(APPEND _prism_wayland_generated "${_header}")
    endif()
  endforeach()
  target_sources(prism_backend_clipboard PRIVATE ${_prism_wayland_generated})
  set_source_files_properties(${_prism_wayland_generated}
                              PROPERTIES SKIP_LINTING ON)
  target_include_directories(prism_backend_clipboard
                             PRIVATE "${_prism_wayland_out}")
endif()
prism_declare_backend(no_speech SOURCE no_speech.cpp DOC
                      "Backend that produces no output")
if(NOT PRISM_BACKEND_TARGETS)
  if(PRISM_CONSOLE)
    message(
      STATUS
        "Prism: no built-in console backend selected; custom/static backend registration remains available"
    )
  else()
    message(
      FATAL_ERROR
        "No backends will be built. Prism would compile but do nothing at runtime."
    )
  endif()
endif()
list(JOIN PRISM_BACKEND_SUMMARY " " _s)
message(STATUS "Prism backends: ${_s}")
# A static link only pulls an archive member in when something references it,
# and nothing references a backend's object, so prism.cpp does. MSVC is told per
# object with /include:; elsewhere prism.cpp takes each anchor's address.
if(ANDROID)
  # source/backends/android/jni_module.cpp, which keeps Djinni's JNI glue.
  list(APPEND PRISM_BACKEND_ANCHORS jni_module)
endif()
set(_anchors "")
if(MSVC)
  foreach(_name IN LISTS PRISM_BACKEND_ANCHORS)
    if(PRISM_ARCH_CLASS STREQUAL "x86")
      # cdecl decorates with a leading underscore on x86 only.
      set(_sym "_prism_anchor_${_name}")
    else()
      set(_sym "prism_anchor_${_name}")
    endif()
    string(APPEND _anchors "#pragma comment(linker, \"/include:${_sym}\")
")
  endforeach()
else()
  set(_refs "")
  foreach(_name IN LISTS PRISM_BACKEND_ANCHORS)
    string(APPEND _anchors "extern \"C\" void prism_anchor_${_name}();
")
    string(APPEND _refs "    prism_anchor_${_name},
")
  endforeach()
  string(
    APPEND
    _anchors
    "// NOLINTNEXTLINE(modernize-avoid-c-arrays)
[[gnu::used]] static void (*const prism_backend_anchors[])() = {
${_refs}};
")
endif()
# PrismCodegen, which owns PRISM_GEN_DIR, is included after this file.
set(_gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${_gen}")
# A header so the references land in prism.cpp. The linker reads them only from
# objects it already links, so a source file holding nothing else would be
# dropped before they were read.
configure_file("${PRISM_SOURCE_ROOT}/cmake/backend_anchors.h.in"
               "${_gen}/backend_anchors.h" @ONLY)
target_include_directories(prism PRIVATE "${_gen}")
target_compile_definitions(prism PRIVATE PRISM_HAVE_BACKEND_ANCHORS)
