# ==============================================================================
# @file Source/Dev/CMakeLists.txt
# @brief 개발 전용 모듈 묶음(언리얼 Developer 모듈 자리). 배포 구성은 셋 다 짓지 않는다.
# ==============================================================================

# Engine 이 맨 앞이다. Tools 와 키트 · 게임 모듈이 `if(TARGET EngineDev)` 로 링크를 고른다(`sw_link_engine_dev`).
# Game(GameFrameworkDev)은 GameFramework 보다 먼저 만들어진다. 링크 대상 이름은 생성 단계에서 풀리고, 런타임 적재 순서는 매니페스트 의존이 정한다.
# 하위마다 볼 수 있는 것이 다르다(TargetLayers.toml 가드): Engine · Tools 는 Game 을 보지 못하고 Game 만 GameFramework 를 본다.
add_subdirectory(Engine)
add_subdirectory(Tools)
add_subdirectory(Game)

# 개발 기능 DLL(매니페스트 종류 DevFeature, `SW_DEV_FEATURE`) — 목록은 매니페스트다(키트와 같다). 영역마다 DLL 하나이고 핫 리로드한다.
# 개발 기반(DevTools — 등록부 · 모듈 리로드 · 파일 감시)은 리로드하지 않는다. 정적 구성(웹 · Android 개발)은 모듈 레지스트리가 실행 파일에 통째로 링크한다.
sw_get_module_folders_of_kind(DevFeature list_dev_feature_directory)
foreach(dev_feature_directory IN LISTS list_dev_feature_directory)
	file(RELATIVE_PATH dev_feature_relative_directory "${CMAKE_CURRENT_SOURCE_DIR}" "${dev_feature_directory}")
	add_subdirectory(${dev_feature_relative_directory})
endforeach()
