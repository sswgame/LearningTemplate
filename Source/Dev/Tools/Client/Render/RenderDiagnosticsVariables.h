/**
 * @file RenderDiagnosticsVariables.h
 * @brief 에디터의 볼륨 안개 창이 읽고 쓰는 렌더 진단 변수입니다. 뜻은 정의(`RenderDiagnosticsVariables.cpp`)에 있습니다.
 * @details 일반 참조 매크로를 쓰는 까닭은 `Dev/Tools/DevToolsVariables.h` 에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"

namespace sw
{
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( FogDebugView, gv_fogDebugView );
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE_RANGE( int32, gv_fogDebugSlice );
} // namespace sw
