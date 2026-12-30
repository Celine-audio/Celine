# Set up as cmake/Tests.cmake sets up Tests: the plugin's own code, not a copy of it.
add_executable(celine-bench "${CMAKE_CURRENT_LIST_DIR}/main.cpp")
target_include_directories(celine-bench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/source")
target_compile_definitions(celine-bench PRIVATE
    $<TARGET_PROPERTY:${PROJECT_NAME},COMPILE_DEFINITIONS>
    JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(celine-bench PRIVATE SharedCode)
