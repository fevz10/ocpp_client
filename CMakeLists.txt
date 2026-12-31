cmake_minimum_required(VERSION 3.10)
project(ocpp_client LANGUAGES C)

option(OCPP_CLIENT_BUILD_TESTS "Build the simulator used by the tests" OFF)
option(OCPP_CLIENT_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
find_package(libwebsockets CONFIG REQUIRED)
include(GNUInstallDirs)

if(OCPP_CLIENT_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    link_libraries(-fsanitize=address,undefined)
endif()

add_library(cjson_bundled STATIC src/cJSON.c)
target_include_directories(cjson_bundled SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/include)

set(COMMON_SOURCES
    main.c
    src/Auth.c
    src/Calls.c
    src/Charging.c
    src/Client.c
    src/Clock.c
    src/Config.c
    src/Connector.c
    src/Diagnostics.c
    src/Evse.c
    src/Firmware.c
    src/Hmi.c
    src/Json.c
    src/Log.c
    src/Meter.c
    src/Ocpp.c
    src/Payload.c
    src/Process.c
    src/Profile.c
    src/Session.c
    src/Settings.c
    src/Station.c
    src/Storage.c
    src/Transfer.c
    src/Uuid.c
)

function(add_ocpp_client name)
    add_executable(${name} ${COMMON_SOURCES} ${ARGN})
    target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wshadow -Wconversion)
    target_link_libraries(${name} PRIVATE cjson_bundled websockets Threads::Threads m)
endfunction()

add_ocpp_client(ocpp_client src/CAN.c)
install(TARGETS ocpp_client RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(OCPP_CLIENT_BUILD_TESTS)
    enable_testing()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    add_ocpp_client(ocpp_client_sim tests/SimulatedCAN.c)
    target_compile_definitions(ocpp_client_sim PRIVATE
        TRANSACTION_FILE="transaction_id.txt"
        STORAGE_DIRECTORY="state"
        HMI_FIFO="hmi_fifo"
        HMI_STATUS_FILE="ocpp_status"
    )
    add_test(NAME integration
        COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/test_client.py $<TARGET_FILE:ocpp_client_sim>
    )
endif()
