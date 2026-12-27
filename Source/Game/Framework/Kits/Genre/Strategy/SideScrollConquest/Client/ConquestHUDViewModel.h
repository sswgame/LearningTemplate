/**
 * @file ConquestHUDViewModel.h
 * @brief 정복 HUD 문서가 보이는 값입니다 — 클라이언트 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다. 글은 문서의 번역 키다(뷰모델은 수와 보임만 든다).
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
     * @class ConquestHUDViewModel
     * @brief 정복 HUD 의 뷰모델입니다. `ConquestViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "SideScrollConquest HUD View Model" )
    class SW_KIT_CLIENT_API ConquestHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Territory" )
        int32 _territory{ 0 }; ///< 내 거점 수입니다
        PROPERTY( DisplayName = "Site Count" )
        int32 _siteCount{ 0 }; ///< 모든 거점 수입니다
        PROPERTY( DisplayName = "Squad" )
        int32 _squad{ 0 }; ///< 부대원 수입니다
        PROPERTY( DisplayName = "Population" )
        int32 _population{ 0 }; ///< 인구입니다(훈련 대기 포함)
        PROPERTY( DisplayName = "Population Cap" )
        int32 _populationCap{ 0 }; ///< 인구 한도입니다
        PROPERTY( DisplayName = "Resource" )
        int32 _resource{ 0 }; ///< 훈련에 쓰는 자원입니다
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 0.0f }; ///< 지휘관 체력 비율(0..1, 막대)입니다
    };
} // namespace sw
