# ==============================================================================
# @file Source/Dev/Features/RHIValidation/CMakeLists.txt
# @brief RHI 검증 개발 기능 DLL(DevFeature_RHIValidation) — bindless 색인 검증 겹을 RHI 데코레이터 칸에 붙인다.
#        개발 기능 등록부(`SW_DEV_FEATURE`)가 DevTools 에 있어 DevTools 를 더 링크하고, 엔진 서비스를 범위에서 찾는다(SW_TOOL_INTERNAL, DevTools 와 같다).
# ==============================================================================

sw_add_dev_feature(DevFeature_RHIValidation
	LINK_PRIVATE DevTools
	DEFINITIONS SW_TOOL_INTERNAL
)
