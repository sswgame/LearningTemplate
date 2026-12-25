/**
 * @file SceneLaunchVariables.h
 * @brief 처음 열 씬을 고르는 실행 인자(`gv_firstScene`)입니다. 게임 프레임워크가 읽고, 에디터의 새 창 플레이 · 시나리오 실행기가 자식 프로세스 · 재시작한 게임에 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Engine/Data/Content/GlobalAssetPath.h"

namespace sw
{
    SW_API SW_EXTERN_GLOBAL_VARIABLE( GlobalAssetPath, gv_firstScene );
} // namespace sw
