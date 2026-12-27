/**
 * @file MonsterHuntProgress.h
 * @brief 판을 넘어 남는 사냥꾼 진행입니다 — 일일 의뢰 피로도와 직업 레벨. 디렉터가 `PlayerStatsSubsystem` 의 진행 파일로 쓰고 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/JobTree.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 피로도 사용 기록과 직업 레벨 · 지금 직업입니다. */
    REFLECT()
    struct SW_KIT_API MonsterHuntProgress
    {
        REFLECT_BODY();
        static constexpr StateFormatDesc kStateFormat{ "MHPG" };

        /** @brief 진행을 바이트로 싣습니다. 깨진 바이트는 상태를 바꾸지 않고 false 입니다. */
        SW_DECLARE_STATE_IO();

        PROPERTY( RuntimeState )
        PeriodicProgress _fatigue{};
        PROPERTY( RuntimeState )
        JobTree _job{};
    };
} // namespace sw
