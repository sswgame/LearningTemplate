// SmartObjectTest — 스마트 오브젝트 슬롯(차지 · 비우기 · 태그 찾기)과 컴포넌트(사라진 쪽의 자리 · 슬롯 자리), 일정 예약 어댑터(시간 창 · 결정성 · 점유 · 저장)를 본다(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectScheduleSlotProvider.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ISchedulePathing.h"

SW_TEST_FILE_BEGIN( TestSmartObject )

using namespace sw;

namespace
{
    /** @struct SmartObjectComponentTestAccess @brief `SmartObjectComponent` 의 비공개 값을 테스트에 엽니다. */
    struct SmartObjectComponentTestAccess
    {
        static constexpr const utf8* kClaimantField = "_listClaimant";
        static constexpr const utf8* kMutexField = "_mutex";

        static int32 countFreeSlots( const SmartObjectComponent& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) }; // 원래 `mutable` 인 칸이다
            return VectorUtil::countBy<&GameObjectHandle::isValid>( test::ReflectedFieldRead::readReference<vector<GameObjectHandle>>( self, kClaimantField ), false );
        }
    };

    /** @struct SmartObjectScheduleSlotProviderTestAccess @brief `SmartObjectScheduleSlotProvider` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SmartObjectScheduleSlotProviderTestAccess
    {
        static constexpr const utf8* kReservationListField = "_reservationList";

        static size_t getReservationCount( const SmartObjectScheduleSlotProvider& self ) { return test::ReflectedFieldRead::readReference<ScheduleReservationList>( self, kReservationListField ).getCount(); }
    };

    struct SmartObjectTestUtil
    {
        /** @brief 앉는 자리 둘(x −0.5 · +0.5)과 만드는 자리 하나(z +1)를 가진 정의입니다. */
        static SmartObjectDef makeDefinition( const utf8* pID )
        {
            SmartObjectDef     def;
            SmartObjectSlotDef left;
            left._id     = hashed_string( "Left" );
            left._offset = float3{ -0.5f, 0.0f, 0.0f };
            left._tags.addTag( "Activity.Sit"_tag );
            SmartObjectSlotDef right = left;
            right._id                = hashed_string( "Right" );
            right._offset            = float3{ 0.5f, 0.0f, 0.0f };
            SmartObjectSlotDef craft;
            craft._id     = hashed_string( "Craft" );
            craft._offset = float3{ 0.0f, 0.0f, 1.0f };
            craft._tags.addTag( "Activity.Craft"_tag );
            def._id = hashed_string( pID );
            def._listSlot.push_back( left );
            def._listSlot.push_back( right );
            def._listSlot.push_back( craft );
            return def;
        }

        static TagContainer makeTags( const utf8* pTag )
        {
            TagContainer tags;
            tags.addTag( test::TestRunner::declareTestTag( pTag ) );
            return tags;
        }

        static SmartObjectComponent* makeObject( GameObjectManager& manager, const utf8* pName, const float3& position )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            pObject->addComponent<SceneComponent>()->setLocalPosition( position );
            SmartObjectComponent* pSmart = pObject->addComponent<SmartObjectComponent>();
            pSmart->setDefinition( makeDefinition( "Bench" ) );
            return pSmart;
        }

        static ScheduleReserveRequest makeRequest( const utf8* pNPC, int32 startMinute, int32 endMinute, const float3& nearPosition )
        {
            ScheduleReserveRequest request;
            request._npc         = hashed_string( pNPC );
            request._objectType  = hashed_string( "Bench" );
            request._near        = nearPosition;
            request._startMinute = startMinute;
            request._endMinute   = endMinute;
            return request;
        }
    };
    using Util = SmartObjectTestUtil;
} // namespace

