# ==============================================================================
# @file cmake/Toolchain/CppStandard.cmake
# @brief C++ 표준 INTERFACE — C++17 하나(저장소 규칙, docs/agents/CppStyle.md). 판을 고르는 옵션은 두지 않는다.
#        std::source_location 이 C++20 형식이라 SW_ENABLE_STL_SOURCE_LOCATION 을 켠 구성만 20 이다(BuildOptions.cmake).
# ==============================================================================

add_library(sw_cpp_standard INTERFACE)
target_compile_features(sw_cpp_standard INTERFACE cxx_std_17)

if(SW_ENABLE_STL_SOURCE_LOCATION)
	set(CMAKE_CXX_STANDARD 20)
else()
	set(CMAKE_CXX_STANDARD 17)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND SW_FLAG_LIBRARIES sw_cpp_standard)
