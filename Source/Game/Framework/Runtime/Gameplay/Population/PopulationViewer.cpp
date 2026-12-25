#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Population/PopulationViewer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Population/PopulationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct PopulationViewerInternal
        {
            /** @brief @p position 이 든 구역 가운데 밀도 줄이 있는 것의 이름입니다. 겹치면 오브젝트 id 가 작은 쪽입니다. */
            static hashed_string findZone( const GameObjectManager& manager, const PopulationCatalog& catalog, const float3& position )
            {
                const GameObject* pFound = nullptr;
                ZoneSample        sample{};
                for ( const ZoneVolumeComponent* pVolume : manager.getComponentRegistry().getAll<ZoneVolumeComponent>() )
                {
                    const GameObject& owner  = pVolume->getOwner();
                    const bool        bLater = pFound != nullptr && owner.getObjectID() > pFound->getObjectID();
                    if ( bLater || catalog.hasZone( owner.getName() ) == false )
                        continue;
                    if ( pVolume->trySampleAt( position, catalog.getParams()._eyeHeight, sample ) )
                        pFound = &owner;
                }
                return pFound != nullptr ? pFound->getName() : hashed_string{};
            }
        };
    } // namespace

    vector<PopulationViewer> PopulationViewer::collect( const GameObjectManager& manager, const PopulationCatalog& catalog )
    {
        vector<PopulationViewer> listViewer;
        for ( const PawnComponent* pPawn : manager.getComponentRegistry().getAll<PawnComponent>() )
        {
            const GameObject&     owner   = pPawn->getOwner();
            const SceneComponent* pScene  = owner.getPrimarySceneComponent();
            const bool            bPlayer = pPawn->getInputPeer() != 0 || ControlSystem::findControllerKind( manager, *pPawn ) == PawnControllerKind::Player;
            if ( pScene == nullptr || bPlayer == false )
                continue;
            PopulationViewer viewer{};
            viewer._position = pScene->getWorldPosition();
            viewer._forward  = OrientationUtil::computeLookDirection( pPawn->getControlYaw(), 0.0f );
            viewer._objectID = owner.getObjectID();
            viewer._zone     = PopulationViewerInternal::findZone( manager, catalog, viewer._position );
            listViewer.push_back( viewer );
        }
        VectorUtil::sort( listViewer, []( const PopulationViewer& lhs, const PopulationViewer& rhs )
        { return lhs._objectID < rhs._objectID; } );
        return listViewer;
    }

    float32 PopulationViewer::computeNearestDistance( const vector<PopulationViewer>& listViewer, const float3& point )
    {
        float32 nearest = std::numeric_limits<float32>::max();
        for ( const PopulationViewer& viewer : listViewer )
        {
            nearest = MathUtil::min( nearest, float3::getHorizontalDistance( viewer._position, point ) );
        }
        return nearest;
    }

    bool PopulationViewer::isSeen( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, const float3& point,
                                   uint64 targetObjectID )
    {
        const float3 eyeOffset{ 0.0f, params._eyeHeight, 0.0f };
        for ( const PopulationViewer& viewer : listViewer )
        {
            const bool bFacing = OrientationUtil::isInFlatCone( viewer._position, viewer._forward, params._viewHalfAngle.degrees(), params._maxDistance, point );
            if ( bFacing && ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( viewer._position + eyeOffset, point + eyeOffset, viewer._objectID, targetObjectID ) )
                return true;
        }
        return false;
    }

    bool PopulationViewer::canSpawnAt( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, const float3& point )
    {
        return computeNearestDistance( listViewer, point ) >= params._spawnInner && isSeen( manager, params, listViewer, point, 0 ) == false;
    }

    bool PopulationViewer::isAround( const PopulationCatalogRootParams& params, const GameObject& member ) const
    {
        const SceneComponent* pRoot = member.getPrimarySceneComponent();
        return pRoot != nullptr && float3::getHorizontalDistance( pRoot->getWorldPosition(), _position ) <= params._recycleDistance;
    }

    optional<float3> PopulationViewer::findWalkPoint( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer,
                                                      DeterministicRandom32& random ) const
    {
        const SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
        for ( int32 attempt = 0; attempt < PopulationCatalogRootParams::kSpawnAttemptCount; ++attempt )
        {
            const float32 yaw    = random.nextRange( -MathUtil::kPi, MathUtil::kPi );
            const float32 radius = random.nextRange( params._spawnInner, params._spawnOuter );
            const float3  thrown = _position + OrientationUtil::computeLookDirection( yaw, 0.0f ) * radius;
            NavLocation   location{};
            if ( navigation.tryGetNearestPoint( params._agentType, thrown, location ) && canSpawnAt( manager, params, listViewer, location._position ) )
                return location._position;
        }
        return nullopt;
    }
} // namespace sw
