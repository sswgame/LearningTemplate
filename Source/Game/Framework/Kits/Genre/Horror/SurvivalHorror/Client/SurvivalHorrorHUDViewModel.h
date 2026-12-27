/**
 * @file SurvivalHorrorHUDViewModel.h
 * @brief 생존 공포 HUD 문서가 보이는 값입니다 — 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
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
     * @class SurvivalHorrorHUDViewModel
     * @brief 생존 공포 HUD 의 뷰모델입니다. `SurvivalHorrorViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서의 번역 키다 — 여기는 수와 보임만 든다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 된다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Survival Horror HUD View Model" )
    class SW_KIT_CLIENT_API SurvivalHorrorHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Items" )
        int32 _items{ 0 }; ///< 가방에 든 물건 수입니다
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 0.0f }; ///< 체력 비율입니다
        PROPERTY( DisplayName = "Sanity Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _sanityRatio{ 0.0f }; ///< 정신력 비율입니다
        PROPERTY( DisplayName = "Battery Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _batteryRatio{ 0.0f }; ///< 손전등 배터리 비율입니다
        PROPERTY( DisplayName = "Dark Visibility" )
        WidgetVisibility _darkVisibility{ WidgetVisibility::Collapsed }; ///< 빛 없이 어둠에 있는 안내를 보입니다
        PROPERTY( DisplayName = "Hallucination Visibility" )
        WidgetVisibility _hallucinationVisibility{ WidgetVisibility::Collapsed }; ///< 환각의 글을 보입니다
        PROPERTY( DisplayName = "Fight Visibility" )
        WidgetVisibility _fightVisibility{ WidgetVisibility::Collapsed }; ///< 전투 중의 글을 보입니다
    };
} // namespace sw