/** @brief [SmartObjectTest] 한 쪽은 슬롯 하나만 차지하고, 남이 차지한 슬롯은 거절하며, 같은 슬롯을 다시 차지하면 그대로다. 범위 밖은 거절한다 */
SW_TEST_CASE( SmartObjectTest, SlotHoldsOneClaimant )
{
    GameObjectManager     manager;
    SmartObjectComponent* pSmart  = Util::makeObject( manager, "Bench", float3{} );
    GameObject*           pFirst  = manager.createGameObject( hashed_string( "Anna" ) );
    GameObject*           pSecond = manager.createGameObject( hashed_string( "Ben" ) );
    SW_EXPECT_EQUAL( 3, SmartObjectComponentTestAccess::countFreeSlots( *pSmart ) );
    SW_EXPECT_TRUE( pSmart->claimSlot( *pFirst, 0 ) );
    SW_EXPECT_TRUE( pSmart->claimSlot( *pFirst, 0 ) );   // 멱등
    SW_EXPECT_FALSE( pSmart->claimSlot( *pSecond, 0 ) ); // 남의 자리
    SW_EXPECT_FALSE( pSmart->claimSlot( *pFirst, 1 ) );  // 이미 하나를 차지했다
    SW_EXPECT_FALSE( pSmart->claimSlot( *pSecond, 3 ) );
    SW_EXPECT_FALSE( pSmart->claimSlot( *pSecond, -1 ) );
    SW_EXPECT_EQUAL( 2, SmartObjectComponentTestAccess::countFreeSlots( *pSmart ) );
    SW_EXPECT_TRUE( pSmart->releaseSlot( *pFirst ) );
    SW_EXPECT_FALSE( pSmart->releaseSlot( *pFirst ) );
    SW_EXPECT_TRUE( pSmart->claimSlot( *pSecond, 0 ) );
}

/** @brief [SmartObjectTest] 빈 슬롯 차지는 요구한 태그를 모두 가진 빈 슬롯 가운데 앞의 것이고, 다 차면 비어 있다 */
SW_TEST_CASE( SmartObjectTest, FreeSlotSearchFollowsTags )
{
    GameObjectManager     manager;
    SmartObjectComponent* pSmart   = Util::makeObject( manager, "Bench", float3{} );
    GameObject*           pCrafter = manager.createGameObject( hashed_string( "Cora" ) );
    GameObject*           pFirst   = manager.createGameObject( hashed_string( "Anna" ) );
    GameObject*           pSecond  = manager.createGameObject( hashed_string( "Ben" ) );
    GameObject*           pThird   = manager.createGameObject( hashed_string( "Carl" ) );
    SW_EXPECT_EQUAL( 2, pSmart->claimFreeSlot( *pCrafter, Util::makeTags( "Activity.Craft" ) ).value() );
    SW_EXPECT_TRUE( pSmart->releaseSlot( *pCrafter ) );
    SW_EXPECT_EQUAL( 0, pSmart->claimFreeSlot( *pFirst, Util::makeTags( "Activity.Sit" ) ).value() );
    SW_EXPECT_EQUAL( 1, pSmart->claimFreeSlot( *pSecond, Util::makeTags( "Activity.Sit" ) ).value() );
    SW_EXPECT_FALSE( pSmart->claimFreeSlot( *pThird, Util::makeTags( "Activity.Sit" ) ).has_value() ); // 만드는 자리는 남았지만 태그가 다르다
    SW_EXPECT_EQUAL( 2, pSmart->claimFreeSlot( *pThird, TagContainer{} ).value() );
    SW_EXPECT_EQUAL( 1, pSmart->findSlotOf( *pSecond ).value() );
}

