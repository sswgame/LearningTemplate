/**
 * @file MechArenaHUDViewModel.h
 * @brief 기체 대전 HUD 문서가 보이는 값(체력 · 부스트 · 탄창 · 두 팀 게이지 · 안내 · 결과)입니다 — 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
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
     * @class MechArenaHUDViewModel
     * @brief 기체 대전 HUD 의 뷰모델입니다. `MechArenaViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서가 들고(번역 키) 여기는 수와 보임만 정합니다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 됩니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Mech Arena HUD View Model" )
    class SW_KIT_CLIENT_API MechArenaHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 1.0f }; ///< 플레이어 기체의 체력 비율 · 남은 부스트 비율(0..1)과 주무기 탄창입니다
        PROPERTY( DisplayName = "Boost Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _boostRatio{ 1.0f };
        PROPERTY( DisplayName = "Ammo" )
        int32 _ammo{ 0 };
        PROPERTY( DisplayName = "Player Gauge" )
        int32 _playerGauge{ 0 }; ///< 두 팀의 남은 전력 게이지입니다
        PROPERTY( DisplayName = "Enemy Gauge" )
        int32 _enemyGauge{ 0 };
        PROPERTY( DisplayName = "Overheat Visibility" )
        WidgetVisibility _overheatVisibility{ WidgetVisibility::Collapsed }; ///< 과열 · 격추 글을 보이거나 숨깁니다
        PROPERTY( DisplayName = "Destroyed Visibility" )
        WidgetVisibility _destroyedVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
