cmake_minimum_required(VERSION 3.16)
project(SockChat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(
  sockchat_net STATIC
  src/net/SockAddr.cpp src/net/Socket.cpp src/net/TcpSocket.cpp
  src/net/UdpSocket.cpp src/protocol/Packet.cpp)

target_include_directories(sockchat_net
                           PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(WIN32)
  target_link_libraries(sockchat_net PUBLIC ws2_32)
endif()

find_package(Threads REQUIRED)

enable_testing()

add_executable(test_tcp tests/test_tcp.cpp)
target_link_libraries(test_tcp PRIVATE sockchat_net Threads::Threads)
add_test(NAME test_tcp COMMAND test_tcp)

add_executable(test_udp tests/test_udp.cpp)
target_link_libraries(test_udp PRIVATE sockchat_net)
add_test(NAME test_udp COMMAND test_udp)

add_executable(chat_demo tests/chat_demo.cpp)
target_link_libraries(chat_demo PRIVATE sockchat_net Threads::Threads)

foreach(target sockchat_net test_tcp test_udp chat_demo)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endforeach()
