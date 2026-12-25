# 리타깃 베이크(`App --bake-retarget=<프로필>,<원본 클립>,<출력 클립>`)를 한 번 돈다 — 커밋된 프로필 knight_to_minion 으로 기사 클립 하나를 미니언 스켈레톤에 굽는다.
# 클립은 임포트 산출물(`common/animation/imported/<해시>.animclip`)이라 이름이 고정되지 않는다 — 기사 애님셋(임포트가 `Content/` 에 쓴다, 고정 단계 `Import.assets` 뒤)의 첫 클립을 쓴다.
# 판정: 종료 0, 출력 클립 파일이 비어 있지 않다.
# 입력: APP · CONTENT_DIR(콘텐츠 뿌리 `Content`) · OUT_DIR · LOG_DIR(절대 경로).

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../AppStep.cmake")
sw_require_script_args(SCRIPT RunBakeRetarget NON_EMPTY APP CONTENT_DIR OUT_DIR LOG_DIR)
set(profile "common/rigs/kaykit/knight_to_minion.retarget.xml")
set(animset "${CONTENT_DIR}/common/resource/models/kaykit/knight/knight/knight.animset.xml")
set(out_clip "${OUT_DIR}/knight_on_minion.animclip")
file(REMOVE_RECURSE "${OUT_DIR}")
file(MAKE_DIRECTORY "${OUT_DIR}" "${LOG_DIR}")
if(NOT EXISTS "${animset}")
	sw_log(Test FATAL_ERROR "${animset} is missing - the model import (Import.assets) writes it")
endif()
file(READ "${animset}" animset_text)
if(NOT animset_text MATCHES "path=\"([^\"]+\.animclip)\"")
	sw_log(Test FATAL_ERROR "${animset} names no .animclip")
endif()
set(source_clip "${CMAKE_MATCH_1}")

sw_run_app_step(Tool.BakeRetarget ARGS "--bake-retarget=${profile},${source_clip},${out_clip}")
if(EXISTS "${out_clip}")
	file(SIZE "${out_clip}" out_size)
endif()
if(NOT EXISTS "${out_clip}" OR out_size EQUAL 0)
	sw_log(Test FATAL_ERROR "--bake-retarget did not write a clip to ${out_clip}")
endif()
