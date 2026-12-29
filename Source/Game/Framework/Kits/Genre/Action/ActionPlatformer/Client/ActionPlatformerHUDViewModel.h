/**
 * @file ActionPlatformerHUDViewModel.h
 * @brief 갈림길 판의 HUD 문서가 보이는 글(단계 · 금화 · 체력 · 마나 · 선택지 · 음식 · 가면)과 막대, 승패입니다 — 뷰 컴포넌트는 `show` 만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ActionPlatformerGameModeComponent;

    /** @class ActionPlatformerHUDViewModel @brief 액션 플랫포머 갈림길 판의 HUD 뷰모델입니다. 게임 스레드만. */
    REFLECT( DisplayName = "Action Platformer HUD View Model" )
    class SW_KIT_CLIENT_API ActionPlatformerHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 디렉터의 지금 값을 넣습니다. 같은 글이면 알리지 않는다. */
        void show( const ActionPlatformerGameModeComponent& director );

    private:
        friend struct ActionPlatformerHUDViewModelTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 가면 칸의 한 줄(이름과 랭크)입니다 — 풀지 않은 현지화 메시지다. 가면을 들지 않은 칸은 빈 글입니다. */
        static string makeMaskLine( string_view name, optional<int32> rank );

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
        string _maskWorn{}; ///< 쓴 가면의 이름과 랭크(`makeMaskLine`, 가면 없는 판은 빈 글)
        PROPERTY( DisplayName = "Spare Mask" )
        string _maskSpare{}; ///< 남는 가면의 이름과 랭크(버린 가면이 올린다)
        PROPERTY( DisplayName = "Swap Ready Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _swapReadyRatio{ 1.0f }; ///< 가면을 다시 바꿔 쓸 수 있기까지 찬 비율
    };
} // namespace sw
