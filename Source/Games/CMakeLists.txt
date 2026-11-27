# ==============================================================================
# @file Source/Games/CMakeLists.txt
# @brief 활성 게임 팩 → 타깃 SWGame_<게임>, 모듈 이름 · 산출물은 SWGame(`Bin/Modules/SWGame`, App HotReload / Shipping 링크)
# @details 게임은 Playground 하나다(구성 검사 `cmake/Modules/Config/BuildOptions.cmake`). App HotReload 는 모듈 이름을, Shipping 정적 링크는 전역 속성 SW_ACTIVE_GAME_TARGET 을 본다.
# ==============================================================================

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${SW_ACTIVE_GAME}/CMakeLists.txt")
	message(FATAL_ERROR "SW_ACTIVE_GAME='${SW_ACTIVE_GAME}' has no CMakeLists.txt under Source/Games/ (an existing build cache keeps the old value: cmake --preset <preset> -DSW_ACTIVE_GAME=Playground)")
endif()

message(STATUS "[Games] SW_ACTIVE_GAME=${SW_ACTIVE_GAME} -> target SWGame_${SW_ACTIVE_GAME} (Bin/Modules/SWGame)")
add_subdirectory(${SW_ACTIVE_GAME})

# 등록은 여기서 하지 않는다 — 타겟을 **만드는** `sw_add_game_module` 이 한다
# (`cmake/Modules/Build/ModuleRegistry.cmake` 의 "동적 모듈 레지스트리"). 호출부가 등록하면
# 새 모듈이 조용히 빠진다.
