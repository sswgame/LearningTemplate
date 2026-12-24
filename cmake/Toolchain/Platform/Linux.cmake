# ==============================================================================
# @file cmake/Toolchain/Platform/Linux.cmake
# @brief Linux 플랫폼 정의 (find_library, RPATH, INTERFACE)
# @note GPU(OpenGL/GLX/Vulkan) → sw_graphics_libs
# X11/xcb는 플랫폼(윈도잉/WSI)에 유지
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../../Modules/Config/Log.cmake")

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
	return()
endif()

add_library(sw_platform_linux INTERFACE)
target_compile_definitions(sw_platform_linux INTERFACE SW_PLATFORM_LINUX SW_PLATFORM_POSIX SW_PLATFORM_NAME="Linux")  # 이름은 sw::build::kPlatformName

# arm64 리눅스는 전용 서버만 지원한다 — vcpkg.json 이 DXC · Dawn · Vulkan 로더 · 텍스처 코덱을 arm64-linux 에 깔지 않는다(directx-dxc 는 x64 만 지어진다).
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$" AND NOT SW_TARGET_TYPE STREQUAL "Server")
	sw_log(Toolchain FATAL_ERROR "Linux ARM64 builds the dedicated server only - use a server preset (cmake --preset Ninja-Release-Server) or -DSW_TARGET_TYPE=Server")
endif()

