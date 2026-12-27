/**
 * @file KartHUDViewModel.h
 * @brief 카트 경기 HUD 문서가 보이는 값입니다 — 클라이언트 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다. 글은 문서의 번역 키다(뷰모델은 수와 보임만 든다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class KartHUDViewModel
     * @brief 카트 경기 HUD 의 뷰모델입니다. `KartRaceViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "KartRacing HUD View Model" )
    class SW_KIT_CLIENT_API KartHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Place" )
        int32 _place{ 0 }; ///< 지금 순위입니다(1 부터)
        PROPERTY( DisplayName = "Racer Count" )
        int32 _racerCount{ 0 }; ///< 달리는 차 수입니다
        PROPERTY( DisplayName = "Lap" )
        int32 _lap{ 0 }; ///< 지금 바퀴입니다
        PROPERTY( DisplayName = "Lap Count" )
        int32 _lapCount{ 0 }; ///< 마칠 바퀴 수입니다
        PROPERTY( DisplayName = "Speed" )
        int32 _speed{ 0 }; ///< 속도입니다(km/h)
        PROPERTY( DisplayName = "Countdown" )
        int32 _countdown{ 0 }; ///< 출발까지 남은 초입니다(올림)
        PROPERTY( DisplayName = "Countdown Visibility" )
        WidgetVisibility _countdownVisibility{ WidgetVisibility::Collapsed }; ///< 카운트다운을 보이거나 숨깁니다
        PROPERTY( DisplayName = "Item Visibility" )
        WidgetVisibility _itemVisibility{ WidgetVisibility::Collapsed }; ///< 아이템을 든 표시를 보이거나 숨깁니다
        PROPERTY( DisplayName = "Wrong Way Visibility" )
        WidgetVisibility _wrongWayVisibility{ WidgetVisibility::Collapsed }; ///< 역주행 경고를 보이거나 숨깁니다
        PROPERTY( DisplayName = "Finish Visibility" )
        WidgetVisibility _finishVisibility{ WidgetVisibility::Collapsed }; ///< 결승 표시를 보이거나 숨깁니다
    };
} // namespace sw
