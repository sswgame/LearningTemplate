# ==============================================================================
# @file cmake/Modules/Environment/WriteFileIfChanged.cmake
# @brief 내용이 달라졌을 때만 파일을 쓴다 — 같으면 mtime 이 그대로라 그 파일에 건 빌드 단계가 다시 돌지 않는다
# ==============================================================================
include_guard(GLOBAL)

# 언리얼 UBT 의 FileReference.WriteAllText 와 같은 자리다. 읽어 비교하고 임시 파일을 남기지 않는다.
function(sw_write_file_if_changed PATH CONTENT)
	if(EXISTS "${PATH}")
		file(READ "${PATH}" old_content)
		if(old_content STREQUAL CONTENT)
			return()
		endif()
	endif()
	file(WRITE "${PATH}" "${CONTENT}")
endfunction()
