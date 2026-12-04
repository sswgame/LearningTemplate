/**
 * @file PartyHUDViewModel.h
 * @brief 파티 아레나 HUD 문서가 보이는 값입니다 — 클라이언트 뷰 컴포넌트는 세터만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다. 글은 문서의 번역 키다(뷰모델은 수와 보임만 든다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Presentation/UIViewModel.h"
#include "Engine/Presentation/WidgetVisibility.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Foundation/GameMode/MatchResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PartyHUDViewModel
     * @brief 파티 아레나 HUD 의 뷰모델입니다. `PartyArenaViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 세터는 값이 같으면 알리지 않으므로 매 프레임 불러도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "PartyArena HUD View Model" )
    class SW_KIT_CLIENT_API PartyHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY();

        PartyHUDViewModel();
        ~PartyHUDViewModel() override;

        const TypeInfo* getTypeInfo() const override;

        /** @brief 지금 라운드입니다(1 부터). */
        void setRound( int32 round );
        /** @brief 라운드의 남은 초입니다(올림, 제한이 없으면 0). */
        void setTimeLeft( int32 timeLeft );
        /** @brief 내 라운드 점수입니다. */
        void setRoundScore( int32 roundScore );
        /** @brief 내 순위 점수 합입니다. */
        void setTotal( int32 total );
        /** @brief 우승 점수입니다. */
        void setWinScore( int32 winScore );
        /** @brief 튕김 콤보입니다. */
        void setCombo( int32 combo );
        /** @brief 판 결과입니다. Win 이면 승리 표시, Lose 이면 패배 표시를 보이고 나머지는 둘 다 숨깁니다. */
        void setResult( MatchResult result );

        int32            getRound() const { return _round; }
        int32            getTimeLeft() const { return _timeLeft; }
        int32            getRoundScore() const { return _roundScore; }
        int32            getTotal() const { return _total; }
        int32            getWinScore() const { return _winScore; }
        int32            getCombo() const { return _combo; }
        WidgetVisibility getWonVisibility() const { return _wonVisibility; }
        WidgetVisibility getLostVisibility() const { return _lostVisibility; }

    private:
        PROPERTY( DisplayName = "Round" )
        int32 _round{ 0 };
        PROPERTY( DisplayName = "Time Left" )
        int32 _timeLeft{ 0 };
        PROPERTY( DisplayName = "Round Score" )
        int32 _roundScore{ 0 };
        PROPERTY( DisplayName = "Total" )
        int32 _total{ 0 };
        PROPERTY( DisplayName = "Win Score" )
        int32 _winScore{ 0 };
        PROPERTY( DisplayName = "Combo" )
        int32 _combo{ 0 };
        PROPERTY( DisplayName = "Won Visibility" )
        WidgetVisibility _wonVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Lost Visibility" )
        WidgetVisibility _lostVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