/** @brief [SmartObjectTest] 컴포넌트: 차지한 오브젝트가 사라지면 다음에 찾는 이가 그 자리를 얻고, 슬롯 자리는 오브젝트의 월드 자세를 따른다 */
SW_TEST_CASE( SmartObjectTest, DestroyedClaimantFreesItsSlot )
{
    GameObjectManager     manager;
    SmartObjectComponent* pSmart  = Util::makeObject( manager, "Bench", float3{ 10.0f, 0.0f, 0.0f } );
    GameObject*           pFirst  = manager.createGameObject( hashed_string( "Anna" ) );
    GameObject*           pSecond = manager.createGameObject( hashed_string( "Ben" ) );
    SW_EXPECT_EQUAL( 0, pSmart->claimFreeSlot( *pFirst, Util::makeTags( "Activity.Sit" ) ).value() );
    SW_EXPECT_EQUAL( 0, pSmart->claimFreeSlot( *pFirst, Util::makeTags( "Activity.Sit" ) ).value() ); // 이미 앉은 자리
    SW_EXPECT_EQUAL( 1, pSmart->claimFreeSlot( *pSecond, Util::makeTags( "Activity.Sit" ) ).value() );
    SW_EXPECT_EQUAL( 1, SmartObjectComponentTestAccess::countFreeSlots( *pSmart ) );

    float3  position{};
    float32 yaw = 0.0f;
    SW_REQUIRE_TRUE( pSmart->tryComputeSlotTransform( 1, position, yaw ) );
    SW_EXPECT_NEAR( 10.5f, position._x, 1.0e-4f );
    SW_EXPECT_FALSE( pSmart->tryComputeSlotTransform( 3, position, yaw ) );

    manager.destroyGameObject( pFirst );
    GameObject* pThird = manager.createGameObject( hashed_string( "Carl" ) );
    SW_EXPECT_EQUAL( 0, pSmart->claimFreeSlot( *pThird, Util::makeTags( "Activity.Sit" ) ).value() );
    SW_EXPECT_TRUE( pSmart->releaseSlot( *pSecond ) );
    SW_EXPECT_FALSE( pSmart->releaseSlot( *pSecond ) );
}

/**
 * @brief [SmartObjectTest] 예약 어댑터는 꺼진 스마트 오브젝트의 자리를 주지 않는다 — 되감기가 파괴를 맡은 오브젝트는 삭제 예정이 아닌 채 꺼져 있다. 다시 켜지면 준다
 * @details 결함: 삭제 예정만 걸러, 부서져 감춰진 벤치로 NPC 일과가 자리를 예약했다(`d5d299d12b1` 이 남긴 활성 검사 없는 곳).
 */
SW_TEST_CASE( SmartObjectTest, LocatorSkipsADeactivatedObject )
{
    Scene                           scene( "SmartObjectHidden" );
    SmartObjectComponent* const     pSmart = Util::makeObject( *scene.getObjectManager(), "Bench", float3{} );
    SmartObjectScheduleSlotProvider locator{ scene };
    ScheduleLocation                spot;
    uint32                          reservationID = 0;
    pSmart->getOwner().setActive( false );
    SW_EXPECT_FALSE( locator.reserve( Util::makeRequest( "anna", 600, 720, float3{} ), spot, reservationID ) );
    pSmart->getOwner().setActive( true );
    SW_EXPECT_TRUE( locator.reserve( Util::makeRequest( "anna", 600, 720, float3{} ), spot, reservationID ) );
}

/** @brief [SmartObjectTest] 예약 어댑터: 겹치는 시간 창은 다른 슬롯을, 겹치지 않으면 같은 슬롯을 주고, 같은 요청은 같은 예약이다(멱등). 슬롯이 모자라면 거절한다 */
SW_TEST_CASE( SmartObjectTest, LocatorReservesTimeWindows )
{
    Scene scene( "SmartObjectWindows" );
    (void)Util::makeObject( *scene.getObjectManager(), "Bench", float3{} );
    SmartObjectScheduleSlotProvider locator{ scene };

    ScheduleLocation firstSpot;
    ScheduleLocation secondSpot;
    uint32           firstID  = 0;
    uint32           secondID = 0;
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "anna", 600, 720, float3{ -4.0f, 0.0f, 0.0f } ), firstSpot, firstID ) );
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "ben", 660, 780, float3{ -4.0f, 0.0f, 0.0f } ), secondSpot, secondID ) );
    SW_EXPECT_TRUE( firstID != 0 && secondID != 0 && firstID != secondID );
    SW_EXPECT_NEAR( -0.5f, firstSpot._position._x, 1.0e-4f ); // 가장 가까운 자리
    SW_EXPECT_NEAR( 0.0f, secondSpot._position._x, 1.0e-4f ); // 왼쪽이 찼으니 그다음 가까운 자리(가운데 만드는 자리)

    ScheduleLocation again;
    uint32           againID = 0;
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "anna", 630, 700, float3{ 4.0f, 0.0f, 0.0f } ), again, againID ) );
    SW_EXPECT_EQUAL( firstID, againID ); // 같은 NPC · 종류 · 날의 겹치는 창

    ScheduleLocation laterSpot;
    uint32           laterID = 0;
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "carl", 720, 800, float3{ -4.0f, 0.0f, 0.0f } ), laterSpot, laterID ) );
    SW_EXPECT_NEAR( -0.5f, laterSpot._position._x, 1.0e-4f ); // anna 의 창이 끝난 뒤라 같은 자리

    uint32 thirdID = 0;
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "dora", 660, 700, float3{} ), laterSpot, thirdID ) );
    uint32 fourthID = 0;
    SW_EXPECT_FALSE( locator.reserve( Util::makeRequest( "eve", 660, 700, float3{} ), laterSpot, fourthID ) ); // 세 자리가 모두 찼다
    locator.release( thirdID );
    SW_EXPECT_TRUE( locator.reserve( Util::makeRequest( "eve", 660, 700, float3{} ), laterSpot, fourthID ) );
}

