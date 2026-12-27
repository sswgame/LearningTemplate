# ==============================================================================
# @file Test/Integration/Build/RunStaleModuleOutputs.cmake
# @brief configure 의 낡은 모듈 산출물 지우기(cmake/Modules/Build/ModuleOutputs.cmake)를 가짜 `Bin` 에서 돌려 본다.
#        매니페스트 명단에 있는 모듈의 산출물만 지우고, 명단 밖 `Bin/Modules` 파일은 남긴 채 알리는지 본다.
#        이름 모양(`Game_*` · `*Test`)이 아니라 명단으로 고르는지가 요점이다. 그래서 명단 밖 파일에 모듈처럼 보이는 이름을 준다.
#        이미지 접두는 리눅스(`lib`)와 Windows(빈 글) 둘 다 돈다. 빈 접두에서 명단이 비어 모든 모듈 이미지를 모르는 파일로 낸 적이 있다.
#        배치 규칙(`Bin` 최상위에는 실행 파일만)도 본다: 옛 배치의 `Bin` 최상위 DLL(Engine 계열 · vcpkg applocal 사본)은 지우고 ASan 런타임만 남긴다.
#        `Bin/ThirdParty` 에 같은 이름이 있는 `Bin/Modules` 아래의 DLL(옛 applocal 의 두 번째 사본)도 지운다.
#        모듈 이미지의 제 자리는 성격 폴더(`Bin/Modules/<성격>`)라, `Bin/Modules` 바로 아래의 것은 옛 자리다.
# 인자: -DWORK_DIR=<비워도 되는 폴더>
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
sw_require_script_args(SCRIPT RunStaleModuleOutputs NON_EMPTY WORK_DIR)
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Build/ModuleOutputs.cmake")

# 매니페스트가 없는 라이브러리의 명단은 손으로 적은 목록이 아니라 선언 줄에서 읽힌다. 가짜 트리에 선언을 적어 본다: 더한 선언이 명단에 들고, `Source/Dev/` 의 것은 Dev 쪽이고,
# 호스트 실행 파일은 `<이름>Main` 이고, 주석 줄과 이름을 변수로 적은 줄은 들지 않는다.
set(declaration_tree "${WORK_DIR}/DeclarationTree")
file(REMOVE_RECURSE "${declaration_tree}")
file(WRITE "${declaration_tree}/Source/Engine/CMakeLists.txt" "sw_add_engine_library(Engine\n\tEXPORTS ENGINE)\n# sw_add_engine_library(Commented\n")
file(WRITE "${declaration_tree}/Source/Dev/Probe/CMakeLists.txt" "\tsw_add_engine_library( ProbeDev EXPORTS DEV_TOOLS)\nsw_set_module_bin_output(\${target})\n")
file(WRITE "${declaration_tree}/Source/Host/Probe/CMakeLists.txt" "sw_add_host_executable(ProbeHost probe_code Main.cpp)\n")
file(WRITE "${declaration_tree}/Test/Integration/Probe/CMakeLists.txt" "sw_set_module_bin_output(ProbeCore) # 프로그램 모듈\n")
sw_read_declared_libraries("${declaration_tree}" list_program_module list_dev_engine_library list_engine_library)
if(NOT "${list_program_module}|${list_dev_engine_library}|${list_engine_library}" STREQUAL "ProbeCore|ProbeDev|Engine;ProbeHostMain")
	sw_log(Test FATAL_ERROR "RunStaleModuleOutputs: declared libraries differ\n  got:      ${list_program_module}|${list_dev_engine_library}|${list_engine_library}\n  expected: ProbeCore|ProbeDev|Engine;ProbeHostMain")
endif()
# 이 트리의 선언: 구성이 선언하지 않는 것(테스트 전용 FuzzSaveHeaderCore · 개발 전용 DevTools)도 든다.
foreach(expected IN ITEMS "SW_PROGRAM_MODULE_NAMES:FuzzSaveHeaderCore" "SW_DEV_ENGINE_LIBRARY_NAMES:DevTools" "SW_ENGINE_LIBRARY_NAMES:AppMain" "SW_ENGINE_LIBRARY_NAMES:DevTools")
	string(REPLACE ":" ";" expected "${expected}")
	list(GET expected 0 list_name)
	list(GET expected 1 library)
	if(NOT library IN_LIST ${list_name})
		sw_log(Test FATAL_ERROR "RunStaleModuleOutputs: ${library} is not in ${list_name} (${${list_name}}) - the declaration lines of this tree were not read")
	endif()
endforeach()
sw_get_module_group(EngineDev engine_dev_group)
sw_get_module_group(GameHost game_host_group)
if(NOT engine_dev_group STREQUAL "Dev" OR NOT game_host_group STREQUAL "Engine")
	sw_log(Test FATAL_ERROR "RunStaleModuleOutputs: output group differs - EngineDev '${engine_dev_group}' (Dev), GameHost '${game_host_group}' (Engine)")
