/**
 * @file JRPGStoryProgress.h
 * @brief 판을 넘어 남는 계정 진행입니다 — 주인공별 챕터와 인스턴스 던전의 입장 횟수. 디렉터가 `PlayerStatsSubsystem` 의 진행 파일로 쓰고 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/PassiveLoadout.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/StoryRoster.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 멤버 하나의 패시브 숙련과 끼운 목록입니다. */
    REFLECT()
    struct JRPGPassiveMastery
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _memberID{};
        PROPERTY()
        PassiveLoadout _loadout{};
    };

    /** @brief 주인공 진행, 던전 입장 기록, 패시브 숙련, 끝낸 필드 커맨드입니다. */
    REFLECT()
    struct SW_KIT_API JRPGStoryProgress
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        StoryRoster _roster{};
        PROPERTY( RuntimeState )
        PeriodicProgress _dungeon{};
        PROPERTY( RuntimeState )
        vector<JRPGPassiveMastery> _listMastery{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listNPCDone{}; ///< 필드 커맨드를 끝낸 NPC
        PROPERTY( RuntimeState, Min = 0 )
        int64 _fieldGold{ 0 }; ///< 필드 커맨드로 받은 돈의 합. NPC 는 계정에 한 번만 주므로 판이 져도 허브로 나간다

        static constexpr StateFormatDesc kStateFormat{ "JRPS" };

        /** @brief 진행을 바이트로 싣습니다. 깨진 바이트는 상태를 바꾸지 않고 false 입니다. */
        SW_DECLARE_STATE_IO();

        /** @brief @p memberID 의 숙련입니다. 없으면 만듭니다. */
        PassiveLoadout& editLoadout( const hashed_string& memberID );
    };
} // namespace sw
