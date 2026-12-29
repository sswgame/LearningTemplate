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

namespace sw
{
    vector<PopulationViewer> PopulationViewer::collect( const GameObjectManager& manager )
    {
        vector<PopulationViewer> listViewer;
        for ( const PawnComponent* pPawn : manager.getComponentRegistry().getAll<PawnComponent>() )
        {
            const GameObject&     owner   = pPawn->getOwner();
            const SceneComponent* pScene  = owner.getPrimarySceneComponent();
            const bool            bPlayer = pPawn->getInputPeer() != 0 || ControlSystem::findControllerType( manager, *pPawn ) == PawnControllerType::Player;
            if ( pScene == nullptr || bPlayer == false )
                continue;
            PopulationViewer viewer{};
            viewer._position = pScene->getWorldPosition();
            viewer._forward  = OrientationUtil::computeLookDirection( pPawn->getControlYaw(), 0.0f );
            viewer._objectID = owner.getObjectID();
            listViewer.push_back( viewer );
        }
        VectorUtil::sort( listViewer, []( const PopulationViewer& lhs, const PopulationViewer& rhs )
        { return lhs._objectID < rhs._objectID; } );
        return listViewer;
    }

    optional<float32> PopulationViewer::computeNearestDistance( const vector<PopulationViewer>& listViewer, const float3& point )
    {
        optional<float32> nearest;
        for ( const PopulationViewer& viewer : listViewer )
        {
            const float32 distance = float3::getHorizontalDistance( viewer._position, point );
            nearest                = nearest.has_value() ? MathUtil::min( *nearest, distance ) : distance;
        }
        return nearest;
    }

    bool PopulationViewer::isSeen( const GameObjectManager& manager, const PopulationSight& sight, const vector<PopulationViewer>& listViewer, const float3& point, uint64 targetObjectID )
    {
        const float3 eyeOffset{ 0.0f, sight._eyeHeight, 0.0f };
        for ( const PopulationViewer& viewer : listViewer )
        {
            const bool bFacing = OrientationUtil::isInFlatCone( viewer._position, viewer._forward, sight._halfAngle.degrees(), sight._maxDistance, point );
            if ( bFacing && ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( viewer._position + eyeOffset, point + eyeOffset, viewer._objectID, targetObjectID ) )
                return true;
        }
        return false;
    }

    bool PopulationViewer::canSpawnAt( const GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, const float3& point )
    {
        const optional<float32> nearest  = computeNearestDistance( listViewer, point );
        const bool              bOutside = nearest.has_value() && *nearest >= params._spawnInner;
        return bOutside && isSeen( manager, params.makeSight(), listViewer, point, 0 ) == false;
    }

    hashed_string PopulationViewer::findZone( const GameObjectManager& manager, const PopulationCatalog& catalog ) const
    {
        const GameObject* pFound = nullptr;
        ZoneSample        sample{};
        for ( const ZoneVolumeComponent* pVolume : manager.getComponentRegistry().getAll<ZoneVolumeComponent>() )
        {
            const GameObject& owner  = pVolume->getOwner();
            const bool        bLater = pFound != nullptr && owner.getObjectID() > pFound->getObjectID();
            if ( bLater || catalog.hasZone( owner.getName() ) == false )
                continue;
            if ( pVolume->trySampleAt( _position, catalog.getParams()._eyeHeight, sample ) )
                pFound = &owner;
        }
        return pFound != nullptr ? pFound->getName() : hashed_string{};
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
