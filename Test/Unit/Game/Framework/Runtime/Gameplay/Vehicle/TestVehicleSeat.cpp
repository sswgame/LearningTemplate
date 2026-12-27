#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Character/Socket/SocketAttachmentComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/DismountOnDeathComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/MountInteractionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/MountMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"

SW_TEST_FILE_BEGIN( TestVehicleSeat )

using namespace sw;

namespace
{
    /** @brief 조종자가 쥔 탑승자와 폰이 있는 탈것입니다. 물리 씬은 없습니다(빈 자리로 봅니다). */
    struct VehicleFixture
    {
        GameObjectManager               _manager;
        GameObject*                     _pRider{ nullptr };
        PawnComponent*                  _pRiderPawn{ nullptr };
        SceneComponent*                 _pRiderRoot{ nullptr };
        GameObject*                     _pVehicle{ nullptr };
        PawnComponent*                  _pVehiclePawn{ nullptr };
        SceneComponent*                 _pVehicleRoot{ nullptr };
        VehicleSeatComponent*           _pSeat{ nullptr };
        IntentTrackControllerComponent* _pController{ nullptr };

        VehicleFixture()
            : _pRider( _manager.createGameObject( hashed_string( "Rider" ) ) )
        {
            _pRiderRoot   = _pRider->addComponent<SceneComponent>();
            _pRiderPawn   = _pRider->addComponent<PawnComponent>();
            _pVehicle     = _manager.createGameObject( hashed_string( "Car" ) );
            _pVehicleRoot = _pVehicle->addComponent<SceneComponent>();
            _pVehiclePawn = _pVehicle->addComponent<PawnComponent>();
            _pSeat        = _pVehicle->addComponent<VehicleSeatComponent>();
            _pController  = _manager.createGameObject( hashed_string( "Controller" ) )->addComponent<IntentTrackControllerComponent>();
            _manager.beginPlay();
            _pController->possess( *_pRiderPawn );
        }

        void update() { _manager.update( GameSeconds{ 1.0f / 60.0f } ); }
    };
} // namespace

SW_TEST_CASE( VehicleSeatTest, DriverTakesTheVehicleAndGivesItBack )
{
    VehicleFixture rig;
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_FALSE( rig._pSeat->isFree() );
    SW_EXPECT_TRUE( rig._pSeat->getOccupant() == rig._pRider->getHandle() );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( *rig._pRiderPawn ) == rig._pSeat );
    SW_EXPECT_TRUE( rig._pVehiclePawn->getController() == rig._pController->getHandle() );
    SW_EXPECT_FALSE( rig._pRiderPawn->isPossessed() );
    SW_EXPECT_TRUE( rig._pRider->getComponent<DismountOnDeathComponent>() != nullptr );

    SW_EXPECT_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( *rig._pRiderPawn ) == nullptr );
    SW_EXPECT_TRUE( rig._pRiderPawn->getController() == rig._pController->getHandle() );
    SW_EXPECT_FALSE( rig._pVehiclePawn->isPossessed() );
    SW_EXPECT_FALSE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) ); // 앉아 있지 않다
}

SW_TEST_CASE( VehicleSeatTest, RiderSitsOnTheSeatOffsetAndFollowsTheVehicle )
{
    VehicleFixture rig;
    rig._pSeat->setSeatOffset( float3{ 0.0f, 2.0f, 0.0f } );
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_NEAR( 2.0f, rig._pRiderRoot->getWorldPosition()._y, 1e-4f );
    rig._pVehicleRoot->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( 1.0f, rig._pRiderRoot->getWorldPosition()._x, 1e-4f );
}

SW_TEST_CASE( VehicleSeatTest, RiderLandsOnTheExitSpotAndUpright )
{
    VehicleFixture rig;
    rig._pSeat->setExitOffset( float3{ -2.0f, 0.0f, 0.0f } );
    rig._pVehicleRoot->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } ); // 타는 거리 안이다
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    rig._pVehicleRoot->setLocalPosition( float3{ 10.0f, 0.0f, 0.0f } );
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_EXPECT_NEAR( 8.0f, rig._pRiderRoot->getWorldPosition()._x, 1e-3f );
    const float3 rotation = rig._pRiderRoot->getLocalRotation();
    SW_EXPECT_NEAR( 0.0f, rotation._x, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, rotation._z, 1e-4f );
}

// 강제 하차(쓰러짐)는 지금 자리에서 떨어뜨린다.
SW_TEST_CASE( VehicleSeatTest, ForcedDismountStaysWhereTheRiderIs )
{
    VehicleFixture rig;
    rig._pVehicleRoot->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    rig._pVehicleRoot->setLocalPosition( float3{ 20.0f, 0.0f, 0.0f } );
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, true ) );
    SW_EXPECT_NEAR( 20.0f, rig._pRiderRoot->getWorldPosition()._x, 1e-3f );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
}

