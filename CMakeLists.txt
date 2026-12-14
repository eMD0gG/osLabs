cmake_minimum_required(VERSION 3.10)
project(myprot C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(client client.c)
target_compile_options(client PRIVATE -Wall -Wextra -pedantic)
if(WIN32)
    target_link_libraries(client PRIVATE ws2_32)
endif()

add_executable(server server.c)
target_compile_options(server PRIVATE -Wall -Wextra -pedantic)
if(WIN32)
    target_link_libraries(server PRIVATE ws2_32)
endif()