# ==============================================================================
# @file cmake/Toolchain/CompilerClang.cmake
# @brief Clang 컴파일러 플래그 INTERFACE
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Modules/Config/Log.cmake")

add_library(sw_compiler_clang INTERFACE)

# ------------------------------------------------------------------------------
# 1) SYSTEM include 플래그 — target_include_directories(... SYSTEM ...)용
# MSVC=1 이면 clang-cl (MSVC 호환 드라이버) → /imsvc
# ------------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
	set(CMAKE_INCLUDE_SYSTEM_FLAG_C "/imsvc ")
	set(CMAKE_INCLUDE_SYSTEM_FLAG_CXX "/imsvc ")
else()
	set(CMAKE_INCLUDE_SYSTEM_FLAG_C "-isystem ")
	set(CMAKE_INCLUDE_SYSTEM_FLAG_CXX "-isystem ")
endif()

# ------------------------------------------------------------------------------
# 소스 경로 — `__FILE__` · `__builtin_FILE`(source_location) · 함수 이름 속 람다 위치를 저장소 루트 기준 상대 경로(`Source/…` · `Test/…`)로 적는다.
# 없으면 배포 바이너리에 빌드 기계의 절대 경로가 남는다(shipping-check 가 본다). -ffile-prefix-map 은 쓰지 않는다 — 디버그 정보(PDB · DWARF)까지 바뀌어
# 디버거가 소스를 못 찾는다. 디버그 정보는 배포물 밖이다(PDB 는 /PDBALTPATH, ELF 는 sw_split_shipping_debug_info).
# Windows 대상의 `__FILE__` 구분자는 `\` 다(이 플래그가 -ffile-reproducible 을 함께 켠다).
# 인터페이스 타깃이 아니라 add_compile_options — 서드파티 · 생성 소스까지 이 빌드의 모든 C · C++ TU 가 받는다(RC 는 뺀다).
# https://releases.llvm.org/20.1.0/tools/clang/docs/ClangCommandLineReference.html (-fmacro-prefix-map)
# ------------------------------------------------------------------------------
set(source_prefix_map "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")
if(MSVC)
	set(source_prefix_map "-clang:${source_prefix_map}")
endif()
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:${source_prefix_map}>")

# ------------------------------------------------------------------------------
# 컴파일 — 드라이버 공통 → clang-cl(MSVC 드라이버) → GNU 드라이버
# MSVC 는 **설정 시점**에 값이 정해지는 변수다. 플래그마다 $<BOOL:${MSVC}> 로 감싸지 않는다 —
# 제너레이터 표현식은 설정 시점에 모르는 것(CONFIG/COMPILE_LANGUAGE)에나 쓸 값이다.
# 그렇게 감싸 두면 같은 개념을 드라이버마다 한 줄씩 적게 되고("디버그 최적화 끄기" 와
# "clang-cl 디버그 최적화 끄기"), 어느 쪽이 실제로 걸리는지 읽어서는 알 수 없다.
# if(MSVC) 로 가르면 각 블록이 그냥 플래그 목록이 된다.
# ------------------------------------------------------------------------------
# clang-cl 은 GNU 철자 `-Wall` 을 `-Weverything` 으로 받는다(`clang-cl -### -Wall` 의 출력, LLVM 20.1.8 에서 확인). 두 플랫폼이 같은
# 경고 집합(`-Wall -Wextra`)을 쓰도록 clang-cl 에는 `-clang:` 으로 clang 드라이버의 철자를 그대로 넘긴다.
if(MSVC)
	set(warning_base -clang:-Wall -clang:-Wextra -clang:-Werror=undef)
else()
	set(warning_base -Wall -Wextra -Werror=undef)
