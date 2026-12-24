# ==============================================================================
# @file cmake/Modules/Build/ExecutableTargets.cmake
# @brief 실행 파일의 링크 · 배치 규칙 — 리플렉션 정적 라이브러리 통째 링크 · App/Server 의존 · 실행 파일 만들기(프로세스 매니페스트) · Shipping 심볼 분리
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# ------------------------------------------------------------------------------
# 정적 라이브러리 통째 링크 — 리플렉션 등록기 보존
# ------------------------------------------------------------------------------
# 생성된 *.gen.cpp 의 등록기는 파일 스코프 static 객체(생성자가 전역 링크드 리스트에 자신을
# 매단다)라 외부에서 참조되는 심볼이 없다. Dev 는 Engine 이 DLL 이라 전부 로드되지만, Shipping 은
# 정적 라이브러리라 링커가 "아무도 참조 안 하는 오브젝트 파일" 을 통째로 버린다. 타입은
# (StaticType() 정의가 같은 파일에 있어) 살아남고 **열거형만 조용히 사라진다** — RHIEnums.gen.cpp
# 가 빠지면 RHIBackend · RHIFormat 이 등록되지 않아 EngineConfig 역직렬화가 기본값으로 떨어지고,
# 렌더패스 포맷이 전부 미상이 되며, findKeyByName 이 Unknown 만 내서 InputMap 바인딩이
# 하나도 안 붙고, SaveGame 의 리플렉션 왕복이 깨진다. 그래서 리플렉션을 담은 정적 라이브러리는
# 통째로 링크한다.
#
# 플래그는 링커마다 다르다. 주의: 한쪽(`/WHOLEARCHIVE`)만 `WIN32` 가드 안에 두면 리눅스 Shipping 은 등록된 열거형이
# 거의 없는 채로 테스트를 돈다 — 그리고 Engine 이 SHARED 인 구성만 돌려서는 재현되지 않는다.
#
#   | 링커                  | 플래그                                     |
#   | --------------------- | ------------------------------------------ |
#   | link.exe · lld-link   | `/WHOLEARCHIVE:<lib>`                      |
#   | GNU ld · lld · gold   | `--whole-archive <lib> --no-whole-archive` |
#
# 링크 옵션은 오브젝트보다 앞에 놓이지만 문제없다 — 통째로 올라온 멤버가 필요로 하는 심볼은 뒤에
# 오는 라이브러리가 채우고, 같은 아카이브가 뒤에 한 번 더 나와도 이미 올라온 멤버는 다시 올리지
# 않는다. STATIC 이 아닌 타겟(SHARED/MODULE/OBJECT)이나 없는 타겟은 조용히 건너뛴다 — 호출부가
# 구성마다 다른 목록을 그대로 넘겨도 되게.
function(sw_link_whole_archive_internal TARGET_NAME)
	foreach(refl_lib IN LISTS ARGN)
		if(NOT TARGET ${refl_lib})
			continue()
		endif()

		get_target_property(refl_lib_type ${refl_lib} TYPE)

		if(NOT refl_lib_type STREQUAL "STATIC_LIBRARY")
			continue()
		endif()

		# 링크 옵션만 걸면 그 라이브러리의 링크 의존(키트가 PRIVATE 로 링크한 서드파티 — Game_SQLStore 의 sqlite3 · Game_Server_SQLStore 의
		# libpq)이 따라오지 않는다. 타깃으로도 링크해 전이 의존을 링크 줄에 올린다(같은 아카이브가 한 번 더 나와도 이미 올라온 멤버는 다시 올리지 않는다).
		target_link_libraries(${TARGET_NAME} PRIVATE ${refl_lib})
		if(MSVC)
			# 링크 옵션으로 주면 명령줄에 그대로 실려 키트가 늘자 cmd 의 한도(8191 자)를 넘었다 — 라이브러리 기능으로 주면 응답 파일(.rsp)에 든다.
			set_property(TARGET ${TARGET_NAME} PROPERTY LINK_LIBRARY_OVERRIDE_${refl_lib} WHOLE_ARCHIVE)
		else()
			target_link_options(${TARGET_NAME} PRIVATE
				"LINKER:--whole-archive,$<TARGET_FILE:${refl_lib}>,--no-whole-archive")
		endif()
	endforeach()
