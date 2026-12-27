/**
 * @file MatchHUDViewModel.h
 * @brief 판의 결과(이김 · 짐 · 비김)를 보이는 HUD 뷰모델의 바탕입니다.
 * @details 결과 보임 칸을 키트마다 이름을 달리해(won · victory · cleared) 두고 넣는 줄을 따로 적던 자리다 — 비김에 아무 글도 뜨지 않는 HUD 가 섞였다.
 *          칸은 여기 셋이 전부이고, 판 디렉터(`MatchGameModeComponent`)의 뷰는 베이스(`GameModeViewComponent`)가 갱신마다 결과를 넣는다. 키트는 이 형식에서 물려받고 문서에 글 위젯만 둔다.
 *          뷰모델을 디렉터가 쥔 게임(전용 서버도 짓는 쪽)도 쓰도록 `Client` 가 아니라 결과 열거 곁에 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class MatchHUDViewModel @brief 결과 글 셋의 보임을 든 뷰모델입니다. 끝난 판에는 셋 가운데 하나만 보입니다. 게임 스레드만. */
    REFLECT( DisplayName = "Match HUD View Model" )
    class SW_GAME_API MatchHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Win Visibility" )
        WidgetVisibility _winVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Lose Visibility" )
        WidgetVisibility _loseVisibility{ WidgetVisibility::Collapsed }; ///< 졌거나 도망쳐 끝났다(`Lose` · `Fled`)
        PROPERTY( DisplayName = "Draw Visibility" )
        WidgetVisibility _drawVisibility{ WidgetVisibility::Collapsed };

        /** @brief 결과 @p result 의 글 하나만 보입니다(`Ongoing` 이면 셋 다 숨긴다). 값이 같으면 알리지 않는다. */
        void setMatchResult( MatchResult result )
        {
            setShown( _winVisibility, result == MatchResult::Win );
            setShown( _loseVisibility, result == MatchResult::Lose || result == MatchResult::Fled );
            setShown( _drawVisibility, result == MatchResult::Draw );
        }
    };
} // namespace sw