endif()

set(CMAKE_BINARY_DIR "${WORK_DIR}")
set(bin "${WORK_DIR}/Bin")
set_property(GLOBAL PROPERTY SW_MODULE_NAMES "Game_On;Game_Off;RHI_Off;GameFramework")
set_property(GLOBAL PROPERTY SW_MODULE_Game_On_KIND "Kit")
set_property(GLOBAL PROPERTY SW_MODULE_Game_Off_KIND "Kit")
set_property(GLOBAL PROPERTY SW_MODULE_RHI_Off_KIND "RHI")
set_property(GLOBAL PROPERTY SW_MODULE_GameFramework_KIND "GameFramework")
set(list_active Game_On GameFramework)

# PREFIX 는 공유 라이브러리 접두, IMAGE_SUFFIX 는 그 플랫폼의 이미지 확장자다.
function(sw_require_stale_outputs_internal PREFIX IMAGE_SUFFIX)
	file(REMOVE_RECURSE "${WORK_DIR}")
	set(CMAKE_SHARED_LIBRARY_PREFIX "${PREFIX}")
	set(CMAKE_SHARED_MODULE_PREFIX "${PREFIX}")

	set(list_expected_stale
		"${bin}/Modules/Game/Game_Off${IMAGE_SUFFIX}"         # 꺼진 모듈
		"${bin}/Modules/RHI/${PREFIX}RHI_Off${IMAGE_SUFFIX}"  # 꺼진 모듈(플랫폼 접두 이름)
		"${bin}/Modules/Game_On${IMAGE_SUFFIX}"               # 성격 폴더를 두기 전의 자리
		"${bin}/Modules/Engine${IMAGE_SUFFIX}"
		"${bin}/Modules/Dev/Engine${IMAGE_SUFFIX}"            # 다른 성격 폴더
		"${bin}/GameFramework${IMAGE_SUFFIX}"                 # `Bin` 의 옛 자리
		"${bin}/OnlineLoadBotCore${IMAGE_SUFFIX}"             # 프로그램 모듈(`SW_PROGRAM_MODULE_NAMES`)의 `Bin` 옛 자리
		"${bin}/ClientOnlyTypes.json"                         # 옛 자리 파일(`SW_RETIRED_BIN_FILES`)
		"${bin}/NodeEditor.json"
		"${bin}/ModuleTable.txt"
		"${bin}/SourceTree.txt"
		"${bin}/VkLayer_khronos_validation.json"
		"${bin}/Game_On${IMAGE_SUFFIX}"                       # 제 폴더(`Bin/Modules/Game`) 밖, 옛 자리
		"${bin}/Game_On.module.json"                          # 옛 매니페스트 사본
		"${bin}/Modules/Game_On.module.json"
		"${bin}/Engine.pdb"                                   # `Bin/Symbols/Engine` 에 같은 이름이 있다
		"${bin}/Engine.dll"                                   # Engine 계열(`SW_ENGINE_LIBRARY_NAMES`)의 `Bin` 옛 자리
		"${bin}/AppMain${IMAGE_SUFFIX}"                       # 호스트 코드 이미지도 같다
		"${bin}/zlib1.dll"                                    # 옛 applocal 이 실행 파일 옆에 둔 서드파티 사본(`Bin` 최상위 DLL)
		"${bin}/dxcompiler.dll"
		"${bin}/libdxcompiler.so"                             # `Bin/ThirdParty` 로 옮긴 옛 자리 파일(`SW_RETIRED_BIN_FILES`)
		"${bin}/tint.exe"
		"${bin}/Modules/zlib1.dll"                            # `Bin/ThirdParty` 에 같은 이름이 있는 두 번째 사본
		"${bin}/Modules/Game/zlib1.dll"
	)
	set(list_expected_unknown
		"${bin}/Modules/Game_Removed${IMAGE_SUFFIX}"          # 모듈 이름 꼴이지만 명단에 없다
		"${bin}/Modules/Game/Game_On_temp_1${IMAGE_SUFFIX}"
		"${bin}/Modules/brotlicommon.dll"                     # `Bin/ThirdParty` 에 짝이 없는 DLL — 무엇이 만들었는지 모른다
	)
	set(list_expected_kept
		"${bin}/Modules/Game/Game_On${IMAGE_SUFFIX}"
		"${bin}/Modules/Game/${PREFIX}Game_On${IMAGE_SUFFIX}"
		"${bin}/Modules/Game/GameFramework${IMAGE_SUFFIX}"
		"${bin}/Modules/Dev/OnlineLoadBotCore${IMAGE_SUFFIX}" # 명단 밖이지만 프로그램 모듈이라 모르는 파일이 아니다
		"${bin}/Modules/Engine/Engine${IMAGE_SUFFIX}"         # Engine 계열 · 호스트 코드 이미지의 제 자리
		"${bin}/Modules/Engine/${PREFIX}Engine${IMAGE_SUFFIX}"
		"${bin}/Modules/Engine/AppMain${IMAGE_SUFFIX}"
		"${bin}/clang_rt.asan_dynamic-x86_64.dll"             # 계측한 실행 파일이 import 하는 런타임 — `Bin` 최상위에 남는 유일한 DLL
		"${bin}/SomethingTest.exe"                            # 이름 끝 `Test` 로 지우지 않는다
		"${bin}/ThirdParty/zlib1.dll"
		"${bin}/Symbols/Engine/Engine.pdb"
	)
	list(REMOVE_DUPLICATES list_expected_kept)
	foreach(path IN LISTS list_expected_stale list_expected_unknown list_expected_kept)
		file(WRITE "${path}" "")
	endforeach()

	sw_find_stale_module_outputs("${list_active}" list_stale list_unknown)
	list(SORT list_stale)
	list(SORT list_unknown)
	list(SORT list_expected_stale)
	list(SORT list_expected_unknown)
	if(NOT list_stale STREQUAL list_expected_stale)
		sw_log(Test FATAL_ERROR "RunStaleModuleOutputs(prefix '${PREFIX}'): stale list differs\n  got:      ${list_stale}\n  expected: ${list_expected_stale}")
	endif()
	if(NOT list_unknown STREQUAL list_expected_unknown)
		sw_log(Test FATAL_ERROR "RunStaleModuleOutputs(prefix '${PREFIX}'): unknown list differs\n  got:      ${list_unknown}\n  expected: ${list_expected_unknown}")
	endif()

	# 모르는 파일의 경고는 위 목록이 정한다. 테스트 로그에 경고가 남지 않게 지우고 나서 지우기를 돌린다.
	file(REMOVE ${list_expected_unknown})
	sw_remove_stale_binary_outputs("${list_active}")
	foreach(path IN LISTS list_expected_stale)
		if(EXISTS "${path}")
			sw_log(Test FATAL_ERROR "RunStaleModuleOutputs(prefix '${PREFIX}'): stale output was not removed: ${path}")
		endif()
	endforeach()
	foreach(path IN LISTS list_expected_kept)
		if(NOT EXISTS "${path}")
			sw_log(Test FATAL_ERROR "RunStaleModuleOutputs(prefix '${PREFIX}'): removed a file that is not a stale module output: ${path}")
		endif()
	endforeach()