SW_TEST_CASE( VehicleSeatTest, ReservedSeatTakesOnlyItsRider )
{
    VehicleFixture rig;
    rig._pSeat->setReservedRider( GameObjectHandle{} ); // 아무도 못 앉는다
    SW_EXPECT_TRUE( VehicleSeatComponent::findNearestFreeSeat( *rig._pRiderPawn ) == nullptr );
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::NotAllowed );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
    rig._pSeat->setReservedRider( rig._pRider->getHandle() );
    SW_EXPECT_TRUE( VehicleSeatComponent::findNearestFreeSeat( *rig._pRiderPawn ) == rig._pSeat );
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
}

SW_TEST_CASE( VehicleSeatTest, RefusalsNameTheReasonAndChangeNothing )
{
    VehicleFixture rig;
    rig._pVehicleRoot->setLocalPosition( float3{ 100.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::TooFar );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
    rig._pVehicleRoot->setLocalPosition( float3{} );

    rig._pController->unpossess(); // 넘겨줄 빙의가 없다
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::NotPossessed );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
    rig._pController->possess( *rig._pRiderPawn );

    rig._pSeat->setSocketName( hashed_string( "NoSuchSocket" ) ); // 외형이 없어 소켓을 못 찾는다
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::NoSocket );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
    rig._pSeat->setSocketName( hashed_string{} );

    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::SeatTaken );
}

/**
 * @brief [VehicleSeatTest] 외형이 없는 탈것(스킨 메시 하나인 말)의 좌석 소켓은 뼈에서 풀리고 뼈의 배율을 물려받지 않으며, 탄 사람은 걸음새로 내려간 뼈를 따라 내려간다.
 *        스켈레톤을 받지 않은 탈것(전용 서버)은 좌석 오프셋에 앉히고, 스켈레톤에 없는 소켓은 오류로 거절한다
 */
SW_TEST_CASE( VehicleSeatTest, RiderFollowsTheSeatBoneOfASkinnedMount )
{
    VehicleFixture         rig;
    SkeletalMeshComponent* pUnit = rig._pVehicle->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pUnit );
    SW_REQUIRE_TRUE( pUnit->attachToComponent( rig._pVehicleRoot ) );
    pUnit->setLocalScale( float3{ 0.4f, 0.4f, 0.4f } );
    rig._pSeat->setSeatOffset( float3{ 0.0f, 1.6f, 0.0f } );
    rig._pSeat->setSocketName( hashed_string( "Body" ) );

    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted ); // 포즈가 없다 — 좌석 오프셋
    SW_EXPECT_NEAR( 1.6f, rig._pRiderRoot->getWorldPosition()._y, 1e-4f );
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );

    const shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    BoneTransform              rootPose;
    rootPose._scale = float3{ 100.0f, 100.0f, 100.0f }; // 임포트한 말 스켈레톤의 루트 배율
    BoneTransform bodyPose;
    bodyPose._translation = float3{ 0.0f, 0.02f, 0.0f };
    (void)skeleton->addBone( hashed_string( "root" ), -1, rootPose );
    (void)skeleton->addBone( hashed_string( "Body" ), 0, bodyPose );
    pUnit->setSkeleton( skeleton );

    SW_EXPECT_LOG( "VehicleSeat.SocketMissing" );
    rig._pSeat->setSocketName( hashed_string( "NoSuchBone" ) );
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::NoSocket );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );

    rig._pSeat->setSocketName( hashed_string( "Body" ) );
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_NEAR( 0.8f, rig._pRiderRoot->getWorldPosition()._y, 1e-3f ); // 0.02 × 100 × 0.4
    SW_EXPECT_NEAR( 1.0f, rig._pRiderRoot->getLocalScale()._y, 1e-3f );    // 뼈의 배율 40 을 물려받지 않는다

    BoneTransform lowered;
    lowered._translation = float3{ 0.0f, 0.015f, 0.0f }; // 달리는 걸음새가 몸을 내린다
    pUnit->getLocalPose().setBoneTransform( 1, lowered );
    pUnit->applyExternalPose();
    rig.update(); // 좌석 틱이 탑승 반응을 잰다
    rig.update(); // 다음 프레임 맨 앞에서 탑승자에게 건다
    SW_EXPECT_NEAR( 0.6f, rig._pRiderRoot->getWorldPosition()._y, 1e-3f );
}

