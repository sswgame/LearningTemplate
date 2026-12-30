# ==============================================================================
# @file Source/Dev/CMakeLists.txt
# @brief 개발 전용 모듈 묶음(언리얼 Developer 모듈 자리). 배포 구성은 모두 짓지 않는다.
# ==============================================================================

# Engine 이 맨 앞이다. Tools 와 게임 모듈이 `if(TARGET EngineDev)` 로 링크를 고른다(`sw_link_dev_library`).
# 하위마다 볼 수 있는 것이 다르다(TargetLayers.toml 가드): Engine · Tools 는 게임 코드를 보지 못하고 개발 기능(Game · Features)만 GameFramework 를 본다.
add_subdirectory(Engine)
add_subdirectory(Tools)

# 개발 기능 DLL(매니페스트 종류 DevFeature) — 목록은 매니페스트다(키트와 같다). GameFramework 의 개발 몫(`Game/`, GameFrameworkDev)과 영역 · 키트마다(`Features/`) DLL 하나이고 핫 리로드한다.
# GameFramework 보다 먼저 만들어진다. 링크 대상 이름은 생성 단계에서 풀리고, 런타임 적재 순서는 매니페스트 의존이 정한다.
# 개발 기반(EngineDev · DevTools — 등록부 · 모듈 리로드 · 파일 감시)은 리로드하지 않는다. 정적 구성(웹 · Android 개발)은 모듈 레지스트리가 실행 파일에 통째로 링크한다.
sw_add_modules_of_type(DevFeature)
