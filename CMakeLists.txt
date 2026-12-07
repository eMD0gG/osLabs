cmake_minimum_required(VERSION 3.10)
project(lab4 C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(lab4
    main.c
    serial.c
    logger.c
)

target_compile_options(lab4 PRIVATE -Wall -Wextra -pedantic)