SW_TEST_CASE( VehicleSeatTest, DriverSeatNeedsAVehiclePawn )
{
    GameObjectManager manager;
    GameObject*       pRider = manager.createGameObject( hashed_string( "Rider" ) );
    (void)pRider->addComponent<SceneComponent>();
    PawnComponent* pRiderPawn = pRider->addComponent<PawnComponent>();
    GameObject*    pCart      = manager.createGameObject( hashed_string( "Cart" ) );
    (void)pCart->addComponent<SceneComponent>();
    VehicleSeatComponent* pSeat = pCart->addComponent<VehicleSeatComponent>();
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *pRiderPawn, *pSeat ) == MountResult::NoVehiclePawn );
    pSeat->setDriverSeat( false );
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *pRiderPawn, *pSeat ) == MountResult::Mounted ); // 승객석은 폰이 없어도 된다
}

// 승객은 빙의를 옮기지 않는다.
SW_TEST_CASE( VehicleSeatTest, PassengerKeepsItsOwnController )
{
    VehicleFixture rig;
    rig._pSeat->setDriverSeat( false );
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_TRUE( rig._pRiderPawn->getController() == rig._pController->getHandle() );
    SW_EXPECT_FALSE( rig._pVehiclePawn->isPossessed() );
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_EXPECT_TRUE( rig._pRiderPawn->getController() == rig._pController->getHandle() );
}

// 주인을 따라오던 말 AI 처럼 탈것을 쥐고 있던 조종자는 내리면 다시 쥔다.
SW_TEST_CASE( VehicleSeatTest, PreviousVehicleControllerGetsItBack )
{
    VehicleFixture                  rig;
    IntentTrackControllerComponent* pHorseAI = rig._manager.createGameObject( hashed_string( "HorseAI" ) )->addComponent<IntentTrackControllerComponent>();
    pHorseAI->possess( *rig._pVehiclePawn );
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_TRUE( rig._pVehiclePawn->getController() == rig._pController->getHandle() );
    SW_EXPECT_TRUE( pHorseAI->findPawn() == nullptr );
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_EXPECT_TRUE( rig._pVehiclePawn->getController() == pHorseAI->getHandle() );
    SW_EXPECT_TRUE( rig._pRiderPawn->getController() == rig._pController->getHandle() );
}

SW_TEST_CASE( VehicleSeatTest, NearestFreeSeatPrefersTheDriverThenTheClosest )
{
    VehicleFixture rig;
    rig._pSeat->setDriverSeat( false );
    rig._pVehicleRoot->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( VehicleSeatComponent::findNearestFreeSeat( *rig._pRiderPawn ) == rig._pSeat );

    GameObject* pFar = rig._manager.createGameObject( hashed_string( "FarBus" ) );
    pFar->addComponent<SceneComponent>()->setLocalPosition( float3{ 2.0f, 0.0f, 0.0f } );
    VehicleSeatComponent* pDriver = pFar->addComponent<VehicleSeatComponent>();
    SW_EXPECT_TRUE( VehicleSeatComponent::findNearestFreeSeat( *rig._pRiderPawn ) == pDriver ); // 멀어도 운전석이 먼저다

    pDriver->setDriverSeat( false );
    SW_EXPECT_TRUE( VehicleSeatComponent::findNearestFreeSeat( *rig._pRiderPawn ) == rig._pSeat ); // 같은 종류면 가까운 쪽

    pFar->getPrimarySceneComponent()->setLocalPosition( float3{ 100.0f, 0.0f, 0.0f } );
    rig._pVehicleRoot->setLocalPosition( float3{ 100.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( VehicleSeatComponent::findNearestFreeSeat( *rig._pRiderPawn ) == nullptr ); // 타는 거리 밖
}

// 탈것이 사라지면 앉은 쪽은 지금 자리에서 내려 다시 자기 폰을 쥔다.
SW_TEST_CASE( VehicleSeatTest, RiderSurvivesTheVehicle )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    rig._pVehicleRoot->setLocalPosition( float3{ 2.0f, 0.0f, 0.0f } );
    const GameObjectHandle rider = rig._pRider->getHandle();
    rig._manager.destroyGameObject( rig._pVehicle );
    rig.update();
    rig.update();
    SW_REQUIRE_TRUE( rig._manager.resolveGameObject( rider ) == rig._pRider ); // 탑승자는 탈것의 일부가 아니다
    SW_EXPECT_NEAR( 2.0f, rig._pRiderRoot->getWorldPosition()._x, 1e-3f );     // 지금 자리에 남는다
    SW_EXPECT_TRUE( rig._pRiderRoot->getParent() == nullptr );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( *rig._pRiderPawn ) == nullptr );
    SW_EXPECT_TRUE( rig._pRiderPawn->getController() == rig._pController->getHandle() );
}

