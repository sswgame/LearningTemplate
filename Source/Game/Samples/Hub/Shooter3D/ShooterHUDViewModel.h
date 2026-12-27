/**
 * @file ShooterHUDViewModel.h
 * @brief 슈터 HUD 문서가 보이는 값(체력 · 탄약 · 무기 이름 · 거리 측정기의 거리 · 조준선 · 맞음 표시)입니다 — 게임은 세터만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ShooterHUDViewModel
     * @brief 슈터 플레이어 HUD 의 뷰모델입니다(Lyra 의 HUD 위젯이 보는 값 · UE5 MVVM ViewModel 자리). `ShooterPlayerComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다(UI 를 모른다 — 전용 서버도 짓는다).
     * @details 칸은 슈터의 것이라 게임이 가집니다 — HUD 컨트롤러(클라이언트 전용)는 게임이 건 뷰모델을 빌려 쓰기만 합니다(`HUDControllerComponent::attachViewModel`).
     *          값은 보일 모양이 아니라 데이터입니다. 탄약은 탄창 · 예비 두 수, 무기 이름은 현지화 키(글 위젯이 문화권으로 푼다. 언어를 바꾸면 다시 풀린다).
     *          보임은 `WidgetVisibility` 칸이라 문서가 `_visibility="{bind:_crosshairVisibility}"` 로 그대로 잇습니다(보이면 `HitTestInvisible` — HUD 는 클릭을 받지 않는다).
     *          세터는 값이 같으면 알리지 않으므로 게임이 매 프레임 불러도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만(틱 안이면 틱 뒤 큐에서).
     */
    REFLECT( DisplayName = "Shooter HUD View Model" )
    class ShooterHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 체력(보이는 정수 — 소수는 올림)과 비율(0..1, 막대)입니다. */
        void setHealth( float32 health, float32 ratio );
        /** @brief 탄창 · 예비 탄약입니다. */
        void setAmmo( int32 magazineAmmo, int32 reserveAmmo );
        /** @brief 무기 이름입니다(현지화 키 — 표에 없으면 원문이 보인다). */
        void setWeaponName( string_view weaponName );
        /** @brief 거리 측정기가 잰 거리(m)입니다. 0 이하(조준하지 않거나 닿는 것이 없다)면 거리 줄을 숨깁니다. 보이는 수는 내림한 정수입니다. */
        void setAimDistance( float32 distance );
        /** @brief 조준선 · 맞음 표시를 보이거나 숨깁니다. */
        void setCrosshairShown( bool bShown );
        void setHitMarkerShown( bool bShown );
        /** @brief 머리 맞음 · 처치 표시입니다(맞음 표시 위에 겹친다). */
        void setHeadMarkerShown( bool bShown );
        void setKillMarkerShown( bool bShown );
        /** @brief 난입 예고 경고입니다. */
        void setInvasionWarningShown( bool bShown );

        int32   getHealth() const { return _health; }
        float32 getHealthRatio() const { return _healthRatio; }
        int32   getMagazineAmmo() const { return _magazineAmmo; }
        int32   getReserveAmmo() const { return _reserveAmmo; }
        int32   getAimDistance() const { return _aimDistance; }

    private:
        PROPERTY( DisplayName = "Health" )
        int32 _health{ 0 };
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 0.0f };
        PROPERTY( DisplayName = "Magazine Ammo" )
        int32 _magazineAmmo{ 0 };
        PROPERTY( DisplayName = "Reserve Ammo" )
        int32 _reserveAmmo{ 0 };
        PROPERTY( DisplayName = "Weapon Name", Tooltip = "Localization key (the source text when the table has no entry)" )
        string _weaponName{};
        PROPERTY( DisplayName = "Aim Distance", Tooltip = "Range finder distance in whole meters" )
        int32 _aimDistance{ 0 };
        PROPERTY( DisplayName = "Aim Distance Visibility" )
        WidgetVisibility _aimDistanceVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Crosshair Visibility" )
        WidgetVisibility _crosshairVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Hit Marker Visibility" )
        WidgetVisibility _hitMarkerVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Head Marker Visibility" )
        WidgetVisibility _headMarkerVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Kill Marker Visibility" )
        WidgetVisibility _killMarkerVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Invasion Warning Visibility" )
        WidgetVisibility _invasionWarningVisibility{ WidgetVisibility::Collapsed };
    };
} // namespace sw
