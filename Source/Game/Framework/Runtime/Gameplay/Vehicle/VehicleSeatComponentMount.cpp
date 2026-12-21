#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Character/Socket/SocketBindingComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/DismountOnDeathComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

namespace sw
{
    namespace
    {
        struct VehicleSeatMountInternal
        {
            /** @brief 하차 위치가 막혔을 때 둘러보는 방향 수입니다. 45° 간격입니다. */
            static constexpr int32 kExitProbeCount = 8;

            /** @brief 탑승 자세 파라미터를 켜거나 끕니다. 애니메이터가 없거나 이름이 비어 있으면 아무것도 하지 않습니다. */
            static void setRiderPose( GameObject& rider, const hashed_string& parameter, bool bSeated )
            {
                if ( parameter.empty() )
                    return;
                SkeletalAnimatorComponent* pAnimator = rider.getComponent<SkeletalAnimatorComponent>();
                if ( pAnimator != nullptr )
                    (void)pAnimator->getParameters().setNumberByName( parameter, bSeated ? 1.0f : 0.0f );
            }

            /** @brief 탑승자의 걷기를 멈추는 구독입니다. 쥔 동안 물리 캡슐이 사라져서 탈것과 부딪치지 않습니다. 컨트롤러가 없으면 빈 구독입니다. */
            [[nodiscard]] static Subscription suspendRider( GameObject& rider )
            {
                CharacterControllerComponent* pController = rider.getComponent<CharacterControllerComponent>();
                return pController != nullptr ? pController->suspend() : Subscription{};
            }

            /** @brief 탑승자 캡슐을 @p feet 에 두어도 겹치지 않는지 봅니다. 컨트롤러가 없으면 비어 있는 것으로 봅니다. */
            static bool isSpotFree( const GameObject& rider, const float3& feet )
            {
                const CharacterControllerComponent* pController = rider.getComponent<CharacterControllerComponent>();
                return pController == nullptr || pController->isSpotFree( feet );
            }