/** @brief [VehicleSeatTest] 탈것을 모는 동안에도 탑승자의 조종자 오브젝트(가방 · 일지 주인)를 찾고, 내리면 평소 길이다 */
SW_TEST_CASE( VehicleSeatTest, RiderKeepsItsPlayerWhileDriving )
{
    VehicleFixture    rig;
    GameObject& owner = rig._pController->getOwner();
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_FALSE( rig._pRiderPawn->isPossessed() );
    SW_EXPECT_TRUE( PawnComponent::findControllerObject( rig._manager, *rig._pRider ) == &owner );
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_EXPECT_TRUE( PawnComponent::findControllerObject( rig._manager, *rig._pRider ) == &owner );
    rig._pController->unpossess();
    SW_EXPECT_TRUE( PawnComponent::findControllerObject( rig._manager, *rig._pRider ) == nullptr ); // 내린 뒤의 끈은 남지 않는다
}

/** @brief [VehicleSeatTest] 탄 채 찍은 상태(미니게임에서 돌아오기 · 세이브 · 핫 리로드)를 되살리면 다시 앉아 있다 — 빙의 · 이동 멈춤은 상태에 실리지 않아 다시 만든다 */
SW_TEST_CASE( VehicleSeatTest, RestoredRiderSitsAgain )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( rig._pVehicle, bytes, ObjectSaveParams{ SerializePurpose::Snapshot } ) );
    rig._manager.destroyGameObject( rig._pVehicle ); // 되감기 · 불러오기가 씬을 비운다 — 뜬 상태에는 앉아 있다(내린 것은 좌석의 사실이라 뜨기 전에만 실린다)
    rig.update();

    // 되살아난 씬에서는 조종자가 자기 폰을 다시 쥐고 있다 — 좌석에 적힌 탑승자를 다시 앉힌다.
    GameObject*       pRestored = rig._manager.createGameObject( hashed_string( "Car" ) );
    ObjectLoadContext context{ SerializePurpose::Snapshot };
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRestored, bytes.data(), bytes.size(), context ) != 0 );
    VehicleSeatComponent* pSeat = pRestored->getComponent<VehicleSeatComponent>();
    PawnComponent*        pPawn = pRestored->getComponent<PawnComponent>();
    SW_REQUIRE_TRUE( pSeat != nullptr && pPawn != nullptr );
    rig.update();
    rig.update();
    SW_EXPECT_TRUE( pSeat->getOccupant() == rig._pRider->getHandle() );
    SW_EXPECT_TRUE( pPawn->getController() == rig._pController->getHandle() );
    SW_EXPECT_TRUE( rig._pRiderRoot->getParent() == pRestored->getPrimarySceneComponent() );
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_EXPECT_TRUE( rig._pRiderPawn->getController() == rig._pController->getHandle() );
}

/** @brief [VehicleSeatTest] 탈것만 셀과 함께 내려가면 뜨기 전에 내린다 — 떠 둔 좌석은 비어 있어, 다시 오를 때 곁에 선 사람을 되앉히지 않는다. 둘이 함께 내려가면 앉은 채 실린다 */
SW_TEST_CASE( VehicleSeatTest, UnloadedVehicleLetsTheStayingRiderOff )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    const uint64               arrBoth[2] = { rig._pVehicle->getObjectID(), rig._pRider->getObjectID() };
    const GameObjectUnloadInfo both{
        vector_reference<const uint64>{ arrBoth, 2 }
    };
    GameObjectEvents::broadcast( *rig._pVehicle, &GameObjectEvents::_unloading, both );
    GameObjectEvents::broadcast( *rig._pRider, &GameObjectEvents::_unloading, both );
    SW_EXPECT_TRUE( rig._pSeat->getOccupant() == rig._pRider->getHandle() );

    const GameObjectUnloadInfo vehicleOnly{
        vector_reference<const uint64>{ arrBoth, 1 }
    };
    GameObjectEvents::broadcast( *rig._pVehicle, &GameObjectEvents::_unloading, vehicleOnly );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
    SW_EXPECT_TRUE( rig._pRiderPawn->getController() == rig._pController->getHandle() );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( rig._pVehicle, bytes, ObjectSaveParams{ SerializePurpose::Snapshot } ) );
    rig._manager.destroyGameObject( rig._pVehicle );
    rig.update();

    GameObject*       pRestored = rig._manager.createGameObject( hashed_string( "Car" ) );
    ObjectLoadContext context{ SerializePurpose::Snapshot };
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRestored, bytes.data(), bytes.size(), context ) != 0 );
    const VehicleSeatComponent* pSeat = pRestored->getComponent<VehicleSeatComponent>();
    SW_REQUIRE_NOT_NULL( pSeat );
    rig.update();
    rig.update();
    SW_EXPECT_TRUE( pSeat->isFree() ); // 탑승자는 탈것 곁(하차 자리)에 서 있다
    SW_EXPECT_TRUE( rig._pRiderPawn->getController() == rig._pController->getHandle() );
}

