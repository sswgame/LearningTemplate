/**
 * @file MetroidvaniaHUDViewModel.h
 * @brief 메트로배니아 HUD 문서가 보이는 값(체력 · 스태미나 · 물약 · 통화 · 완료율 · 안내 · 결과)입니다 — 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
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
     * @class MetroidvaniaHUDViewModel
     * @brief 메트로배니아 HUD 의 뷰모델입니다. `MetroidvaniaViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서가 들고(번역 키) 여기는 수와 보임만 정합니다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 됩니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Metroidvania HUD View Model" )
    class SW_KIT_CLIENT_API MetroidvaniaHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 1.0f }; ///< 체력 · 스태미나 비율(0..1)과 남은 물약입니다
        PROPERTY( DisplayName = "Stamina Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _staminaRatio{ 1.0f };
        PROPERTY( DisplayName = "Flasks" )
        int32 _flaskCount{ 0 };
        PROPERTY( DisplayName = "Currency" )
        int32 _currency{ 0 };
        PROPERTY( DisplayName = "Completion Percent" )
        int32 _completion{ 0 }; ///< 보이는 완료율은 내린 정수다
        PROPERTY( DisplayName = "Crest" )
        string _crest{};
        PROPERTY( DisplayName = "Tool Ammo" )
        int32 _toolAmmo{ 0 };
        PROPERTY( DisplayName = "Selected Charm" )
        string _charm{};
        PROPERTY( DisplayName = "Compass Room" )
        string _compassRoom{}; ///< 나침반이 보이는 방 이름(빈 글이면 아무것도 보이지 않는다)
        PROPERTY( DisplayName = "Thought" )
        string _thought{};
        PROPERTY( DisplayName = "Dead Visibility" )
        WidgetVisibility _deadVisibility{ WidgetVisibility::Collapsed }; ///< 죽음 글을 보이거나 숨깁니다(죽어 되살아나기를 기다리는 동안)
        PROPERTY( DisplayName = "Deaths Left" )
        int32 _deathsLeft{ 0 }; ///< 판을 지기까지 남은 죽음 수(상한이 없는 판이면 `_deathsLeftVisibility` 가 칸을 숨긴다)
        PROPERTY( DisplayName = "Deaths Left Visibility" )
        WidgetVisibility _deathsLeftVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