endif()
# -Werror=undef — 정의되지 않은 매크로를 #if 에서 읽으면 조용히 0 이 된다(include 를 빠뜨리면 기능이 꺼진 채 컴파일된다 — profile.trace 명령이 통째로 빠졌다). 경고는 로그에 묻히므로 빌드를 세운다. 켜는 매크로는 늘 정의된 값(0 · 1)으로 쓴다.
# 서드파티는 이 범위 밖이다 — ThirdParty · vcpkg 헤더는 아래 /external:I(clang-cl) · SYSTEM include 로 들어와 시스템 헤더로 보므로 경고가 나지 않는다.

target_compile_options(sw_compiler_clang INTERFACE
	# 경고 활성화
	${warning_base}
	# 실패를 알리는 결과([[nodiscard]])를 버리면 빌드가 선다. 실패할 수 있는 동사(load · save · parse · apply …)는 선언에 [[nodiscard]] 를
	# 붙이고, 일부러 버릴 때는 `(void)` 와 이유를 쓴다. 경고로 두면 빌드 로그에 한 번 보이고 사라진다.
	-Werror=unused-result
	# 값을 돌려주는 함수가 끝에 return 없이 빠지면 미정의 동작이다(Debug 에서 트랩). void → bool 로 바꾸며 return 을 빠뜨린 것이 경고 한 줄로만 지나가 단위 실행이 죽었다(2026-11-12 RigidBody2DComponent::readWorldPose2D).
	-Werror=return-type
	# enum switch — 모든 열거자를 다룬 switch 에는 default: 를 두지 않는다(LLVM 코딩 표준). 그래야 열거자를 늘리고 case 를 빠뜨리면
	# -Wswitch 가 빌드를 세운다. 다 다뤘는데 default: 가 있으면 그 검사가 꺼지므로 그것도 오류다. 일부만 다루는 switch 는 default: 를 쓴다.
	-Werror=switch
	-Werror=covered-switch-default
	# case 끝에 break · return 없이 다음 case 로 흐르면 빌드가 선다. 일부러 흐를 때는 `[[fallthrough]];` 를 적는다(빈 case 라벨을 잇는 묶음은 대상 밖).
	# 큰 switch 표에서 끝줄을 빠뜨리면 다음 case 의 값으로 덮인 채 지나간다. 크로미엄 · 언리얼도 엔진 전체에 건다. C17 에는 그 속성이 없어 C++ 에만 건다.
	$<$<COMPILE_LANGUAGE:CXX>:-Werror=implicit-fallthrough>
	# 프로젝트 include("...") 철자의 대소문자가 디스크와 다르면 빌드가 선다. Windows 는 대소문자를 가리지 않아 지나가고 Linux 에서야 "없는 파일" 이 된다.
	# 시스템 include(<...>)는 보지 않는다 — Windows SDK 의 이름이 대소문자가 제각각이고(<ShlObj.h> · shlobj.h) 그 파일들은 Windows 에서만 짓는다.
	-Werror=nonportable-include-path
	-Wno-switch-default # 모든 switch 에 default: 를 요구하지 않는다(위 규칙과 반대)
	-Wno-switch-enum # 일부만 다루는 switch 가 상관없는 열거자를 다 적지 않아도 된다
	# 잠금 계약(`Core/Concurrency/ThreadRole.h` 의 SW_GUARDED_BY · SW_REQUIRES_LOCK · SW_EXCLUDES_LOCK) — 잠그지 않고 만진 멤버 · 쥔 채 다시 잠그는 호출이 경고다
	# std 잠금 구성(SW_ENABLE_STL_MUTEX)은 std 형식에 capability 표시가 없어 분석을 켜지 않는다.
	$<$<NOT:$<BOOL:${SW_ENABLE_STL_MUTEX}>>:-Wthread-safety>
	# beta 묶음(잠금 순서 `acquired_after` 등)도 켠다. 켜기 전 Source · Test/Integration 전체(약 2800 TU)에서 잰 경고 수는 0 이었다(2026-10-27)
	$<$<NOT:$<BOOL:${SW_ENABLE_STL_MUTEX}>>:-Wthread-safety-beta>

	# 경고 비활성화 (C++17+ 표준 및 엔진 아키텍처 지원, 알파벳 정렬)
	-Wno-c++98-compat # C++17+ 타깃 프로젝트이므로 C++98 하위 호환성 경고 억제
	-Wno-c++98-compat-pedantic # C++17+ 타깃 프로젝트이므로 C++98 pedantic 경고 억제
	-Wno-cast-function-type-strict # C-ABI 동적 심볼(GetProcAddress/vkGetInstanceProcAddr 등) 함수 포인터 캐스팅 허용
	-Wno-exit-time-destructors # 정적 전역 레지스트라(SW_TEST_CASE, 리플렉션 등록 등)의 종료 소멸자 허용
	-Wno-float-equal # SW_EXPECT_EQUAL 등 테스트 매크로의 정확한 값 비교(반올림 없는 왕복 검증)를 위해 부동소수점 == 허용
	-Wno-global-constructors # 정적 전역 생성자(SW_GLOBAL_VARIABLE, 테스트 등록 등) 허용
	-Wno-invalid-offsetof # 다형성/비-표준 레이아웃 클래스 대상 리플렉션 프로퍼티 오프셋 연산 허용
	-Wno-padded # 64비트 정렬(alignas)에 따른 자연스러운 구조체 패딩 허용
	-Wno-unknown-warning-option # 다양한 Clang 버전 간 신규/미지원 경고 옵션 억제 경고 방지
	-Wno-unsafe-buffer-usage # RHI/그래픽스/SIMD 등 네이티브 포인터 버퍼 연산 허용

	# PCH 에 헤더 타임스탬프를 넣지 않는다 — 내용이 같은 PCH 는 같은 바이트다(바꿨는지는 ninja 의 의존 추적이 정한다)
	-Xclang
	-fno-pch-timestamp
)

