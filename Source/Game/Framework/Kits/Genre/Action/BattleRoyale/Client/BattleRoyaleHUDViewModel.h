/**
 * @file BattleRoyaleHUDViewModel.h
 * @brief 배틀로얄 HUD 문서가 보이는 값(체력 · 총과 탄 · 남은 인원 · 구역 시간 · 안내 · 결과)입니다 — 뷰 컴포넌트는 세터만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BattleRoyaleHUDViewModel
     * @brief 배틀로얄 HUD 의 뷰모델입니다. `BattleRoyaleViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서가 들고(번역 키) 여기는 수와 보임만 정합니다. 세터는 값이 같으면 알리지 않으므로 매 프레임 불러도 됩니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Battle Royale HUD View Model" )
    class SW_KIT_CLIENT_API BattleRoyaleHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 체력 비율(0..1)입니다. */
        void setHealth( float32 ratio );
        /** @brief 든 총의 이름(아이템 표의 원문 — 글 위젯이 문화권에 맞게 풀어 보인다)과 탄창 · 더 넣을 탄입니다. */
        void setWeapon( string_view name, int32 magazine, int32 spareAmmo );
        /** @brief 죽지 않은 사람 수입니다. */
        void setRemaining( int32 remaining );
        /** @brief 구역의 지금 단계가 끝날 때까지 남은 시간(초)입니다. 보이는 값은 올린 정수다. */
        void setZoneSeconds( float32 seconds );
        /** @brief 뛰어내리기 안내 · 기절 글을 보이거나 숨깁니다. */
        void setHints( bool bDropHint, bool bDowned );
        /** @brief 판의 결과에 맞춰 이긴 글 · 진 글을 보이거나 숨깁니다(`Ongoing` 이면 둘 다 숨긴다). */
        void setResult( MatchResult result );
        /** @brief 총성 · 발소리 방향 줄과 처지 줄(시점 · 자세 · 투척물 · 소모품 · 연료)입니다. */
        void setSense( string_view heard, string_view status );
        /** @brief 데스캠이 비추는 사람(없으면 −1)과 섬광에 먼 화면입니다. */
        void setDeath( int32 killer, bool bBlind );

    private:
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 1.0f };
        PROPERTY( DisplayName = "Weapon Name" )
        string _weaponName{};
        PROPERTY( DisplayName = "Magazine" )
        int32 _magazine{ 0 };
        PROPERTY( DisplayName = "Spare Ammo" )
        int32 _spareAmmo{ 0 };
        PROPERTY( DisplayName = "Remaining People" )
        int32 _remaining{ 0 };
        PROPERTY( DisplayName = "Zone Seconds" )
        int32 _zoneSeconds{ 0 };
        PROPERTY( DisplayName = "Drop Hint Visibility" )
        WidgetVisibility _dropHintVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Downed Visibility" )
        WidgetVisibility _downedVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Win Visibility" )
        WidgetVisibility _winVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Lose Visibility" )
        WidgetVisibility _loseVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Heard Direction" )
        string _heard{};
        PROPERTY( DisplayName = "Status Line" )
        string _status{};
        PROPERTY( DisplayName = "Killer" )
        int32 _killer{ constant::invalid_index::kInt32 };
        PROPERTY( DisplayName = "Deathcam Visibility" )
        WidgetVisibility _deathcamVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Blind Visibility" )
        WidgetVisibility _blindVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
