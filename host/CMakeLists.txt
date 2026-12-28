cmake_minimum_required(VERSION 3.16)
project(meshcore_node CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  message(FATAL_ERROR "The MeshCore core needs GCC or Clang. On Windows use MinGW-w64, see host/README.md.")
endif()

set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(CRYPTO ${CMAKE_CURRENT_SOURCE_DIR}/third_party/Crypto)
file(GLOB ED25519 ${CORE}/lib/ed25519/*.c)
file(GLOB CRYPTO_SRC ${CRYPTO}/*.cpp)

set(UI_HEADER ${CMAKE_CURRENT_BINARY_DIR}/ui_files.h)
file(GLOB UI_FILES ${CMAKE_CURRENT_SOURCE_DIR}/ui/*)
add_custom_command(OUTPUT ${UI_HEADER}
  COMMAND ${CMAKE_COMMAND} -DDIR=${CMAKE_CURRENT_SOURCE_DIR}/ui -DOUT=${UI_HEADER} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
  DEPENDS ${UI_FILES} cmake/embed.cmake)

# The MeshCore core is compiled from the unmodified sources in ../src.
add_library(meshcore STATIC
  ${CORE}/src/Dispatcher.cpp ${CORE}/src/Identity.cpp ${CORE}/src/Mesh.cpp ${CORE}/src/Packet.cpp ${CORE}/src/Utils.cpp
  ${CORE}/src/helpers/AdvertDataHelpers.cpp ${CORE}/src/helpers/BaseChatMesh.cpp
  ${CORE}/src/helpers/StaticPoolPacketManager.cpp ${CORE}/src/helpers/TxtDataHelpers.cpp
  ${ED25519} ${CRYPTO_SRC} shim/platform.cpp)
target_include_directories(meshcore PUBLIC shim ${CORE}/src ${CORE}/lib/ed25519 ${CRYPTO})
target_compile_definitions(meshcore PUBLIC MAX_CONTACTS=1000 MAX_GROUP_CHANNELS=40)
target_compile_options(meshcore PRIVATE -w)

add_executable(meshcore-node
  src/main.cpp src/Node.cpp src/HostMesh.cpp src/HostRadio.cpp src/LanLink.cpp src/KissLink.cpp src/SerialPort.cpp src/Webhook.cpp src/Mailer.cpp src/TlsSocket.cpp ${UI_HEADER})
target_include_directories(meshcore-node PRIVATE src third_party ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(meshcore-node PRIVATE meshcore)

if(WIN32)
  enable_language(RC)
  target_sources(meshcore-node PRIVATE src/app.rc)
  target_include_directories(meshcore-node PRIVATE ui)
  target_compile_definitions(meshcore PUBLIC _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(meshcore PUBLIC bcrypt)
  # Static runtime: the result is a single .exe without extra DLLs.
  target_link_libraries(meshcore-node PRIVATE ws2_32 secur32 crypt32 winhttp setupapi shell32 -static)
else()
  find_package(Threads REQUIRED)
  target_link_libraries(meshcore-node PRIVATE Threads::Threads)
  find_package(OpenSSL)       # only for sending mail
  if(OPENSSL_FOUND)
    target_compile_definitions(meshcore-node PRIVATE HAVE_OPENSSL)
    target_link_libraries(meshcore-node PRIVATE OpenSSL::SSL)
  endif()
endif()

option(MESHCORE_TESTS "Build the KISS modem simulator (not on Windows)" OFF)
if(MESHCORE_TESTS AND NOT WIN32)
  add_executable(kiss-sim tests/kiss_sim.cpp ${CORE}/examples/kiss_modem/KissModem.cpp)
  target_include_directories(kiss-sim PRIVATE ${CORE}/examples/kiss_modem tests/mocks)
  target_link_libraries(kiss-sim PRIVATE meshcore)
endif()
