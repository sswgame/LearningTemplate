# ==============================================================================
# @file Source/Game/Framework/CMakeLists.txt
# @brief 장르 비의존 게임플레이 프레임워크 (Dev: SHARED / Shipping: STATIC)
# ==============================================================================

# ------------------------------------------------------------------------------
# 1) GameFramework — 모듈 라이브러리 기본값은 sw_add_module_library(cmake/Modules/Build/ModuleLibrary.cmake). Kits/ 는 키트마다 따로 짓는다.
# ------------------------------------------------------------------------------
sw_skip_inactive_module(GameFramework skip_game_framework)
if(skip_game_framework)
	return()
endif()

sw_glob_source_tree(list_game_framework_source RECURSE "*.cpp" "*.c" "*.h" "*.hpp")
list(FILTER list_game_framework_source EXCLUDE REGEX "Kits/")
# 에디터 확장(Plugin/Editor/)은 따로 짓는 모듈이다(Game_EditorPlugin_<이름>) - GameFramework DLL(배포본 포함)에 섞지 않는다.
list(FILTER list_game_framework_source EXCLUDE REGEX "Plugin/")
# 클라이언트 전용 소스(Client/ — HUD · 마커 · 로딩 화면)는 전용 서버가, 서버 전용 소스(Server/ — 온라인 서버 조립, 서비스 호스트 · 메모리 저장소 · 캐시 · 버스 구현)는
# 클라이언트 구성이, 개발 전용 소스는 배포가 짓지 않는다. 층 부분(아래 1-1)도 이 목록에서 고르므로 같이 빠진다(구성의 표 — cmake/Modules/Build/ExcludedSources.cmake).
sw_filter_configuration_sources(list_game_framework_source)

# 리플렉션 대상 헤더는 소스와 **같은 목록**에서 고른다. 주의: 폴더를 이름으로 적어 모으면 최상위 폴더를 하나 더 만들 때 그 안의 REFLECT() 타입이
# 조용히 등록되지 않는다 — 컴파일은 되고 역직렬화만 실패하므로 찾기 어렵다. (자동 훑기를 쓰지 않는 이유: 폴더 재귀가 Kits/ 까지 내려간다.)
# 확장자는 리플렉션 입력 판정(`sw_get_reflection_input_regex`)에서 온다. .cpp 는 그중 REFLECT · ENUM 이 든 것만 입력이 된다(`sw_add_reflection_step`).
sw_get_reflection_input_regex(reflection_input_regex)
set(list_game_framework_header ${list_game_framework_source})
list(FILTER list_game_framework_header INCLUDE REGEX "${reflection_input_regex}")

# ------------------------------------------------------------------------------
# 1-1) 층 — Runtime 의 파일마다 층(Config/Build/Layers/GameFrameworkLayers.toml → configure 가 GameFrameworkLayers.cmake 로)을 정하고, 층의 .cpp 는
#      아래 2) 의 층 부분(`GameFrameworkLayer<N>`)이 짓는다. GameFramework 타깃 자신은 헤더 · 리플렉션 산출물 · Runtime 밖(Client · 루트) 소스만 든다.
# ------------------------------------------------------------------------------
sw_split_layer_sources(GameFramework list_game_framework_source)

sw_add_module_library(GameFramework
	DEV_TYPE SHARED
	EXPORTS GAME
	LOG_TAG "GameFramework"
	FOLDER "Source/Game/Framework"
	SOURCES ${list_game_framework_source}
	LINK_PUBLIC Engine sw_public_source_includes
	REFLECTION_HEADERS ${list_game_framework_header}
)
# 로컬 저장의 장치 키(Runtime/Base/Save/Local/LocalDeviceKeyProvider)는 Windows DPAPI 로 감싼다.
if(WIN32)
	target_link_libraries(GameFramework PRIVATE crypt32)
endif()

# 네트워크 보안 — OpenSSL 4(TLS 1.3 · X25519 · AEAD · HKDF · Argon2id). 헤더는 Runtime/Online/Security/OpenSSL 에서만 include 하고
# 링크도 여기서만 한다 — Engine.dll 은 libssl · libcrypto 를 모른다. Core · 키트 · 게임은 Foundation/Network/Security/INetSecurityProvider.h 와
# Runtime/Online/Security/NetSecurity.h 만 본다. x64-windows 는 DLL 두 개(libssl-4-x64 · libcrypto-4-x64), 리눅스는 정적.
target_link_libraries(GameFramework PRIVATE openssl)

# ------------------------------------------------------------------------------
# 2) 층 부분 — 층마다 OBJECT 라이브러리 `GameFrameworkLayer<N>`(오브젝트는 GameFramework 이미지 안, ModuleLibrary.cmake).
# ------------------------------------------------------------------------------
sw_add_layer_parts(GameFramework)

# ------------------------------------------------------------------------------
# 3) 장르 키트(매니페스트 종류 Kit) — 목록이 없다. 폴더와 매니페스트를 놓으면 짓는다(뼈대 `py -3 -m Scripts create-kit`, 폴더 규칙 docs/agents/FolderLayout.md).
# ------------------------------------------------------------------------------
sw_add_modules_of_type(Kit)
