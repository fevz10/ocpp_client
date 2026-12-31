cmake_minimum_required(VERSION 3.10)
project(ocpp_client LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
find_package(libwebsockets CONFIG REQUIRED)
include(GNUInstallDirs)

add_library(cjson_bundled STATIC src/cJSON.c)
target_include_directories(cjson_bundled SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/include)

set(COMMON_SOURCES
    main.c
    src/Client.c
    src/Clock.c
    src/Config.c
    src/Evse.c
    src/Hmi.c
    src/Ocpp.c
    src/Payload.c
    src/Session.c
    src/Storage.c
    src/Uuid.c
)

function(add_ocpp_client name)
    add_executable(${name} ${COMMON_SOURCES} ${ARGN})
    target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wshadow -Wconversion)
    target_link_libraries(${name} PRIVATE cjson_bundled websockets Threads::Threads)
endfunction()

add_ocpp_client(ocpp_client src/CAN.c)
install(TARGETS ocpp_client RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
