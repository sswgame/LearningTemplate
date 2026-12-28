# ==============================================================================
# @file Source/Game/CMakeLists.txt
# @brief 게임 층 — 장르 공통 틀과 키트(Framework), 게임 프로젝트(Samples), 에디터 확장을 묶는다
# @details 언리얼은 게임 프로젝트를 `Samples/Games` 에 두고 엔진 쪽 게임 틀(GameFramework)과 가른다. 여기는 Framework 를 먼저 짓는다(게임 모듈이 링크한다).
# ==============================================================================

add_subdirectory(Framework)
add_subdirectory(Samples)

# 에디터 확장(매니페스트 종류 EditorExtension) — GameFramework · 키트 폴더의 `Editor/` 와 여러 키트를 잇는 `Framework/Plugin/Editor/<이름>/` 모두. 링크하는 키트가 선 뒤다.
sw_add_modules_of_type(EditorExtension)