/** @brief [SmartObjectTest] 예약한 자리를 플레이어가 먼저 차지했으면 점유를 거절하고, 놓은 뒤에는 점유한다. 저장한 예약은 같은 자리로 돌아오고 사라진 오브젝트의 예약은 버린다 */
SW_TEST_CASE( SmartObjectTest, LocatorClaimsAndRestores )
{
    Scene scene( "SmartObjectReservation" );
    scene.setSourcePath( "game/maps/test/reservation.scene.xml" );
    GameObjectManager&         manager = *scene.getObjectManager();
    SmartObjectComponent*      pSmart  = Util::makeObject( manager, "Bench", float3{} );
    GameObject*                pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    GameObject*                pFirst  = manager.createGameObject( hashed_string( "anna" ) );
    SmartObjectScheduleSlotProvider locator{ scene };
    ScheduleLocation           spot;
    uint32           reservationID = 0;
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "anna", 600, 720, float3{ -4.0f, 0.0f, 0.0f } ), spot, reservationID ) );

    SW_EXPECT_TRUE( pSmart->claimSlot( *pPlayer, 0 ) );
    SW_EXPECT_FALSE( locator.claimReserved( reservationID, *pFirst ) );
    SW_EXPECT_TRUE( pSmart->releaseSlot( *pPlayer ) );
    SW_EXPECT_TRUE( locator.claimReserved( reservationID, *pFirst ) );
    SW_EXPECT_EQUAL( 0, pSmart->findSlotOf( *pFirst ).value() );
    SW_EXPECT_TRUE( locator.releaseClaim( reservationID, *pFirst ) );
    SW_EXPECT_FALSE( locator.releaseClaim( reservationID, *pFirst ) );
    SW_EXPECT_FALSE( locator.claimReserved( reservationID + 1, *pFirst ) ); // 모르는 예약

    vector<ScheduleReservationSaveState> listSaved;
    locator.fillState( listSaved );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSaved.size() );
    SW_EXPECT_EQUAL( scene.findFileID( pSmart->getOwner().getObjectID() ), listSaved[0]._object._fileID ); // 런타임 id 가 아니라 파일 id 다
    SmartObjectScheduleSlotProvider restored{ scene };
    restored.restoreState( listSaved );
    SW_EXPECT_EQUAL( size_t{ 1 }, SmartObjectScheduleSlotProviderTestAccess::getReservationCount( restored ) );
    ScheduleLocation restoredSpot;
    uint32           restoredID = 0;
    SW_REQUIRE_TRUE( restored.reserve( Util::makeRequest( "anna", 600, 720, float3{ 4.0f, 0.0f, 0.0f } ), restoredSpot, restoredID ) );
    SW_EXPECT_EQUAL( reservationID, restoredID );

    manager.destroyGameObject( &pSmart->getOwner() );
    SmartObjectScheduleSlotProvider orphaned{ scene };
    orphaned.restoreState( listSaved );
    SW_EXPECT_EQUAL( size_t{ 0 }, SmartObjectScheduleSlotProviderTestAccess::getReservationCount( orphaned ) );
}

