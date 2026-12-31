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

if(OCPP_CLIENT_BUILD_TESTS)
    enable_testing()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    add_ocpp_client(ocpp_client_sim tests/SimulatedCAN.c)
    target_compile_definitions(ocpp_client_sim PRIVATE
        TRANSACTION_FILE="transaction_id.txt"
        HMI_FIFO="hmi_fifo"
        OCPP_RESPONSE_TIMEOUT_S=2
        OCPP_RETRY_DELAY_S=1
        SESSION_PLUG_TIMEOUT_S=2
    )
    add_test(NAME integration
        COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/test_client.py $<TARGET_FILE:ocpp_client_sim>
    )
endif()
