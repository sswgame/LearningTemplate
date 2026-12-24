# ==============================================================================
# @file cmake/Toolchain/Instrumentation/Sanitizer.cmake
# @brief Address/UB 또는 Thread Sanitizer 플래그 (SW_ENABLE_SANITIZER · SW_SANITIZER_KIND)
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../../Modules/Config/Log.cmake")

if(NOT SW_ENABLE_SANITIZER)
	return()
endif()

add_library(sw_sanitizer INTERFACE)

# 리눅스 Clang 은 새니타이저 런타임을 공유 라이브러리로 링크한다(GCC 는 원래 그렇다). 기본(정적)이면 런타임이 App 에 들어가는데, 리눅스 심볼 숨김의
# `--exclude-libs,ALL`(cmake/Modules/Build/OutputLayout.cmake)이 그 심볼까지 가려 모듈 .so 가 __asan_* · __tsan_* 을 찾지 못하고 링크에서 진다.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	target_link_options(sw_sanitizer INTERFACE -shared-libsan -frtlib-add-rpath)
endif()

# ------------------------------------------------------------------------------
# 0) ThreadSanitizer — 데이터 경쟁 탐지(태스크 후속 목록 · 렌더 스레드 깨움 · 게임/렌더 스레드 맵 경쟁 같은 동시성 결함이
#    이것 하나로 잡힌다). GNU/Clang 전용이고 ASan 과 함께 켤 수 없다.
# ------------------------------------------------------------------------------
if(SW_SANITIZER_KIND STREQUAL "thread")
	if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
		sw_log(Toolchain FATAL_ERROR "Sanitizer: ThreadSanitizer 는 clang-cl · MSVC 에서 지원되지 않는다 — 리눅스 Clang 에서 `SW_SANITIZER_KIND=thread` 로 구성하십시오")
	endif()
	# 원자 연산으로 스스로 동기화하는 포트(Jolt · Box2D)는 TSan 으로 지은 것과 링크해야 한다 — 계측 안 된 라이브러리는 그 동기화가 안 보여
	# 거짓 경쟁 수백 건을 낸다(cmake/Toolchain/Vcpkg/VcpkgTriplets.cmake 의 x64-linux-tsan). 억제 목록은 그것을 덮지 않는다.
	if(NOT VCPKG_TARGET_TRIPLET STREQUAL "x64-linux-tsan")
		sw_log(Toolchain WARNING "Sanitizer: ThreadSanitizer with vcpkg triplet '${VCPKG_TARGET_TRIPLET}': Jolt/Box2D are not instrumented and will report false races — configure on Linux Clang with SW_SANITIZER_KIND=thread (x64-linux-tsan)")
	endif()
	target_compile_definitions(sw_sanitizer INTERFACE SW_SANITIZER_THREAD=1)
	target_compile_options(sw_sanitizer INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
	target_link_options(sw_sanitizer INTERFACE -fsanitize=thread)
	sw_log(Toolchain STATUS "Sanitizer: ThreadSanitizer (GNU/Clang)")
	list(APPEND SW_FLAG_LIBRARIES sw_sanitizer)
	return()
elseif(NOT SW_SANITIZER_KIND STREQUAL "address")
	sw_log(Toolchain FATAL_ERROR "Sanitizer: SW_SANITIZER_KIND 는 address 또는 thread 입니다(받은 값: ${SW_SANITIZER_KIND})")
endif()

# 코드·테스트가 "지금 ASan 빌드인가" 를 알아야 하는 자리가 있다. clang-cl 은
# `__SANITIZE_ADDRESS__` 를 정의하지 않고(`__has_feature` 방식) 컴파일러마다 달라서, 빌드가
# 직접 내려 준다.
target_compile_definitions(sw_sanitizer INTERFACE SW_SANITIZER_ADDRESS=1)

# ------------------------------------------------------------------------------
# 1) 프론트엔드별 sanitizer 플래그
# clang-cl: Clang ID + MSVC 프론트엔드 → /fsanitize=address (GNU -fsanitize 아님)
# ------------------------------------------------------------------------------
set(SW_IS_CLANG_CL FALSE)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
	set(SW_IS_CLANG_CL TRUE)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
	set(SW_IS_CLANG_CL TRUE)
endif()

if(MSVC OR SW_IS_CLANG_CL)
	# Windows 입구는 프리셋 Ninja-Release-ASan(손으로 돌린다 — 묶음 검증에는 없다)이다 — Release 라 CRT 는 이미 /MD 고 아래의 Debug 짝 맞추기
	# (CRT 강제 · 임포트 구성 매핑)는 사람이 Debug 로 구성할 때만 뜻이 있다. 런타임 DLL · 썽크 라이브러리는 구성과 무관하게 아래가 넣는다.
	# clang-cl 의 ASan 은 디버그 CRT 를 지원하지 않는다("AddressSanitizer doesn't support linking
	# with debug runtime libraries yet"). 그래서 Debug 구성이어도 릴리스 CRT(/MD)를 써야 한다.
	# 보통 변수로 둔다(아래 둘도) — 캐시에 적으면 새니타이저를 끈 뒤에도 같은 빌드 폴더에 남는다.
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

	# 그런데 CRT 를 바꾸면 **의존성도 같이 바꿔야 한다.** vcpkg 는 Debug 구성에서 /MDd 로 빌드된
	# 디버그 라이브러리를 물려주는데, 우리 오브젝트는 /MD(`_ITERATOR_DEBUG_LEVEL=0`)이므로
	# /failifmismatch 를 심어 둔 라이브러리(imgui-node-editor 등)가 링크를 세운다. 이것 때문에
	# Windows ASan 빌드는 EditorModule.dll 링크에서 멈춰 **한 번도 완주하지 못했다** — CI 는
	# Linux ASan 만 돌려 이 경로를 밟지 않았다.
	# 임포트 타깃을 릴리스 쪽으로 매핑해 CRT 를 맞춘다.
	set(CMAKE_MAP_IMPORTED_CONFIG_DEBUG "Release;RelWithDebInfo;")

	# 링크를 릴리스로 바꿨으면 **런타임 DLL 도 릴리스여야 한다.** vcpkg 의 applocal 은 구성이
	# Debug 면 `debug/bin` 에서만 복사한다(경로가 툴체인에 박혀 있어 우리가 바꿀 수 없다). 그래서
	# 이름이 다른 DLL(z.dll ↔ zd.dll)은 아예 안 오고, 이름이 같은 DLL(pugixml.dll)은 /MDd 로
	# 빌드된 것이 와서 CRT 가 엇갈린다. 실제로 이 때문에 CoreTest.exe 가 z.dll 을 못 찾아 떴다.
	# applocal 을 끄고 릴리스 DLL 을 직접 넣는다. 자리는 다른 구성과 같은 `Bin/ThirdParty` 다(부트스트랩이 사용자 폴더로 등록한다 — `sw_add_host_executable`).
	set(VCPKG_APPLOCAL_DEPS OFF)

	if(DEFINED _VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
		file(GLOB SW_ASAN_DEP_DLL "${_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/*.dll")
		if(SW_ASAN_DEP_DLL)
			include("${CMAKE_SOURCE_DIR}/cmake/Modules/Build/ModuleOutputs.cmake") # 폴더 이름(SW_THIRD_PARTY_FOLDER_NAME) — OutputLayout 보다 먼저 읽힌다
			set(SW_ASAN_DEP_DIR "${CMAKE_BINARY_DIR}/Bin/${SW_THIRD_PARTY_FOLDER_NAME}")
			file(MAKE_DIRECTORY "${SW_ASAN_DEP_DIR}")
			file(COPY ${SW_ASAN_DEP_DLL} DESTINATION "${SW_ASAN_DEP_DIR}")
			list(LENGTH SW_ASAN_DEP_DLL SW_ASAN_DEP_DLL_COUNT)
			sw_log(Toolchain STATUS "Sanitizer: vcpkg 릴리스 DLL ${SW_ASAN_DEP_DLL_COUNT}개를 ${SW_ASAN_DEP_DIR} 로 복사했다")
		endif()
	endif()

	target_compile_options(sw_sanitizer INTERFACE /fsanitize=address)
	target_link_options(sw_sanitizer INTERFACE /INCREMENTAL:NO)
	# lld 의 문자열 꼬리 병합은 빈 글 `L""`(2 바이트)와 `""`(1 바이트)를 한 주소에 겹쳐 둔다 — ASan 이 그 둘을 같은 전역의 다른 정의로 보고
	# odr-violation 으로 멈춘다(ReflectionParser 가 빌드 중에 돌아 Windows ASan 빌드가 끝나지 않았다). 꼬리 병합만 끈다 — 나머지 ODR 검사는 그대로다.
	if(SW_IS_CLANG_CL)
		target_link_options(sw_sanitizer INTERFACE /OPT:NOLLDTAILMERGE)
	endif()

	# /fsanitize=address 를 켜면 MSVC STL 이 컨테이너 버퍼에 ASan 주석을 달고 오브젝트에
	# `annotate_string` / `annotate_vector` / `annotate_optional` 표시를 심는다
	# (`__msvc_sanitizer_annotate_container.hpp`). vcpkg 라이브러리는 ASan 없이 빌드되어 0 이므로
	# 또 링크가 선다. 우산 매크로 하나로 전부 끈다 — 개별 매크로를 나열하면 STL 이 주석 대상을
	# 늘릴 때마다 같은 링크 오류를 다시 만난다(string · vector 를 막으면 optional 이 나오는 식).
	# 잃는 것은 STL 컨테이너 오버플로 탐지뿐이고, 힙·스택·use-after-free 검사는 그대로다.
	target_compile_definitions(sw_sanitizer INTERFACE _DISABLE_STL_ANNOTATION)

	if(SW_IS_CLANG_CL)
		execute_process(
			COMMAND "${CMAKE_CXX_COMPILER}" -print-resource-dir
			OUTPUT_VARIABLE SW_CLANG_RESOURCE_DIR
			OUTPUT_STRIP_TRAILING_WHITESPACE
		)
		set(SW_CLANG_ASAN_DIR "${SW_CLANG_RESOURCE_DIR}/lib/windows")
		# 런타임 이름 꼬리는 대상 아키텍처다(clang 의 `clang_rt.<이름>-<arch>`). 못 찾으면 멈춘다 — 건너뛰면 링크(미해결 __asan_*)나 기동(DLL 없음)에서야 드러난다.
		if(SW_TARGET_ARCHITECTURE STREQUAL "arm64")
			set(SW_CLANG_ASAN_ARCH "aarch64")
		else()
			set(SW_CLANG_ASAN_ARCH "x86_64")
		endif()
		set(SW_CLANG_ASAN_RUNTIME "${SW_CLANG_ASAN_DIR}/clang_rt.asan_dynamic-${SW_CLANG_ASAN_ARCH}")
		if(NOT EXISTS "${SW_CLANG_ASAN_RUNTIME}.lib" OR NOT EXISTS "${SW_CLANG_ASAN_RUNTIME}.dll")
			sw_log(Toolchain FATAL_ERROR "Sanitizer: ASan runtime ${SW_CLANG_ASAN_RUNTIME}.lib/.dll not found (clang -print-resource-dir: '${SW_CLANG_RESOURCE_DIR}') - the pinned LLVM kit carries it (py -3 -m Scripts setup --install)")
		endif()

		target_link_libraries(sw_sanitizer INTERFACE
			"${SW_CLANG_ASAN_RUNTIME}.lib"
			"${SW_CLANG_ASAN_DIR}/clang_rt.asan_dynamic_runtime_thunk-${SW_CLANG_ASAN_ARCH}.lib"
		)
		# ASan 런타임은 **실행 파일 옆**에 있어야 한다 — 계측한 실행 파일(부트스트랩 포함)이 import 하고, OS 는 실행 파일의 import 를 그 폴더 · 시스템 폴더에서만 찾는다.
		# `Bin` 최상위에 남는 유일한 DLL 이다(ModuleOutputs.cmake `SW_BIN_TOP_LEVEL_DLL_REGEX`). 실행 파일이 나가는 곳이 두 군데다:
		#   Bin/        — App · Server · OnlineLoadBot
		#   Intermediate/BuildTools/ — ReflectionParser (libclang.dll 때문에 따로 나간다)
		# BuildTools 를 빼먹으면 ASan 빌드가 **빌드 도중에** 죽는다. 코드젠이 빌드 단계에서
		# ReflectionParser 를 실행하는데, 그게 DLL 을 못 찾아 0xc0000135 로 뜨지 못한다.
		foreach(SW_ASAN_DEST "Bin" "${SW_BUILD_TOOL_SUBDIR}")
			file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/${SW_ASAN_DEST}")
			file(COPY "${SW_CLANG_ASAN_RUNTIME}.dll" DESTINATION "${CMAKE_BINARY_DIR}/${SW_ASAN_DEST}")
		endforeach()
	endif()

	sw_log(Toolchain STATUS "Sanitizer: AddressSanitizer (MSVC/clang-cl frontend, CRT: /MD + 릴리스 의존성)")
else()
	target_compile_options(sw_sanitizer INTERFACE
		$<$<CXX_COMPILER_ID:GNU>:-fsanitize=address,undefined>
		$<$<CXX_COMPILER_ID:Clang>:-fsanitize=address,undefined>
	)
	target_link_options(sw_sanitizer INTERFACE
		$<$<CXX_COMPILER_ID:GNU>:-fsanitize=address,undefined>
		$<$<CXX_COMPILER_ID:Clang>:-fsanitize=address,undefined>
	)
	sw_log(Toolchain STATUS "Sanitizer: Address+UBSanitizer (GNU/Clang)")
endif()

list(APPEND SW_FLAG_LIBRARIES sw_sanitizer)
