/**
 * @file BattleHUDViewModel.h
 * @brief 전장 지휘관 HUD 문서(`battlefield/hud.ui.xml`)가 보이는 값입니다 — `BattleHUDComponent` 는 값을 넣기만 하고 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct BattleHUDValues @brief 전장 HUD 한 번 갱신의 값입니다. */
    struct BattleHUDValues
    {
        string  _target{};
        int32   _squad{ 0 };
        int32   _found{ 0 };
        int32   _downed{ 0 };
        int32   _supportWait{ 0 }; ///< 남은 대기시간(초, 올림)
        float32 _guardRatio{ 0.0f };
    };

    /**
     * @class BattleHUDViewModel
     * @brief `BattleHUDComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Battle HUD View Model" )
    class SW_GAME_API BattleHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 값을 넣습니다. 같은 값은 알리지 않으므로 매 프레임 불러도 됩니다. */
        void setValues( const BattleHUDValues& values );

    private:
        PROPERTY( DisplayName = "Target" )
        string _target{};
        PROPERTY( DisplayName = "Squad" )
        int32 _squad{ 0 };
        PROPERTY( DisplayName = "Found" )
        int32 _found{ 0 };
        PROPERTY( DisplayName = "Downed" )
        int32 _downed{ 0 };
        PROPERTY( DisplayName = "Support Wait", Units = s )
        int32 _supportWait{ 0 };
        PROPERTY( DisplayName = "Guard Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _guardRatio{ 0.0f };
    };
} // namespace sw
