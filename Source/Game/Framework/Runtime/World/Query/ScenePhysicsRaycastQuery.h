/**
 * @file ScenePhysicsRaycastQuery.h
 * @brief 게임플레이가 월드에 묻는 기하 질의(광선과 시야)의 좁은 인터페이스를 정의합니다. 물리 백엔드를 몰라도 쓸 수 있습니다.
 * @details 상호작용 시야(line of sight), 장치 레이저, 포탑 조준이 이것만 부른다.
 *          씬의 물리(`ScenePhysicsRaycastQuery`)에 묻는다. Jolt 3D 와 Box2D 2D 씬에 광선을 쏘고 트리거는 제외한다. 테스트는 `IRaycastQuery` 가짜를 직접 넘긴다.
 *          2D 콜라이더(`BoxCollider2DComponent`)도 2D 씬의 바디라 같은 광선이 맞히며, 2D 씬은 XY 평면이라 광선의 Z 와 상관없이 맞힌다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 광선이 처음 맞은 것입니다. */
    struct WorldRayHit
    {
        float3  _point{};
        float3  _normal{};         ///< 맞은 면의 바깥 법선(2D 씬이면 Z = 0)
        float32 _fraction{ 1.0f }; ///< 시작(0)..끝(1) 사이 맞은 위치
        uint64  _objectID{ 0 };
        /// 맞은 셰이프의 물리 재질 이름. 비면 기본 재질이다(`SurfaceSample::resolveMaterialName`)
        hashed_string _material{};
    };
} // namespace sw

namespace sw
{
    /** @brief 광선 질의 인터페이스입니다. 물리 백엔드가 구현하며, 여러 스레드에서 동시에 불릴 수 있으므로 읽기만 해야 합니다. */
    class IRaycastQuery
    {
    public:
        IRaycastQuery()          = default;
        virtual ~IRaycastQuery() = default;

        IRaycastQuery( const IRaycastQuery& )            = default;
        IRaycastQuery& operator=( const IRaycastQuery& ) = default;

        /** @brief @p from 에서 @p to 까지의 선분이 처음 맞는 막는 바디를 구합니다. @p ignoreObjectID 의 바디는 건너뛰며, 맞으면 true 입니다. */
        virtual bool raycast( const float3& from, const float3& to, uint64 ignoreObjectID, WorldRayHit& outHit ) const = 0;
    };
} // namespace sw

namespace sw
{
    /**
     * @class ScenePhysicsRaycastQuery
     * @brief 씬의 강체 물리(3D 씬과 2D 씬)에 대한 광선 질의입니다.
     * @details 무시할 오브젝트의 바디는 모두 건너뛴다. 래그돌 뼈와 든 무기가 그 예이다. 3D 를 먼저 보고, 2D 는 XY 평면에서 본다.
     */
    class SW_GAME_API ScenePhysicsRaycastQuery final : public IRaycastQuery
    {
    public:
        explicit ScenePhysicsRaycastQuery( const GameObjectManager& manager );

        bool raycast( const float3& from, const float3& to, uint64 ignoreObjectID, WorldRayHit& outHit ) const override;
        /**
         * @brief @p from 에서 @p to 가 보이면 true 입니다. 보는 쪽(@p viewerObjectID)은 건너뛰고, 처음 맞은 것이 없거나 대상(@p targetObjectID) 자신이면 보이는 것으로 봅니다.
         * @details `raycast` 와 달리 트레이스 채널 `Visibility` 를 막는 바디만 가린다(언리얼 `LineOfSightTo`). 손에 든 무기 · 파편은 그 채널을 무시한다(`physicssettings.xml` 의 `Debris`).
         */
        bool hasLineOfSight( const float3& from, const float3& to, uint64 viewerObjectID, uint64 targetObjectID ) const;

    private:
        /** @brief @p layerMask 에 든 레이어의 바디만 보는 `raycast` 입니다. */
        bool raycastLayers( const float3& from, const float3& to, uint64 ignoreObjectID, uint32 layerMask, WorldRayHit& outHit ) const;

    private:
        const GameObjectManager& _manager;
    };
} // namespace sw