endfunction()

# App의 런타임/플러그인/모듈 의존성을 구성합니다.
function(sw_configure_app_dependencies TARGET_NAME)
	if(NOT TARGET ${TARGET_NAME})
		return()
	endif()

	# 1) 동적 모듈은 App 보다 먼저 빌드되어야 한다 — App 이 런타임에 로드하기 때문이다. 이름을 적지 않는다: 레지스트리가 답한다.
	sw_add_dynamic_module_dependencies(${TARGET_NAME})
	sw_get_dynamic_modules(list_dynamic_module)
	# 링크는 코드를 든 타깃에 건다(Windows 는 `<이름>Main` 공유 라이브러리, 그 밖은 실행 파일 자신 — `sw_add_host_executable`).
	sw_get_host_code_target_internal(${TARGET_NAME} code_target)

	# 2) 정적 모듈 구성(SW_STATIC_MODULES — Shipping · 웹 · Android 개발)은 게임을 정적으로 링크하고, App 이 서면 에셋을 쿠킹한다.
	#    (Dev 는 모듈을 런타임에 `Bin/Modules` 에서 올려 링크하지 않는다 — 빌드 순서는 위 1) 이 이미 걸어 두었다.)
	#    개발 정적 구성의 쿠킹이 App 뒤인 이유: 씬 쿠킹이 App --cook-scenes 라서다. 반대로 걸면 깨끗한 트리에서 App 이
	#    없는 채로 쿠커가 돌아 죽는다(리눅스 CI). 기본 빌드(all)에 넣어 `cmake --build` 한 번이면 팩까지 선다(배포 · 교차는 호스트 개발 빌드가 굽는다).
	if(SW_STATIC_MODULES)
		get_property(active_game_target GLOBAL PROPERTY SW_ACTIVE_GAME_TARGET) # SWGame_<활성 게임>(`sw_add_game_module`)
		if(active_game_target AND TARGET ${active_game_target})
			target_link_libraries(${code_target} PRIVATE ${active_game_target})
		endif()

		# 3) 리플렉션을 담은 정적 라이브러리(Engine · GameFramework · 킷 · 게임)는 통째로 링크한다. 생성된 *.gen.cpp 의 등록기는 파일 범위
		#    static 객체라(생성자가 전역 연결 리스트에 자신을 매단다) 밖에서 참조하는 심볼이 없고, 정적 링크에서 링커는 아무도 참조하지 않는
		#    오브젝트 파일을 버린다 — 그 타입 · 열거형은 등록되지 않고 씬의 컴포넌트는 MissingComponent 가 된다. 목록은 모듈 레지스트리이므로
		#    모든 모듈이 등록된 뒤인 여기서 읽는다. 플랫폼별 링커 플래그는 `sw_link_whole_archive_internal` 가 고른다.
		if(TARGET GameFramework AND NOT GameFramework IN_LIST list_dynamic_module)
			sw_log(Build FATAL_ERROR "App: sw_configure_app_dependencies ran before GameFramework registered itself — its reflection registrars would not be linked into ${TARGET_NAME}.")
		endif()
		set(list_reflection_static_lib Engine ${list_dynamic_module})
		# 정적 개발 구성(웹 · Android — 배포가 아닌 SW_STATIC_MODULES)은 DevTools(자동화 실행기 — 모듈 서브시스템으로 스스로 선다 · 개발 명령 · 시나리오 단계)와
		# ModuleManager(단위 테스트 등록) · EngineDev(수면 미리보기 · 쿠킹 변환 등록)도 정적 라이브러리라, 아무도 참조하지 않는 등록자 오브젝트를 링커가 버리지 않게 통째로 링크한다.
		if(NOT SW_SHIPPING_BUILD)
			list(APPEND list_reflection_static_lib DevTools ModuleManager EngineDev)
		endif()
		list(REMOVE_DUPLICATES list_reflection_static_lib)
		sw_link_whole_archive_internal(${code_target} ${list_reflection_static_lib})

		# 쿠킹은 기본 빌드(all)에 든다. 이 빌드의 실행 파일이 구우면(SW_COOK_HOST_TARGET) 그 뒤에만 걸고, 교차 · 배포 빌드는 호스트 빌드가 구우므로 이 빌드의 실행 파일을 기다리지 않는다.
		if(TARGET CookAssets)
			set_target_properties(CookAssets PROPERTIES EXCLUDE_FROM_ALL FALSE)
			if(TARGET_NAME STREQUAL SW_COOK_HOST_TARGET)
				add_dependencies(CookAssets ${TARGET_NAME})
			endif()
		endif()
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_executable — 실행 파일 하나. 모든 실행 파일은 이것으로 만든다(`add_executable` 을 직접 부르지 않는다).
#   Windows 는 프로세스 설정 매니페스트(UTF-8 ANSI 코드 페이지 · 긴 경로; cmake/Templates/WindowsProcess.manifest 설명)를 박는다 —
#   .manifest 를 소스로 주면 CMake 가 링크 단계에서 CMAKE_MT 로 합쳐 넣는다. 예전에는 실행 파일마다 따로 불러 부하 봇만 빠졌고,
#   한국어 Windows 에서 봇 인자가 CP949 로 들어왔다 — 만드는 함수 하나가 매니페스트까지 붙이면 빠뜨릴 자리가 없다.
# ------------------------------------------------------------------------------
function(sw_add_executable TARGET_NAME)
	set_property(GLOBAL APPEND PROPERTY SW_EXECUTABLE_TARGETS ${TARGET_NAME}) # 배포 링크 검사(`sw_require_shipping_link_closure`)의 뿌리
	# Android 는 실행 파일이 없다 — NativeActivity 가 공유 라이브러리(lib<이름>.so)를 열고 android_main 을 부른다(Host/App/Android/AndroidMain.cpp).
	if(CMAKE_SYSTEM_NAME STREQUAL "Android")
		add_library(${TARGET_NAME} SHARED ${ARGN})
		target_link_libraries(${TARGET_NAME} PRIVATE sw_android_native_app_glue)
		return()
	endif()
	add_executable(${TARGET_NAME} ${ARGN})
	if(WIN32)
		target_sources(${TARGET_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/cmake/Templates/WindowsProcess.manifest")
	endif()
endfunction()

# ------------------------------------------------------------------------------
# sw_add_host_executable — 엔진을 띄우는 실행 파일(App · Server · OnlineLoadBot) 하나. 코드를 드는 타깃 이름을 OUT_CODE_TARGET 에 돌려준다
#   (링크 · 정의 · PCH · 층 가드는 그 타깃에, 아이콘 · 서브시스템 · 실행 파일 옆 런타임 복사는 실행 파일 타깃에 건다).
#   Windows: OS 는 실행 파일의 정적 import 를 실행 파일 폴더 · 시스템 폴더에서만 찾는다 — Engine · 서드파티를 import 하는 실행 파일은 그 DLL 을 `Bin` 최상위에 둬야 한다.
#     그래서 실행 파일 `<이름>.exe` 는 부트스트랩(cmake/Templates/WindowsHostBootstrap.cpp.in) 하나만 짓고 시스템 DLL 과 VC++ 런타임(System32)만 import 한다. 코드는 공유 라이브러리
#     `<이름>Main`(`Bin/Modules`)이 들고, 부트스트랩이 사용자 폴더(`Bin/ThirdParty` · `Bin/Modules`)를 등록한 뒤 그것을 전체 경로로 올려 진입 함수를 부른다(`HostEntry.h`).
#     유니티 플레이어(Game.exe → UnityPlayer.dll 의 UnityMain) · 크롬(chrome.exe → chrome.dll)과 같은 배치다.
#     고르지 않은 길(개발): 지연 로드(`/DELAYLOAD`)는 lld 썽크가 float 인자를 망가뜨렸고(LLVM #51941) 데이터 import 가 있는 DLL 은 지연 로드할 수 없다.
#     정적 서드파티(static triplet)는 핫 리로드 모듈마다 서드파티 상태가 따로 생긴다.
#   Windows 배포는 핫 리로드가 없어 부트스트랩 없이 `<이름>.exe` 하나에 정적으로 링크한다(언리얼 · 유니티의 monolithic shipping). 진입 `main` 은 같은 틀의
#   `SW_HOST_STATIC_IMAGE` 갈래가 낸다(vcpkg 정적 triplet — Toolchain/Vcpkg/Vcpkg.cmake).
#   다른 플랫폼은 RPATH(리눅스) · 정적 링크(웹 · Android)라 실행 파일 자신이 코드 타깃이다.
#   PREFER_DISCRETE_GPU: 하이브리드 그래픽 드라이버가 보는 내보내기(NvOptimusEnablement · AmdPowerXpressRequestHighPerformance)를 Windows 실행 파일에 둔다(App).
# ------------------------------------------------------------------------------
function(sw_add_host_executable TARGET_NAME OUT_CODE_TARGET)
	cmake_parse_arguments(PARSE_ARGV 2 ARG "PREFER_DISCRETE_GPU" "" "")
	if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Android|Emscripten)$")
		sw_add_executable(${TARGET_NAME} ${ARG_UNPARSED_ARGUMENTS})
		set(${OUT_CODE_TARGET} ${TARGET_NAME} PARENT_SCOPE)
		return()
	elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
		sw_log(Build FATAL_ERROR "sw_add_host_executable(${TARGET_NAME}): no host executable layout for platform '${CMAKE_SYSTEM_NAME}' - name it here")
	endif()
	set(SW_HOST_PREFERS_DISCRETE_GPU ${ARG_PREFER_DISCRETE_GPU})
	set(SW_HOST_STATIC_IMAGE ${SW_SHIPPING_BUILD})
	set(entry_source "${CMAKE_CURRENT_BINARY_DIR}/${TARGET_NAME}Bootstrap.cpp")
	if(SW_SHIPPING_BUILD)
		configure_file("${CMAKE_SOURCE_DIR}/cmake/Templates/WindowsHostBootstrap.cpp.in" "${entry_source}" @ONLY)
		# 틀은 windows.h 만 본다 — 코드 타깃의 PCH · 유니티 묶음에 넣지 않는다.
		set_source_files_properties("${entry_source}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON SKIP_UNITY_BUILD_INCLUSION ON)
		sw_add_executable(${TARGET_NAME} ${ARG_UNPARSED_ARGUMENTS} "${entry_source}")
		set(${OUT_CODE_TARGET} ${TARGET_NAME} PARENT_SCOPE)
		return()
	endif()
	set(code_target ${TARGET_NAME}Main)
	if(NOT code_target IN_LIST SW_ENGINE_LIBRARY_NAMES)
		sw_log(Build FATAL_ERROR "sw_add_host_executable(${TARGET_NAME}): list ${code_target} in SW_ENGINE_LIBRARY_NAMES (cmake/Modules/Build/ModuleOutputs.cmake) - its output folder and stale-output cleanup come from that list")
	endif()
	sw_add_bin_library(${code_target} SHARED ${ARG_UNPARSED_ARGUMENTS})
	sw_set_module_bin_output(${code_target} ${code_target})
	set_property(GLOBAL APPEND PROPERTY SW_EXECUTABLE_TARGETS ${code_target}) # 배포 링크 검사의 뿌리는 코드를 든 이미지다

	set(SW_HOST_CODE_IMAGE_NAME "${code_target}${CMAKE_SHARED_LIBRARY_SUFFIX}")
	sw_get_module_group(${code_target} SW_HOST_CODE_IMAGE_GROUP)
	list(TRANSFORM SW_MODULE_GROUPS REPLACE "^(.+)$" "L\"\\1\"" OUTPUT_VARIABLE list_group_literal)
	list(JOIN list_group_literal ", " SW_HOST_MODULE_GROUP_LITERALS)
	configure_file("${CMAKE_SOURCE_DIR}/cmake/Templates/WindowsHostBootstrap.cpp.in" "${entry_source}" @ONLY)
	set(VCPKG_APPLOCAL_DEPS OFF) # 부트스트랩은 시스템 DLL 과 VC++ 런타임만 import 한다 — 옆에 복사할 서드파티가 없다
	add_executable(${TARGET_NAME} "${entry_source}" "${CMAKE_SOURCE_DIR}/cmake/Templates/WindowsProcess.manifest")
	# sw_global_options: 계측 구성(ASan)에서 부트스트랩도 같은 런타임으로 계측한다. 헤더(Core/Module/HostEntry.h · 생성된 ProcessExitCodes.gen.h)는 `Source/` · `Intermediate/Generated/` 기준 경로다.
	target_link_libraries(${TARGET_NAME} PRIVATE sw_public_source_includes sw_global_options)
	add_dependencies(${TARGET_NAME} ${code_target}) # 실행 파일을 지으면 올릴 이미지도 선다
	set_target_properties(${TARGET_NAME} PROPERTIES SW_HOST_CODE_TARGET ${code_target})
	set(${OUT_CODE_TARGET} ${code_target} PARENT_SCOPE)
endfunction()

# sw_get_host_code_target_internal — `sw_add_host_executable` 로 만든 실행 파일 TARGET_NAME 의 코드 타깃(Windows `<이름>Main`, 그 밖은 실행 파일 자신)을 OUT_VAR 에.
function(sw_get_host_code_target_internal TARGET_NAME OUT_VAR)
	get_target_property(code_target ${TARGET_NAME} SW_HOST_CODE_TARGET)
	if(NOT code_target)
		set(code_target ${TARGET_NAME})
	endif()
	set(${OUT_VAR} ${code_target} PARENT_SCOPE)
endfunction()

# sw_split_shipping_debug_info — 리눅스 · Android Shipping(웹은 -gseparate-dwarf): 디버그 정보를 `Bin/Symbols/<이름>.debug` 로 떼고 실행 파일에는 `.gnu_debuglink` 만 남긴다
#   (배포물에 정보가 실리지 않는다). Windows 는 PDB 가 원래 따로다(`CMAKE_PDB_OUTPUT_DIRECTORY`).
# ------------------------------------------------------------------------------
function(sw_split_shipping_debug_info TARGET_NAME)
	if(NOT SW_SHIPPING_BUILD OR WIN32 OR SW_RELEASE_DEBUG_INFO STREQUAL "none")
		return()
	endif()
	set(symbols_dir "${CMAKE_BINARY_DIR}/Bin/Symbols")
	if(EMSCRIPTEN)
		# wasm 에는 objcopy 가 없다 — Emscripten 링커가 DWARF 를 따로 쓴다(-gseparate-dwarf). 배포 .wasm 에는 그 파일 이름만 남는다.
		file(MAKE_DIRECTORY "${symbols_dir}")
		target_link_options(${TARGET_NAME} PRIVATE "-g" "-gseparate-dwarf=${symbols_dir}/${TARGET_NAME}.debug.wasm")
		return()
	endif()
	if(NOT CMAKE_OBJCOPY)
		sw_log(Build FATAL_ERROR "sw_split_shipping_debug_info(${TARGET_NAME}): CMAKE_OBJCOPY is not set - install llvm-objcopy or binutils")
	endif()
	add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E make_directory "${symbols_dir}"
		COMMAND ${CMAKE_OBJCOPY} --only-keep-debug "$<TARGET_FILE:${TARGET_NAME}>" "${symbols_dir}/$<TARGET_FILE_NAME:${TARGET_NAME}>.debug"
		COMMAND ${CMAKE_OBJCOPY} --strip-debug "--add-gnu-debuglink=${symbols_dir}/$<TARGET_FILE_NAME:${TARGET_NAME}>.debug" "$<TARGET_FILE:${TARGET_NAME}>"
		COMMENT "Splitting debug info of ${TARGET_NAME} into Bin/Symbols/"
		VERBATIM)
endfunction()
