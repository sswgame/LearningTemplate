# 개발 구성의 쿠킹본 실행(`-cooked-content`)을 한 바퀴 돈다 — 배포 읽기 경로(팩만 · 미리 구운 셰이더 · 이진 번역 표)를 배포 빌드 없이 돌려 본다.
#   1) `--cook-all` 이 게임(Hub) · 백엔드 하나(-dx12)의 스테이징과 팩을 굽는다. 스테이징은 상대 경로(`../Intermediate/Cook/Cooked`)로 넘긴다 — `..` 가 남은 스테이징 경로를
#      포함 판정이 밖으로 봐 셰이더 바이너리 · 번역 표가 팩에서 통째로 빠지던 결함(명령줄 경로의 `..` 를 풀지 않았다 — `AbsolutePath::tryResolve`)을 이 길이 잡는다.
#      팩은 실행 파일 옆(`Bin/Packs`) 하나다 — 쿠킹본 실행이 그 자리만 읽는다(`ProcessRoots::_packs`). 스테이징은 CookAssets 와 같은 `<빌드>/Intermediate/Cook/Cooked` 라 바뀐 것만 다시 굽는다.
#   2) 구운 팩으로 기동해 셀 스트리밍 시나리오를 돈다. 셀 파일을 읽는 길은 여기뿐이다(소스 콘텐츠 실행은 메모리에서 나눈다). 시나리오가 `Memory.LiveBytes` 를 단언해 `-memory-tracking` 이 필요하다.
#   3) DLC 팩을 지우고 `--cook-dlc` 로 그 DLC 만 다시 굽는다 — DLC 팩이 생기고 팩 폴더의 나머지 파일(본편 팩 · 형제 팩 · 청크 · 빌드 기록)은 늘지도 줄지도 바뀌지도 않아야 한다(따로 배포하는 길).
#   4) 그 DLC 를 산 플레이어(`-own-dlc`)와 사지 않은 플레이어로 한 번씩 띄워, 산 쪽에서만 DLC 의 데이터가 읽히는지 본다.
# 입력: APP · BIN_DIR · LOG_DIR(절대 경로) · SKIP_CODE(시나리오의 건너뜀 종료 코드 — 그대로 돌려준다) · OWNED_SCENARIO · NOT_OWNED_SCENARIO(4 의 시나리오, 에셋 id).

include("${CMAKE_CURRENT_LIST_DIR}/../AppStep.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
sw_require_script_args(SCRIPT RunCookedContent NON_EMPTY APP BIN_DIR LOG_DIR SKIP_CODE OWNED_SCENARIO NOT_OWNED_SCENARIO)
file(MAKE_DIRECTORY "${LOG_DIR}")

sw_run_app_step(Pack.CookedContent.cook WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS --cook-all --cooked-dir=../Intermediate/Cook/Cooked --pack-dir=./Packs -dx12)
sw_run_app_step(Pack.CookedContent.run WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS -scenario=dev/game/automation/testbed/load/streaming_cells.scenario.xml -cooked-content -memory-tracking -dx12)

set(dlc_name winter_larder)
set(dlc_app_id 1000001) # Content/game/hub/dlc/winter_larder/resource/winter_larder.pack.xml 의 dlcAppID — 다르면 산 플레이어의 시나리오가 진다
set(dlc_pack "${BIN_DIR}/Packs/dlc/dlc_${dlc_name}.pack")

# 팩 폴더에서 이 DLC 의 것(이름에 `dlc_<이름>` — 개발 전용 팩 · 청크 포함)을 뺀 파일마다 "<SHA256> <상대 경로>" 한 줄을 모은다.
function(sw_read_base_file_hashes_internal out_list)
	file(GLOB_RECURSE list_file RELATIVE "${BIN_DIR}/Packs" "${BIN_DIR}/Packs/*")
	list(FILTER list_file EXCLUDE REGEX "dlc_${dlc_name}")
	list(SORT list_file)
	set(list_hash "")
	foreach(file IN LISTS list_file)
		file(SHA256 "${BIN_DIR}/Packs/${file}" hash)
		list(APPEND list_hash "${hash} ${file}")
	endforeach()
	set(${out_list} "${list_hash}" PARENT_SCOPE)
endfunction()

if(NOT EXISTS "${dlc_pack}")
	sw_log(Test FATAL_ERROR "Pack.CookedContent: --cook-all did not write ${dlc_pack}")
endif()
file(REMOVE_RECURSE "${BIN_DIR}/Packs/dlc")
sw_read_base_file_hashes_internal(list_hash_before)
if(NOT list_hash_before MATCHES "game/game\\.pack")
	sw_log(Test FATAL_ERROR "Pack.CookedContent: ${BIN_DIR}/Packs has no game/game.pack to compare")
endif()
sw_run_app_step(Pack.CookedContent.cookdlc WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS --cook-packs --cook-dlc=${dlc_name} --cooked-dir=../Intermediate/Cook/Cooked --pack-dir=./Packs -dx12)
if(NOT EXISTS "${dlc_pack}")
	sw_log(Test FATAL_ERROR "Pack.CookedContent: --cook-dlc=${dlc_name} did not write ${dlc_pack}")
endif()
sw_read_base_file_hashes_internal(list_hash_after)
if(NOT list_hash_after STREQUAL list_hash_before)
	set(list_changed ${list_hash_before} ${list_hash_after})
	foreach(line IN LISTS list_hash_before)
		if(line IN_LIST list_hash_after)
			list(REMOVE_ITEM list_changed "${line}")
		endif()
	endforeach()
	sw_log(Test FATAL_ERROR "Pack.CookedContent: --cook-dlc=${dlc_name} changed files outside the DLC: ${list_changed}")
endif()

sw_run_app_step(Pack.CookedContent.owned WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS -scenario=${OWNED_SCENARIO} -cooked-content -own-dlc=${dlc_app_id} -dx12)
sw_run_app_step(Pack.CookedContent.notowned WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS -scenario=${NOT_OWNED_SCENARIO} -cooked-content -dx12)