# 부동소수점 축약(a * b + c 를 FMA 한 번으로 합치기)은 모든 TU 에서 끈다. Release 의 Haswell 수준(Architecture.cmake) · arm64 는 합치고 Debug 는 합치지 않아,
# 입력만 주고받는 롤백 · 파괴 · 락스텝의 비트가 구성 · 플랫폼마다 갈린다. 파일 표로 고르면 새 시뮬레이션 파일 · 헤더 인라인이 조용히 빠진다(유니티 Burst 도 결정성 모드를 모듈 통째로 건다).
if(MSVC)
	# clang-cl — MSVC 호환 드라이버
	target_compile_options(sw_compiler_clang INTERFACE
		/utf-8 # 소스 및 실행 문자셋 UTF-8
		/bigobj # 대규모 템플릿/리플렉션 오브젝트용 64K+ 섹션 허용
		-clang:-ffp-contract=off
		/GR- # RTTI 비활성화로 바이너리 크기 및 vtable 오버헤드 축소
		/Gw # 전체 프로그램 데이터/가상함수 최적화 지원
		/Zc:inline # 미사용 인라인 함수 제거로 컴파일 및 링크 가속
		# 멤버 포인터를 늘 가장 일반적인 꼴(같은 크기)로 만든다. 기본(/vmb)은 클래스 정의를 본 TU 와 앞 선언만 본 TU 가 크기를 다르게 잡아,
		# `DataPath EngineDefaultAssets::*` 를 주고받는 두 TU 가 칸 위치를 다르게 읽고 기동에서 멈췄다(include 순서만 바뀌어도 난다). Itanium ABI(Linux)는 원래 한 꼴이다.
		/vmg
		# 템플릿 지연 파싱을 끈다 — clang-cl 은 MSVC 호환으로 기본이 켜짐이라, 정의 시점에 보이지 않는 이름 · 불완전 형식을 부르는 템플릿이 Windows 에서는 지나가고 Linux clang 에서야 섰다(ReflectValue.h 의 type_fqn, 2026-11-09 ComponentStateStore · OnlineServerKit). keep-old-name
		-clang:-fno-delayed-template-parsing
		-clang:-fmerge-all-constants # 중복된 상수 문자열 및 데이터 병합
		-clang:-fno-spell-checking # 오타 교정 기능 비활성화로 컴파일 속도 향상
		-Wno-language-extension-token # Windows SDK 및 MSVC 전용 키워드(__declspec, __FUNCSIG__ 등) 허용

		# 서드파티 외부 헤더는 경고를 내지 않는다 (SYSTEM include 는 위의 /imsvc)
		/external:I${CMAKE_SOURCE_DIR}/ThirdParty
		/external:W0

		$<$<CONFIG:Debug>:/Od>
		$<$<CONFIG:Debug>:/Z7> # CodeView 심볼을 오브젝트에 직접(공유 PDB 쓰기 경합이 없다)
		# -g 는 GNU 드라이버만이 아니라 clang-cl 에도 건다(/Z7 와 겹친다). 빼는 것은 디버그 정보 동작을
		# 바꾸는 일이라 검증 없이 하지 말 것.
		$<$<CONFIG:Debug>:-g>
		$<$<CONFIG:Debug>:-gcodeview-ghash> # 형식 레코드 해시를 오브젝트에 미리 넣는다(/DEBUG:GHASH 링크가 쓴다)

		# Release · Shipping 디버그 정보(`SW_RELEASE_DEBUG_INFO`). /Z7 은 정보를 오브젝트에 넣는다(/Zi 의 공유 PDB 는 병렬 컴파일이 한 파일을 다툰다).
		$<$<AND:$<CONFIG:Release>,$<STREQUAL:${SW_RELEASE_DEBUG_INFO},full>>:/Z7>
		$<$<AND:$<CONFIG:Release>,$<STREQUAL:${SW_RELEASE_DEBUG_INFO},lines>>:-gline-tables-only>

		# 새니타이저 구성은 메모리 오류를 잡는 곳이라 실행 속도보다 컴파일 시간을 고른다(사용자 2026-12-15, clang ASan 문서도 -O1 을 권한다).
		# CMake 기본값의 /O2 뒤에 붙으므로 마지막 값이 이긴다.
		$<$<AND:$<CONFIG:Release>,$<NOT:$<BOOL:${SW_ENABLE_SANITIZER}>>>:/O2>
		$<$<AND:$<CONFIG:Release>,$<BOOL:${SW_ENABLE_SANITIZER}>>:/O1>
		$<$<CONFIG:Release>:-clang:-fno-math-errno> # 수학 함수의 errno 설정 오버헤드 제거
		$<$<CONFIG:Release>:-clang:-fno-trapping-math> # 부동소수점 예외 트랩 비활성화
	)
