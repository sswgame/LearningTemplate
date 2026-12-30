/**
 * @file TrafficLaneSpot.h
 * @brief 차로 위 자리 하나와, 실행 중에 차를 올릴 자리를 찾는 규칙입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct DeterministicRandom32;

    /** @brief 차로와 그 위의 거리입니다. `TrafficVehicleComponent::placeOnLane` 이 받습니다. */
    struct SW_GAME_API TrafficLaneSpot
    {
        GameObjectHandle _lane{};
        float32          _distance{ 0.0f }; ///< 차로 시작에서 잰 거리(m)
        float3           _position{};       ///< 그 자리의 월드 위치

        /** @brief @p center 에서 수평 @p radius(m) 안을 지나는 차로를 가까운 순서로 모읍니다. 같은 거리면 오브젝트 id 순서입니다. */
        static vector<const GameObject*> collectLanes( const GameObjectManager& manager, const float3& center, float32 radius );
        /** @brief @p listLane 가운데 하나를 고르고, 그 차로에서 @p center 에 가장 가까운 곳의 앞뒤 @p radius(m) 안 한 자리를 난수로 고릅니다. @p listLane 은 비어 있지 않아야 합니다. */
        static TrafficLaneSpot pickNear( const vector<const GameObject*>& listLane, const float3& center, float32 radius, DeterministicRandom32& random );
        /**
         * @brief 차로 @p lane 에서 @p point 에 가장 가까운 곳보다 @p aheadDistance(m) 앞의 자리입니다. 차로가 짧으면 첫 다음 차로로 이어집니다.
         * @return 이어진 차로가 모자라면 비어 있습니다.
         */
        static optional<TrafficLaneSpot> findAhead( const GameObjectManager& manager, const GameObject& lane, const float3& point, float32 aheadDistance );

        /** @brief 이 자리에서 @p spacing(m) 안에 통행 차가 없으면 true 입니다. */
        bool isClear( const GameObjectManager& manager, float32 spacing ) const;
    };
} // namespace sw
