cmake_minimum_required(VERSION 3.16)
project(subworlds C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(SUBWORLDS_ASAN "Build with AddressSanitizer/UBSan" OFF)

find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(LWS libwebsockets)
endif()

# raylib: a vendored copy in ./raylib wins (the way Aura builds
# it on Dirk's machine); otherwise the system raylib.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/raylib/CMakeLists.txt")
  set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/raylib" "${CMAKE_CURRENT_BINARY_DIR}/raylib")
else()
  find_package(raylib REQUIRED)
endif()

find_library(WEBSOCKETS_LIBRARY NAMES websockets REQUIRED)
find_library(CJSON_LIBRARY NAMES cjson REQUIRED)
find_path(CJSON_INCLUDE_DIR NAMES cjson/cJSON.h REQUIRED)
find_path(LWS_INCLUDE_DIR NAMES libwebsockets.h REQUIRED)

# libcurl: resolve it through pkg-config first, because
# pkg-config knows curl's own dependency list. That matters
# when the library found is a STATIC archive (Dirk's machine
# resolves /usr/local/lib/libcurl.a): a static curl drags
# OpenSSL and friends onto the link line, and without them
# the link dies with "DSO missing from command line".
# pkg-config --static names them all. With a shared libcurl
# the plain library alone is enough, exactly as before.
# A -DCURL_LIBRARY=<path> given on the command line wins.
set(SUBWORLDS_CURL_LIBRARIES "")
set(SUBWORLDS_CURL_INCLUDE_DIRS "")
if(PkgConfig_FOUND)
  pkg_check_modules(CURLPC libcurl)
endif()
if(NOT CURL_LIBRARY)
  if(CURLPC_FOUND)
    find_library(CURL_LIBRARY NAMES curl HINTS ${CURLPC_LIBRARY_DIRS})
  else()
    find_library(CURL_LIBRARY NAMES curl)
  endif()
endif()
if(CURLPC_FOUND AND CURL_LIBRARY MATCHES "\\.a$")
  # Static archive: curl itself first, then every library
  # pkg-config --static names, in pkg-config's order.
  set(SUBWORLDS_CURL_LIBRARIES ${CURL_LIBRARY})
  foreach(_curllib ${CURLPC_STATIC_LIBRARIES})
    if(_curllib STREQUAL "curl")
      continue()
    endif()
    find_library(_curldep NAMES ${_curllib}
                 HINTS ${CURLPC_STATIC_LIBRARY_DIRS} ${CURLPC_LIBRARY_DIRS})
    if(_curldep)
      list(APPEND SUBWORLDS_CURL_LIBRARIES ${_curldep})
    else()
      list(APPEND SUBWORLDS_CURL_LIBRARIES ${_curllib})
    endif()
    unset(_curldep CACHE)
  endforeach()
  set(SUBWORLDS_CURL_INCLUDE_DIRS ${CURLPC_INCLUDE_DIRS})
elseif(CURL_LIBRARY)
  set(SUBWORLDS_CURL_LIBRARIES ${CURL_LIBRARY})
  if(CURLPC_FOUND)
    set(SUBWORLDS_CURL_INCLUDE_DIRS ${CURLPC_INCLUDE_DIRS})
  endif()
else()
  find_package(CURL REQUIRED)
  set(SUBWORLDS_CURL_LIBRARIES CURL::libcurl)
endif()

# QuickJS (step 4): vendored under third_party/quickjs the
# way raylib and miniaudio are - the small embeddable
# JavaScript engine the smart-block design names. It is
# third-party code: it builds with its own flags (and -w;
# our -Wall -Wextra is for our sources), with the version
# define its Makefile would pass.
set(QUICKJS_SOURCES
  third_party/quickjs/quickjs.c
  third_party/quickjs/cutils.c
  third_party/quickjs/libregexp.c
  third_party/quickjs/libunicode.c
  third_party/quickjs/libbf.c
)
# -fno-sanitize=undefined: upstream QuickJS trips UBSan's
# nonnull-argument checks in a few memcpy paths; the
# vendored engine stays under ASan but out of UBSan. Our
# own sources keep both, in full.
set_source_files_properties(${QUICKJS_SOURCES} PROPERTIES
  COMPILE_OPTIONS "-w;-fno-sanitize=undefined"
  COMPILE_DEFINITIONS "CONFIG_VERSION=\"2024-01-13\";CONFIG_BIGNUM;_GNU_SOURCE")

add_executable(subworlds
  src/main.c
  src/app.c
  src/config.c
  src/daylight.c
  src/physics.c
  src/apiclient.c
  src/audio.c
  src/miniaudioimpl.c
  src/worldmap.c
  src/smartscript.c
  src/buspackage.c
  src/streambuffer.c
  src/websocketclient.c
  src/packagering.c
  src/commons.c
  src/linkedlist.c
  src/log.c
  ${QUICKJS_SOURCES}
)

target_include_directories(subworlds PRIVATE src third_party/miniaudio third_party/quickjs ${CJSON_INCLUDE_DIR} ${LWS_INCLUDE_DIR} ${SUBWORLDS_CURL_INCLUDE_DIRS})
if(LWS_FOUND)
  target_include_directories(subworlds PRIVATE ${LWS_INCLUDE_DIRS})
endif()
target_compile_options(subworlds PRIVATE -Wall -Wextra)
target_link_libraries(subworlds PRIVATE
  raylib
  Threads::Threads
  ${WEBSOCKETS_LIBRARY}
  ${CJSON_LIBRARY}
  ${SUBWORLDS_CURL_LIBRARIES}
  ${CMAKE_DL_LIBS}
  m
)

if(SUBWORLDS_ASAN)
  target_compile_options(subworlds PRIVATE -fsanitize=address,undefined -g)
  target_link_options(subworlds PRIVATE -fsanitize=address,undefined)
endif()

# Protocol test: the buspackage helpers against Axon-shaped
# frames, no window needed. Build with -DSUBWORLDS_TESTS=ON.
# The websocketclient joins it against the fake libwebsockets
# in tests/stubs (that directory comes FIRST in the test
# target's includes, so <libwebsockets.h> resolves to the
# stub there - the real client target above keeps the real
# library). The stub exists for the teardown regression:
# DESTROY must never service the socket (the 2026-12-27
# exit freeze).
option(SUBWORLDS_TESTS "Build the protocol test" OFF)
if(SUBWORLDS_TESTS)
  add_executable(test_protocol
    tests/test_protocol.c
    src/buspackage.c
    src/streambuffer.c
    src/apiclient.c
    src/audio.c
    src/miniaudioimpl.c
    src/worldmap.c
    src/smartscript.c
    src/daylight.c
    src/physics.c
    src/websocketclient.c
    src/packagering.c
    src/commons.c
    src/linkedlist.c
    src/log.c
    tests/stubs/lwsstub.c
    ${QUICKJS_SOURCES}
  )
  target_include_directories(test_protocol PRIVATE tests/stubs src third_party/miniaudio third_party/quickjs ${CJSON_INCLUDE_DIR} ${LWS_INCLUDE_DIR} ${SUBWORLDS_CURL_INCLUDE_DIRS})
  target_compile_options(test_protocol PRIVATE -Wall -Wextra)
  target_link_libraries(test_protocol PRIVATE ${CJSON_LIBRARY} ${SUBWORLDS_CURL_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS} m)
endif()

install(TARGETS subworlds RUNTIME DESTINATION bin)
