#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/World/Object/Component/ComponentTestAccess.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Base/Trigger/TriggerComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestTriggerComponent )

// TriggerComponentTest — 볼륨 바탕(한 번 · 거리로 들어오기, 안에 있는 동안 되풀이하지 않기, 판정 자리, 진입 동작, 재발동 대기)을 자동 저장 동작 볼륨으로 본다. 슬롯은 메모리 저장소다(nogpu. 컴포넌트 껐다 켜기만 실제 물리로 본다).

using namespace sw;

namespace
{
    /** @brief 자동 저장 관리자를 게임 범위에 걸고 볼륨과 걷는 오브젝트를 둔 씬입니다. */
    struct AutosaveVolumeFixture
    {
        MemoryLocalStoreBackend         _database;
        unique_ptr<LocalStoreSubsystem> _pStore;
        SaveBlockList                        _saveBlockList;
        AutosaveController              _autosave;
        SubsystemCollection             _scope;
        GameObjectManager               _manager;
        GameObject*                     _pWalker{ nullptr };
        SceneComponent*                 _pWalkerRoot{ nullptr };
        TriggerComponent*               _pVolume{ nullptr };

        AutosaveVolumeFixture()
            : _pStore{ make_unique<LocalStoreSubsystem>( make_unique<test::ImmediateLocalStore>( &_database, LocalSealContext{} ) ) }
        {
            AutosaveRules settings;
            settings._interval = Duration::zero();
            SW_REQUIRE_TRUE( _autosave.initialize( settings, *_pStore, _saveBlockList, SW_DELEGATE_LAMBDA( AutosaveController::SaveDelegate, []( vector<uint8>& outBytes, float64& outPlayTime )
            {
                outBytes.push_back( 1 );
                outPlayTime = 0.0;
                return true;
            } ),
                                                   SW_DELEGATE_LAMBDA( AutosaveController::LoadDelegate, []( const string& slot, const AutosaveController::RestoreCompletedFunction& onCompleted )
            {
                (void)slot;
                onCompleted( true );
                return true;
            } ) ) );
            _autosave.update( GameSeconds{} ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
            _pStore->update();
            SW_REQUIRE_TRUE( _scope.registerBorrowed( &_autosave ) );

            GameObject* pVolumeObject = _manager.createGameObject( hashed_string( "Volume" ) );
            (void)pVolumeObject->addComponent<SceneComponent>();
            _pVolume = pVolumeObject->addComponent<TriggerComponent>();
            SW_REQUIRE_TRUE( _pVolume->setEnterActions( "save.autosave(Checkpoint, gate)" ) );
            _pWalker     = _manager.createGameObject( hashed_string( "Walker" ) );
            _pWalkerRoot = _pWalker->addComponent<SceneComponent>();
            _pWalkerRoot->setWorldPosition( float3{ 100.0f, 0.0f, 0.0f } );
            _manager.beginPlay();
        }

        void moveWalkerAndTick( float32 x )
        {
            _pWalkerRoot->setWorldPosition( float3{ x, 0.0f, 0.0f } );
            _manager.update( GameSeconds{ 1.0f / 60.0f } );
        }
    };
} // namespace

/** @brief [TriggerComponentTest] 한 번만 하는 볼륨은 두 번째 활성자를 거절하고, 관리자에 체크포인트 이름을 넘긴다 */
SW_TEST_CASE( TriggerComponentTest, OnceFiresOnlyTheFirstTime )
{
    AutosaveVolumeFixture     fixture;
    game::ScopedGameScope scopedScope( fixture._scope );
    SW_EXPECT_FALSE( fixture._pVolume->activate( nullptr ) );
    SW_EXPECT_TRUE( fixture._pVolume->activate( fixture._pWalker ) );
    SW_EXPECT_FALSE( fixture._pVolume->activate( fixture._pWalker ) );
    SW_EXPECT_TRUE( fixture._pVolume->hasFired() );
    SW_EXPECT_TRUE( fixture._autosave.getLastCheckpointID() == hashed_string( "gate" ) );
}

/** @brief [TriggerComponentTest] 일을 못 하면(관리자가 없는 게임) 발동한 것으로 치지 않는다 */
SW_TEST_CASE( TriggerComponentTest, RefusedJobDoesNotCountAsFired )
{
    AutosaveVolumeFixture   fixture;
    SubsystemCollection emptyScope;
    {
        game::ScopedGameScope scopedScope( emptyScope );
        SW_EXPECT_FALSE( fixture._pVolume->activate( fixture._pWalker ) );
        SW_EXPECT_FALSE( fixture._pVolume->hasFired() );
    }
    game::ScopedGameScope scopedScope( fixture._scope );
    SW_EXPECT_TRUE( fixture._pVolume->activate( fixture._pWalker ) );
}

/** @brief [TriggerComponentTest] 물리 몸이 없는 활성자는 거리로 들어오고, 반지름이 0 이면 재지 않는다(틱도 없다) */
SW_TEST_CASE( TriggerComponentTest, ProximityFiresWhenTheActivatorEnters )
{
    AutosaveVolumeFixture     fixture;
    game::ScopedGameScope scopedScope( fixture._scope );
    SW_EXPECT_FALSE( ComponentTestAccess::hasTickJobs( *fixture._pVolume ) ); // 겹침만 받는 볼륨은 틱하지 않는다
    fixture.moveWalkerAndTick( 1.0f );                  // 반지름을 정하기 전이라 재지 않는다
    SW_EXPECT_FALSE( fixture._pVolume->hasFired() );

    SW_REQUIRE_TRUE( PropertyTestUtil::write( *fixture._pVolume, "_activator", fixture._pWalker->getHandle() ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::writeAndNotify( *fixture._pVolume, "_radius", 2.0f ) );
    SW_EXPECT_TRUE( ComponentTestAccess::hasTickJobs( *fixture._pVolume ) );
    fixture.moveWalkerAndTick( 50.0f );
    SW_EXPECT_FALSE( fixture._pVolume->hasFired() );
    fixture.moveWalkerAndTick( 1.5f );
    SW_EXPECT_TRUE( fixture._pVolume->hasFired() );
    SW_EXPECT_TRUE( fixture._autosave.getLastCheckpointID() == hashed_string( "gate" ) );
}

/** @brief [TriggerComponentTest] 자동 저장 동작은 서버 판정이다(동작이 스스로 거른다) — 클라이언트 넷 월드는 진입을 받아도 저장을 부르지 않고(발동 아님), 서버 넷 월드는 부른다 */
SW_TEST_CASE( TriggerComponentTest, AutosaveJudgesOnlyOnTheServer )
{
    AutosaveVolumeFixture     fixture;
    game::ScopedGameScope scopedScope( fixture._scope );
    {
        SceneNetLinkTestBinding client( fixture._manager, NetPeerRole::Client );
        SW_EXPECT_FALSE( fixture._pVolume->activate( fixture._pWalker ) );
        SW_REQUIRE_TRUE( PropertyTestUtil::write( *fixture._pVolume, "_activator", fixture._pWalker->getHandle() ) );
        SW_REQUIRE_TRUE( PropertyTestUtil::writeAndNotify( *fixture._pVolume, "_radius", 2.0f ) );
        fixture.moveWalkerAndTick( 1.0f ); // 거리로 들어와도 같다
        SW_EXPECT_FALSE( fixture._pVolume->hasFired() );
        SW_EXPECT_FALSE( fixture._autosave.getLastCheckpointID() == hashed_string( "gate" ) );
    }
    SceneNetLinkTestBinding server( fixture._manager, NetPeerRole::Server );
    SW_EXPECT_TRUE( fixture._pVolume->activate( fixture._pWalker ) );
    SW_EXPECT_TRUE( fixture._autosave.getLastCheckpointID() == hashed_string( "gate" ) );
}

/** @brief [TriggerComponentTest] 읽히지 않는 진입 동작 글은 오류를 남기고, 고칠 때까지 볼륨이 일하지 않는다(맞은 동작만으로 돌지 않는다) */
SW_TEST_CASE( TriggerComponentTest, BrokenEnterActionsDoNothing )
{
    SW_EXPECT_LOG( "GameAction.Invalid" );
    AutosaveVolumeFixture     fixture;
    game::ScopedGameScope scopedScope( fixture._scope );
    SW_EXPECT_FALSE( fixture._pVolume->setEnterActions( "save.autosave(Checkpoint, gate); no.such.action" ) );
    SW_EXPECT_FALSE( fixture._pVolume->activate( fixture._pWalker ) );
    SW_EXPECT_FALSE( fixture._pVolume->hasFired() );
    SW_EXPECT_TRUE( fixture._pVolume->setEnterActions( "save.autosave(Checkpoint, gate)" ) );
    SW_EXPECT_TRUE( fixture._pVolume->activate( fixture._pWalker ) );
}

/** @brief [TriggerComponentTest] 한 번만 하지 않는 볼륨은 재발동 대기(`_cooldown`) 동안 다시 들어와도 일하지 않고, 대기가 지나면 다시 한다 */
SW_TEST_CASE( TriggerComponentTest, CooldownDelaysTheNextFire )
{
    AutosaveVolumeFixture     fixture;
    game::ScopedGameScope scopedScope( fixture._scope );
    TriggerComponentTestAccess::setOnce( *fixture._pVolume, false );
    SW_REQUIRE_TRUE( PropertyTestUtil::writeAndNotify( *fixture._pVolume, "_cooldown", Duration::fromMilliseconds( 500 ) ) );
    SW_EXPECT_TRUE( ComponentTestAccess::hasTickJobs( *fixture._pVolume ) );
    SW_EXPECT_TRUE( fixture._pVolume->activate( fixture._pWalker ) );
    SW_EXPECT_FALSE( fixture._pVolume->activate( fixture._pWalker ) );
    for ( uint32 frame = 0; frame < 40; ++frame )
    {
        fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( fixture._pVolume->activate( fixture._pWalker ) );
    SW_EXPECT_EQUAL( 2, fixture._pVolume->getFireCount() );
}

/** @brief [TriggerComponentTest] 콜라이더는 두고 볼륨 컴포넌트만 껐다 켜면 안에 있던 몸이 들어온 것이 된다. 나타남을 받지 않는 볼륨은 세지 않는다 */
SW_TEST_CASE( TriggerComponentTest, ReenabledComponentReentersTheBodiesInside )
{
    GameObjectManager         manager;
    RigidBodyComponent* const pVolumeBody = test::PhysicsTestBodies::addBox( manager, "Volume", float3{}, float3{ 2.0f, 2.0f, 2.0f }, PhysicsBodyType::Static );
    RigidBodyComponent* const pWalkerBody = test::PhysicsTestBodies::addBox( manager, "Walker", float3{}, float3{ 0.25f, 0.25f, 0.25f }, PhysicsBodyType::Dynamic );
    SW_REQUIRE_NOT_NULL( pVolumeBody );
    SW_REQUIRE_NOT_NULL( pWalkerBody );
    pVolumeBody->setTrigger( true );
    pVolumeBody->setLayer( hashed_string( "Trigger" ) );
    pWalkerBody->setGravityFactor( 0.0f );
    TriggerComponent* const pVolume = pVolumeBody->getOwner().addComponent<TriggerComponent>();
    TriggerComponentTestAccess::setOnce( *pVolume, false );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager, 3 );
    SW_EXPECT_EQUAL( 1, pVolume->getFireCount() );

    pVolume->setActive( false );
    test::PhysicsTestBodies::runFrames( manager, 3 );
    SW_EXPECT_EQUAL( 1, pVolume->getFireCount() );
    pVolume->setActive( true );
    test::PhysicsTestBodies::runFrames( manager, 3 );
    SW_EXPECT_EQUAL( 2, pVolume->getFireCount() );

    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pVolume, "_bIgnoreSpawnInside", "true" ) );
    pVolume->setActive( false );
    pVolume->setActive( true );
    test::PhysicsTestBodies::runFrames( manager, 3 );
    SW_EXPECT_EQUAL( 2, pVolume->getFireCount() );
}

SW_TEST_FILE_END()