# 전용 서버(SW_TARGET_TYPE=Server)는 창이 없다 — X11 · xcb 를 찾지도 링크하지도 않는다. 서버 기계에는 X 가 없고, 링크해 두면 동적 링커가
# main 전에 libX11.so 를 찾다 실패한다. X11 을 쓰는 .cpp(Window · Input 의 Linux 폴더)는 서버가 폴더째 짓지 않는다(`SW_EXCLUDED_ENGINE_FOLDERS`).
if(NOT SW_TARGET_TYPE STREQUAL "Server")
	# ------------------------------------------------------------------------------
	# 1) X11 / xcb — 윈도잉 + Vulkan WSI (XGetXCBConnection / VK_KHR_xcb_surface)
	# ------------------------------------------------------------------------------
	# 클라이언트 빌드에는 모두 필수다 — 없으면 구성을 세운다(예전에는 경고만 남기고 링크 단계에서야 섰다).
	# 패키지: libx11-dev · libxcb1-dev · libx11-xcb-dev(apt 로 깐다).
	find_package(X11 REQUIRED)
	target_link_libraries(sw_platform_linux INTERFACE ${X11_LIBRARIES})
	target_include_directories(sw_platform_linux INTERFACE ${X11_INCLUDE_DIR})

	# RandR(모니터 목록)은 헤더만 빌드에 쓰고 라이브러리는 실행 때 올린다(`X11Monitors`) - X 없이 도는 기계에서도 게임이 동적 링커 단계에서 서지 않게 한다(GLFW · SDL 과 같다). 패키지: libxrandr-dev(apt 로 깐다).
	if(NOT X11_Xrandr_INCLUDE_PATH)
		sw_log(Toolchain FATAL_ERROR "X11/extensions/Xrandr.h not found (package libxrandr-dev) - the X11 window reads monitors through RandR")
	endif()
	target_include_directories(sw_platform_linux INTERFACE ${X11_Xrandr_INCLUDE_PATH})

	# pkg-config 로 찾는 선택 의존(AT-SPI · XTest · Wayland)보다 먼저 찾는다 — 찾기 전에는 `pkg_check_modules` 명령 자체가 없다.
	# XTest 만 켰으면 없어도 멈추지 않는다(그 주입기는 없으면 끄는 개발 도구다).
	if(SW_ENABLE_ATSPI OR SW_ENABLE_WAYLAND)
		find_package(PkgConfig REQUIRED)
	elseif(SW_ENABLE_XTEST)
		find_package(PkgConfig)
	endif()

	find_path(SW_XCB_INCLUDE_DIR NAMES xcb/xcb.h REQUIRED)
	find_library(SW_XCB_LIBRARY NAMES xcb REQUIRED)
	find_library(SW_X11_XCB_LIBRARY NAMES X11-xcb REQUIRED)
	target_include_directories(sw_platform_linux INTERFACE ${SW_XCB_INCLUDE_DIR})
	target_link_libraries(sw_platform_linux INTERFACE ${SW_XCB_LIBRARY} ${SW_X11_XCB_LIBRARY})

	# AT-SPI 접근성 브리지(`SW_ENABLE_ATSPI`) — D-Bus 위의 org.a11y.atspi 객체를 libdbus-1 로 내보낸다. 패키지: libdbus-1-dev(apt 로 깐다).
	# 라이선스: libdbus 는 AFL-2.1 또는 GPL-2.0+ 이중 — AFL-2.1(허용 라이선스)로 쓴다. 동적 링크이고 배포물에 싣지 않는 시스템 라이브러리다.
	if(SW_ENABLE_ATSPI)
		pkg_check_modules(SW_DBUS REQUIRED IMPORTED_TARGET GLOBAL dbus-1)
		target_link_libraries(sw_platform_linux INTERFACE PkgConfig::SW_DBUS)
		target_compile_definitions(sw_platform_linux INTERFACE SW_WITH_ATSPI)
		sw_log(Toolchain STATUS "Linux: AT-SPI accessibility bridge enabled (libdbus-1 ${SW_DBUS_VERSION})")
	endif()

	# ------------------------------------------------------------------------------
	# XTest 입력 주입기(`SW_ENABLE_XTEST`, 선택 의존) — X 서버에 마우스 · 키를 넣어 X11 창 입력을 시험한다. 패키지: libxtst-dev(apt 로 깐다).
	# 라이선스: libXtst 는 MIT 계열이다. 동적 링크이고 배포물에 싣지 않는 시스템 라이브러리다. 없으면 오류로 멈추지 않고 기능을 끈다(주입기는 개발 도구).
	if(SW_ENABLE_XTEST)
		if(PKG_CONFIG_FOUND)
			pkg_check_modules(SW_XTST IMPORTED_TARGET GLOBAL xtst)
		endif()
		if(SW_XTST_FOUND)
			target_link_libraries(sw_platform_linux INTERFACE PkgConfig::SW_XTST)
			target_compile_definitions(sw_platform_linux INTERFACE SW_WITH_XTEST)
			sw_log(Toolchain STATUS "Linux: XTest input injector enabled (libxtst ${SW_XTST_VERSION})")
		else()
			sw_log(Toolchain STATUS "Linux: XTest injector not available (pkg-config or libxtst not found) - input.xtest reports it is off")
		endif()
	endif()

	# 1-1) Wayland(선택, `SW_ENABLE_WAYLAND`) — 창 · 입력 · 커서. 프로토콜 클라이언트 코드(xdg-shell · fractional-scale · cursor-shape · pointer-constraints · relative-pointer)는 구성 때 wayland-scanner 로 만든다.
	# 패키지: libwayland-dev(wayland-egl 포함) · libegl-dev(GL 컨텍스트 `EGLPlatformContext`) · libxkbcommon-dev · wayland-protocols(apt 로 깐다). Vulkan 표면은 vcpkg vulkan-loader[wayland] 가 낸다.
	# ------------------------------------------------------------------------------
	if(SW_ENABLE_WAYLAND)
		pkg_check_modules(SW_WAYLAND REQUIRED IMPORTED_TARGET wayland-client wayland-cursor wayland-egl egl xkbcommon)
		pkg_get_variable(SW_WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
		if(NOT SW_WAYLAND_PROTOCOLS_DIR)
			sw_log(Toolchain FATAL_ERROR "SW_ENABLE_WAYLAND: wayland-protocols (pkgdatadir) not found")
		endif()
		find_program(SW_WAYLAND_SCANNER wayland-scanner REQUIRED)

		# 프로토콜 XML 목록(wayland-protocols pkgdatadir 아래 상대 경로). 헤더 이름은 XML 파일 이름에서 정해진다(`<이름>-client-protocol.h`).
		# fractional-scale · cursor-shape 는 staging 이라 wayland-protocols 1.32 이상이 있어야 한다 — 없으면 아래 검사가 구성을 세운다.
		set(wayland_protocol_xmls
			"stable/xdg-shell/xdg-shell.xml"
			"staging/fractional-scale/fractional-scale-v1.xml" # 소수 배율(`wp_fractional_scale_v1`)
			"staging/cursor-shape/cursor-shape-v1.xml" # 커서 모양(`wp_cursor_shape_manager_v1`)
			# cursor-shape 의 생성 코드가 `zwp_tablet_tool_v2` 인터페이스를 가리켜 링크에 필요하다(쓰지는 않는다).
			"unstable/tablet/tablet-unstable-v2.xml"
			"unstable/pointer-constraints/pointer-constraints-unstable-v1.xml" # 포인터 잠금 · 가둠
			"unstable/relative-pointer/relative-pointer-unstable-v1.xml" # 잠긴 동안의 상대 이동
			"unstable/text-input/text-input-unstable-v3.xml" # 입력기(`zwp_text_input_v3`)
		)
		set(wayland_gen_dir "${CMAKE_BINARY_DIR}/generated/wayland")
		file(MAKE_DIRECTORY "${wayland_gen_dir}")
		set(wayland_gen_files "")
		foreach(protocol_rel_xml IN LISTS wayland_protocol_xmls)
			set(protocol_xml "${SW_WAYLAND_PROTOCOLS_DIR}/${protocol_rel_xml}")
			if(NOT EXISTS "${protocol_xml}")
				sw_log(Toolchain FATAL_ERROR "SW_ENABLE_WAYLAND: protocol XML not found: ${protocol_xml} (wayland-protocols 1.32 or newer is required)")
			endif()
			get_filename_component(protocol_name "${protocol_xml}" NAME_WE)
			set(protocol_header "${wayland_gen_dir}/${protocol_name}-client-protocol.h")
			set(protocol_source "${wayland_gen_dir}/${protocol_name}-protocol.c")
			add_custom_command(
				OUTPUT "${protocol_header}" "${protocol_source}"
				COMMAND "${SW_WAYLAND_SCANNER}" client-header "${protocol_xml}" "${protocol_header}"
				COMMAND "${SW_WAYLAND_SCANNER}" private-code "${protocol_xml}" "${protocol_source}"
				DEPENDS "${protocol_xml}"
				COMMENT "wayland-scanner: ${protocol_name}"
				VERBATIM
			)
			list(APPEND wayland_gen_files "${protocol_header}" "${protocol_source}")
		endforeach()
		# 생성 코드는 C 다. Engine(공유 라이브러리)에 들어가므로 위치 독립 코드로 짓는다.
		add_library(sw_wayland_protocols STATIC ${wayland_gen_files})
		set_target_properties(sw_wayland_protocols PROPERTIES POSITION_INDEPENDENT_CODE ON LINKER_LANGUAGE C)
		target_include_directories(sw_wayland_protocols PUBLIC "${wayland_gen_dir}")
		target_link_libraries(sw_wayland_protocols PUBLIC PkgConfig::SW_WAYLAND)
		target_link_libraries(sw_platform_linux INTERFACE sw_wayland_protocols)
		target_compile_definitions(sw_platform_linux INTERFACE SW_WITH_WAYLAND)
		sw_log(Toolchain STATUS "Linux: Wayland window layer enabled (protocols from ${SW_WAYLAND_PROTOCOLS_DIR}: xdg-shell, fractional-scale, cursor-shape, tablet, pointer-constraints, relative-pointer, text-input)")
	endif()

	# ------------------------------------------------------------------------------
	# 2) GPU — OpenGL/GLX + Vulkan 로더 → sw_graphics_*_libs / sw_graphics_libs (전용 서버는 RHI 가 없어 찾지 않는다 — GPU 없는 기계에서도 구성된다)
	# Engine PUBLIC 링크로만 전파 (tools/tests는 미링크)
	# Vulkan: vcpkg vulkan-loader[wayland,xcb,xlib], 없으면 시스템 폴백
	# ------------------------------------------------------------------------------
	if(NOT TARGET sw_graphics_gl_libs)
		add_library(sw_graphics_gl_libs INTERFACE)
	endif()

	# GL · Vulkan 로더는 필수다 — 못 찾으면 구성을 세운다(예전에는 경고만 남기고 RHI 링크에서야 섰다). 아래 갈래는 폴백이 아니라
	# FindOpenGL · FindVulkan 이 시스템마다 다른 모양(타깃 · 변수 · GLVND)으로 답하는 것을 받는 자리다.
	find_package(OpenGL REQUIRED)

	if(OpenGL_FOUND)
		if(TARGET OpenGL::GL)
			target_link_libraries(sw_graphics_gl_libs INTERFACE OpenGL::GL)
		elseif(OPENGL_gl_LIBRARY)
			target_link_libraries(sw_graphics_gl_libs INTERFACE ${OPENGL_gl_LIBRARY})
		endif()

		if(TARGET OpenGL::GLX)
			target_link_libraries(sw_graphics_gl_libs INTERFACE OpenGL::GLX)
		elseif(OPENGL_opengl_LIBRARY AND NOT TARGET OpenGL::GL)
			target_link_libraries(sw_graphics_gl_libs INTERFACE ${OPENGL_opengl_LIBRARY})
		else()
			find_library(SW_GLX_LIBRARY NAMES GLX glx REQUIRED)
			target_link_libraries(sw_graphics_gl_libs INTERFACE ${SW_GLX_LIBRARY})
		endif()
	endif()

	if(NOT TARGET sw_graphics_vulkan_libs)
		add_library(sw_graphics_vulkan_libs INTERFACE)
	endif()

	find_package(Vulkan QUIET)

	if(TARGET Vulkan::Vulkan)
		target_link_libraries(sw_graphics_vulkan_libs INTERFACE Vulkan::Vulkan)
	elseif(Vulkan_LIBRARIES)
		target_link_libraries(sw_graphics_vulkan_libs INTERFACE ${Vulkan_LIBRARIES})
	else()
		# FindVulkan 은 헤더까지 찾아야 답한다 — 헤더는 vcpkg 가 주고 로더만 시스템에 있는 경우 라이브러리를 직접 찾는다.
		find_library(SW_SYSTEM_VULKAN_LIBRARY NAMES vulkan REQUIRED)
		target_link_libraries(sw_graphics_vulkan_libs INTERFACE ${SW_SYSTEM_VULKAN_LIBRARY})
		sw_log(Toolchain STATUS "Linux: Vulkan loader (system): ${SW_SYSTEM_VULKAN_LIBRARY}")
	endif()

	if(NOT TARGET sw_graphics_libs)
		add_library(sw_graphics_libs INTERFACE)
		target_link_libraries(sw_graphics_libs INTERFACE
			sw_graphics_gl_libs
			sw_graphics_vulkan_libs
		)
	endif()
endif()

# ------------------------------------------------------------------------------
# 3) 링크 — 증분 링크 · 기동 결속 · 배포 섹션 GC
# ------------------------------------------------------------------------------
# 공유 라이브러리가 바뀌어도 그것을 링크하는 쪽을 다시 링크하지 않는다(Windows 의 임포트 라이브러리 유지 — OutputLayout.cmake 와 같은 자리, 크로미움 `.TOC` 의 거친 판).
# libEngine.so 하나를 고치면 모듈 · 키트 .so 전부가 다시 링크되던 것을 Engine 하나로 줄인다. 헤더가 바뀐 변경은 ABI 다이제스트 TU 가 다시 컴파일돼 그 모듈이
# 옵션과 무관하게 다시 링크된다(EngineABIDigest.cmake) — 남는 틈은 헤더는 두고 `.cpp` 에서만 지운 내보내기다. 그 틈은 아래 `-z now` 가 기동에서 잡는다.
# 타깃을 만들기 전에 정해야 한다(LINK_DEPENDS_NO_SHARED 의 기본값) — LoadCompileFlags 는 타깃 규칙보다 먼저 읽힌다.
set(CMAKE_LINK_DEPENDS_NO_SHARED ON)
# 개발 구성은 실행 파일도 기동 때 모든 심볼을 결속한다 — 모듈은 이미 `dlopen( RTLD_NOW )`(DynamicLibrary)라 적재에서 죽지만, 실행 파일(App · 테스트)은
# 기본이 지연 결속이라 지운 함수를 처음 부를 때에야 죽었다. 위 증분 링크와 짝이다 — 빌드를 빠져나간 내보내기 제거를 기동에서 잡는다.
# 배포는 정적 링크 한 실행 파일이라 둘 다 해당이 없다.
if(NOT SW_SHIPPING_BUILD)
	target_link_options(sw_platform_linux INTERFACE LINKER:-z,now)
endif()
# 배포본은 쓰지 않는 함수 · 데이터 섹션을 링크에서 버린다(Windows 의 /OPT:REF, NDK 는 이미 준다 — Android.cmake). 등록자는 정적 객체 생성자라
# `.init_array` 가 붙잡아 지워지지 않는다. 크기 판정(5 % 미만이면 뺀다)은 배포본 바이트로 — ThinLTO 가 이미 많이 지운다.
if(SW_SHIPPING_BUILD)
	target_compile_options(sw_platform_linux INTERFACE $<$<CONFIG:Release>:-ffunction-sections> $<$<CONFIG:Release>:-fdata-sections>)
	target_link_options(sw_platform_linux INTERFACE $<$<CONFIG:Release>:LINKER:--gc-sections>)
endif()

list(APPEND SW_FLAG_LIBRARIES sw_platform_linux)
