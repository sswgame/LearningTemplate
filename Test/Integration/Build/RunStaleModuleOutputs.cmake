# ==============================================================================
# @file Test/Integration/Build/RunStaleModuleOutputs.cmake
# @brief configure 의 낡은 모듈 산출물 지우기(cmake/Modules/Build/ModuleOutputs.cmake)를 가짜 `Bin` 에서 돌려 본다.
#        매니페스트 명단에 있는 모듈의 산출물만 지우고, 명단 밖 `Bin/Modules` 파일은 남긴 채 알리는지 본다.
#        이름 모양(`Game_*` · `*Test`)이 아니라 명단으로 고르는지가 요점이다. 그래서 명단 밖 파일에 모듈처럼 보이는 이름을 준다.
# 인자: -DWORK_DIR=<비워도 되는 폴더>
# ==============================================================================
if(NOT WORK_DIR)
	message(FATAL_ERROR "RunStaleModuleOutputs: pass -DWORK_DIR=<folder>")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Build/ModuleOutputs.cmake")

file(REMOVE_RECURSE "${WORK_DIR}")
set(CMAKE_BINARY_DIR "${WORK_DIR}")
set(CMAKE_SHARED_LIBRARY_PREFIX "lib")
set(CMAKE_SHARED_MODULE_PREFIX "lib")
set(bin "${WORK_DIR}/Bin")

set_property(GLOBAL PROPERTY SW_MODULE_NAMES "Game_On;Game_Off;RHI_Off;GameFramework")
set_property(GLOBAL PROPERTY SW_MODULE_Game_On_KIND "Kit")
set_property(GLOBAL PROPERTY SW_MODULE_Game_Off_KIND "Kit")
set_property(GLOBAL PROPERTY SW_MODULE_RHI_Off_KIND "RHI")
set_property(GLOBAL PROPERTY SW_MODULE_GameFramework_KIND "GameFramework")
set(list_active Game_On GameFramework)

set(list_expected_stale
	"${bin}/Modules/Game_Off.dll"          # 꺼진 모듈
	"${bin}/Modules/libRHI_Off.so"       # 꺼진 모듈(리눅스 이름)
	"${bin}/Modules/GameFramework.dll"   # 제 폴더(`Bin`) 밖
	"${bin}/Game_On.dll"                   # 제 폴더(`Bin/Modules`) 밖, 옛 자리
	"${bin}/Game_On.module.json"           # 매니페스트의 옛 자리
	"${bin}/Engine.pdb"                  # `Bin/Symbols` 에 같은 이름이 있다
)
set(list_expected_unknown
	"${bin}/Modules/Game_Removed.dll"      # 모듈 이름 꼴이지만 명단에 없다
	"${bin}/Modules/Game_On_temp_1.dll"
	"${bin}/Modules/zlib1.dll"
)
set(list_expected_kept
	"${bin}/Modules/Game_On.dll"
	"${bin}/Modules/Game_On.module.json"
	"${bin}/Modules/ResolvedModules.txt"
	"${bin}/GameFramework.dll"
	"${bin}/Engine.dll"
	"${bin}/SomethingTest.exe"           # 이름 끝 `Test` 로 지우지 않는다
	"${bin}/zlib1.dll"
	"${bin}/Symbols/Engine.pdb"
)
foreach(path IN LISTS list_expected_stale list_expected_unknown list_expected_kept)
	file(WRITE "${path}" "")
endforeach()

sw_find_stale_module_outputs("${list_active}" list_stale list_unknown)
list(SORT list_stale)
list(SORT list_unknown)
set(list_expected_stale_sorted ${list_expected_stale})
set(list_expected_unknown_sorted ${list_expected_unknown})
list(SORT list_expected_stale_sorted)
list(SORT list_expected_unknown_sorted)
if(NOT list_stale STREQUAL list_expected_stale_sorted)
	message(FATAL_ERROR "RunStaleModuleOutputs: stale list differs\n  got:      ${list_stale}\n  expected: ${list_expected_stale_sorted}")
endif()
if(NOT list_unknown STREQUAL list_expected_unknown_sorted)
	message(FATAL_ERROR "RunStaleModuleOutputs: unknown list differs\n  got:      ${list_unknown}\n  expected: ${list_expected_unknown_sorted}")
endif()

# 모르는 파일의 경고는 위 목록이 정한다. 테스트 로그에 경고가 남지 않게 지우고 나서 지우기를 돌린다.
file(REMOVE ${list_expected_unknown})
sw_remove_stale_binary_outputs("${list_active}")
foreach(path IN LISTS list_expected_stale)
	if(EXISTS "${path}")
		message(FATAL_ERROR "RunStaleModuleOutputs: stale output was not removed: ${path}")
	endif()
endforeach()
foreach(path IN LISTS list_expected_kept)
	if(NOT EXISTS "${path}")
		message(FATAL_ERROR "RunStaleModuleOutputs: removed a file that is not a stale module output: ${path}")
	endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
message(STATUS "RunStaleModuleOutputs: passed")
