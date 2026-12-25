# ==============================================================================
# @file cmake/Modules/Build/ClangdDatabase.cmake
# @brief 전체 빌드가 clangd 컴파일 DB(본 트리 · 워크트리의 `build/compile_commands.json`)를 이 구성의 명령으로 맞춘다
# ==============================================================================

# 구성이 `compile_commands.json` 을 다시 쓰면 전체 빌드가 `clangd-db` 로 clangd 의 DB 를 다시 펼친다(sw_add_clangd_database). 디버그 프리셋의 빌드 폴더에만 단다.
#   예전에는 VS Code 의 구성 뒤 작업만 불러, 명령줄로 구성하면 DB 가 낡았다 — 생성 헤더 폴더를 옮긴 뒤 없는 `-I` 5522 개가 남아 `pch.h` 를 못 찾고 워크트리마다 "too many errors" 가 났다.
#   구성이 아니라 빌드 단계인 이유: CMake 는 DB 를 생성 단계에서 쓰고, 명령이 가리키는 생성 헤더도 빌드가 만든다.
function(sw_add_clangd_database)
	if(NOT CMAKE_BINARY_DIR STREQUAL "${CMAKE_SOURCE_DIR}/build/${SW_DEBUG_PRESET}")
		return()
	endif()
	set(stamp "${SW_INTERMEDIATE_DIR}/ClangdDatabase.stamp")
	add_custom_command(OUTPUT "${stamp}"
		COMMAND "${Python3_EXECUTABLE}" -X utf8 "${CMAKE_SOURCE_DIR}/Scripts" clangd-db --preset ${SW_DEBUG_PRESET}
		COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
		DEPENDS "${CMAKE_BINARY_DIR}/compile_commands.json" "${CMAKE_SOURCE_DIR}/Scripts/environment_setup/clangd_db.py"
		COMMENT "Refreshing the clangd compile database"
		VERBATIM
	)
	add_custom_target(SwClangdDatabase ALL DEPENDS "${stamp}")
	set_target_properties(SwClangdDatabase PROPERTIES FOLDER "CMakePredefinedTargets")
endfunction()
