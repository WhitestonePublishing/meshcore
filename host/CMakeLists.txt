cmake_minimum_required(VERSION 3.16)
# The program version is the topmost entry of the version history, see tools/release.py.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md VERSIONS REGEX "^## [0-9]+[.][0-9]+[.][0-9]+ ")
list(GET VERSIONS 0 HUB_VERSION)
string(REGEX REPLACE "^## ([0-9.]+) .*" "\\1" HUB_VERSION "${HUB_VERSION}")
project(meshcore_hub VERSION ${HUB_VERSION} LANGUAGES CXX C)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS CHANGELOG.md)
message(STATUS "MeshCore Hub ${PROJECT_VERSION}")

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
  DEPENDS ${UI_FILES} CHANGELOG.md cmake/embed.cmake)

# The MeshCore core is compiled from the unmodified sources in ../src.
add_library(meshcore STATIC
  ${CORE}/src/Dispatcher.cpp ${CORE}/src/Identity.cpp ${CORE}/src/Mesh.cpp ${CORE}/src/Packet.cpp ${CORE}/src/Utils.cpp
  ${CORE}/src/helpers/AdvertDataHelpers.cpp ${CORE}/src/helpers/BaseChatMesh.cpp
  ${CORE}/src/helpers/StaticPoolPacketManager.cpp ${CORE}/src/helpers/TxtDataHelpers.cpp
  ${ED25519} ${CRYPTO_SRC} shim/platform.cpp)
target_include_directories(meshcore PUBLIC shim ${CORE}/src ${CORE}/lib/ed25519 ${CRYPTO})
target_compile_definitions(meshcore PUBLIC MAX_CONTACTS=1000 MAX_GROUP_CHANNELS=40)
target_compile_options(meshcore PRIVATE -w)

add_executable(meshcore-hub
  src/main.cpp src/Node.cpp src/HostMesh.cpp src/HostRadio.cpp src/LanLink.cpp src/KissLink.cpp src/SerialPort.cpp src/Webhook.cpp src/Mailer.cpp src/Repeaters.cpp src/TlsSocket.cpp ${UI_HEADER})
target_include_directories(meshcore-hub PRIVATE src third_party ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(meshcore-hub PRIVATE meshcore)
configure_file(cmake/version.h.in version.h)

if(WIN32)
  enable_language(RC)
  target_sources(meshcore-hub PRIVATE src/app.rc)
  set_target_properties(meshcore-hub PROPERTIES OUTPUT_NAME "meshcore-hub-${PROJECT_VERSION}")     # the file name carries the version
  target_include_directories(meshcore-hub PRIVATE ui)
  target_compile_definitions(meshcore PUBLIC _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(meshcore PUBLIC bcrypt)
  # Static runtime: the result is a single .exe without extra DLLs.
  target_link_libraries(meshcore-hub PRIVATE ws2_32 secur32 crypt32 winhttp setupapi shell32 -static)
else()
  find_package(Threads REQUIRED)
  target_link_libraries(meshcore-hub PRIVATE Threads::Threads)
  find_package(OpenSSL)       # only for sending mail
  if(OPENSSL_FOUND)
    target_compile_definitions(meshcore-hub PRIVATE HAVE_OPENSSL)
    target_link_libraries(meshcore-hub PRIVATE OpenSSL::SSL)
  endif()
endif()

option(MESHCORE_TESTS "Build the simulators for KISS modem and repeater (not on Windows)" OFF)
if(MESHCORE_TESTS AND NOT WIN32)
  add_executable(kiss-sim tests/kiss_sim.cpp ${CORE}/examples/kiss_modem/KissModem.cpp)
  target_include_directories(kiss-sim PRIVATE ${CORE}/examples/kiss_modem tests/mocks)
  target_link_libraries(kiss-sim PRIVATE meshcore)
  # the real repeater firmware, built like for an RP2040 with replaced hardware
  add_executable(repeater-sim tests/repeater_sim.cpp ${CORE}/examples/simple_repeater/MyMesh.cpp
    ${CORE}/src/helpers/ClientACL.cpp ${CORE}/src/helpers/CommonCLI.cpp ${CORE}/src/helpers/CommonGpsPrefs.cpp ${CORE}/src/helpers/CommonRadioPrefs.cpp
    ${CORE}/src/helpers/ConfigSerializer.cpp ${CORE}/src/helpers/DynamicConfigSerializer.cpp ${CORE}/src/helpers/IdentityStore.cpp
    ${CORE}/src/helpers/RegionMap.cpp ${CORE}/src/helpers/TransportKeyStore.cpp src/HostRadio.cpp src/LanLink.cpp src/KissLink.cpp src/SerialPort.cpp)
  target_include_directories(repeater-sim BEFORE PRIVATE tests/repeater_mocks)
  target_include_directories(repeater-sim PRIVATE ${CORE}/examples/simple_repeater src third_party)
  target_compile_definitions(repeater-sim PRIVATE RP2040_PLATFORM LORA_FREQ=869.618 LORA_BW=62.5 LORA_SF=8 LORA_CR=8 MAX_NEIGHBOURS=16 MAX_CLIENTS=16 ADMIN_PASSWORD="geheim" ADVERT_NAME="Repeater")
  target_compile_options(repeater-sim PRIVATE -w)
  target_link_libraries(repeater-sim PRIVATE meshcore Threads::Threads)
endif()
