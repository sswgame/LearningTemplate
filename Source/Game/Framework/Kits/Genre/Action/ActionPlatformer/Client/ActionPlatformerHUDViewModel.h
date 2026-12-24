/**
 * @file ActionPlatformerHUDViewModel.h
 * @brief 갈림길 판의 HUD 문서가 보이는 글(단계 · 금화 · 체력 · 마나 · 선택지)입니다 — 뷰 컴포넌트는 `show` 만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/UI/Interface/UIViewModel.h"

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
    };
} // namespace sw
