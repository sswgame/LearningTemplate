/**
 * @file CardBattleHUDViewModel.h
 * @brief 덱 전투 HUD 문서가 보이는 값입니다 — 클라이언트 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다. 글은 문서의 번역 키다(뷰모델은 수와 보임만 든다).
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
     * @class CardBattleHUDViewModel
     * @brief 덱 전투 HUD 의 뷰모델입니다. `CardBattleViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "CardGame HUD View Model" )
    class SW_KIT_CLIENT_API CardBattleHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Player HP" )
        int32 _playerHP{ 0 }; ///< 내 체력입니다
        PROPERTY( DisplayName = "Player Block" )
        int32 _playerBlock{ 0 }; ///< 내 방어입니다
        PROPERTY( DisplayName = "Enemy HP" )
        int32 _enemyHP{ 0 }; ///< 적 체력입니다
        PROPERTY( DisplayName = "Enemy Intent" )
        int32 _enemyIntent{ 0 }; ///< 적이 이번 턴에 할 일의 양입니다
        PROPERTY( DisplayName = "Energy" )
        int32 _energy{ 0 }; ///< 남은 에너지입니다
        PROPERTY( DisplayName = "Turn" )
        int32 _turn{ 0 }; ///< 턴입니다
        PROPERTY( DisplayName = "Cost" )
        int32 _cost{ 0 }; ///< 고른 카드의 비용입니다
        PROPERTY( DisplayName = "Draw Count" )
        int32 _drawCount{ 0 }; ///< 뽑을 더미 장수입니다
    };
} // namespace sw
