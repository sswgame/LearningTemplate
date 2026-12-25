# ==============================================================================
# @file Source/Game/Framework/Kits/Feature/Storage/SQLStore/Server/CMakeLists.txt
# @brief 키트 설명은 이 폴더 매니페스트(*.module.json)의 _description 이 정본이다
# ==============================================================================

sw_add_game_framework_kit(Game_Server_SQLStore)
if(NOT TARGET Game_Server_SQLStore)
	return()
endif()
# libpq-fe.h 는 PostgresDriver.cpp 에서만 include 한다 — 링크도 이 파일에서만.
find_package(PostgreSQL REQUIRED)
target_link_libraries(Game_Server_SQLStore PRIVATE PostgreSQL::PostgreSQL)
