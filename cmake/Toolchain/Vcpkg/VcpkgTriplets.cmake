# ==============================================================================
# @file cmake/Toolchain/Vcpkg/VcpkgTriplets.cmake
# @brief vcpkg 오버레이 triplet · 포트 툴체인을 구성 단계가 빌드 폴더에 생성한다 — 포트 ABI 해시가 "포트 결과를 정하는 값" 만 보게 한다
#
# vcpkg 는 포트의 ABI 해시에 triplet 파일과 chainload 툴체인 파일의 **바이트**를 넣고, 그 파일이 include 한 파일은 보지 않는다.
# 저장소의 .cmake 를 그대로 triplet 으로 쓰면 두 방향으로 틀린다(2026-11-08 — 줄끝을 LF 로 바꾼 커밋 하나에 포트 95 개를 모두 다시 지었다):
#   - 너무 거칠다: 주석 · 이름 · 줄끝만 바뀌어도 모든 포트를 다시 짓는다(바이너리 캐시 275 벌을 하나도 쓰지 못했다).
#   - 빠뜨린다: 툴체인이 include 한 탐색 코드가 다른 도구를 골라도 해시가 그대로라 옛 바이너리를 쓴다.
# 그래서 생성 파일에는 풀린 값만 적는다(주석 없음 · include 없음, 줄끝은 CMake 가 호스트 꼴로 쓴다 — Windows 는 CRLF 이고 호스트마다 늘 같다). 값은 본 구성과 같은 `SW_TOOLCHAIN_*`(setup 이 쓴 ToolchainConfig.json)이다. 내용이 같으면 다시 쓰지 않는다.
# 컴파일 규칙 파일(CMAKE_USER_MAKE_RULES_OVERRIDE)은 `VCPKG_HASH_ADDITIONAL_FILES` 로 해시에 넣는다. 컴파일러 자체는 vcpkg 가 실행 파일 SHA1 로 따로 센다.
# 파일 사이 참조는 `${CMAKE_CURRENT_LIST_DIR}` 그대로 적어 빌드 폴더 위치가 해시에 섞이지 않게 한다(워크트리 · 프리셋마다 같은 해시).
# 언리얼 UBT 가 툴체인 버전 · 플래그로 빌드 키를 만드는 것과 같은 자리다. 이 파일을 고쳐도 생성 결과가 같으면 포트를 다시 짓지 않는다.
# ==============================================================================
include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/../../Modules/Config/Log.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/../../Modules/Environment/WriteFileIfChanged.cmake")

# ------------------------------------------------------------------------------
# 1) sw_write_vcpkg_file_if_changed_internal — 줄 목록을 LF 로 이어 sw_write_file_if_changed 로 쓴다
# ------------------------------------------------------------------------------
function(sw_write_vcpkg_file_if_changed_internal FILE_PATH)
	list(JOIN ARGN "\n" content)
	sw_write_file_if_changed("${FILE_PATH}" "${content}\n")
endfunction()

# ------------------------------------------------------------------------------
# 2) sw_resolve_vcpkg_windows_port_tools_internal — 포트 빌드 도구(고정 LLVM 키트 + 매니페스트 도구). 없으면 구성을 멈춘다(폴백 없음)
#   DetectToolchain 이 include 한 ToolchainVars.cmake 의 값만 읽는다(이 파일은 DetectToolchain 뒤의 Vcpkg.cmake 가 부른다).
# ------------------------------------------------------------------------------
function(sw_resolve_vcpkg_windows_port_tools_internal OUT_PREFIX)
	set(llvm_bin "${SW_TOOLCHAIN_LLVM_PATH}/bin")
	if(NOT SW_TOOLCHAIN_LLVM_PATH OR NOT IS_DIRECTORY "${llvm_bin}")
		sw_log(ThirdParty FATAL_ERROR "VcpkgTriplets: ${SW_DIR_BUILD_ENV}/${SW_FILE_TOOLCHAIN_CONFIG}: llvm_path='${SW_TOOLCHAIN_LLVM_PATH}' has no bin folder (py -3 -m Scripts setup --install)")
	endif()
	foreach(tool IN ITEMS clang-cl lld-link llvm-lib llvm-rc)
		if(NOT EXISTS "${llvm_bin}/${tool}.exe")
			sw_log(ThirdParty FATAL_ERROR "VcpkgTriplets: ${llvm_bin}/${tool}.exe is missing — the pinned LLVM kit builds the ports (py -3 -m Scripts setup --install)")
		endif()
	endforeach()

	set(mt "${SW_TOOLCHAIN_MANIFEST_TOOL_PATH}")
	if(NOT mt OR NOT EXISTS "${mt}")
		sw_log(ThirdParty FATAL_ERROR "VcpkgTriplets: ${SW_DIR_BUILD_ENV}/${SW_FILE_TOOLCHAIN_CONFIG}: manifest_tool_path='${mt}' is missing — port links need the manifest tool (py -3 -m Scripts setup)")
	endif()

	set(${OUT_PREFIX}_LLVM_BIN "${llvm_bin}" PARENT_SCOPE)
	set(${OUT_PREFIX}_MT "${mt}" PARENT_SCOPE)
