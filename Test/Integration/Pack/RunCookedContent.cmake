# 개발 구성의 쿠킹본 실행(`-cooked-content`)을 한 바퀴 돈다 — 배포 읽기 경로(팩만 · 미리 구운 셰이더 · 이진 번역 표)를 배포 빌드 없이 돌려 본다.
#   1) `--cook-all` 이 게임(Hub) · 백엔드 하나(-dx12)의 스테이징과 팩을 굽는다. 스테이징은 상대 경로(`../Intermediate/Cook/Cooked`)로 넘긴다 — `..` 가 남은 스테이징 경로를
#      포함 판정이 밖으로 봐 셰이더 바이너리 · 번역 표가 팩에서 통째로 빠지던 결함(명령줄 경로의 `..` 를 풀지 않았다 — `AbsolutePath::tryResolve`)을 이 길이 잡는다.
#      팩은 실행 파일 옆(`Bin/Packs`) 하나다 — 쿠킹본 실행이 그 자리만 읽는다(`ProcessRoots::_packs`). 스테이징은 CookAssets 와 같은 `<빌드>/Intermediate/Cook/Cooked` 라 바뀐 것만 다시 굽는다.
#   2) 구운 팩으로 기동해 셀 스트리밍 시나리오를 돈다(셀은 쿠킹본에만 있다 — 소스 콘텐츠로는 스트리밍을 지나지 않는다).
#   3) DLC 팩을 지우고 `--cook-dlc` 로 그 DLC 만 다시 굽는다 — DLC 팩이 생기고 본편 팩의 바이트는 그대로여야 한다(따로 배포하는 길).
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
	ARGS -scenario=dev/game/automation/testbed/load/streaming_cells.scenario.xml -cooked-content -dx12)

set(dlc_name winter_larder)
set(dlc_app_id 1000001) # Content/game/hub/dlc/winter_larder/resource/winter_larder.pack.xml 의 dlcAppID — 다르면 산 플레이어의 시나리오가 진다
set(dlc_pack "${BIN_DIR}/Packs/dlc/dlc_${dlc_name}.pack")
set(list_base_pack engine/engine.pack common/common.pack game/game.pack)
if(NOT EXISTS "${dlc_pack}")
	sw_log(Test FATAL_ERROR "Pack.CookedContent: --cook-all did not write ${dlc_pack}")
endif()
file(REMOVE_RECURSE "${BIN_DIR}/Packs/dlc")
foreach(base_pack IN LISTS list_base_pack)
	file(SHA256 "${BIN_DIR}/Packs/${base_pack}" hash_before_${base_pack})
endforeach()
sw_run_app_step(Pack.CookedContent.cookdlc WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS --cook-packs --cook-dlc=${dlc_name} --cooked-dir=../Intermediate/Cook/Cooked --pack-dir=./Packs -dx12)
if(NOT EXISTS "${dlc_pack}")
	sw_log(Test FATAL_ERROR "Pack.CookedContent: --cook-dlc=${dlc_name} did not write ${dlc_pack}")
endif()
foreach(base_pack IN LISTS list_base_pack)
	file(SHA256 "${BIN_DIR}/Packs/${base_pack}" hash_after)
	if(NOT hash_after STREQUAL hash_before_${base_pack})
		sw_log(Test FATAL_ERROR "Pack.CookedContent: --cook-dlc=${dlc_name} rewrote the base pack ${base_pack}")
	endif()
endforeach()

sw_run_app_step(Pack.CookedContent.owned WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS -scenario=${OWNED_SCENARIO} -cooked-content -own-dlc=${dlc_app_id} -dx12)
sw_run_app_step(Pack.CookedContent.notowned WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS -scenario=${NOT_OWNED_SCENARIO} -cooked-content -dx12)
