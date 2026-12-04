cmake_minimum_required(VERSION 3.21)
project(ImmersiveTransportSimulation VERSION 0.2.0 LANGUAGES CXX)

# Adapters consume the contracts. Building public interfaces needs no GUI or network SDK.
add_library(sim_contracts INTERFACE)
add_library(sim::contracts ALIAS sim_contracts)
target_include_directories(sim_contracts INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_compile_features(sim_contracts INTERFACE cxx_std_17)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