/** @brief [VehicleSeatTest] 탑승자만 내려가도 뜨기 전에 내린다 — 다시 오른 탑승자가 좌석 없이 매달려 있지 않는다 */
SW_TEST_CASE( VehicleSeatTest, UnloadedRiderLeavesTheSeat )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    const uint64               riderID = rig._pRider->getObjectID();
    const GameObjectUnloadInfo riderOnly{
        vector_reference<const uint64>{ &riderID, 1 }
    };
    GameObjectEvents::broadcast( *rig._pRider, &GameObjectEvents::_unloading, riderOnly );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
    SW_EXPECT_TRUE( rig._pRiderRoot->getParent() == nullptr );
}

// 내린 탑승자는 다시 평범한 자식이다. 표시가 남으면 다음에 붙은 부모가 사라져도 살아남는다.
SW_TEST_CASE( VehicleSeatTest, DismountClearsTheKeptMark )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_TRUE( rig._pRider->isKeptWhenParentDestroyed() );
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_EXPECT_FALSE( rig._pRider->isKeptWhenParentDestroyed() );
}

// 탑승자가 사라지면 좌석은 빈다. 끊긴 핸들을 든 채 "사람이 있다" 고 하면 그 탈것은 다시 탈 수 없다.
SW_TEST_CASE( VehicleSeatTest, SeatFreesWhenTheRiderIsGone )
{
    VehicleFixture                  rig;
    IntentTrackControllerComponent* pHorseAI = rig._manager.createGameObject( hashed_string( "HorseAI" ) )->addComponent<IntentTrackControllerComponent>();
    pHorseAI->possess( *rig._pVehiclePawn );
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    rig._manager.destroyGameObject( rig._pRider );
    rig.update();
    rig.update();
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
    SW_EXPECT_TRUE( rig._pVehiclePawn->getController() == pHorseAI->getHandle() ); // 사라진 탑승자의 조종자가 탈것을 들고 있지 않는다

    GameObject* pNext = rig._manager.createGameObject( hashed_string( "NextRider" ) );
    (void)pNext->addComponent<SceneComponent>();
    PawnComponent* pNextPawn = pNext->addComponent<PawnComponent>();
    rig._pController->possess( *pNextPawn );
    SW_EXPECT_TRUE( VehicleSeatComponent::mount( *pNextPawn, *rig._pSeat ) == MountResult::Mounted );
}

namespace
{
    constexpr const utf8* kOccupantField = "_occupant";

    /** @brief 탑승자 쪽 역색인에 적힌 탈것 수입니다. 색인이 없거나 항목이 없으면 0 입니다. */
    size_t countIndexedVehicles( const GameObjectManager& manager, const GameObjectHandle& rider )
    {
        const OccupantIndex*            pIndex      = OccupantIndex::find( manager );
        const vector<GameObjectHandle>* pListSource = pIndex != nullptr ? pIndex->findSources( OccupantRelation::Seat, rider ) : nullptr;
        return pListSource != nullptr ? pListSource->size() : 0;
    }
} // namespace

/** @brief [VehicleSeatTest] 탑승자 찾기 색인이 타기 · 내리기 · 다른 좌석으로 옮겨 타기를 따라간다 — 한 탑승자는 늘 좌석 하나에만 적힌다 */
SW_TEST_CASE( VehicleSeatTest, SeatIndexFollowsMountDismountAndSeatSwap )
{
    VehicleFixture rig;
    GameObject*    pBus = rig._manager.createGameObject( hashed_string( "Bus" ) );
    (void)pBus->addComponent<SceneComponent>();
    VehicleSeatComponent* pBusSeat = pBus->addComponent<VehicleSeatComponent>();
    pBusSeat->setDriverSeat( false );
    rig.update(); // 새 좌석이 시작한다
    const GameObjectHandle rider = rig._pRider->getHandle();
    SW_EXPECT_EQUAL( size_t{ 0 }, countIndexedVehicles( rig._manager, rider ) );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( rig._manager, rider ) == nullptr );

    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    SW_EXPECT_EQUAL( size_t{ 1 }, countIndexedVehicles( rig._manager, rider ) );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( rig._manager, rider ) == rig._pSeat );

    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countIndexedVehicles( rig._manager, rider ) );

    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *pBusSeat ) == MountResult::Mounted );
    SW_EXPECT_EQUAL( size_t{ 1 }, countIndexedVehicles( rig._manager, rider ) );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( rig._manager, rider ) == pBusSeat );
    SW_EXPECT_TRUE( rig._pSeat->isFree() );
}

