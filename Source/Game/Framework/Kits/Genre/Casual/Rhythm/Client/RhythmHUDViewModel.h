/**
 * @file RhythmHUDViewModel.h
 * @brief 리듬 HUD 문서가 보이는 값입니다 — 클라이언트 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다. 글은 문서의 번역 키다(뷰모델은 수와 보임만 든다).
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
     * @class RhythmHUDViewModel
     * @brief 리듬 HUD 의 뷰모델입니다. `RhythmViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Rhythm HUD View Model" )
    class SW_KIT_CLIENT_API RhythmHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Score" )
        int32 _score{ 0 }; ///< 점수입니다
        PROPERTY( DisplayName = "Combo" )
        int32 _combo{ 0 }; ///< 지금 콤보입니다
        PROPERTY( DisplayName = "Accuracy" )
        int32 _accuracy{ 0 }; ///< 정확도입니다(%)
        PROPERTY( DisplayName = "Life Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _lifeRatio{ 0.0f }; ///< 남은 라이프 비율(0..1, 막대)입니다
    };
} // namespace sw
