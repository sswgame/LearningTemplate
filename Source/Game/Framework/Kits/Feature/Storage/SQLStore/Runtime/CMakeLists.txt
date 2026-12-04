# ==============================================================================
# @file Source/Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/CMakeLists.txt
# @brief SQL 저장 키트(공유) — 드라이버 레지스트리 · 마이그레이션 실행기 · SQLite 드라이버(드라이버 계약 · 연결 풀은 런타임 Foundation/SQL)
# ==============================================================================

sw_add_game_framework_kit(GF_SQLStore)
if(NOT TARGET GF_SQLStore)
	return()
endif()
# sqlite3.h 는 Driver/SQLite 에서만 include 한다 — 링크도 이 파일에서만.
find_package(unofficial-sqlite3 CONFIG REQUIRED)
target_link_libraries(GF_SQLStore PRIVATE unofficial::sqlite3::sqlite3)
