# ==============================================================================
# @file ThirdParty/alembic/CMakeLists.txt
# @brief Alembic(BSD-3-Clause, Imath 와 함께) — DCC 가 내보낸 머리카락 곡선(.abc) 임포트(`StrandGroomImporter`). 에디터만 링크한다(배포물에 싣지 않는다).
# ==============================================================================

# 에디터를 짓지 않는 정적 모듈 구성(배포 · 웹 · Android)은 찾지 않는다 — vcpkg 도 데스크톱에만 깐다.
if(SW_STATIC_MODULES)
	return()
endif()

sw_add_vcpkg_package(
	NAME alembic
	PACKAGE Alembic
	CONFIG_TARGET Alembic::Alembic
)
