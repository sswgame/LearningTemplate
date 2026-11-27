# ==============================================================================
# @file cmake/Toolchain/CppStandard.cmake
# @brief C++ 표준 INTERFACE — C++17 하나(저장소 규칙, docs/agents/CppStyle.md). 판을 고르는 옵션은 두지 않는다.
# ==============================================================================

add_library(sw_cpp_standard INTERFACE)
target_compile_features(sw_cpp_standard INTERFACE cxx_std_17)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND SW_FLAG_LIBRARIES sw_cpp_standard)
