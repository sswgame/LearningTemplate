/**
 * @file ScavengerHUDViewModel.h
 * @brief 협동 수집 공포 HUD 문서가 보이는 값입니다 — 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ScavengerHUDViewModel
     * @brief 협동 수집 공포 HUD 의 뷰모델입니다. `ScavengerViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서의 번역 키다 — 여기는 수와 보임만 든다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 된다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Scavenger HUD View Model" )
    class SW_KIT_CLIENT_API ScavengerHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Quota Left" )
        int32 _quotaLeft{ 0 }; ///< 이번 주기에 더 팔아야 할 값입니다
        PROPERTY( DisplayName = "Days Left" )
        int32 _daysLeft{ 0 }; ///< 마감 날까지 남은 날입니다
        PROPERTY( DisplayName = "Ship Value" )
        int32 _shipValue{ 0 }; ///< 우주선에 실은 고철의 값입니다
        PROPERTY( DisplayName = "Credits" )
        int32 _credits{ 0 }; ///< 회사 돈입니다
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 0.0f }; ///< 승무원 0 의 체력 비율입니다
        PROPERTY( DisplayName = "Day Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _dayRatio{ 0.0f }; ///< 지금 위성에서 흐른 하루의 비율입니다
        PROPERTY( DisplayName = "Terminal Name", Tooltip = "Localization key (the source text when the table has no entry)" )
        string _terminalName{}; ///< 터미널에서 고른 물건의 이름(번역 키)과 값입니다
        PROPERTY( DisplayName = "Terminal Price" )
        int32 _terminalPrice{ 0 };
        PROPERTY( DisplayName = "Hour" )
        int32 _hour{ 0 }; ///< 시계의 시(0..23)입니다
        PROPERTY( DisplayName = "Scrap Percent" )
        int32 _scrapPercent{ 0 }; ///< 지금 날씨의 고철 값 배율(%)입니다
        PROPERTY( DisplayName = "Threat Percent" )
        int32 _threatPercent{ 0 }; ///< 지금 날씨의 위협 배율(%)입니다
        PROPERTY( DisplayName = "Orbit Visibility" )
        WidgetVisibility _orbitVisibility{ WidgetVisibility::Collapsed }; ///< 궤도의 안내와 터미널을 보입니다
        PROPERTY( DisplayName = "Dead View Visibility" )
        WidgetVisibility _deadViewVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Guide Visibility" )
        WidgetVisibility _guideVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "View Number Visibility" )
        WidgetVisibility _viewNumberVisibility{ WidgetVisibility::Collapsed }; ///< 관전 · 안내에 함께 쓰는 번호 칸
        PROPERTY( DisplayName = "Viewed Crew Number" )
        int32 _viewNumber{ 0 };
        PROPERTY( DisplayName = "Light Visibility" )
        WidgetVisibility _lightVisibility{ WidgetVisibility::Collapsed }; ///< 화면이 보이는 승무원의 손전등이 켜진 표시입니다
        PROPERTY( DisplayName = "Warning Visibility" )
        WidgetVisibility _warningVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Warning Steps" )
        int32 _warningSteps{ 0 };

        /** @brief 남의 화면을 보는 까닭(죽어서 관전 · 우주선에서 안내)과 그 승무원의 번호(1 부터)입니다. 둘 다 false 면 내 화면입니다. */
        void setOtherView( bool bDead, bool bGuide, int32 crewNumber );
        /** @brief 동료 경고의 위협까지 칸 수입니다. 없음이면 감춥니다. */
        void setWarning( optional<int32> steps );
    };
} // namespace sw
