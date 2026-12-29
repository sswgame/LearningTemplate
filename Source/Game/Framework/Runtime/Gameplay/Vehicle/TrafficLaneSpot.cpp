#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneSpot.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Curve/SplinePath.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"

namespace sw
{
    namespace
    {
        struct TrafficLaneSpotInternal
        {
            static constexpr int32 kMaxLaneHop = 8; ///< 앞 자리를 찾아 넘어가는 차로 수의 상한. 아주 짧은 차로가 도는 순환에서 멈춘다

            struct Candidate
            {
                const GameObject* _pLane{ nullptr };
                float32           _distance{ 0.0f }; ///< 중심에서 차로까지의 수평 거리
            };
        };
    } // namespace

    vector<const GameObject*> TrafficLaneSpot::collectLanes( const GameObjectManager& manager, const float3& center, float32 radius )
    {
        using Candidate = TrafficLaneSpotInternal::Candidate;
        vector<Candidate> listCandidate;
        for ( const TrafficLaneComponent* pLane : manager.getComponentRegistry().getAll<TrafficLaneComponent>() )
        {
            const SplinePath* pPath = TrafficLaneComponent::findPath( &pLane->getOwner() );
            if ( pPath == nullptr )
                continue;
            const float32 distance = float3::getHorizontalDistance( pPath->findClosest( center )._position, center );
            if ( distance <= radius )
                listCandidate.push_back( Candidate{ &pLane->getOwner(), distance } );
        }
        VectorUtil::sort( listCandidate, []( const Candidate& lhs, const Candidate& rhs )
        { return lhs._distance != rhs._distance ? lhs._distance < rhs._distance : lhs._pLane->getObjectID() < rhs._pLane->getObjectID(); } );
        vector<const GameObject*> listLane;
        for ( const Candidate& candidate : listCandidate )
        {
            listLane.push_back( candidate._pLane );
        }
        return listLane;
    }

    TrafficLaneSpot TrafficLaneSpot::pickNear( const vector<const GameObject*>& listLane, const float3& center, float32 radius, DeterministicRandom32& random )
    {
        const GameObject&        lane    = *listLane[static_cast<size_t>( random.nextInt( 0, static_cast<int32>( listLane.size() ) - 1 ) )];
        const SplinePath&        path    = *TrafficLaneComponent::findPath( &lane );
        const float32            nearest = path.findClosest( center )._distance;
        const float32            from    = MathUtil::max( nearest - radius, 0.0f );
        const float32            to      = MathUtil::min( nearest + radius, path.getLength() );
        const SplinePath::Sample sample  = path.sampleAtDistance( random.nextRange( from, to ) );
        return TrafficLaneSpot{ lane.getHandle(), sample._distance, sample._position };
    }

    optional<TrafficLaneSpot> TrafficLaneSpot::findAhead( const GameObjectManager& manager, const GameObject& lane, const float3& point, float32 aheadDistance )
    {
        const GameObject* pLane    = &lane;
        const SplinePath* pPath    = TrafficLaneComponent::findPath( pLane );
        float32           distance = pPath != nullptr ? pPath->findClosest( point )._distance + aheadDistance : 0.0f;
        for ( int32 hop = 0; hop < TrafficLaneSpotInternal::kMaxLaneHop && pLane != nullptr && pPath != nullptr; ++hop )
        {
            if ( distance <= pPath->getLength() )
                return TrafficLaneSpot{ pLane->getHandle(), distance, pPath->sampleAtDistance( distance )._position };
            const TrafficLaneComponent* pRule = pLane->getComponent<TrafficLaneComponent>();
            const bool                  bEnd  = pRule == nullptr || pRule->getNextLanes().empty();
            distance -= pPath->getLength();
            pLane = bEnd ? nullptr : manager.resolveGameObject( pRule->getNextLanes().front() );
            pPath = TrafficLaneComponent::findPath( pLane );
        }
        return nullopt;
    }

    bool TrafficLaneSpot::isClear( const GameObjectManager& manager, float32 spacing ) const
    {
        for ( const TrafficVehicleComponent* pCar : manager.getComponentRegistry().getAll<TrafficVehicleComponent>() )
        {
            const SceneComponent* pRoot  = pCar->getOwner().getPrimarySceneComponent();
            const bool            bAlive = pRoot != nullptr && pCar->isPendingDestroy() == false;
            if ( bAlive && float3::getDistance( pRoot->getWorldPosition(), _position ) < spacing )
                return false;
        }
        return true;
    }
} // namespace sw
