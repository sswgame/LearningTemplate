/**
 * @file ActionPlatformerHUDViewModel.h
 * @brief 갈림길 판의 HUD 문서가 보이는 글(단계 · 금화 · 체력 · 마나 · 선택지 · 음식 · 가면)과 막대, 승패입니다 — 뷰 컴포넌트는 `show` 만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ActionPlatformerGameModeComponent;

    /** @class ActionPlatformerHUDViewModel @brief 액션 플랫포머 갈림길 판의 HUD 뷰모델입니다. 게임 스레드만. */
    REFLECT( DisplayName = "Action Platformer HUD View Model" )
    class SW_KIT_CLIENT_API ActionPlatformerHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 디렉터의 지금 값을 넣습니다. 같은 글이면 알리지 않는다. */
        void show( const ActionPlatformerGameModeComponent& director );

    private:
        PROPERTY( DisplayName = "Status" )
        string _status{};
        PROPERTY( DisplayName = "Choice 1" )
        string _choice1{};
        PROPERTY( DisplayName = "Choice 2" )
        string _choice2{};
        PROPERTY( DisplayName = "Choice 3" )
        string _choice3{};
        PROPERTY( DisplayName = "Cutscene Text" )
        string _cutsceneText{}; ///< 컷신의 글
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 1.0f };
        PROPERTY( DisplayName = "Mana Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _manaRatio{ 1.0f };
        PROPERTY( DisplayName = "Satiety Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _satietyRatio{ 0.0f };
        PROPERTY( DisplayName = "Gold" )
        int32 _gold{ 0 };
        PROPERTY( DisplayName = "Food" )
        string _food{}; ///< 가방 맨 앞 음식의 이름과 든 수
        PROPERTY( DisplayName = "Worn Mask" )
        string _maskWorn{}; ///< 쓴 가면의 이름(가면 없는 판은 빈 글)
        PROPERTY( DisplayName = "Spare Mask" )
        string _maskSpare{}; ///< 남는 가면의 이름
        PROPERTY( DisplayName = "Worn Mask Rank" )
        int32 _maskWornRank{ 0 }; ///< 쓴 가면의 랭크(가면이 없으면 0 이고 `_maskWornRankVisibility` 가 감춘다)
        PROPERTY( DisplayName = "Spare Mask Rank" )
        int32 _maskSpareRank{ 0 }; ///< 남는 가면의 랭크(버린 가면이 올린다)
        PROPERTY( DisplayName = "Worn Mask Rank Visibility" )
        WidgetVisibility _maskWornRankVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Spare Mask Rank Visibility" )
        WidgetVisibility _maskSpareRankVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Swap Ready Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _swapReadyRatio{ 1.0f }; ///< 가면을 다시 바꿔 쓸 수 있기까지 찬 비율
        PROPERTY( DisplayName = "Win Visibility" )
        WidgetVisibility _winVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Lose Visibility" )
        WidgetVisibility _loseVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