/** @brief [SmartObjectTest] 다른 실행에서 런타임 id 가 달라져도 파일 id 로 같은 오브젝트의 예약이 돌아온다. 저장한 적 없는 씬의 예약은 오류를 남기고 저장하지 않는다 */
SW_TEST_CASE( SmartObjectTest, LocatorReservationSurvivesNewRuntimeIDs )
{
    Scene first( "SmartObjectFirstRun" );
    first.setSourcePath( "game/maps/test/reservation.scene.xml" );
    SmartObjectComponent*      pFirstBench = Util::makeObject( *first.getObjectManager(), "Bench", float3{} );
    SmartObjectScheduleSlotProvider locator{ first };
    ScheduleLocation           spot;
    uint32           reservationID = 0;
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "anna", 600, 720, float3{} ), spot, reservationID ) );
    vector<ScheduleReservationSaveState> listSaved;
    locator.fillState( listSaved );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSaved.size() );

    // 다른 실행 — 저장할 때의 런타임 id 는 다른 벤치가 받고, 예약한 벤치는 새 id 를 받는다.
    Scene second( "SmartObjectSecondRun" );
    second.setSourcePath( "game/maps/test/reservation.scene.xml" );
    GameObjectManager& manager = *second.getObjectManager();
    GameObject*        pOther  = manager.createGameObjectWithID( hashed_string( "Other" ), pFirstBench->getOwner().getObjectID() );
    pOther->addComponent<SceneComponent>()->setLocalPosition( float3{ 50.0f, 0.0f, 0.0f } );
    pOther->addComponent<SmartObjectComponent>()->setDefinition( Util::makeDefinition( "Bench" ) );
    SmartObjectComponent* pSecondBench = Util::makeObject( manager, "Bench", float3{ 10.0f, 0.0f, 0.0f } );
    second.rebindRestoredFileIDs( {
        SceneDocument::StateReference{ pSecondBench->getOwner().getObjectID(), listSaved[0]._object._fileID }
    } );

    SmartObjectScheduleSlotProvider restored{ second };
    restored.restoreState( listSaved );
    SW_REQUIRE_EQUAL( size_t{ 1 }, SmartObjectScheduleSlotProviderTestAccess::getReservationCount( restored ) );
    ScheduleLocation restoredSpot;
    uint32           restoredID = 0;
    SW_REQUIRE_TRUE( restored.reserve( Util::makeRequest( "anna", 600, 720, float3{} ), restoredSpot, restoredID ) );
    SW_EXPECT_EQUAL( reservationID, restoredID );
    SW_EXPECT_NEAR( spot._position._x + 10.0f, restoredSpot._position._x, 1.0e-4f );

    second.setSourcePath( "" );
    SW_EXPECT_LOG( "SmartObject.ReservationHasNoIdentity" );
    restored.fillState( listSaved );
    SW_EXPECT_TRUE( listSaved.empty() );
}

/**
 * @brief [SmartObjectTest] 결함: 예약을 런타임 오브젝트 id 로만 들어, 오브젝트가 내려가면(스트리밍 셀 · 데이터 레이어) 예약이 버려지고 세이브 복원도 내려간 오브젝트의 예약을 버렸다.
 *        열쇠를 파일 id 로 들어, 내려간 오브젝트의 예약이 남아 예약할 때의 자리로 답하고, 저장 · 복원을 지나며, 새 런타임 id 로 다시 오른 오브젝트가 같은 예약을 받는다
 * @details 내려감은 오브젝트를 지우고 그 파일 id 를 든 것으로 알리는 것으로(`Scene::recordHeldFileIDs` — 셀을 내릴 때와 같은 표시), 오름은 새 오브젝트에 그 파일 id 를 다시 붙이는 것으로 대신한다.
 *          변이: 열쇠를 런타임 id 로 되돌리면 내려간 뒤의 같은 요청이 거절된다(후보가 없다). 복원이 `ObjectNotLoaded` 를 버리면 복원한 쪽의 예약 수가 0 이다.
 */
