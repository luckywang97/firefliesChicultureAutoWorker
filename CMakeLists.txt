cmake_minimum_required(VERSION 3.14)
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.0")
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
endif()
project(firefliesChicultureAutoWorker C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ---- cJSON (vendored via FetchContent) ----
include(FetchContent)
FetchContent_Declare(cjson
    GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git
    GIT_TAG        v1.7.18
    GIT_SHALLOW    TRUE
)
set(CJSON_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ENABLE_CJSON_TEST       OFF CACHE BOOL "" FORCE)
set(ENABLE_CJSON_UTILS      OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(cjson)

# ---- libcurl ----
find_package(CURL REQUIRED)

# ---- Executable ----
add_executable(${PROJECT_NAME}
    main.c
    app_auth.c
    app_quiz.c
    app_auto.c
    app_http.c
    config.c
    terminal.c
    tui.c
)

target_include_directories(${PROJECT_NAME} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${cjson_SOURCE_DIR}"
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    CURL::libcurl
    cjson
)

# ---- Platform-specific linking ----
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE ws2_32)
endif()

if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads)
endif()

# ---- Strip symbols in Release ----
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT MSVC AND NOT APPLE)
    target_link_options(${PROJECT_NAME} PRIVATE -s)
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND APPLE)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND strip $<TARGET_FILE:${PROJECT_NAME}>)
endif()
