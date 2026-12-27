# ==============================================================================
# @file cmake/Toolchain/BuildType.cmake
# @brief 구성(Debug · Release — BuildOptions.cmake 가 다른 이름을 막는다)마다의 매크로 SW_DEBUG · SW_RELEASE
# ==============================================================================

add_library(sw_build_type INTERFACE)
target_compile_definitions(sw_build_type INTERFACE
	$<$<CONFIG:Debug>:SW_DEBUG>
	$<$<CONFIG:Release>:SW_RELEASE>
)
list(APPEND SW_FLAG_LIBRARIES sw_build_type)
