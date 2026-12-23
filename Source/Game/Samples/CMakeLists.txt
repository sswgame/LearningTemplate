# ==============================================================================
# @file Source/Game/Samples/CMakeLists.txt
# @brief 게임 팩 → 타깃 SWGame_<게임>, 모듈 이름 · 산출물은 SWGame(`Bin/Modules/SWGame`, App HotReload / Shipping 링크)
# @details 게임은 Hub(`SW_GAME_NAME`) 하나다(구성 검사 `cmake/Modules/Config/GenerateConfigConstants.cmake`). App HotReload 는 모듈 이름을, Shipping 정적 링크는 전역 속성 SW_ACTIVE_GAME_TARGET 을 본다.
# ==============================================================================

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${SW_GAME_NAME}/CMakeLists.txt")
	sw_log(Module FATAL_ERROR "SW_GAME_NAME='${SW_GAME_NAME}' has no CMakeLists.txt under Source/Game/Samples/")
endif()

sw_log(Module STATUS "Games: SW_GAME_NAME=${SW_GAME_NAME} -> target SWGame_${SW_GAME_NAME} (Bin/Modules/SWGame)")
add_subdirectory(${SW_GAME_NAME})

# 등록은 여기서 하지 않는다 — 타겟을 **만드는** `sw_add_game_module` 이 한다
# (`cmake/Modules/Build/ModuleRegistry.cmake` 의 "동적 모듈 레지스트리"). 호출부가 등록하면
# 새 모듈이 조용히 빠진다.
