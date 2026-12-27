/**
 * @file BattleHUDViewModel.h
 * @brief 전장 지휘관 HUD 문서(`battlefield/hud.ui.xml`)가 보이는 값입니다 — `BattleHUDComponent` 가 칸에 값을 넣고(`set`) 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BattleHUDViewModel
     * @brief `BattleHUDComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Battle HUD View Model" )
    class SW_GAME_API BattleHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Target" )
        string _target{};
        PROPERTY( DisplayName = "Squad" )
        int32 _squad{ 0 };
        PROPERTY( DisplayName = "Found" )
        int32 _found{ 0 };
        PROPERTY( DisplayName = "Downed" )
        int32 _downed{ 0 };
        PROPERTY( DisplayName = "Support Wait", Units = s )
        int32 _supportWait{ 0 }; ///< 남은 대기시간(올림)
        PROPERTY( DisplayName = "Guard Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _guardRatio{ 0.0f };
    };
} // namespace sw
