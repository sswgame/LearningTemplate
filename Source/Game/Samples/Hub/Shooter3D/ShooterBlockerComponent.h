/**
 * @file ShooterBlockerComponent.h
 * @brief 아레나의 막는 상자 하나 — 벽 · 엄폐물. 오브젝트 자리를 가운데로 하고 오브젝트의 요(세로 축 회전)를 따르는 상자(반 크기)이고, 몸 · 적 · 탄 · 래그돌이 이것에 막힙니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct Ray;

    /**
     * @brief 막는 상자입니다(절대 자리 — 바닥 y = 0 부터 쌓인다). 가운데를 지나는 세로 축으로만 돈다.
     * @details 몸 이동은 수평 원(`ShooterArenaMath::resolveCircle`)이라 기울인 상자는 받지 않는다(요만 — 언리얼 · 유니티의 회전한 박스 콜라이더를 수평 판정에 맞춘 꼴).
     *          판정은 모두 상자 틀(가운데 원점, 상자 축)로 옮겨 축 상자로 한다. 축 정렬이면 상자 틀이 월드 축과 같다.
     */
    struct ShooterArenaBox
    {
        float3 _center{};
        float3 _halfSize{};
        float3 _axisX{ 1.0f, 0.0f, 0.0f }; ///< 상자 +X 의 월드 방향(수평 단위)
        float3 _axisZ{ 0.0f, 0.0f, 1.0f }; ///< 상자 +Z 의 월드 방향(수평 단위, `_axisX` × 위)
        uint64 _ownerID{ 0 };              ///< 상자를 낸 오브젝트 — 탄이 막힌 것이 부서지는 소품인지 묻는다(바닥은 0)

        /** @brief 윗면 높이입니다. */
        float32 getTop() const { return _center._y + _halfSize._y; }
        /** @brief 월드 방향을 상자 틀로 옮깁니다(세로 성분은 그대로). */
        float3 toBoxDirection( const float3& direction ) const { return float3{ direction.dot( _axisX ), direction._y, direction.dot( _axisZ ) }; }
        /** @brief 상자 틀 방향을 월드로 옮깁니다. */
        float3 fromBoxDirection( const float3& local ) const { return _axisX * local._x + float3{ 0.0f, local._y, 0.0f } + _axisZ * local._z; }
        /** @brief 월드 점을 상자 틀(가운데 원점)로 옮깁니다. */
        float3 toBoxSpace( const float3& point ) const { return toBoxDirection( point - _center ); }
        /** @brief 상자 틀 점을 월드로 옮깁니다. */
        float3 fromBoxSpace( const float3& local ) const { return _center + fromBoxDirection( local ); }
        /**
         * @brief 광선 @p ray 가 @p maxDistance 안에서 상자에 처음 닿는 거리와 그 면의 밖 법선(월드)입니다. 닿지 않으면 false 이고 출력은 그대로입니다.
         * @details 돌린 상자의 면 법선도 상자 축으로 돌려 낸다(탄흔 데칼이 맞은 면에 붙는다).
         */
        [[nodiscard]] bool intersectRay( const Ray& ray, float32 maxDistance, float32& outDistance, float3& outNormal ) const;
        /**
         * @brief 발 @p feet(절대)에서 @p reach 안의 옆면이 있으면 그 면에서 몸 반지름 @p radius 만큼 떨어진 자리와 밖 법선을 냅니다(엄폐 붙기).
         * @details 윗면이 @p minTop 보다 낮은 상자는 몸을 가리지 못해 받지 않는다. 상자 안이나 모서리 바깥(두 축 모두 밖)은 면이 아니다.
         */
        [[nodiscard]] bool tryFindCoverFace( const float3& feet, float32 radius, float32 reach, float32 minTop, float3& outPoint, float3& outNormal ) const
        {
            if ( getTop() < minTop )
                return false;
            const float3  local    = toBoxSpace( feet );
            const float32 outsideX = ( local._x < 0.0f ? -local._x : local._x ) - _halfSize._x;
            const float32 outsideZ = ( local._z < 0.0f ? -local._z : local._z ) - _halfSize._z;
            const bool    bNearX   = 0.0f < outsideX && outsideX <= reach;
            const bool    bNearZ   = 0.0f < outsideZ && outsideZ <= reach;
            const bool    bFaceX   = bNearX && outsideZ <= 0.0f;
            const bool    bFaceZ   = bNearZ && outsideX <= 0.0f;
            if ( bFaceX == false && bFaceZ == false )
                return false;
            float3 normal = bFaceX ? float3{ local._x < 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f } : float3{ 0.0f, 0.0f, local._z < 0.0f ? -1.0f : 1.0f };
            float3 point  = local;
            if ( bFaceX )
                point._x = normal._x * ( _halfSize._x + radius );
            else
                point._z = normal._z * ( _halfSize._z + radius );
            const float3 world = fromBoxSpace( point );
            outPoint           = float3{ world._x, feet._y, world._z };
            outNormal          = fromBoxDirection( normal );
            return true;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @class ShooterBlockerComponent
     * @brief 씬에 놓인 벽 · 엄폐물 상자입니다. 디렉터가 플레이 시작에 모아 몸 이동 판정에 쓰고, 플레이 시작에 같은 상자의 정적 강체를 만들어
     *        물리 질의(히트스캔 · 시야)와 래그돌 · 떨어진 무기가 같은 상자에 막히게 합니다(틱하지 않는다).
     * @details 모양(벽 큐브 · 나무 상자 더미)은 같은 오브젝트 · 자식 오브젝트의 메시이고, 충돌은 이 상자 그대로다 — 에디터에서 오브젝트를 옮기거나 요로 돌리면 함께 옮겨진다.
     *          반 크기는 상자 틀(돌리기 전)의 값이다. 세로 축 밖으로 기울인 오브젝트는 오류를 남기고 요만 따른다.
     *          상자의 기준은 `_halfSize` 하나다. 강체는 그 값으로 만든 런타임 사본이라 씬에 저장하지 않는다(데이터에 강체를 따로 적으면 두 크기가 어긋난다).
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Blocker", Tooltip = "Box (turned by the object's yaw) that blocks the player, the enemies, the shots and the ragdolls" )
    class ShooterBlockerComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ShooterBlockerComponent );

        explicit ShooterBlockerComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~ShooterBlockerComponent() override = default;

        void onBeginPlay() override;

        /** @brief 같은 상자의 정적 강체를 만듭니다(이미 있으면 모양과 자리만 맞춥니다). 플레이 중에 상자를 옮긴 쪽도 부릅니다. */
        void syncBody();

        /** @brief 오브젝트의 월드 자리를 가운데로 하고 그 요를 따른 상자입니다. */
        ShooterArenaBox computeBox() const;
        /** @brief 지금 막는지입니다. 몸(주 씬 컴포넌트)이 꺼진 소품(터진 드럼통)은 막지 않습니다. */
        bool isBlocking() const;
        void setHalfSize( const float3& halfSize ) { _halfSize = halfSize; }

    private:
        PROPERTY( Category = "Blocker", DisplayName = "Half Size", Tooltip = "Half extents of the box around the object position", Units = m )
        float3 _halfSize{ 0.5f, 0.5f, 0.5f };
        PROPERTY( DefaultName, Category = "Blocker", DisplayName = "Body Layer", Tooltip = "Physics layer of the static body made from the box (physics settings)" )
        hashed_string _bodyLayer{ "Static" };
    };
} // namespace sw