SW_TEST_CASE( SmartObjectTest, ReservationOutlivesAnUnloadedObject )
{
    Scene scene( "SmartObjectUnloaded" );
    scene.setSourcePath( "game/maps/test/reservation.scene.xml" );
    GameObjectManager&              manager = *scene.getObjectManager();
    SmartObjectComponent*           pBench  = Util::makeObject( manager, "Bench", float3{ 10.0f, 0.0f, 0.0f } );
    GameObject*                     pFirst  = manager.createGameObject( hashed_string( "anna" ) );
    SmartObjectScheduleSlotProvider locator{ scene };
    ScheduleLocation                spot;
    uint32                          reservationID = 0;
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "anna", 600, 720, float3{} ), spot, reservationID ) );
    const uint64 fileID = scene.findFileID( pBench->getOwner().getObjectID() );
    SW_REQUIRE_TRUE( fileID != 0 ); // 예약한 오브젝트는 파일 id 를 받았다

    // 셀이 내려간다 — 오브젝트는 사라지고 그 파일 id 는 든 것으로 남는다.
    manager.destroyGameObject( &pBench->getOwner() );
    scene.recordHeldFileIDs( vector<uint64>{ fileID }, fileID );
    ScheduleLocation heldSpot;
    uint32           heldID = 0;
    SW_REQUIRE_TRUE( locator.reserve( Util::makeRequest( "anna", 600, 720, float3{} ), heldSpot, heldID ) );
    SW_EXPECT_EQUAL( reservationID, heldID );                            // 예약이 남았다
    SW_EXPECT_NEAR( spot._position._x, heldSpot._position._x, 1.0e-4f ); // 예약할 때의 자리로 답한다
    SW_EXPECT_FALSE( locator.claimReserved( reservationID, *pFirst ) );  // 오브젝트가 없는 동안은 점유하지 못한다

    vector<ScheduleReservationSaveState> listSaved;
    locator.fillState( listSaved );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSaved.size() );
    SW_EXPECT_EQUAL( fileID, listSaved[0]._object._fileID );
    SmartObjectScheduleSlotProvider restored{ scene };
    restored.restoreState( listSaved );
    SW_REQUIRE_EQUAL( size_t{ 1 }, SmartObjectScheduleSlotProviderTestAccess::getReservationCount( restored ) ); // 내려간 오브젝트의 예약을 버리지 않는다

    // 자리를 적지 않은 저장은 버린다 — 기본값(원점)으로 답하면 NPC 가 원점으로 간다.
    vector<ScheduleReservationSaveState> listNoPosition = listSaved;
    listNoPosition[0]._position.reset();
    SmartObjectScheduleSlotProvider withoutPosition{ scene };
    withoutPosition.restoreState( listNoPosition );
    SW_EXPECT_EQUAL( size_t{ 0 }, SmartObjectScheduleSlotProviderTestAccess::getReservationCount( withoutPosition ) );

    // 셀이 다시 오른다 — 같은 파일 id 의 새 오브젝트(새 런타임 id)다.
    SmartObjectComponent* pReloaded = Util::makeObject( manager, "Bench", float3{ 10.0f, 0.0f, 0.0f } );
    scene.rebindRestoredFileIDs( {
        SceneDocument::StateReference{ pReloaded->getOwner().getObjectID(), fileID }
    } );
    ScheduleLocation liveSpot;
    uint32           liveID = 0;
    SW_REQUIRE_TRUE( restored.reserve( Util::makeRequest( "anna", 600, 720, float3{} ), liveSpot, liveID ) );
    SW_EXPECT_EQUAL( reservationID, liveID );
    SW_EXPECT_TRUE( restored.claimReserved( reservationID, *pFirst ) );
    ScheduleLocation otherSpot;
    uint32           otherID = 0;
    SW_REQUIRE_TRUE( restored.reserve( Util::makeRequest( "ben", 600, 720, float3{} ), otherSpot, otherID ) );
    SW_EXPECT_TRUE( float3::getDistance( otherSpot._position, liveSpot._position ) > 0.1f ); // 같은 창의 다른 NPC 는 그 슬롯을 받지 못한다
}

SW_TEST_FILE_END()
