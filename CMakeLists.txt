cmake_minimum_required(VERSION 3.10)
project(ocpp_client LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
find_package(libwebsockets CONFIG REQUIRED)
include(GNUInstallDirs)

add_executable(${PROJECT_NAME}
    main.c
    src/CAN.c
    src/Client.c
    src/Config.c
    src/cJSON.c
)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(${PROJECT_NAME} PRIVATE websockets Threads::Threads)

install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
