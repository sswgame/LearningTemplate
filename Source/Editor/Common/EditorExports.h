/**
 * @file EditorExports.h
 * @brief EditorModule SHARED DLL 의 SW_EDITOR_API 입니다(Dev 전용 — 확장 모듈 `GF_EditorPlugin_*` · `SWGameEditor` 가 링크합니다).
 */
#pragma once
#include "Core/Foundation/Macros.h"

// ------------------------------------------------------------------------------
// 1) SW_EDITOR_API — EditorModule 내보내기
//    EditorTest 처럼 소스를 직접 컴파일하는 곳(둘 다 정의 안 됨)은 SW_DLL_DEFAULT 다
// ------------------------------------------------------------------------------

#if defined( SW_EDITOR_EXPORTS )
    #define SW_EDITOR_API SW_DLL_EXPORT
#elif defined( SW_EDITOR_IMPORTS )
    #define SW_EDITOR_API SW_DLL_IMPORT
#else
    #define SW_EDITOR_API SW_DLL_DEFAULT
#endif
