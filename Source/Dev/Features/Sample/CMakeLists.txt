# ==============================================================================
# @file Source/Dev/Features/Sample/CMakeLists.txt
# @brief 견본 개발 기능 DLL(DevFeature_Sample) — 개발 기능 DLL 의 틀이다. 영역별 기능(검증 RHI 장치 · 프레임 캡처 …)이 이 모양을 따른다.
# ==============================================================================

sw_skip_inactive_module(DevFeature_Sample skip_dev_feature_sample)
if(skip_dev_feature_sample)
	return()
endif()

sw_glob_source_tree(list_dev_feature_sample_source RECURSE "*.cpp" "*.h")
sw_add_module_library(DevFeature_Sample
	DEV_TYPE MODULE
	EXPORTS MODULE # 내보내는 형식이 없다 — 정적 등록(`SW_DEV_FEATURE` · `SW_DEV_COMMAND`)만 한다
	LOG_TAG "DevFeature"
	FOLDER "Source/Dev/Features"
	SOURCES ${list_dev_feature_sample_source}
	LINK_PRIVATE DevTools Engine
	DEFINITIONS SW_TOOL_INTERNAL # 엔진 서비스를 범위에서 찾는다(DevTools 와 같다)
)
