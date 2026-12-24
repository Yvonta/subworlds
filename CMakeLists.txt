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
find_library(CURL_LIBRARY NAMES curl REQUIRED)
find_path(CJSON_INCLUDE_DIR NAMES cjson/cJSON.h REQUIRED)
find_path(LWS_INCLUDE_DIR NAMES libwebsockets.h REQUIRED)

add_executable(subworlds
  src/main.c
  src/app.c
  src/config.c
  src/apiclient.c
  src/audio.c
  src/miniaudioimpl.c
  src/buspackage.c
  src/streambuffer.c
  src/websocketclient.c
  src/packagering.c
  src/commons.c
  src/linkedlist.c
  src/log.c
)

target_include_directories(subworlds PRIVATE src third_party/miniaudio ${CJSON_INCLUDE_DIR} ${LWS_INCLUDE_DIR})
if(LWS_FOUND)
  target_include_directories(subworlds PRIVATE ${LWS_INCLUDE_DIRS})
endif()
target_compile_options(subworlds PRIVATE -Wall -Wextra)
target_link_libraries(subworlds PRIVATE
  raylib
  Threads::Threads
  ${WEBSOCKETS_LIBRARY}
  ${CJSON_LIBRARY}
  ${CURL_LIBRARY}
  ${CMAKE_DL_LIBS}
  m
)

if(SUBWORLDS_ASAN)
  target_compile_options(subworlds PRIVATE -fsanitize=address,undefined -g)
  target_link_options(subworlds PRIVATE -fsanitize=address,undefined)
endif()

# Protocol test: the buspackage helpers against Axon-shaped
# frames, no window needed. Build with -DSUBWORLDS_TESTS=ON.
option(SUBWORLDS_TESTS "Build the protocol test" OFF)
if(SUBWORLDS_TESTS)
  add_executable(test_protocol
    tests/test_protocol.c
    src/buspackage.c
    src/streambuffer.c
    src/apiclient.c
    src/audio.c
    src/miniaudioimpl.c
    src/commons.c
    src/linkedlist.c
    src/log.c
  )
  target_include_directories(test_protocol PRIVATE src third_party/miniaudio ${CJSON_INCLUDE_DIR} ${LWS_INCLUDE_DIR})
  target_compile_options(test_protocol PRIVATE -Wall -Wextra)
  target_link_libraries(test_protocol PRIVATE ${CJSON_LIBRARY} ${CURL_LIBRARY} Threads::Threads ${CMAKE_DL_LIBS} m)
endif()

install(TARGETS subworlds RUNTIME DESTINATION bin)