/** @brief [VehicleSeatTest] 시작 전에 저장된 탑승자 칸은 onBeginPlay 가 색인에 심는다 — 첫 틱(다시 앉히기) 전에도 탑승자가 찾힌다 */
SW_TEST_CASE( VehicleSeatTest, SeatIndexIsSeededFromTheSavedOccupantOnBeginPlay )
{
    GameObjectManager manager;
    GameObject*       pRider = manager.createGameObject( hashed_string( "Rider" ) );
    GameObject*       pCar   = manager.createGameObject( hashed_string( "Car" ) );
    (void)pCar->addComponent<SceneComponent>();
    VehicleSeatComponent*  pSeat = pCar->addComponent<VehicleSeatComponent>();
    const GameObjectHandle rider = pRider->getHandle();
    test::ReflectedFieldRead::write( *pSeat, kOccupantField, rider ); // 저장 데이터에서 읽힌 값
    manager.beginPlay();
    SW_EXPECT_EQUAL( size_t{ 1 }, countIndexedVehicles( manager, rider ) );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( manager, rider ) == pSeat );
}

/** @brief [VehicleSeatTest] 시작 뒤에 상태 복원이 탑승자 칸을 덮어써도 색인이 새 칸을 따른다 — 옛 탑승자 항목은 남지 않고, 되살린 탑승자는 앉는 사건 없이도 찾힌다 */
SW_TEST_CASE( VehicleSeatTest, SeatIndexFollowsAStateRestoredOverTheOccupant )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    const GameObjectHandle rider = rig._pRider->getHandle();
    Component&             base  = *rig._pSeat;

    test::ReflectedFieldRead::write( *rig._pSeat, kOccupantField, GameObjectHandle{} ); // 복원이 빈 좌석을 되돌렸다
    base.onStateApplied( true );
    SW_EXPECT_EQUAL( size_t{ 0 }, countIndexedVehicles( rig._manager, rider ) );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( rig._manager, rider ) == nullptr );

    test::ReflectedFieldRead::write( *rig._pSeat, kOccupantField, rider ); // 복원이 앉은 좌석을 되돌렸다
    base.onStateApplied( true );
    SW_EXPECT_EQUAL( size_t{ 1 }, countIndexedVehicles( rig._manager, rider ) );
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( rig._manager, rider ) == rig._pSeat );
}

/** @brief [VehicleSeatTest] 시작 뒤 복원이 탑승자 칸을 되돌리면 첫 틱 뒤에 다시 앉힌다(`onStateApplied` 가 대기를 올린다) */
SW_TEST_CASE( VehicleSeatTest, StateRestoredOverTheOccupantSeatsTheRiderAgain )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    const GameObjectHandle rider = rig._pRider->getHandle();
    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    SW_REQUIRE_TRUE( rig._pSeat->isFree() );

    test::ReflectedFieldRead::write( *rig._pSeat, kOccupantField, rider ); // 복원이 앉은 좌석을 되돌렸다
    Component& base = *rig._pSeat;
    base.onStateApplied( true );
    rig.update();
    rig.update();
    SW_EXPECT_TRUE( VehicleSeatComponent::findSeatOf( rig._manager, rider ) == rig._pSeat );
    SW_EXPECT_TRUE( rig._pSeat->getOccupant() == rider );
}

/** @brief [VehicleSeatTest] 탈것이 사라지거나 탑승자가 사라지면 색인 항목이 함께 정리된다 */
SW_TEST_CASE( VehicleSeatTest, SeatIndexDropsEntriesWhenVehicleOrRiderIsDestroyed )
{
    {
        VehicleFixture rig;
        SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
        const GameObjectHandle rider = rig._pRider->getHandle();
        rig._manager.destroyGameObject( rig._pVehicle );
        rig.update();
        rig.update();
        SW_EXPECT_EQUAL( size_t{ 0 }, countIndexedVehicles( rig._manager, rider ) );
    }
    {
        VehicleFixture rig;
        SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
        const GameObjectHandle rider = rig._pRider->getHandle();
        rig._manager.destroyGameObject( rig._pRider );
        rig.update();
        rig.update();
        SW_EXPECT_EQUAL( size_t{ 0 }, countIndexedVehicles( rig._manager, rider ) );
        SW_EXPECT_TRUE( rig._pSeat->isFree() );
    }
}