else()
	# GNU 드라이버
	target_compile_options(sw_compiler_clang INTERFACE
		-finput-charset=UTF-8
		-fexec-charset=UTF-8
		-ffp-contract=off
		$<$<COMPILE_LANGUAGE:CXX>:-fno-rtti> # C 소스에는 걸 수 없는 플래그다

		$<$<CONFIG:Debug>:-g>
		$<$<CONFIG:Debug>:-O0>
		$<$<AND:$<CONFIG:Debug>,$<NOT:$<BOOL:${EMSCRIPTEN}>>>:-gz=zlib> # 디버그 정보 압축(emsdk 의 clang 은 zlib 없이 지어져 파일마다 경고한다)

		$<$<AND:$<CONFIG:Release>,$<STREQUAL:${SW_RELEASE_DEBUG_INFO},full>>:-g>
		$<$<AND:$<CONFIG:Release>,$<STREQUAL:${SW_RELEASE_DEBUG_INFO},lines>>:-gline-tables-only>
		$<$<AND:$<CONFIG:Release>,$<NOT:$<STREQUAL:${SW_RELEASE_DEBUG_INFO},none>>,$<NOT:$<BOOL:${EMSCRIPTEN}>>>:-gz=zlib>

		$<$<CONFIG:Release>:-O3>
		$<$<CONFIG:Release>:-fno-math-errno> # 수학 함수의 errno 설정 오버헤드 제거
		$<$<CONFIG:Release>:-fno-trapping-math> # 부동소수점 예외 트랩 비활성화
	)
