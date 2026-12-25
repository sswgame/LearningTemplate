# ==============================================================================
# @file Source/Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/CMakeLists.txt
# @brief 키트 설명은 이 폴더 매니페스트(*.module.json)의 _description 이 정본이다
# ==============================================================================

sw_add_game_framework_kit(Game_SQLStore)
if(NOT TARGET Game_SQLStore)
	return()
endif()
# sqlite3.h 는 SQLiteDriver.cpp 에서만 include 한다 — 링크도 이 파일에서만.
find_package(unofficial-sqlite3 CONFIG REQUIRED)
target_link_libraries(Game_SQLStore PRIVATE unofficial::sqlite3::sqlite3)
