/**
 * @file PortalLauncherComponent.h
 * @brief 표면에 쏴서 포털 한 쌍을 옮기는 총입니다(포탈 2). 넘어가는 일과 운동량 잇기는 포털 오브젝트의 `SceneLinkComponent` + `TeleportTriggerComponent` 가 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PortalLauncherComponent
     * @brief 쏜 광선이 맞은 면 앞에 포털 오브젝트를 놓습니다. 두 쪽이 모두 놓이면 두 오브젝트를 켭니다. 게임 스레드, 틱 밖에서 옮깁니다.
     * @details 두 포털은 씬에 서로를 출구로 둔 채 꺼 둔 오브젝트다. 폰이면 의도 버튼 `_fireAButton` · `_fireBButton` 이 조종 시선으로 쏜다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Portal Gun", Tooltip = "Shoots a surface and moves one of two linked portal objects there" )
    class SW_GAME_API PortalLauncherComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr uint8 kBothPlaced = 3; ///< `_placedMask` 의 두 비트

        explicit PortalLauncherComponent( GameObject& owner );
        ~PortalLauncherComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 요 · 피치(도, 피치는 위가 +)로 @p portal(0 · 1)을 쏩니다. 면에 놓았으면 true 입니다. */
        FUNCTION( DevCommand = "portalgun.shoot", Tooltip = "portal(0|1) yawDegrees pitchDegrees" )
        bool shoot( int32 portal, float32 yawDegree, float32 pitchDegree );
        /** @brief 방향 @p direction(단위)으로 @p portal 을 쏩니다. */
        bool  shootDirection( int32 portal, const float3& direction );
        uint8 getPlacedMask() const { return _placedMask; }
        /** @brief 두 포털을 끄고 놓임을 비웁니다(소멸 그릴). 게임 스레드, 틱 밖. */
        void close();

        /**
         * @brief 맞은 점 @p point 의 면(@p normal, 단위)에 놓을 자리와 오일러 회전(+Z 가 면 바깥)입니다.
         * @details 바닥 · 천장은 요가 정해지지 않으므로 쏜 방향 @p aimDirection 의 수평 성분을 포털의 위로 둔다.
         */
        static void computePlacement( const float3& point, const float3& normal, float32 offset, const float3& aimDirection, float3& outPosition, float3& outRotation );

    private:
        /** @brief 폰의 지금 조종 시선으로 @p portal 을 쏩니다(틱 뒤). */
        void shootAimed( int32 portal );

    private:
        PROPERTY( Category = "Portal Gun", DisplayName = "Portal A" )
        GameObjectHandle _portalA{};
        PROPERTY( Category = "Portal Gun", DisplayName = "Portal B" )
        GameObjectHandle _portalB{};
        PROPERTY( Category = "Portal Gun", DisplayName = "Surface Material", Tooltip = "Only surfaces with this physics material take a portal (empty: any)" )
        hashed_string _surfaceMaterial{};
        PROPERTY( Category = "Portal Gun", DisplayName = "Range", Min = 0.0, Units = m )
        float32 _range{ 50.0f };
        PROPERTY( Category = "Portal Gun", DisplayName = "Muzzle Height", Tooltip = "Height of the ray origin above the object position (a pawn's position is at its feet)", Units = m )
        float32 _muzzleHeight{ 0.0f };
        // shortcut: 벽에 구멍을 내지 않으므로 경계를 면에서 띄운다(몸 중심이 경계를 넘어야 옮긴다). 면 충돌을 뚫는 일이 생기면 0 으로.
        // 보이는 자리는 바디보다 한 스텝 늦으므로 몸 반 크기 + 두 스텝에 가는 거리보다 커야 한다. 작으면 빠른 몸이 옮겨지기 전에 면에 닿아 속도를 잃는다(기본값은 걷는 몸만 맞다).
        PROPERTY( Category = "Portal Gun", DisplayName = "Surface Offset", Min = 0.0, Units = m )
        float32 _surfaceOffset{ 0.5f };
        PROPERTY( Category = "Input", DisplayName = "Fire A Button" )
        hashed_string _fireAButton{};
        PROPERTY( Category = "Input", DisplayName = "Fire B Button" )
        hashed_string _fireBButton{};
        PROPERTY( RuntimeState, Category = "Portal Gun", DisplayName = "Placed Mask", Tooltip = "Runtime, bit 0 = A, bit 1 = B" )
        uint8 _placedMask{ 0 };
        PROPERTY( Transient )
        optional<int32> _fireAIndex;
        PROPERTY( Transient )
        optional<int32> _fireBIndex;
    };
} // namespace sw
