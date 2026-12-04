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
