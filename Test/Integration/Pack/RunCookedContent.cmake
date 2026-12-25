# 개발 구성의 쿠킹본 실행(`-cooked-content`)을 한 바퀴 돈다 — 배포 읽기 경로(팩만 · 미리 구운 셰이더 · 이진 번역 표)를 배포 빌드 없이 돌려 본다.
#   1) `--cook-all` 이 게임(Hub) · 백엔드 하나(-dx12)의 스테이징과 팩을 굽는다. 스테이징은 상대 경로(`../Intermediate/Cook/Cooked`)로 넘긴다 — `..` 가 남은 스테이징 경로를
#      포함 판정이 밖으로 봐 셰이더 바이너리 · 번역 표가 팩에서 통째로 빠지던 결함(명령줄 경로의 `..` 를 풀지 않았다 — `AbsolutePath::tryResolve`)을 이 길이 잡는다.
#      팩은 실행 파일 옆(`Bin/Packs`) 하나다 — 쿠킹본 실행이 그 자리만 읽는다(`ProcessRoots::_packs`). 스테이징은 CookAssets 와 같은 `<빌드>/Intermediate/Cook/Cooked` 라 바뀐 것만 다시 굽는다.
#   2) 구운 팩으로 기동해 셀 스트리밍 시나리오를 돈다. 셀 파일을 읽는 길은 여기뿐이다(소스 콘텐츠 실행은 메모리에서 나눈다). 시나리오가 `Memory.LiveBytes` 를 단언해 `-memory-tracking` 이 필요하다.
# 입력: APP · BIN_DIR · LOG_DIR(절대 경로) · SKIP_CODE(시나리오의 건너뜀 종료 코드 — 그대로 돌려준다).

include("${CMAKE_CURRENT_LIST_DIR}/../AppStep.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
sw_require_script_args(SCRIPT RunCookedContent NON_EMPTY APP BIN_DIR LOG_DIR SKIP_CODE)
file(MAKE_DIRECTORY "${LOG_DIR}")

sw_run_app_step(Pack.CookedContent.cook WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS --cook-all --cooked-dir=../Intermediate/Cook/Cooked --pack-dir=./Packs -dx12)
sw_run_app_step(Pack.CookedContent.run WORKING_DIRECTORY "${BIN_DIR}" SKIP_CODE ${SKIP_CODE}
	ARGS -scenario=dev/game/automation/testbed/load/streaming_cells.scenario.xml -cooked-content -memory-tracking -dx12)
