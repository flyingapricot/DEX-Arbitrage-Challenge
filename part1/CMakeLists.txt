cmake_minimum_required(VERSION 3.16)
project(arbitrage_detector LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(arbitrage_detector src/main.cpp)
target_include_directories(arbitrage_detector PRIVATE include)
target_compile_options(arbitrage_detector PRIVATE -O2 -Wall -Wextra)
