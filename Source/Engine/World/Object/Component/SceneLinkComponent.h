/**
 * @file SceneLinkComponent.h
 * @brief 링크 — 경계(사각형 문 또는 닫힌 상자)와 출구입니다. 넘어간 것은 출구 쪽으로 옮겨집니다.
 * @details 세계는 공간에 평평하게 떨어뜨려 놓고 링크로 잇는다. 링크는 "어디가 경계이고 어디로 가는가"만 들고, 누가 언제 넘는지(서버 판정 · 되돌아오기)는
 *          그 위의 게임플레이(`TeleportTriggerComponent`)가 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /** @brief 링크 경계의 모양입니다. 컴포넌트의 로컬 축이며 배율은 따르지 않습니다. */
    ENUM()
    enum class SceneLinkBoundary : uint8
    {
        Rectangle = 0, ///< XY 평면의 사각형. 앞(+Z)에서 뒤로 지나면 넘고, 뒤에서는 넘지 않는다
        Box,           ///< 닫힌 상자. 안팎이 바뀌면 넘는다(짝 상자와 같은 경계로 친다)
    };

    /**
     * @class SceneLinkComponent
     * @brief 경계와 출구 오브젝트를 드는 씬 컴포넌트입니다.
     * @details 출구 오브젝트에 링크가 있으면 그 링크의 자세가 출구이고, 없으면 오브젝트의 루트 자세가 출구다(한쪽 방향 링크).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Scene Link", Tooltip = "Boundary (rectangle door or closed box) that leads to an exit object", Meta = "Icon=Axes" )
    class SW_API SceneLinkComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        explicit SceneLinkComponent( GameObject& owner );
        ~SceneLinkComponent() override = default;

        GameObjectHandle  getDestination() const { return _destination; }
        void              setDestination( GameObjectHandle destination ) { _destination = destination; }
        SceneLinkBoundary getBoundary() const { return _boundary; }
        void              setBoundary( SceneLinkBoundary boundary ) { _boundary = boundary; }
        void              setHalfExtents( const float3& halfExtents ) { _halfExtents = halfExtents; }

        /** @brief 지금 이 링크의 변환입니다. 출구가 없거나 사라졌으면 nullopt 입니다. */
        [[nodiscard]] optional<SceneLinkTransform> computeTransform() const;
        /** @brief 월드 점이 @p previous 에서 @p current 로 가며 경계를 넘었으면 true 입니다. */
        [[nodiscard]] bool isCrossing( const float3& previous, const float3& current ) const;
        /** @brief @p traveler 를 출구로 넘깁니다(`GameObjectManager::traverseLink`, 게임 스레드 · 틱 밖). 출구가 없으면 false 입니다. */
        [[nodiscard]] bool traverse( GameObject& traveler ) const;

        /** @brief `isCrossing` 의 링크 로컬 판정입니다. */
        [[nodiscard]] static bool isCrossingLocal( SceneLinkBoundary boundary, const float3& halfExtents, const float3& previous, const float3& current );

    private:
        static constexpr float32 kBoundaryTolerance = 0.01f; ///< 문틀 · 바닥에 발이 닿은 자리도 안으로 친다(m)

        PROPERTY( Category = "Link", DisplayName = "Destination", Tooltip = "Exit object; its Scene Link pose (or its transform) is the exit" )
        GameObjectHandle _destination{};
        PROPERTY( Category = "Link", DisplayName = "Boundary", Tooltip = "Rectangle door (cross front to back) or closed box (cross in or out)" )
        SceneLinkBoundary _boundary{ SceneLinkBoundary::Rectangle };
        PROPERTY( Category = "Link", DisplayName = "Half Extents", Tooltip = "Half size in link space (a rectangle uses X and Y)", Units = m )
        float3 _halfExtents{ 1.0f, 1.5f, 1.0f };
    };
} // namespace sw
