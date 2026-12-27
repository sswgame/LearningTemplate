# ==============================================================================
# @file cmake/Toolchain/Architecture.cmake
# @brief 컴파일러가 겨냥하는 아키텍처를 SW_TARGET_ARCHITECTURE(x64 · arm64 · wasm32)에 정하고, 그 매크로 · 명령어 집합 INTERFACE 를 만든다
# @note 코드 쪽 검사는 Source/Core/Base/TargetMacroCheck.h — 여기 판정이 실제 컴파일러와 어긋나면 빌드가 선다.
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Config/Log.cmake")

# CMAKE_SYSTEM_PROCESSOR 는 툴체인 파일이 정하지 않으면 **빌드하는 기계**의 CPU 다. Windows 에서 MSVC arm64 교차 도구나
# clang-cl --target=arm64-pc-windows-msvc 로 지어도 AMD64 로 남는다. 컴파일러가 실제로 겨냥하는 아키텍처는
# CMAKE_CXX_COMPILER_ARCHITECTURE_ID 가 안다 — CMake 가 컴파일러로 식별 소스를 지어 그 내장 매크로에서 읽은 값이다.
# MSVC 계열은 x64 · ARM64, 나머지는 x86_64 · aarch64 로 적는다. 오래된 CMake 는 GNU 계열에서 이 값을
# 비워 두므로 그때만 CMAKE_SYSTEM_PROCESSOR 로 물러선다.
set(architecture_id "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")

if(NOT architecture_id)
	set(architecture_id "${CMAKE_SYSTEM_PROCESSOR}")
endif()

# 매크로는 빌드 트리 하나에 값 하나다. 아키텍처 여럿을 한 번에 짓는 구성(값이 `arm64;x86_64` 같은 목록)은
# 한쪽 조각이 틀린 매크로로 컴파일되므로 받지 않는다.
list(LENGTH architecture_id architecture_count)

if(architecture_count GREATER 1)
	sw_log(Toolchain FATAL_ERROR "Architecture: One build tree targets one architecture, got '${architecture_id}'. "
		"Configure one build directory per architecture.")
endif()

# 엔진은 64 비트 네이티브(x64 · arm64)와 웹(wasm32)을 짓는다 — 32 비트 네이티브(x86 · armv7)와 ARM64EC 는 판정하지 않는다.
# 웹은 wasm32 다(유니티 · Godot 웹과 같다): memory64 는 Safari 가 받지 않고 경계 검사 비용이 있어 고르지 않았다. Emscripten 툴체인은 프로세서를 x86 으로 적어 EMSCRIPTEN 으로 가른다.
if(EMSCRIPTEN)
	set(SW_TARGET_ARCHITECTURE "wasm32")
elseif(architecture_id MATCHES "^(x64|x86_64|AMD64|amd64)$")
	set(SW_TARGET_ARCHITECTURE "x64")
elseif(architecture_id MATCHES "^(ARM64|arm64|aarch64|AArch64)$")
	set(SW_TARGET_ARCHITECTURE "arm64")
else()
	sw_log(Toolchain FATAL_ERROR "Architecture: Unsupported target architecture '${architecture_id}'. "
		"The engine builds x64, arm64 and wasm32 (web) only.")
endif()

sw_log(Toolchain STATUS "Architecture: ${SW_TARGET_ARCHITECTURE} (compiler architecture id: '${architecture_id}')")

unset(architecture_id)
unset(architecture_count)

# ------------------------------------------------------------------------------
# 아키텍처 매크로 · 명령어 집합
# ------------------------------------------------------------------------------
if(SW_TARGET_ARCHITECTURE STREQUAL "x64")
	add_library(sw_architecture_x64 INTERFACE)
	target_compile_definitions(sw_architecture_x64 INTERFACE SW_X64)
	list(APPEND SW_FLAG_LIBRARIES sw_architecture_x64)
	# 명령어 집합은 아키텍처의 것이다 — 컴파일러 모듈에 두면 arm64 · wasm32 대상에도 실린다(Android 빌드가 -mavx2 로 섰다).
	# Release 만 Haswell 수준(AVX2 · FMA · BMI1/2 · LZCNT · F16C). 철자는 드라이버가 정하고 수준은 플랫폼끼리 같다:
	# clang-cl `/arch:AVX2` 는 대상 CPU 를 haswell 로 잡는다(`clang-cl -### /arch:AVX2` → "-target-cpu" "haswell"). GNU 드라이버의 `-mavx2` 는
	# x86-64 에 +avx2 하나만 더해 FMA 가 빠졌다 — 같은 수준은 `-march=haswell`(`-###` → "-target-cpu" "haswell")이다. 기능 하나씩 켜지 않고 수준으로 고른다.
	if(MSVC)
		target_compile_options(sw_architecture_x64 INTERFACE $<$<CONFIG:Release>:/arch:AVX2>)
	else()
		target_compile_options(sw_architecture_x64 INTERFACE $<$<CONFIG:Release>:-march=haswell>)
	endif()
elseif(SW_TARGET_ARCHITECTURE STREQUAL "arm64")
	add_library(sw_architecture_arm64 INTERFACE)
	target_compile_definitions(sw_architecture_arm64 INTERFACE SW_ARM64)
	list(APPEND SW_FLAG_LIBRARIES sw_architecture_arm64)
	# `char`(utf8)의 부호를 x64 · wasm32 와 같게 한다 — AArch64 Linux · Android ABI 의 기본은 부호 없음이라, 0x80 이상 바이트의 비교 · 넓히기가 이 대상에서만 달라진다
	# (Clang ClangCommandLineReference · GCC C Dialect Options 의 -fsigned-char). `char` 는 어느 쪽이든 따로 된 형식이라 맹글링 · 호출 규약이 같아 vcpkg 포트는 다시 짓지 않는다.
	# Windows ARM64(MSVC 드라이버)는 기본이 부호 있음이라 줄 것이 없다. 빠지면 TargetMacroCheck.h 가 빌드를 세운다.
	if(NOT MSVC)
		target_compile_options(sw_architecture_arm64 INTERFACE -fsigned-char)
	endif()
else()
	add_library(sw_architecture_wasm32 INTERFACE)
	target_compile_definitions(sw_architecture_wasm32 INTERFACE SW_WASM32)
	list(APPEND SW_FLAG_LIBRARIES sw_architecture_wasm32)
	# 명령어 집합: WebAssembly SIMD(128 비트) — 모든 구성. 수학 경로(Jolt · 엔진 벡터)가 x64 의 SSE 와 같은 폭을 쓴다.
	# Jolt 는 `__wasm_simd128__` 을 보고 벡터 형식을 v128 로 바꾸므로 포트도 같은 깃발로 지어야 형식 배치(ABI)가 맞는다 — 웹 vcpkg 트리플릿
	# (VcpkgTriplets.cmake 의 wasm32-emscripten-pthread)이 C · C++ 깃발에 같은 값을 둔다. LTO(Web-Shipping)는 링크에서 코드를 만들므로 링크에도 준다.
	# SIMD 가 없는 브라우저는 모듈을 컴파일하지 못한다 — 배포 페이지가 띄우기 전에 확인하고 안내한다(Scripts/packaging/web_package_builder.py SIMD_PROBE_BYTES).
	target_compile_options(sw_architecture_wasm32 INTERFACE -msimd128)
	target_link_options(sw_architecture_wasm32 INTERFACE -msimd128)
endif()