// ---------------------------------------------------------------------- 걸음새

SW_TEST_CASE( MountMovementTest, InputAmountPicksTheGait )
{
    SW_EXPECT_TRUE( MountMovementComponent::computeRequestedGait( 0.0f, false ) == MountGait::Idle );
    SW_EXPECT_TRUE( MountMovementComponent::computeRequestedGait( 0.05f, true ) == MountGait::Idle ); // 스틱 떨림
    SW_EXPECT_TRUE( MountMovementComponent::computeRequestedGait( 0.3f, false ) == MountGait::Walk );
    SW_EXPECT_TRUE( MountMovementComponent::computeRequestedGait( 0.3f, true ) == MountGait::Walk ); // 느리면 질주하지 않는다
    SW_EXPECT_TRUE( MountMovementComponent::computeRequestedGait( 0.7f, false ) == MountGait::Trot );
    SW_EXPECT_TRUE( MountMovementComponent::computeRequestedGait( 1.0f, false ) == MountGait::Canter );
    SW_EXPECT_TRUE( MountMovementComponent::computeRequestedGait( 0.7f, true ) == MountGait::Gallop );
}

/** @brief [VehicleSeatTest] 탑승 가속감 곡선: 가속도를 거슬러 기운다(급정거 → 앞, 가속 → 뒤, 오른쪽 가속 → 왼쪽), 최대 기울기에서 자른다 */
SW_TEST_CASE( VehicleSeatTest, RideFeelLeansAgainstTheAcceleration )
{
    RideFeelSettings feel;
    feel._leanPerAcceleration = 0.02f;
    feel._maxLean             = sw::Radians::fromRadians( 0.3f );
    const float2 braking      = feel.computeLean( float3{ 0.0f, 0.0f, -10.0f } );
    SW_EXPECT_NEAR( 0.2f, braking._x, 1e-5f ); // 앞으로 숙인다
    SW_EXPECT_NEAR( 0.0f, braking._y, 1e-5f );
    SW_EXPECT_NEAR( -0.2f, feel.computeLean( float3{ 0.0f, 0.0f, 10.0f } )._x, 1e-5f );  // 가속은 뒤로
    SW_EXPECT_NEAR( 0.2f, feel.computeLean( float3{ 10.0f, 0.0f, 0.0f } )._y, 1e-5f );   // 오른쪽으로 돌면 왼쪽으로
    SW_EXPECT_NEAR( 0.3f, feel.computeLean( float3{ 0.0f, 0.0f, -100.0f } )._x, 1e-5f ); // 자른다
}

/** @brief [VehicleSeatTest] 결함: 탈것이 순간이동하면(리스폰 · 문) 그 거리를 가속으로 재어 탑승자가 젖혀지고 카메라가 흔들렸다 — 새 자리에서 다시 잰다 */
SW_TEST_CASE( VehicleSeatTest, TeleportedVehicleIsNotAnAcceleration )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    for ( int32 stepIndex = 0; stepIndex < 4; ++stepIndex )
    {
        rig.update();
    }
    rig._pVehicleRoot->teleportTo( float3{ 0.0f, 30.0f, 200.0f } );
    for ( int32 stepIndex = 0; stepIndex < 4; ++stepIndex )
    {
        rig.update();
        SW_EXPECT_NEAR( 0.0f, rig._pSeat->getRideAcceleration().getLength(), 1.0e-3f );
    }
    rig._pVehicleRoot->setWorldPosition( float3{ 0.0f, 30.0f, 230.0f } ); // 알리지 않고 옮긴 것은 움직인 것이다
    rig.update();
    SW_EXPECT_TRUE( rig._pSeat->getRideAcceleration().getLength() > 1.0f );
}