endfunction()

# 배포 구성은 파일이 하나도 없는 `Bin/Modules` · `Bin/ThirdParty` 를 폴더째 지우고 파일이 남은 쪽은 둔다. 개발 구성은 빈 폴더를 그대로 둔다(구성 때 만드는 폴더다 — OutputLayout.cmake).
function(sw_require_shipping_empty_folders_removed_internal)
	file(REMOVE_RECURSE "${WORK_DIR}")
	file(MAKE_DIRECTORY "${bin}/Modules/Engine" "${bin}/Modules/Game" "${bin}/ThirdParty")
	file(WRITE "${bin}/App" "")
	sw_remove_stale_binary_outputs("${list_active}")
	if(NOT IS_DIRECTORY "${bin}/Modules/Engine" OR NOT IS_DIRECTORY "${bin}/ThirdParty")
		sw_log(Test FATAL_ERROR "RunStaleModuleOutputs: 개발 구성이 빈 Bin/Modules · Bin/ThirdParty 폴더를 지웠다")
	endif()

	set(SW_SHIPPING_BUILD ON)
	file(WRITE "${bin}/ThirdParty/libvulkan.so.1" "")
	sw_remove_stale_binary_outputs("${list_active}")
	if(EXISTS "${bin}/Modules")
		sw_log(Test FATAL_ERROR "RunStaleModuleOutputs: 배포 구성에 빈 Bin/Modules 폴더가 남았다")
	endif()
	if(NOT EXISTS "${bin}/ThirdParty/libvulkan.so.1" OR NOT EXISTS "${bin}/App")
		sw_log(Test FATAL_ERROR "RunStaleModuleOutputs: 배포 구성이 빈 폴더를 지우면서 파일을 지웠다")
	endif()
	file(REMOVE "${bin}/ThirdParty/libvulkan.so.1")
	sw_remove_stale_binary_outputs("${list_active}")
	if(EXISTS "${bin}/ThirdParty")
		sw_log(Test FATAL_ERROR "RunStaleModuleOutputs: 배포 구성에 빈 Bin/ThirdParty 폴더가 남았다")
	endif()
endfunction()

sw_require_stale_outputs_internal("lib" ".so")
sw_require_stale_outputs_internal("" ".dll")
sw_require_shipping_empty_folders_removed_internal()
file(REMOVE_RECURSE "${WORK_DIR}")
sw_log(Test STATUS "RunStaleModuleOutputs: passed")