endfunction()

# ------------------------------------------------------------------------------
# 3) sw_write_vcpkg_overlay_triplets — 오버레이 triplet 폴더를 만든다. OUT_DIR 에 그 폴더 경로
# ------------------------------------------------------------------------------
function(sw_write_vcpkg_overlay_triplets OUT_DIR)
	set(dir "${SW_INTERMEDIATE_DIR}/vcpkg_triplets")
	file(MAKE_DIRECTORY "${dir}")

	# 리눅스 포트 컴파일러는 DetectToolchain 이 건 CC · CXX(clang)가 정한다 — 설치 스탬프가 그 값을 센다(Vcpkg.cmake 1 절).
	# arm64 는 전용 서버만이다 — 서버에 필요 없는 포트는 vcpkg.json 의 platform 식이 뺀다.
	# 정적으로 링크하는 포트의 `__FILE__`(opus · abseil 의 단언)은 배포 실행 파일에 들어간다. 본 프로젝트(Clang.cmake)처럼 vcpkg 뿌리를 지워 빌드 기계의 경로를 남기지 않는다.
	# arm64 는 기본 명령어 집합에 FMA 가 있어 clang 기본값(-ffp-contract=on)이 포트의 a * b + c 를 한 명령으로 합친다. x64 포트는 기본 수준(SSE2)으로 지어 합칠 명령이 없으므로,
	# 그대로 두면 시뮬레이션에 드는 포트의 끝 비트가 x64 와 갈린다 — Detour 군중(리플레이 키에 든다)의 recastnavigation 1.6.0 은 이 옵션을 스스로 걸지 않는다
	# (Jolt 는 CROSS_PLATFORM_DETERMINISTIC, Box2D 3.2.0 은 제 CMake 가 건다). 엔진(Clang.cmake)과 같이 끈다.
	# x64 파일은 바이트가 바뀌면 포트를 모두 다시 지으므로 그대로 둔다. https://clang.llvm.org/docs/ClangCommandLineReference.html (-ffp-contract)
	foreach(linux_arch IN ITEMS x64 arm64)
		set(linux_contract_flag "")
		if(linux_arch STREQUAL "arm64")
			set(linux_contract_flag " -ffp-contract=off")
		endif()
		set(linux_common
			"set(VCPKG_CMAKE_SYSTEM_NAME Linux)"
			"set(VCPKG_TARGET_ARCHITECTURE ${linux_arch})"
			"set(VCPKG_CRT_LINKAGE dynamic)"
			"set(VCPKG_LIBRARY_LINKAGE static)"
			"set(VCPKG_C_FLAGS \"-fmacro-prefix-map=\${VCPKG_ROOT_DIR}/=${linux_contract_flag}\")"
			"set(VCPKG_CXX_FLAGS \"-fmacro-prefix-map=\${VCPKG_ROOT_DIR}/=${linux_contract_flag}\")"
		)
		sw_write_vcpkg_file_if_changed_internal("${dir}/${linux_arch}-linux.cmake" ${linux_common})
		# ThreadSanitizer 구성(SW_SANITIZER_KIND=thread, x64 만): 원자 연산으로 스스로 동기화하는 포트만 계측한다(계측 없이 링크하면 그 동기화가 안 보여 거짓 경쟁이 난다).
		# joltphysics — 잡 의존 · 장벽 · 잡 풀 · 임시 할당자, 접촉 콜백이 그 잡 스레드에서 불린다. box2d — 엔진 스레드끼리 월드를 만지는 경쟁이 라이브러리 안 접근이다.
		# 나머지는 스레드를 만들지 않고, 셰이더 컴파일러 · 압축을 계측하면 TSan 감속이 테스트 시한에 닿는다. 새로 들인 포트가 원자 연산으로 동기화하면 목록에 더한다.
		if(linux_arch STREQUAL "x64")
			sw_write_vcpkg_file_if_changed_internal("${dir}/x64-linux-tsan.cmake" ${linux_common}
				"if(PORT MATCHES \"^(joltphysics|box2d)$\")"
				"string(APPEND VCPKG_C_FLAGS \" -fsanitize=thread -fno-omit-frame-pointer\")"
				"string(APPEND VCPKG_CXX_FLAGS \" -fsanitize=thread -fno-omit-frame-pointer\")"
				"set(VCPKG_LINKER_FLAGS \"-fsanitize=thread\")"
				"endif()"
			)
		endif()
	endforeach()

	if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
		sw_resolve_vcpkg_windows_port_tools_internal(tools)
		# 포트를 clang-cl · lld-link · llvm-lib · llvm-rc 로 짓는다(본 프로젝트와 같은 키트 — ABI 를 맞춘다).
		# 개발은 동적, 배포(`-static-md`)는 정적 라이브러리 + 동적 CRT. 도구 사슬은 같고, 배포만 `__FILE__` 에서 vcpkg 뿌리를 지운다(위 리눅스와 같은 까닭).
		# 체인로드 툴체인을 쓰면 vcpkg 가 VCPKG_C_FLAGS 를 넘기지 않아 규칙 파일이 붙인다.
		foreach(variant IN ITEMS "x64-windows=dynamic" "x64-windows-static-md=static")
			string(REPLACE "=" ";" variant "${variant}")
			list(GET variant 0 triplet_name)
			list(GET variant 1 library_linkage)
			set(last_flags "-Wno-error")
			if(library_linkage STREQUAL "static")
				string(APPEND last_flags " -clang:-fmacro-prefix-map=${SW_VCPKG_ROOT}/=")
			endif()
			sw_write_vcpkg_file_if_changed_internal("${dir}/${triplet_name}.cmake"
				"set(VCPKG_TARGET_ARCHITECTURE x64)"
				"set(VCPKG_CRT_LINKAGE dynamic)"
				"set(VCPKG_LIBRARY_LINKAGE ${library_linkage})"
				"set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE \"\${CMAKE_CURRENT_LIST_DIR}/${triplet_name}.toolchain.cmake\")"
				"set(VCPKG_HASH_ADDITIONAL_FILES \"\${CMAKE_CURRENT_LIST_DIR}/${triplet_name}.rules.cmake\")"
			)
			sw_write_vcpkg_file_if_changed_internal("${dir}/${triplet_name}.toolchain.cmake"
				"set(CMAKE_C_COMPILER \"${tools_LLVM_BIN}/clang-cl.exe\" CACHE STRING \"\" FORCE)"
				"set(CMAKE_CXX_COMPILER \"${tools_LLVM_BIN}/clang-cl.exe\" CACHE STRING \"\" FORCE)"
				"set(CMAKE_LINKER \"${tools_LLVM_BIN}/lld-link.exe\" CACHE STRING \"\" FORCE)"
				"set(CMAKE_RC_COMPILER \"${tools_LLVM_BIN}/llvm-rc.exe\" CACHE STRING \"\" FORCE)"
				"set(CMAKE_AR \"${tools_LLVM_BIN}/llvm-lib.exe\" CACHE FILEPATH \"\" FORCE)"
				"set(CMAKE_C_COMPILER_AR \"${tools_LLVM_BIN}/llvm-lib.exe\" CACHE FILEPATH \"\" FORCE)"
				"set(CMAKE_CXX_COMPILER_AR \"${tools_LLVM_BIN}/llvm-lib.exe\" CACHE FILEPATH \"\" FORCE)"
				"set(CMAKE_MT \"${tools_MT}\" CACHE FILEPATH \"\" FORCE)"
				"set(CMAKE_USER_MAKE_RULES_OVERRIDE \"\${CMAKE_CURRENT_LIST_DIR}/${triplet_name}.rules.cmake\")"
			)
			# clang-cl 은 CMAKE_<LANG>_FLAGS 를 타깃 COMPILE_OPTIONS 앞에 두어 포트의 -Werror 가 -Wno-error 를 이긴다 — <FLAGS> 뒤(명령줄 끝)에 붙인다.
			# clang-cl 은 /EHsc 가 없으면 예외가 꺼진다(spirv-cross 가 throw 를 쓴다).
			sw_write_vcpkg_file_if_changed_internal("${dir}/${triplet_name}.rules.cmake"
				"foreach(lang IN ITEMS C CXX)"
				"if(DEFINED CMAKE_\${lang}_COMPILE_OBJECT AND NOT CMAKE_\${lang}_COMPILE_OBJECT MATCHES \"-Wno-error\")"
				"string(REPLACE \"<FLAGS>\" \"<FLAGS> ${last_flags}\" CMAKE_\${lang}_COMPILE_OBJECT \"\${CMAKE_\${lang}_COMPILE_OBJECT}\")"
				"endif()"
				"endforeach()"
				"if(DEFINED CMAKE_CXX_COMPILE_OBJECT AND NOT CMAKE_CXX_COMPILE_OBJECT MATCHES \"/EH\")"
				"string(REPLACE \"<FLAGS>\" \"<FLAGS> /EHsc\" CMAKE_CXX_COMPILE_OBJECT \"\${CMAKE_CXX_COMPILE_OBJECT}\")"
				"endif()"
			)
		endforeach()
	endif()

	# 웹: 엔진은 pthread(공유 메모리)로 짓는다(Platform/Web.cmake) — 포트도 -pthread(atomics · bulk-memory)여야 링크된다. 기본 triplet 을 읽고 플래그만 더해
	# 도구 사슬 · 연결 방식은 vcpkg 기본을 따른다. -msimd128 은 엔진(Architecture.cmake)과 같게 — Jolt 의 벡터 형식이 v128 로 바뀌어 섞으면 ABI 가 갈린다.
	sw_write_vcpkg_file_if_changed_internal("${dir}/wasm32-emscripten-pthread.cmake"
		"include(\"\${VCPKG_ROOT_DIR}/triplets/community/wasm32-emscripten.cmake\")"
		"set(VCPKG_C_FLAGS \"-pthread -msimd128 -fmacro-prefix-map=\${VCPKG_ROOT_DIR}/=\")"
		"set(VCPKG_CXX_FLAGS \"-pthread -msimd128 -fmacro-prefix-map=\${VCPKG_ROOT_DIR}/=\")"
	)

	# Android(arm64): 위 arm64-linux 와 같은 까닭으로 FMA 축약을 끄고, 배포 실행 파일에 vcpkg 뿌리 경로를 남기지 않는다. 나머지는 vcpkg 기본 triplet 을 따른다.
	sw_write_vcpkg_file_if_changed_internal("${dir}/arm64-android.cmake"
		"include(\"\${VCPKG_ROOT_DIR}/triplets/arm64-android.cmake\")"
		"set(VCPKG_C_FLAGS \"-fmacro-prefix-map=\${VCPKG_ROOT_DIR}/= -ffp-contract=off\")"
		"set(VCPKG_CXX_FLAGS \"-fmacro-prefix-map=\${VCPKG_ROOT_DIR}/= -ffp-contract=off\")"
	)

	set(${OUT_DIR} "${dir}" PARENT_SCOPE)
endfunction()
