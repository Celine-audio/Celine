# Adds the `celine-bench` target to Céline's own build without editing CMakeLists.txt:
#
#   cmake -S . -B Builds/bench -DCMAKE_BUILD_TYPE=RelWithDebInfo \
#         -DCMAKE_PROJECT_Celine_INCLUDE=tools/schematic-import/bench/bench.cmake
#
# CMake includes this file at project(Celine), before SharedCode exists, so the target
# itself is deferred to the end of the top-level CMakeLists.txt.
cmake_language(EVAL CODE
    "cmake_language(DEFER CALL include [[${CMAKE_CURRENT_LIST_DIR}/target.cmake]])")