/** @brief [VehicleSeatTest] 좌석이 탈것의 급정거를 재어(앞 가속 −) 탑승자를 앞으로 기울이고, 내리면 잰 값을 비운다 */
SW_TEST_CASE( VehicleSeatTest, SeatMeasuresBrakingAndLeansTheRiderForward )
{
    VehicleFixture rig;
    SW_REQUIRE_TRUE( VehicleSeatComponent::mount( *rig._pRiderPawn, *rig._pSeat ) == MountResult::Mounted );
    constexpr float32 kStep    = 1.0f / 60.0f;
    float32           position = 0.0f;
    float32           speed    = 10.0f;
    for ( int32 stepIndex = 0; stepIndex < 30; ++stepIndex ) // 10 m/s 로 +Z 를 달린다
    {
        position += speed * kStep;
        rig._pVehicleRoot->setLocalPosition( float3{ 0.0f, 0.0f, position } );
        rig.update();
    }
    SW_EXPECT_NEAR( 0.0f, rig._pSeat->getRideAcceleration()._z, 0.5f );
    for ( int32 stepIndex = 0; stepIndex < 24; ++stepIndex ) // −20 m/s² 로 선다
    {
        speed = MathUtil::max( 0.0f, speed - 20.0f * kStep );
        position += speed * kStep;
        rig._pVehicleRoot->setLocalPosition( float3{ 0.0f, 0.0f, position } );
        rig.update();
    }
    SW_EXPECT_TRUE( rig._pSeat->getRideAcceleration()._z < -15.0f );
    SW_EXPECT_TRUE( rig._pSeat->getRiderLean()._x > 0.2f ); // 앞으로
    SW_EXPECT_NEAR( 0.0f, rig._pSeat->getRiderLean()._y, 1e-3f );

    SW_REQUIRE_TRUE( VehicleSeatComponent::dismount( *rig._pRiderPawn, false ) );
    rig.update();
    SW_EXPECT_NEAR( 0.0f, rig._pSeat->getRideAcceleration()._z, 1e-6f );
}

/**
 * @brief [VehicleSeatTest] 타고 내리는 것은 게임 상태를 정하는 쪽만 한다 — 접속한 클라이언트 월드의 버튼은 태우지 않고, 서버 월드의 같은 버튼은 태운다
 * @details 예전에는 복제가 상호작용 컴포넌트를 끄고 켜서, 원래 꺼져 있던 것까지 세션이 끝나면 켰다.
 */
SW_TEST_CASE( VehicleSeatTest, OnlyTheAuthorityMounts )
{
    for ( const NetPeerRole role : { NetPeerRole::Client, NetPeerRole::Server } )
    {
        GameObjectManager manager;
        GameObject*       pRider  = manager.createGameObject( hashed_string( "Rider" ) );
        const bool        bLoaded = ObjectStateSerializer::load( pRider,
                                                                 R"(<GameObject _schemaVersion="0" _name="Rider" _bActive="true"><_listComponent><SceneComponent _localPosition="0,0,0" />)"
                                                                        R"(<PawnComponent _autoPossess="None"><_listButton><item>Ride</item></_listButton></PawnComponent>)"
                                                                        R"(<MountInteractionComponent _interactButton="Ride" /></_listComponent></GameObject>)",
                                                                 SerializeFormat::XML,
                                                                 ObjectLoadContext{ SerializePurpose::Authoring } );
        SW_REQUIRE_TRUE( bLoaded );
        GameObject* pVehicle = manager.createGameObject( hashed_string( "Cart" ) );
        (void)pVehicle->addComponent<SceneComponent>();
        VehicleSeatComponent* pSeat = pVehicle->addComponent<VehicleSeatComponent>();
        pSeat->setDriverSeat( false );
        const SceneNetLinkTestBinding link{ manager, role };
        RemoteControllerComponent*    pRemote = RemoteControllerComponent::spawnForConnection( manager, hashed_string( "Remote" ), 0, *pRider->getComponent<PawnComponent>() );
        SW_REQUIRE_NOT_NULL( pRemote );
        manager.beginPlay();
        ControlIntent press;
        press.setButton( 0, true );
        press.addTrigger( 0, 0.0f, 0.0f, ControlViewTick::makePresent() );
        pRemote->receiveIntent( 0, press );
        manager.update( GameSeconds{ 1.0f / 60.0f } );
        SW_EXPECT_EQUAL( role == NetPeerRole::Client, pSeat->isFree() );
        manager.endPlay();
    }
}

// 손잡이 · 발판 자리는 탈것 공간 값이고 좌우로 벌린다. 벌림이 0 이면 그 팔다리는 IK 를 걸지 않는다.
SW_TEST_CASE( VehicleSeatTest, LimbPointsFollowTheVehicleAndSpreadZeroTurnsThemOff )
{
    VehicleFixture rig;
    rig._pSeat->setLimbPoints( float3{ 0.0f, 1.0f, 0.5f }, 0.25f, float3{ 0.0f, 0.1f, 0.6f }, 0.0f );
    const TraversalContacts contacts = rig._pSeat->computeLimbContacts( float4x4::makeTranslation( float3{ 10.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_TRUE( contacts._bHands );
    SW_EXPECT_FALSE( contacts._bFeet );
    SW_EXPECT_NEAR( 9.75f, contacts._leftHand._x, 1e-4f );
    SW_EXPECT_NEAR( 10.25f, contacts._rightHand._x, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, contacts._leftHand._y, 1e-4f );
    SW_EXPECT_NEAR( 0.5f, contacts._rightHand._z, 1e-4f );
}

SW_TEST_FILE_END()
