# ==============================================================================
# @file Source/Dev/Features/RHIValidation/CMakeLists.txt
# @brief RHI 검증 개발 기능 DLL(DevFeature_RHIValidation) — bindless 색인 검증 겹을 RHI 데코레이터 칸에 붙인다. 다른 개발 기능 DLL 도 이 모양을 따른다.
# ==============================================================================

sw_skip_inactive_module(DevFeature_RHIValidation skip_dev_feature_rhi_validation)
if(skip_dev_feature_rhi_validation)
	return()
endif()

sw_glob_source_tree(list_dev_feature_rhi_validation_source RECURSE "*.cpp" "*.h")
sw_add_module_library(DevFeature_RHIValidation
	DEV_TYPE MODULE
	EXPORTS MODULE # 내보내는 형식이 없다 — 정적 등록(`SW_DEV_FEATURE` · `SW_DEV_COMMAND`)만 한다
	LOG_TAG "DevFeature"
	FOLDER "Source/Dev/Features"
	SOURCES ${list_dev_feature_rhi_validation_source}
	LINK_PRIVATE DevTools Engine
	DEFINITIONS SW_TOOL_INTERNAL # 엔진 서비스를 범위에서 찾는다(DevTools 와 같다)
)
