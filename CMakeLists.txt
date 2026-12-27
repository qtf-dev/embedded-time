cmake_minimum_required(VERSION 3.14)
project(embedded_time C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(TM_BUILD_TESTS "Build embedded-time unit tests" ON)

add_library(embedded_time STATIC
    src/sys_time.c
)

target_include_directories(embedded_time
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/inc>
        $<INSTALL_INTERFACE:include>
)

if(MSVC)
    target_compile_options(embedded_time PRIVATE /W4 /WX)
else()
    target_compile_options(embedded_time PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

if(TM_BUILD_TESTS)
    enable_testing()
    add_executable(test_sys_time tests/test_sys_time.c)
    target_link_libraries(test_sys_time PRIVATE embedded_time)
    if(MSVC)
        target_compile_options(test_sys_time PRIVATE /W4 /WX)
    else()
        target_compile_options(test_sys_time PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
    add_test(NAME embedded_time_unit_tests COMMAND test_sys_time)
endif()
