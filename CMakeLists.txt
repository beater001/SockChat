cmake_minimum_required(VERSION 3.16)
project(SockChat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)

function(sockchat_apply_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

# 1. Network layer (Socket, SockAddr, TcpSocket, UdpSocket)
add_library(sockchat_net STATIC src/net/SockAddr.cpp src/net/Socket.cpp
                                src/net/TcpSocket.cpp src/net/UdpSocket.cpp)
target_include_directories(sockchat_net
                           PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(WIN32)
  target_link_libraries(sockchat_net PUBLIC ws2_32)
endif()
sockchat_apply_warnings(sockchat_net)

# 1. Protocol layer (ByteOP, Packet, and future chat/, discovery/, file/)
add_library(sockchat_protocol STATIC src/protocol/ByteOP.cpp
                                     src/protocol/Packet.cpp
                                     src/protocol/discovery/DiscoveryPacket.cpp)
target_link_libraries(sockchat_protocol PUBLIC sockchat_net)
sockchat_apply_warnings(sockchat_protocol)

# 1. Main application (auto-enabled once src/main.cpp exists)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
  add_executable(sockchat src/main.cpp)
  target_link_libraries(sockchat PRIVATE sockchat_protocol Threads::Threads)
  sockchat_apply_warnings(sockchat)
endif()

# 1. Local test/demo targets under tests/ (guarded because tests/ is gitignored)
enable_testing()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/chat_demo.cpp")
  add_executable(chat_demo tests/chat_demo.cpp)
  target_link_libraries(chat_demo PRIVATE sockchat_protocol Threads::Threads)
  sockchat_apply_warnings(chat_demo)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/chatdemo.cpp")
  add_executable(chatdemo tests/chatdemo.cpp)
  target_link_libraries(chatdemo PRIVATE sockchat_protocol Threads::Threads)
  sockchat_apply_warnings(chatdemo)
endif()
