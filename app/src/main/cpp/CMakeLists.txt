cmake_minimum_required(VERSION 3.10.2)
project("RzToxicEngine")

add_library(
    rztoxic_engine
    SHARED
    rztoxic_engine.cpp
)

find_library(log-lib log)
target_link_libraries(rztoxic_engine ${log-lib})
