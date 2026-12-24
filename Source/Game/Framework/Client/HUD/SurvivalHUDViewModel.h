/**
 * @file SurvivalHUDViewModel.h
 * @brief 생존 HUD 문서(`survival_horde/hud.ui.xml`)가 보이는 값입니다 — `SurvivalHUDComponent` 는 값을 넣기만 하고 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/UI/Interface/UIViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct SurvivalHUDValues @brief 생존 HUD 한 번 갱신의 값입니다. 비율은 0..1 이고 1 이 멀쩡함입니다. */
    struct SurvivalHUDValues
    {
        int32   _wave{ 0 };
        int32   _kills{ 0 };
        int32   _materialCount{ 0 };
        int32   _armedTrapCount{ 0 };
        int32   _followerCount{ 0 };
        float32 _healthRatio{ 1.0f };
        float32 _woundRatio{ 1.0f };
        float32 _infectionRatio{ 1.0f };
    };

    /**
     * @class SurvivalHUDViewModel
     * @brief `SurvivalHUDComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다. 글은 문서의 번역 키이고 여기는 수만 듭니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Survival HUD View Model" )
    class SW_GAME_API SurvivalHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 값을 넣습니다. 같은 값은 알리지 않으므로 매 프레임 불러도 됩니다. */
        void setValues( const SurvivalHUDValues& values );

    private:
        PROPERTY( DisplayName = "Wave" )
        int32 _wave{ 0 };
        PROPERTY( DisplayName = "Kills" )
        int32 _kills{ 0 };
        PROPERTY( DisplayName = "Material Count" )
        int32 _materialCount{ 0 };
        PROPERTY( DisplayName = "Armed Traps" )
        int32 _armedTrapCount{ 0 };
        PROPERTY( DisplayName = "Followers" )
        int32 _followerCount{ 0 };
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 1.0f };
        PROPERTY( DisplayName = "Wound Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _woundRatio{ 1.0f };
        PROPERTY( DisplayName = "Infection Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _infectionRatio{ 1.0f };
    };
} // namespace sw
