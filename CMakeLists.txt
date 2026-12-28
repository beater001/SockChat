cmake_minimum_required(VERSION 3.16)
project(SockChat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Build configuration options:
# - SOCKCHAT_BUILD_TESTS:    Build automated unit/integration tests under tests/test_*.cpp
# - SOCKCHAT_BUILD_EXAMPLES: Build standalone example programs under examples/
# - SOCKCHAT_SANITIZER:      Sanitizer mode: NONE, ASAN, TSAN
option(SOCKCHAT_BUILD_TESTS "Build automated tests under tests/test_*.cpp" ON)
option(SOCKCHAT_BUILD_EXAMPLES "Build example executables under examples/" ON)

set(SOCKCHAT_SANITIZER
    "NONE"
    CACHE STRING "Sanitizer mode: NONE, ASAN, TSAN")
set_property(CACHE SOCKCHAT_SANITIZER PROPERTY STRINGS NONE ASAN TSAN)
string(TOUPPER "${SOCKCHAT_SANITIZER}" SOCKCHAT_SANITIZER_UPPER)

if(NOT SOCKCHAT_SANITIZER_UPPER MATCHES "^(NONE|ASAN|TSAN)$")
  message(
    FATAL_ERROR
      "Invalid SOCKCHAT_SANITIZER='${SOCKCHAT_SANITIZER}'. Expected NONE, ASAN, or TSAN."
  )
endif()

find_package(Threads REQUIRED)

function(sockchat_configure_target target)
  get_target_property(_target_type ${target} TYPE)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    if(SOCKCHAT_SANITIZER_UPPER STREQUAL "ASAN")
      if(NOT MINGW)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined
                                                 -fno-omit-frame-pointer -g)
        if(NOT _target_type STREQUAL "STATIC_LIBRARY")
          target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
      else()
        message(WARNING "SOCKCHAT_SANITIZER=ASAN is not supported on MinGW; ignoring.")
      endif()
    elseif(SOCKCHAT_SANITIZER_UPPER STREQUAL "TSAN")
      if(NOT MINGW)
        target_compile_options(${target} PRIVATE -fsanitize=thread -g)
        if(NOT _target_type STREQUAL "STATIC_LIBRARY")
          target_link_options(${target} PRIVATE -fsanitize=thread)
        endif()
      else()
        message(WARNING "SOCKCHAT_SANITIZER=TSAN is not supported on MinGW; ignoring.")
      endif()
    endif()
  endif()
endfunction()

# 1. Network layer (Socket, SockAddr, TcpSocket, UdpSocket)
add_library(sockchat_net STATIC src/net/SockAddr.cpp src/net/Socket.cpp
                                src/net/TcpSocket.cpp src/net/UdpSocket.cpp)
target_include_directories(sockchat_net
                           PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(WIN32)
  target_compile_definitions(sockchat_net PUBLIC _WIN32_WINNT=0x0601
                                                 WINVER=0x0601)
  target_link_libraries(sockchat_net PUBLIC ws2_32 iphlpapi)
endif()
sockchat_configure_target(sockchat_net)

# 2. Protocol layer (ByteOP, Packet, TcpPacketIO, TcpAcceptor, discovery/, chat/, file/)
add_library(
  sockchat_protocol STATIC
  src/protocol/ByteOP.cpp
  src/protocol/Packet.cpp
  src/protocol/TcpPacketIO.cpp
  src/protocol/TcpAcceptor.cpp
  src/protocol/discovery/DiscoveryPacket.cpp
  src/protocol/discovery/DiscoveryService.cpp
  src/protocol/chat/ChatPacket.cpp
  src/protocol/chat/ChatService.cpp
  src/protocol/file/FilePacket.cpp
  src/protocol/file/FileTransferService.cpp)
target_link_libraries(sockchat_protocol PUBLIC sockchat_net Threads::Threads)
sockchat_configure_target(sockchat_protocol)

# 3. Console UI layer
add_library(sockchat_ui STATIC src/ui/ConsoleUI.cpp)
target_include_directories(sockchat_ui
                           PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(sockchat_ui PUBLIC Threads::Threads)
sockchat_configure_target(sockchat_ui)

# 4. Main application
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
  add_executable(sockchat src/main.cpp)
  target_link_libraries(sockchat PRIVATE sockchat_protocol sockchat_ui)
  sockchat_configure_target(sockchat)
endif()

# 5. Automated tests under tests/test_*.cpp
if(SOCKCHAT_BUILD_TESTS)
  enable_testing()
  file(GLOB SOCKCHAT_TEST_SOURCES CONFIGURE_DEPENDS
       "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.cpp")
  if(NOT SOCKCHAT_TEST_SOURCES)
    message(WARNING "SOCKCHAT_BUILD_TESTS=ON, but no tests/test_*.cpp found.")
  endif()
  foreach(test_src IN LISTS SOCKCHAT_TEST_SOURCES)
    get_filename_component(test_name "${test_src}" NAME_WE)
    add_executable(${test_name} "${test_src}")
    target_link_libraries(${test_name} PRIVATE sockchat_protocol)
    sockchat_configure_target(${test_name})
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 30)
  endforeach()
endif()

# 6. Example executables under examples/
if(SOCKCHAT_BUILD_EXAMPLES)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/discovery_demo.cpp")
    add_executable(discovery_demo examples/discovery_demo.cpp)
    target_link_libraries(discovery_demo PRIVATE sockchat_protocol)
    sockchat_configure_target(discovery_demo)
  endif()
endif()
