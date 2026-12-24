/**
 * @file JRPGStoryProgress.h
 * @brief 판을 넘어 남는 계정 진행입니다 — 주인공별 챕터와 인스턴스 던전의 입장 횟수. 디렉터가 `PlayerStatsSubsystem` 의 진행 파일로 쓰고 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Progression/LiveProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/StoryRoster.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 주인공 진행과 던전 입장 기록입니다. */
    REFLECT()
    struct SW_KIT_API JRPGStoryProgress
    {
        REFLECT_BODY();

        static constexpr FormatDesc kStateFormat{ "JRPS" };

        /** @brief 진행을 바이트로 싣습니다. 깨진 바이트는 상태를 바꾸지 않고 false 입니다. */
        SW_DECLARE_STATE_IO();

        PROPERTY( RuntimeState )
        StoryRoster _roster{};
        PROPERTY( RuntimeState )
        LiveProgress _dungeon{};
    };
} // namespace sw
