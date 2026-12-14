cmake_minimum_required(VERSION 3.10)
project(myprot C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_library(net STATIC net.c)
target_include_directories(net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(net PRIVATE -Wall -Wextra -pedantic)
if(WIN32)
    target_link_libraries(net PUBLIC ws2_32)
endif()

add_executable(client client.c)
target_link_libraries(client PRIVATE net)
target_compile_options(client PRIVATE -Wall -Wextra -pedantic)

add_executable(server server.c)
target_link_libraries(server PRIVATE net)
target_compile_options(server PRIVATE -Wall -Wextra -pedantic)