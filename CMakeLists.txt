# -- project setup -------------------------------------------------------------

cmake_minimum_required(VERSION 3.25 FATAL_ERROR)
project(lib_net CXX)

include(FetchContent)
include(GoogleTest)

# Avoid warning about DOWNLOAD_EXTRACT_TIMESTAMP in CMake 3.24:
if (CMAKE_VERSION VERSION_GREATER_EQUAL "3.24.0")
  cmake_policy(SET CMP0135 NEW)
endif()

# -- set useful CMake options --------------------------------------------------

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_CXX_FLAGS_DEBUG "-g")
set(CMAKE_CXX_FLAGS_RELEASE "-O3")

set(CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# -- build type configuration --------------------------------------------------

message (STATUS "Build type ${CMAKE_BUILD_TYPE}")
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(LIB_NET_DEBUG TRUE)
  add_compile_definitions(LIB_NET_DEBUG)
endif()

# -- find or fetch dependencies ------------------------------------------------

# Threads
find_package(Threads REQUIRED)

if (LIB_NET_ENABLE_TESTS)
  # Googletest
  FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/03597a01ee50ed33e9dfd640b249b4be3799d395.zip
  )
  FetchContent_MakeAvailable(googletest)
endif()

if(LIB_NET_ENABLE_URING)
  if(LINUX)
    find_package(IoUring REQUIRED)
    add_compile_definitions(LIB_NET_URING)
  else()
    message(FATAL_ERROR "io_uring support is only available on Linux")
  endif()
endif()

# OpenSSL
# find_package(OpenSSL REQUIRED)

# -- warnings ------------------------------------------------------------------

# Set after fetching the dependencies, to not apply -Werror to foreign code
add_compile_options(-Wall -Wextra -pedantic -Werror)

# -- project files -------------------------------------------------------------

# Find the packet-routing headers
file(GLOB_RECURSE LIB_NET_HEADERS "${CMAKE_CURRENT_SOURCE_DIR}/libnet/*.hpp")

# New source files have to be added here
set(LIB_NET_SOURCES
  src/net/error.cpp
  src/net/multiplexer.cpp
  src/net/operation.cpp
  src/net/severity.cpp
  src/net/uri.cpp

  src/net/detail/acceptor.cpp
  src/net/detail/close_reason.cpp
  src/net/detail/epoll_multiplexer.cpp
  src/net/detail/kqueue_multiplexer.cpp
  src/net/detail/manager_base.cpp
  src/net/detail/multiplexer_base.cpp
  src/net/detail/pollset_updater.cpp
  src/net/detail/uring_manager.cpp
  src/net/detail/uring_multiplexer.cpp

  src/net/ip/v4_address.cpp
  src/net/ip/v4_endpoint.cpp
  
  src/openssl/tls_context.cpp
  src/openssl/tls_session.cpp
  
  src/net/socket/datagram_socket.cpp
  src/net/socket/pipe_socket.cpp
  src/net/socket/socket.cpp
  src/net/socket/stream_socket.cpp
  src/net/socket/tcp_accept_socket.cpp
  src/net/socket/tcp_stream_socket.cpp
  src/net/socket/udp_datagram_socket.cpp

  src/util/binary_deserializer.cpp
  src/util/binary_serializer.cpp
  src/util/cli_parser.cpp
  src/util/config.cpp
  src/util/error.cpp
  src/util/format.cpp
)


# -- Object for different targets ----------------------------------------------

add_library(net STATIC ${LIB_NET_HEADERS} ${LIB_NET_SOURCES})
set_property(TARGET net PROPERTY POSITION_INDEPENDENT_CODE ON)
target_include_directories(net PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/libnet")
target_link_libraries(net Threads::Threads)

if(LIB_NET_ENABLE_URING)
  target_link_libraries(net IoUring::IoUring)
endif()

# Copy Dummy certs to build folder and set preprocessor definition to the folder
file(COPY "${PROJECT_SOURCE_DIR}/certs" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")
add_compile_definitions(CERT_DIRECTORY="${CMAKE_CURRENT_BINARY_DIR}/certs")

# -- assertion configuration ---------------------------------------------------

option(LIB_NET_ENABLE_ASSERTIONS "Enable runtime assertions" OFF)

if(LIB_NET_ENABLE_ASSERTIONS)
  if(NOT LIB_NET_DEBUG) 
    message(WARNING "This is a release build and assertions are enabled. Assertions have a significant impact on the runtime performance - Consider disabling them if not really necessary.")
  endif()
  add_compile_definitions(LIB_NET_ENABLE_ASSERTIONS)
endif()

# -- logging configuration -----------------------------------------------------

if(LIB_NET_LOG_LEVEL)
  message(STATUS "Logging enabled: ${LIB_NET_LOG_LEVEL}")
  add_compile_definitions(NET_LOG_LEVEL=${LIB_NET_LOG_LEVEL})
else()
  message(STATUS "Logging disabled")
endif()

# -- main for playing with things ----------------------------------------------

macro(add_target name)
  add_executable(${name} "src/${name}.cpp")
  target_include_directories(${name} PRIVATE 
    "${CMAKE_CURRENT_SOURCE_DIR}/libnet")
  target_link_libraries(${name} PRIVATE net)
endmacro()

add_target(playground)

# -- test setup ----------------------------------------------------------------

if (LIB_NET_ENABLE_TESTS)
  enable_testing()

  add_executable(
    lib_net_test
    test/net_test_main.cpp
    test/net/datagram_socket.cpp
    test/net/error.cpp
    test/net/multiplexer.cpp
    test/net/severity.cpp
    test/net/socket_guard.cpp
    test/net/tcp_socket.cpp
    test/net/udp_datagram_socket.cpp
    test/net/uri.cpp

    test/net/detail/acceptor.cpp
    test/net/detail/close_reason.cpp
    test/net/detail/datagram_dispatcher.cpp
    test/net/detail/datagram_transport.cpp
    test/net/detail/manager_base.cpp
    test/net/detail/pollset_updater.cpp
    test/net/detail/stream_transport.cpp
    test/net/detail/transport_adaptor.cpp
    test/net/detail/uring_multiplexer.cpp

    test/net/ip/v4_address.cpp
    test/net/ip/v4_endpoint.cpp

    test/util/binary_deserializer.cpp
    test/util/binary_serializer.cpp
    test/util/cli_parser.cpp
    test/util/config.cpp
    test/util/error.cpp
    test/util/format.cpp
    test/util/intrusive_ptr.cpp
    test/util/ref_counted.cpp
    test/util/scope_guard.cpp
    test/util/serialized_size.cpp

    test/net/full_integration/datagram_transport.cpp
    test/net/full_integration/stream_transport.cpp
  
    # test/net/tls.cpp
    # test/openssl/communication.cpp
  )

  target_include_directories(lib_net_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/libnet")
  target_include_directories(lib_net_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/test")

  target_link_libraries(
    lib_net_test
    net
    gmock
  )

  gtest_discover_tests(lib_net_test)
endif()
