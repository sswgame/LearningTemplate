/**
 * @file AsymmetricHorrorHUDViewModel.h
 * @brief 비대칭 공포 HUD 문서가 보이는 값입니다 — 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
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
     * @class AsymmetricHorrorHUDViewModel
     * @brief 비대칭 공포 HUD 의 뷰모델입니다. `AsymmetricHorrorViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서의 번역 키다 — 여기는 수와 보임만 든다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 된다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Asymmetric Horror HUD View Model" )
    class SW_KIT_CLIENT_API AsymmetricHorrorHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Remaining Generators" )
        int32 _remainingGenerators{ 0 }; ///< 전원까지 남은 발전기 수입니다
        PROPERTY( DisplayName = "Activity Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _activityRatio{ 0.0f }; ///< 생존자 0 이 하고 있는 일의 진행입니다. 하는 일이 없으면 0 입니다
        PROPERTY( DisplayName = "Heartbeat", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _heartbeat{ 0.0f }; ///< 심장 소리 세기입니다
        PROPERTY( DisplayName = "Skill Check Visibility" )
        WidgetVisibility _skillCheckVisibility{ WidgetVisibility::Collapsed }; ///< 스킬 체크가 떴으면 안내를 보입니다
    };
} // namespace sw