endif()

# ------------------------------------------------------------------------------
# 링크 — LLD 필수(리눅스 `-fuse-ld=lld`, Windows lld-link), clang-cl은 MSVC 스타일 링크 옵션
# LLD 는 지금 쓰는 컴파일러와 같은 LLVM 에서 찾는다(링크면 가리키는 실제 폴더도). 없으면 구성을 세운다 — 예전에는 못 찾아도
# 지나가서 링크 단계에서야 "ld.lld 없음" 으로 섰다.
# ------------------------------------------------------------------------------
get_filename_component(clang_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
get_filename_component(clang_real_path "${CMAKE_CXX_COMPILER}" REALPATH)
get_filename_component(clang_real_dir "${clang_real_path}" DIRECTORY)
find_program(SW_LLD_LINK_EXE NAMES lld-link ld.lld HINTS "${clang_dir}" "${clang_real_dir}" REQUIRED)
sw_log(Toolchain STATUS "Clang.cmake: LLD linker: ${SW_LLD_LINK_EXE}")

if(MSVC)
	target_link_options(sw_compiler_clang INTERFACE
		$<$<CONFIG:Debug>:/INCREMENTAL:NO> # 단일 패스 결정론적 빠른 링킹
		$<$<CONFIG:Debug>:/DEBUG:GHASH> # 형식 레코드를 해시로 합친다(오브젝트에 해시가 없으면 lld 가 병렬로 계산) — 측정은 커밋 메시지
		# Release 도 PDB 와 RSDS 서명을 만든다 — 크래시 덤프를 그 빌드의 심볼과 짝짓는 열쇠(`ModuleBuildID`). /DEBUG 는 /OPT:REF · /OPT:ICF 를 끄므로 아래에 다시 켠다.
		# PDB 경로는 이름만 적는다(/PDBALTPATH:%_PDB%) — 빌드 기계의 경로가 배포물에 새지 않고, 심볼 서버는 이름 + GUID 로 찾는다.
		$<$<CONFIG:Release>:/PDBALTPATH:%_PDB%>
		$<$<CONFIG:Release>:/OPT:REF> # 미참조 함수 및 데이터 제거
	)
	# 배포만 같은 기계어 함수를 합친다(/OPT:ICF — 링크가 모든 함수 내용을 견주어 느리다). 개발 Release 는 증분 되풀이가 일이라 ICF 를 빼고
	# 형식 레코드를 해시로 합친다(/DEBUG:GHASH — Debug 와 같다). 언리얼도 Shipping 이 아니면 ICF 를 끈다. LTO 를 배포에만 둔 것과 같은 결정(BuildOptions.cmake 의 SW_SHIPPING_LTO).
	if(SW_SHIPPING_BUILD)
		target_link_options(sw_compiler_clang INTERFACE $<$<CONFIG:Release>:/DEBUG:FULL> $<$<CONFIG:Release>:/OPT:ICF>)
	else()
		target_link_options(sw_compiler_clang INTERFACE $<$<CONFIG:Release>:/DEBUG:GHASH>)
	endif()
else()
	# build-id 노트를 늘 적는다(배포판 clang 의 기본에 기대지 않는다) — `ModuleBuildID` 가 읽고 `.build-id/` 심볼 배치의 열쇠다.
	target_link_options(sw_compiler_clang INTERFACE -fuse-ld=lld LINKER:--build-id=sha1)
endif()

target_compile_definitions(sw_compiler_clang INTERFACE SW_COMPILER_CLANG)

list(APPEND SW_FLAG_LIBRARIES sw_compiler_clang)
