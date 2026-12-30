# ==============================================================================
# @file Test/Integration/Network/CMakeLists.txt
# @brief 여러 프로세스 네트워크 실행을 CTest 항목으로(`Net.<세션>.<하위 명령>`, 라벨 net) — 전용 서버 · 클라이언트를 띄우는 판정 명령(`Scripts/network_sessions`)마다 하나다.
#        목록이 없다 — 생성기 `Scripts/generators/cmake_tables.py` 가 그 폴더의 모듈을 훑어 표로 낸다(모듈에 `CTEST_ITEMS` 가 없으면 구성이 멈춘다). 손으로만 돌리던 때 한 번도 통과할 수 없던
#        기대 · 로그 글이 바뀌어 지는 정규식이 쌓였다.
# @details 다른 항목과 겹쳐 돈다(RUN_SERIAL 없음) — 포트(`app_run.free_port`) · 산출물 폴더 · 사용자 데이터가 세션마다 다르고, 여러 프로세스의 시각은 벽시계가 아니라 프레임 장벽이 맞춘다. 겹치는 수는
#          함께 떠 있는 프로세스 수(`CtestItem.processes`)를 `Scripts/verify/Verify.json` `_netProcessorsLimit` 에서 자른 `PROCESSORS` 로 ctest 가 잰다. 묶음 검증의 gpu-release(Release ctest 전체)가 돌린다. 따로는 `ctest -L net -j 6`.
#          Release 하나에만 둔다: 보는 것은 프로세스 사이의 길이라 구성을 늘려도 얻는 것이 없고, ASan 은 시한을 넘긴다. Server 는 Game 타깃(Ninja-Release · Linux-Release)이
#          App 과 함께 짓는다 — Client · Server 타깃 구성에는 둘 중 하나가 없어 항목이 없다. 배포 서버의 기동은 shipping-check 가 본다.
# ==============================================================================

if(NOT TARGET App OR NOT TARGET Server OR NOT CMAKE_BUILD_TYPE STREQUAL "Release" OR SW_ENABLE_SANITIZER OR SW_SHIPPING_BUILD)
	return()
endif()

file(GLOB list_net_script CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/Scripts/network_sessions/*.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${list_net_script})
include("${SW_CONFIG_TABLE_DIR}/NetworkTestItems.cmake")   # run-generators 가 낸 SW_NETWORK_TEST_ITEMS

get_filename_component(net_preset "${CMAKE_BINARY_DIR}" NAME)   # build/<프리셋> — 실행기가 build/<프리셋>/Bin 의 실행 파일을 쓴다
set(verify_config_file "${CMAKE_SOURCE_DIR}/Scripts/verify/Verify.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${verify_config_file}")
sw_require_json_value(net_processors_limit "${verify_config_file}" _netProcessorsLimit)
if(NOT net_processors_limit MATCHES "^[1-9][0-9]*$")
	sw_log(Test FATAL_ERROR "Network: ${verify_config_file}: _netProcessorsLimit '${net_processors_limit}' is not a whole number from 1")
endif()
foreach(net_line IN LISTS SW_NETWORK_TEST_ITEMS)
	string(REPLACE "|" ";" list_field "${net_line}")
	list(GET list_field 0 net_name)
	list(GET list_field 1 net_timeout)
	list(GET list_field 2 net_processes)
	list(GET list_field 3 net_scenarios)
	list(GET list_field 4 net_arguments)
	if(net_name STREQUAL "Net.loginConnect.bots" AND NOT TARGET OnlineLoadBot)
		continue() # 부하 봇은 온라인 키트가 하나라도 꺼진 구성에서 짓지 않는다(Source/Programs/OnlineLoadBot/CMakeLists.txt)
	endif()
	string(REPLACE "," ";" net_scenarios "${net_scenarios}")
	string(REPLACE "," ";" net_arguments "${net_arguments}")
	sw_register_scenarios(${net_scenarios})
	if(net_processes GREATER net_processors_limit)
		set(net_processes ${net_processors_limit})
	endif()
	sw_add_test(${net_name} LABEL net TIMEOUT ${net_timeout}
		COMMAND "${Python3_EXECUTABLE}" -X utf8 -m Scripts ${net_arguments} --preset ${net_preset}
		WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
		PROPERTIES PROCESSORS ${net_processes} FIXTURES_REQUIRED ImportedAssets)
	if(SW_CPU_HEAVY_TEST)
		set_tests_properties(${net_name} PROPERTIES DEPENDS ${SW_CPU_HEAVY_TEST})
	endif()
endforeach()
