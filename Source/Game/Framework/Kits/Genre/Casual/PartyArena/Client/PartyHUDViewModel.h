/**
 * @file PartyHUDViewModel.h
 * @brief 파티 아레나 HUD 문서가 보이는 값입니다 — 클라이언트 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다. 글은 문서의 번역 키다(뷰모델은 수와 보임만 든다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PartyHUDViewModel
     * @brief 파티 아레나 HUD 의 뷰모델입니다. `PartyArenaViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "PartyArena HUD View Model" )
    class SW_KIT_CLIENT_API PartyHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Round" )
        int32 _round{ 0 }; ///< 지금 라운드입니다(1 부터)
        PROPERTY( DisplayName = "Time Left" )
        int32 _timeLeft{ 0 }; ///< 라운드의 남은 초입니다(올림, 제한이 없으면 0)
        PROPERTY( DisplayName = "Round Score" )
        int32 _roundScore{ 0 }; ///< 내 라운드 점수입니다
        PROPERTY( DisplayName = "Total" )
        int32 _total{ 0 }; ///< 내 순위 점수 합입니다
        PROPERTY( DisplayName = "Win Score" )
        int32 _winScore{ 0 }; ///< 우승 점수입니다
        PROPERTY( DisplayName = "Combo" )
        int32 _combo{ 0 }; ///< 튕김 콤보입니다
    };
} // namespace sw
