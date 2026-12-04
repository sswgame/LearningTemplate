# ==============================================================================
# @file Source/Game/CMakeLists.txt
# @brief 게임 층 — 장르 공통 틀과 키트(Framework), 게임 프로젝트(Samples)를 묶는다
# @details 언리얼은 게임 프로젝트를 `Samples/Games` 에 두고 엔진 쪽 게임 틀(GameFramework)과 가른다. 여기는 Framework 를 먼저 짓는다(게임 모듈이 링크한다).
# ==============================================================================

add_subdirectory(Framework)
add_subdirectory(Samples)