            /** @brief 내릴 위치를 구합니다. 좌석의 하차 위치를 쓰고, 막혀 있으면 탈것 둘레 여덟 방향(같은 거리) 중 처음 빈 곳을 쓰고, 다 막혀 있으면 하차 위치를 그대로 씁니다. */
            static float3 findExitSpot( const GameObject& rider, const VehicleSeatComponent& seat, const SceneComponent& vehicleRoot )
            {
                const float4x4 vehicleWorld = vehicleRoot.getWorldMatrix();
                const float3   preferred    = float3::transform( seat.getExitOffset(), vehicleWorld );
                float3         result       = preferred;
                if ( isSpotFree( rider, preferred ) )
                    return result;
                const float3  offset   = seat.getExitOffset();
                const float32 distance = offset.getHorizontal().getLength();
                const float32 baseYaw  = MathUtil::atan2( offset._x, offset._z );
                for ( int32 probeIndex = 1; probeIndex < kExitProbeCount; ++probeIndex )
                {
                    const float32 yaw = baseYaw + MathUtil::kTwoPi * static_cast<float32>( probeIndex ) / static_cast<float32>( kExitProbeCount );
                    const float3  probe{ MathUtil::sin( yaw ) * distance, offset._y, MathUtil::cos( yaw ) * distance };
                    const float3  spot = float3::transform( probe, vehicleWorld );
                    if ( isSpotFree( rider, spot ) )
                    {
                        result = spot;
                        return result;
                    }
                }
                return result;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    MountResult VehicleSeatComponent::mount( PawnComponent& riderPawn, VehicleSeatComponent& seat )
    {
        using Internal                   = VehicleSeatMountInternal;
        GameObject*        pRider        = riderPawn.getOwner();
        GameObject*        pVehicle      = seat.getOwner();
        GameObjectManager* pManager      = riderPawn.findMutableManager();
        SceneComponent*    pRiderRoot    = riderPawn.findOwnerScene();
        SceneComponent*    pVehicleRoot  = seat.findOwnerScene();
        const bool         bHasAllPieces = pManager != nullptr && pRiderRoot != nullptr && pVehicleRoot != nullptr && pVehicle != pRider;
        if ( bHasAllPieces == false )
            return MountResult::NoSocket;
        if ( seat.isFree() == false || findSeatOf( riderPawn ) != nullptr )
            return MountResult::SeatTaken;
        const float3 riderPosition   = pRiderRoot->getWorldPosition();
        const float3 vehiclePosition = pVehicleRoot->getWorldPosition();
        if ( float3::getHorizontalDistance( riderPosition, vehiclePosition ) > seat.getEnterDistance() )
            return MountResult::TooFar;

        // 운전석은 빙의를 넘긴다. 넘길 조종자와 받을 폰이 있어야 한다.
        PawnComponent*       pVehiclePawn = seat.isDriverSeat() ? pVehicle->getComponent<PawnComponent>() : nullptr;
        ControllerComponent* pController  = pManager->resolveComponent( riderPawn.getController() );
        if ( seat.isDriverSeat() && pVehiclePawn == nullptr )
            return MountResult::NoVehiclePawn;
        if ( seat.isDriverSeat() && pController == nullptr )
            return MountResult::NotPossessed;

        // 소켓 변환은 탈것 외형의 소켓을 쓴다. 이름이 비어 있으면 좌석 오프셋(탈것 루트 기준)을 쓴다.
        float4x4 socketInVehicle = float4x4::makeTranslation( seat.getSeatOffset() );
        if ( seat.getSocketName().empty() == false )
        {
            const CharacterAppearanceComponent* pAppearance = pVehicle->getComponent<CharacterAppearanceComponent>();
            if ( pAppearance == nullptr || pAppearance->findBindSocketTransform( seat.getSocketName(), socketInVehicle ) == false )
                return MountResult::NoSocket;
        }
        SocketBindingComponent* pBinding = pRider->getComponent<SocketBindingComponent>();
        if ( pBinding == nullptr )
            pBinding = pRider->addComponent<SocketBindingComponent>();
        Subscription suspension = Internal::suspendRider( *pRider );
        if ( pBinding == nullptr || pBinding->attachToSocket( pVehicle, seat.getSocketName(), socketInVehicle ) == false )
            return MountResult::NoSocket;
        seat._riderSuspension             = std::move( suspension );
        VehicleSeatComponent* const pSeat = &seat;
        seat._riderUnloadSubscription     = pRider->getOrCreateEvents()._unloading.add( [pSeat]( const GameObjectUnloadInfo& info )
        { pSeat->handleUnloading( info ); } );
        Internal::setRiderPose( *pRider, seat.getRiderPoseParameter(), true );
        // 탑승자가 쓰러지면 강제로 하차시킨다. 규칙이므로 타는 순간 붙인다.
        if ( pRider->getComponent<DismountOnDeathComponent>() == nullptr )
            (void)pRider->addComponent<DismountOnDeathComponent>();

        pRider->setKeptWhenParentDestroyed( true ); // 소켓으로 붙어도 탈것의 일부가 아니다 — 탈것이 사라지면 내린다
        seat.setOccupant( pManager, pRider->getHandle() );
        seat._seatInVehicle   = socketInVehicle; // 탑승 가속감의 기울임이 이 위에 얹힌다
        seat._rideSampleCount = 0;
        if ( seat.isDriverSeat() )
        {
            seat._occupantController        = TComponentHandle<ControllerComponent>{ pController };
            seat._previousVehicleController = pVehiclePawn->getController();
            riderPawn.setRidingController( seat._occupantController ); // 빙의는 탈것으로 가도 탑승자의 플레이어(가방 · 일지)는 그대로다
            pController->possess( *pVehiclePawn );
        }
        return MountResult::Mounted;
    }

    bool VehicleSeatComponent::dismount( PawnComponent& riderPawn, bool bForced )
    {
        VehicleSeatComponent* pSeat = findSeatOf( riderPawn );
        return pSeat != nullptr && pSeat->releaseRider( riderPawn, bForced );
    }

    bool VehicleSeatComponent::releaseRider( PawnComponent& riderPawn, bool bForced )
    {
        using Internal                        = VehicleSeatMountInternal;
        GameObject*        pRider             = riderPawn.getOwner();
        GameObjectManager* pManager           = riderPawn.findMutableManager();
        const bool         bMissingMountParts = pRider == nullptr || pManager == nullptr;
        if ( bMissingMountParts )
            return false;
        GameObject*     pVehicle     = getOwner();
        SceneComponent* pVehicleRoot = findOwnerScene();
        SceneComponent* pRiderRoot   = pRider->getPrimarySceneComponent();

        // 소켓에서 분리한다. 지금 월드 위치를 유지한다. 강제(쓰러짐)이고 물리 바디(래그돌)가 있으면 물리로 떨어지고 걷기를 켜지 않는다.
        // 강제가 아니면 하차 위치로 옮긴다.
        SocketBindingComponent* pBinding           = pRider->getComponent<SocketBindingComponent>();
        const bool              bReleasedToPhysics = bForced && pBinding != nullptr && pBinding->release( SocketReleaseMode::Physics );
        if ( pBinding != nullptr && bReleasedToPhysics == false )
            (void)pBinding->release( SocketReleaseMode::Animated );
        const bool bPlaceRiderAtExit = bForced == false && pVehicleRoot != nullptr && pRiderRoot != nullptr;
        if ( bPlaceRiderAtExit )
        {
            const float3 exitSpot = Internal::findExitSpot( *pRider, *this, *pVehicleRoot );
            pRiderRoot->teleportTo( exitSpot );
            float3 rotation = pRiderRoot->getLocalRotation();
            rotation._x     = 0.0f;
            rotation._z     = 0.0f;
            pRiderRoot->setLocalRotation( rotation );
        }
        Internal::setRiderPose( *pRider, getRiderPoseParameter(), false );
        // 물리로 떨어진 몸은 걷지 않는다 — 부활(체력 다시 채움)까지 탑승자 쪽이 멈춤을 쥔다. 좌석이 쥐고 있으면 다음 탑승자가 앉을 때 풀린다.
        DismountOnDeathComponent* const pDown = bReleasedToPhysics ? pRider->getComponent<DismountOnDeathComponent>() : nullptr;
        if ( pDown != nullptr )
            pDown->holdFall( std::move( _riderSuspension ) );

        // 운전석이면 탔을 때의 조종자가 탑승자를 다시 쥔다. 탈것 폰은 놓여서 의도가 0 이 되므로 멈춰 선다. 탈 때 탈것을 쥐고 있던 조종자(말 AI)는 탈것을 다시 쥔다.
        ControllerComponent* pController                = _occupantController.isValid() ? pManager->resolveComponent( _occupantController ) : nullptr;
        ControllerComponent* pPreviousVehicleController = _previousVehicleController.isValid() ? pManager->resolveComponent( _previousVehicleController ) : nullptr;
        pRider->setKeptWhenParentDestroyed( false );
        riderPawn.setRidingController( TComponentHandle<ControllerComponent>{} );
        clearOccupancy( pManager );
        if ( pController != nullptr )
            pController->possess( riderPawn );
        PawnComponent* pVehiclePawn            = pVehicle != nullptr ? pVehicle->getComponent<PawnComponent>() : nullptr;
        const bool     bReturnControlToVehicle = pPreviousVehicleController != nullptr && pVehiclePawn != nullptr && pVehiclePawn->isPossessed() == false;
        if ( bReturnControlToVehicle )
            pPreviousVehicleController->possess( *pVehiclePawn );
        return true;
    }

    void VehicleSeatComponent::restoreRider()
    {
        using Internal                = VehicleSeatMountInternal;
        _bRestorePending              = SW_FALSE;
        GameObjectManager* pManager   = findMutableManager();
        GameObject*        pRider     = pManager != nullptr ? pManager->resolveGameObject( _occupant ) : nullptr;
        PawnComponent*     pRiderPawn = pRider != nullptr ? pRider->getComponent<PawnComponent>() : nullptr;
        setOccupant( pManager, GameObjectHandle{} );
        if ( pRiderPawn == nullptr )
            return; // 탑승자는 이 씬에 되살아나지 않았다(다른 씬으로 옮겼다) — 빈 좌석이다
        const MountResult result = mount( *pRiderPawn, *this );
        if ( result == MountResult::Mounted )
            return;
        SW_LOG_ERROR_ID( "VehicleSeat.RiderNotRestored", "'%#' could not be seated on '%#' again (result %#) - it stands next to the vehicle", pRider->getName().c_str(), getOwner()->getName().c_str(),
                         static_cast<int32>( result ) );
        SceneComponent* pRiderRoot   = pRider->getPrimarySceneComponent();
        SceneComponent* pVehicleRoot = getOwner()->getPrimarySceneComponent();
        if ( pRiderRoot != nullptr && pVehicleRoot != nullptr )
        {
            if ( pRiderRoot->getParent() == pVehicleRoot )
                pRiderRoot->detachFromComponent( AttachRule::KeepWorld );
            pRiderRoot->teleportTo( Internal::findExitSpot( *pRider, *this, *pVehicleRoot ) );
        }
        Internal::setRiderPose( *pRider, getRiderPoseParameter(), false );
    }

    void VehicleSeatComponent::handleUnloading( const GameObjectUnloadInfo& info )
    {
        GameObjectManager* const pManager   = findMutableManager();
        GameObject* const        pRider     = pManager != nullptr && _occupant.isValid() ? pManager->resolveGameObject( _occupant ) : nullptr;
        PawnComponent* const     pRiderPawn = pRider != nullptr ? pRider->getComponent<PawnComponent>() : nullptr;
        // 한쪽만 내려가면 지금 내린다 — 떠 둔 상태에 내린 것이 실려 다시 오른 좌석이 되잡지 않는다.
        if ( pRiderPawn == nullptr || info.isPairSplit( pRider->getObjectID(), getOwner()->getObjectID() ) == false )
            return;
        if ( _bRestorePending == SW_FALSE )
        {
            (void)releaseRider( *pRiderPawn, false );
            return;
        }
        setOccupant( pManager, GameObjectHandle{} ); // 되살아났지만 아직 앉지 않았다 — 내려놓을 것 없이 기록만 지운다
        _bRestorePending = SW_FALSE;
    }

    void VehicleSeatComponent::setOccupant( GameObjectManager* pManager, GameObjectHandle rider )
    {
        _occupant = rider;
        syncOccupantIndex( pManager );
    }

    void VehicleSeatComponent::syncOccupantIndex( GameObjectManager* pManager )
    {
        OccupantIndex* pIndex = pManager != nullptr ? OccupantIndex::find( *pManager ) : nullptr;
        if ( pIndex == nullptr )
            return;
        if ( _indexedOccupant.isValid() )
            pIndex->remove( OccupantRelation::Seat, _indexedOccupant, _indexSource );
        _indexedOccupant = _occupant;
        if ( _indexedOccupant.isValid() )
            pIndex->add( OccupantRelation::Seat, _indexedOccupant, _indexSource );
    }

    void VehicleSeatComponent::clearOccupancy( GameObjectManager* pManager )
    {
        _riderSuspension.reset();
        _riderUnloadSubscription.reset();
        setOccupant( pManager, GameObjectHandle{} );
        _occupantController        = TComponentHandle<ControllerComponent>{};
        _previousVehicleController = TComponentHandle<ControllerComponent>{};
    }

    void VehicleSeatComponent::releaseGoneOccupant( GameObjectManager& manager, const GameObjectHandle& rider )
    {
        VehicleSeatComponent* const pSeat = findSeatOf( manager, rider );
        if ( pSeat == nullptr )
            return;
        ControllerComponent* pController         = pSeat->_occupantController.isValid() ? manager.resolveComponent( pSeat->_occupantController ) : nullptr;
        ControllerComponent* pPreviousController = pSeat->_previousVehicleController.isValid() ? manager.resolveComponent( pSeat->_previousVehicleController ) : nullptr;
        pSeat->clearOccupancy( &manager );
        // 사라진 탑승자의 조종자가 탈것을 쥔 채 남지 않는다. 내릴 때처럼 탈 때 쥐고 있던 조종자가 되찾는다.
        PawnComponent* pVehiclePawn   = pSeat->findSiblingComponent<PawnComponent>();
        const bool     bHasController = pController != nullptr && pVehiclePawn != nullptr;
        if ( bHasController && pController->findPawn() == pVehiclePawn )
            pController->unpossess();
        const bool bHasPrevious = pPreviousController != nullptr && pVehiclePawn != nullptr;
        if ( bHasPrevious && pVehiclePawn->isPossessed() == false )
            pPreviousController->possess( *pVehiclePawn );
    }

    VehicleSeatComponent* VehicleSeatComponent::findSeatOf( const PawnComponent& riderPawn )
    {
        const GameObjectManager* pManager = riderPawn.findManager();
        return pManager != nullptr ? findSeatOf( *pManager, riderPawn.getOwner()->getHandle() ) : nullptr;
    }

    VehicleSeatComponent* VehicleSeatComponent::findSeatOf( const GameObjectManager& manager, const GameObjectHandle& rider )
    {
        // 탑승자 쪽 역색인에서 탈것만 받는다 — 좌석 수만큼 칸을 견주지 않는다.
        const OccupantIndex*            pIndex       = OccupantIndex::find( manager );
        const vector<GameObjectHandle>* pListVehicle = pIndex != nullptr ? pIndex->findSources( OccupantRelation::Seat, rider ) : nullptr;
        if ( pListVehicle == nullptr )
            return nullptr;
        VehicleSeatComponent* pFound = nullptr;
        for ( const GameObjectHandle& vehicle : *pListVehicle )
        {
            const GameObject* pVehicle = manager.resolveGameObject( vehicle );
            if ( pVehicle == nullptr )
                continue;
            pVehicle->forEachComponentOfType<VehicleSeatComponent>(
                [&pFound, &rider]( VehicleSeatComponent* pSeat )
            {
                if ( pFound == nullptr && pSeat->getOccupant() == rider )
                    pFound = pSeat;
            } );
            if ( pFound != nullptr )
                return pFound;
        }
        return nullptr;
    }

    VehicleSeatComponent* VehicleSeatComponent::findDriverSeat( const GameObject* pVehicle )
    {
        VehicleSeatComponent* pFound = nullptr;
        if ( pVehicle == nullptr )
            return nullptr;
        pVehicle->forEachComponentOfType<VehicleSeatComponent>(
            [&pFound]( VehicleSeatComponent* pSeat )
        {
            if ( pFound == nullptr && pSeat->isDriverSeat() )
                pFound = pSeat;
        } );
        return pFound;
    }

    VehicleSeatComponent* VehicleSeatComponent::findNearestFreeSeat( const PawnComponent& riderPawn )
    {
        const GameObject*        pRider     = riderPawn.getOwner();
        const GameObjectManager* pManager   = riderPawn.findManager();
        const SceneComponent*    pRiderRoot = riderPawn.findOwnerScene();
        if ( pManager == nullptr || pRiderRoot == nullptr )
            return nullptr;
        const float3          riderPosition = pRiderRoot->getWorldPosition();
        VehicleSeatComponent* pBest         = nullptr;
        float32               bestDistance  = MathUtil::kMaxFloat;
        bool                  bBestIsDriver = false;
        for ( VehicleSeatComponent* pSeat : pManager->getComponentRegistry().getAll<VehicleSeatComponent>() )
        {
            const GameObject*     pVehicle         = pSeat != nullptr ? pSeat->getOwner() : nullptr;
            const SceneComponent* pVehicleRoot     = pVehicle != nullptr && pVehicle != pRider ? pVehicle->getPrimarySceneComponent() : nullptr;
            const bool            bSeatUnavailable = pVehicleRoot == nullptr || pSeat->isFree() == false || pSeat->isActiveInHierarchy() == false;
            if ( bSeatUnavailable )
                continue;
            const float3  vehiclePosition = pVehicleRoot->getWorldPosition();
            const float32 distance        = float3::getHorizontalDistance( riderPosition, vehiclePosition );
            if ( distance > pSeat->getEnterDistance() )
                continue;
            // 운전석을 먼저 보고, 같은 종류끼리는 가까운 것을 먼저 본다.
            const bool bBetter = ( pSeat->isDriverSeat() && bBestIsDriver == false ) || ( pSeat->isDriverSeat() == bBestIsDriver && distance < bestDistance );
            if ( pBest == nullptr || bBetter )
            {
                pBest         = pSeat;
                bestDistance  = distance;
                bBestIsDriver = pSeat->isDriverSeat();
            }
        }
        return pBest;
    }
} // namespace sw
