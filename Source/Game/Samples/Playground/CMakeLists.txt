# ==============================================================================
# @file Source/Game/Samples/Playground/CMakeLists.txt
# @brief 엔진 기능 쇼케이스 · 자동화 시험대인 최소 SWGame — 키트는 콘텐츠가 쓰는 것만 매니페스트에 둔다(콘텐츠가 쓰는 컴포넌트의 모듈은 게임 의존이다, 언리얼 .uproject Plugins)
# ==============================================================================

sw_add_game_module(SWGame)

# 핫 리로드 확인 판 머리. 시나리오 단계 `<RebuildModule variant>`(Config/Dev/DevConfig.json:_moduleRebuildVariants)가 덮고, 시나리오 끝에 같은 표의 기본 글(_baseline)로 쓴다.
# 추적 소스를 고치지 않으려고 빌드 트리에 둔다. 파일이 없을 때만 쓴다: 다시 짓기의 ninja 가 CMake 를 다시 돌리면(GLOB 이 바뀌어서) 구성이 덮은 판을 기본 글로 되돌려,
# 시나리오가 판 100 을 지어 갈아 끼웠다(2026-11-29 골든 기록 실행). 판 머리 주인은 시나리오 실행기 하나다.
sw_require_json_value(sw_probe_header "${CMAKE_SOURCE_DIR}/Config/Dev/DevConfig.json" _moduleRebuildVariants _baseline _header)
sw_require_json_value(sw_probe_baseline "${CMAKE_SOURCE_DIR}/Config/Dev/DevConfig.json" _moduleRebuildVariants _baseline _text)
if(NOT EXISTS "${CMAKE_BINARY_DIR}/generated/${sw_probe_header}")
	file(WRITE "${CMAKE_BINARY_DIR}/generated/${sw_probe_header}" "${sw_probe_baseline}")
endif()
