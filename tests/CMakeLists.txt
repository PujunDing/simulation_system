find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)

# One independent translation unit per public header catches accidental include-order dependencies.
set(public_headers contracts types media network observation workbench)
set(header_probes "")
foreach(header IN LISTS public_headers)
    set(probe "${CMAKE_CURRENT_BINARY_DIR}/headers/${header}.cpp")
    file(GENERATE OUTPUT "${probe}" CONTENT "#include <sim/${header}.hpp>\n")
    list(APPEND header_probes "${probe}")
endforeach()

file(MAKE_DIRECTORY "${PROJECT_SOURCE_DIR}/build")
add_test(NAME runtime.measurements-and-archives
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test_runtime.py")

add_library(framework_headers OBJECT public_interfaces.cpp ${header_probes})
target_link_libraries(framework_headers PRIVATE sim::contracts)
set_target_properties(framework_headers PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
if(MSVC)
    target_compile_options(framework_headers PRIVATE /utf-8 /W4)
else()
    target_compile_options(framework_headers PRIVATE -Wall -Wextra -Wpedantic)
endif()

# CTest rebuilds these checks so a fresh checkout cannot pass on missing or stale binaries.
add_test(NAME framework.public-headers
    COMMAND "${CMAKE_COMMAND}" --build "${PROJECT_BINARY_DIR}" --config "$<CONFIG>" --target framework_headers)
add_executable(vobree_receiver_wait_test EXCLUDE_FROM_ALL vobree/receiver_wait_policy.cpp)
target_compile_features(vobree_receiver_wait_test PRIVATE cxx_std_17)
add_custom_target(vobree_receiver_wait_check COMMAND "$<TARGET_FILE:vobree_receiver_wait_test>"
    DEPENDS vobree_receiver_wait_test VERBATIM)
add_test(NAME vobree.receiver-wait-policy
    COMMAND "${CMAKE_COMMAND}" --build "${PROJECT_BINARY_DIR}" --config "$<CONFIG>" --target vobree_receiver_wait_check)
foreach(group SchemasAndExamples RejectedInputs ScenarioLinks)
    add_test(NAME "framework.${group}"
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test_contracts.py" "${group}")
endforeach()
