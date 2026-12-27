/**
 * @file MetroidvaniaHUDViewModel.h
 * @brief 메트로배니아 HUD 문서가 보이는 값(체력 · 스태미나 · 물약 · 통화 · 완료율 · 안내 · 결과)입니다 — 뷰 컴포넌트는 세터만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MetroidvaniaHUDViewModel
     * @brief 메트로배니아 HUD 의 뷰모델입니다. `MetroidvaniaViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서가 들고(번역 키) 여기는 수와 보임만 정합니다. 세터는 값이 같으면 알리지 않으므로 매 프레임 불러도 됩니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Metroidvania HUD View Model" )
    class SW_KIT_CLIENT_API MetroidvaniaHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 체력 · 스태미나 비율(0..1)과 남은 물약입니다. */
        void setVitals( float32 healthRatio, float32 staminaRatio, int32 flaskCount );
        /** @brief 가진 통화와 완료율(%)입니다. 보이는 완료율은 내린 정수다. */
        void setProgress( int32 currency, float32 completionPercent );
        /** @brief 죽음 글을 보이거나 숨깁니다(죽어 되살아나기를 기다리는 동안). */
        void setHints( bool bDead );
        /** @brief 낀 문장 이름, 남은 도구 수, 쉬는 곳에서 고른 부적입니다. */
        void setKit( const utf8* pCrestName, int32 toolAmmo, const utf8* pCharmName );
        /** @brief 나침반이 보이는 방 이름과 들은 속마음입니다. 빈 글이면 아무것도 보이지 않습니다. */
        void setNotes( const utf8* pCompassRoom, const string& thought );
        /** @brief 판을 지기까지 남은 죽음 수입니다. 상한이 없는 판이면(빈 값) 칸을 숨깁니다. */
        void setDeathsLeft( const optional<int32>& deathsLeft );
        /** @brief 판의 결과에 맞춰 승리 · 패배 글을 보이거나 숨깁니다. */
        void setResult( MatchResult result );

    private:
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 1.0f };
        PROPERTY( DisplayName = "Stamina Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _staminaRatio{ 1.0f };
        PROPERTY( DisplayName = "Flasks" )
        int32 _flaskCount{ 0 };
        PROPERTY( DisplayName = "Currency" )
        int32 _currency{ 0 };
        PROPERTY( DisplayName = "Completion Percent" )
        int32 _completion{ 0 };
        PROPERTY( DisplayName = "Crest" )
        string _crest{};
        PROPERTY( DisplayName = "Tool Ammo" )
        int32 _toolAmmo{ 0 };
        PROPERTY( DisplayName = "Selected Charm" )
        string _charm{};
        PROPERTY( DisplayName = "Compass Room" )
        string _compassRoom{};
        PROPERTY( DisplayName = "Thought" )
        string _thought{};
        PROPERTY( DisplayName = "Dead Visibility" )
        WidgetVisibility _deadVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Win Visibility" )
        WidgetVisibility _winVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Lose Visibility" )
        WidgetVisibility _loseVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Deaths Left" )
        int32 _deathsLeft{ 0 };
        PROPERTY( DisplayName = "Deaths Left Visibility" )
        WidgetVisibility _deathsLeftVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
