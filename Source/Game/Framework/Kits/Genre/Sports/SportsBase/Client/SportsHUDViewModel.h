/**
 * @file SportsHUDViewModel.h
 * @brief 스포츠 점수판 HUD 의 뷰모델입니다. 종목이 물려받아 제 칸(공격 시간 · 볼카운트)을 더합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SportsGameModeComponent;

    /** @class SportsHUDViewModel @brief 두 팀의 이름과 점수, 구간과 남은 시간입니다. 결과 글은 바탕(`MatchHUDViewModel`)이 넣습니다. 게임 스레드만. */
    REFLECT( DisplayName = "Sports HUD View Model" )
    class SW_KIT_BASE_CLIENT_API SportsHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Home Name" )
        string _homeName{};
        PROPERTY( DisplayName = "Away Name" )
        string _awayName{};
        PROPERTY( DisplayName = "Home Score" )
        int32 _homeScore{ 0 };
        PROPERTY( DisplayName = "Away Score" )
        int32 _awayScore{ 0 };
        PROPERTY( DisplayName = "Time Left" )
        int32 _timeLeft{ 0 }; ///< 이 구간의 남은 초(올림)
        PROPERTY( DisplayName = "Period" )
        int32 _period{ 0 }; ///< 1 부터
        PROPERTY( DisplayName = "Overtime Visibility" )
        WidgetVisibility _overtimeVisibility{ WidgetVisibility::Collapsed };

        /** @brief 디렉터 @p director 의 점수판(`computeBoard`)과 팀 이름을 넣습니다. */
        void updateBoard( const SportsGameModeComponent& director );
    };
} // namespace sw
