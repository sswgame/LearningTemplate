// ShooterStateRestoreTest — 난입 · 설치물처럼 틱을 넘겨 읽는 슈터 상태가 세이브 저장 → 읽기를 왕복한다.
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Game/Samples/Hub/Shooter3D/ShooterDeployComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterInvasionComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestShooterStateRestore )

using namespace sw;

namespace
{
    /** @struct ShooterDeployComponentTestAccess @brief `ShooterDeployComponent` 의 비공개 값을 테스트에 엽니다. */
    struct ShooterDeployComponentTestAccess
    {
        static constexpr const utf8* kMineUsedField = "_mineUsed";
        static constexpr const utf8* kMineCapacityField = "_mineCapacity";
        static constexpr const utf8* kTripwireUsedField = "_tripwireUsed";
        static constexpr const utf8* kTripwireCapacityField = "_tripwireCapacity";

        static int32 getMineCount( const ShooterDeployComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kMineCapacityField ) - test::ReflectedFieldRead::read<int32>( self, kMineUsedField ); }
        static int32 getTripwireCount( const ShooterDeployComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kTripwireCapacityField ) - test::ReflectedFieldRead::read<int32>( self, kTripwireUsedField ); }
    };

    struct ShooterStateRestoreTestUtil
    {
        /** @brief @p pSource 를 세이브 바이트로 쓰고 빈 오브젝트에 읽어 돌려줍니다(게임 세이브 복원과 같은 길). 실패하면 nullptr 입니다. */
        static GameObject* restoreCopy( GameObjectManager& manager, const GameObject* pSource )
        {
            vector<uint8> bytes;
            if ( ObjectStateSerializer::save( pSource, bytes, ObjectSaveParams{ SerializePurpose::SaveGame } ) == false )
                return nullptr;
            GameObject* const pTarget = manager.createGameObject( hashed_string( "Restored" ) );
            const size_t      read    = ObjectStateSerializer::load( pTarget, bytes.data(), bytes.size(), ObjectLoadContext{ SerializePurpose::SaveGame } );
            return read != 0 ? pTarget : nullptr;
        }
    };
    using Util = ShooterStateRestoreTestUtil;
} // namespace

/** @brief [ShooterStateRestoreTest] 난입의 단계 · 경과 · 장전, 저격수 번호, 판 시작 처치 수, 쏜 수가 저장을 왕복한다 */
SW_TEST_CASE( ShooterStateRestoreTest, InvasionSurvivesSaveAndLoad )
{
    GameObjectManager               manager;
    GameObject* const               pObject   = manager.createGameObject( hashed_string( "Invasion" ) );
    ShooterInvasionComponent* const pInvasion = pObject->addComponent<ShooterInvasionComponent>();
    SW_REQUIRE_NOT_NULL( pInvasion );
    ShooterInvasion& invasion = test::ReflectedFieldRead::edit<ShooterInvasion>( *pInvasion, "_invasion" );
    invasion._state           = ShooterInvasionState::Active;
    invasion._elapsed         = 0.75f;
    invasion._reload          = 1.5f;
    test::ReflectedFieldRead::write<uint32>( *pInvasion, "_invaderNetID", 9 );
    test::ReflectedFieldRead::write<uint32>( *pInvasion, "_baseKillCount", 4 );
    test::ReflectedFieldRead::write<int32>( *pInvasion, "_shotCount", 2 );

    GameObject* const pRestored = Util::restoreCopy( manager, pObject );
    SW_REQUIRE_NOT_NULL( pRestored );
    const ShooterInvasionComponent* const pLoaded = pRestored->getComponent<ShooterInvasionComponent>();
    SW_REQUIRE_NOT_NULL( pLoaded );
    const ShooterInvasion& loaded = test::ReflectedFieldRead::readReference<ShooterInvasion>( *pLoaded, "_invasion" );
    SW_EXPECT_TRUE( loaded._state == ShooterInvasionState::Active );
    SW_EXPECT_NEAR( 0.75f, loaded._elapsed, 1.0e-6f );
    SW_EXPECT_NEAR( 1.5f, loaded._reload, 1.0e-6f );
    SW_EXPECT_EQUAL( 9u, test::ReflectedFieldRead::read<uint32>( *pLoaded, "_invaderNetID" ) );
    SW_EXPECT_EQUAL( 4u, test::ReflectedFieldRead::read<uint32>( *pLoaded, "_baseKillCount" ) );
    SW_EXPECT_EQUAL( 2, test::ReflectedFieldRead::read<int32>( *pLoaded, "_shotCount" ) );
}

/** @brief [ShooterStateRestoreTest] 쓴 설치물 수 · 놓은 설치물 · 든 시체 번호가 저장을 왕복한다 */
SW_TEST_CASE( ShooterStateRestoreTest, PlacementsSurviveSaveAndLoad )
{
    GameObjectManager             manager;
    GameObject* const             pObject = manager.createGameObject( hashed_string( "Player" ) );
    ShooterDeployComponent* const pDeploy = pObject->addComponent<ShooterDeployComponent>();
    GameObject* const             pMine   = manager.createGameObject( hashed_string( "Mine" ) );
    SW_REQUIRE_NOT_NULL( pDeploy );
    const int32 mineCapacity     = ShooterDeployComponentTestAccess::getMineCount( *pDeploy );
    const int32 tripwireCapacity = ShooterDeployComponentTestAccess::getTripwireCount( *pDeploy );
    test::ReflectedFieldRead::write<int32>( *pDeploy, "_mineUsed", 1 );
    test::ReflectedFieldRead::write<int32>( *pDeploy, "_tripwireUsed", 2 );
    test::ReflectedFieldRead::write<uint32>( *pDeploy, "_carriedNetID", 5 );
    ShooterPlacement placement;
    placement._object      = pMine->getHandle();
    placement._corpseNetID = 7;
    test::ReflectedFieldRead::edit<vector<ShooterPlacement>>( *pDeploy, "_listPlacement" ).push_back( placement );

    GameObject* const pRestored = Util::restoreCopy( manager, pObject );
    SW_REQUIRE_NOT_NULL( pRestored );
    const ShooterDeployComponent* const pLoaded = pRestored->getComponent<ShooterDeployComponent>();
    SW_REQUIRE_NOT_NULL( pLoaded );
    SW_EXPECT_EQUAL( mineCapacity - 1, ShooterDeployComponentTestAccess::getMineCount( *pLoaded ) );
    SW_EXPECT_EQUAL( tripwireCapacity - 2, ShooterDeployComponentTestAccess::getTripwireCount( *pLoaded ) );
    SW_EXPECT_TRUE( pLoaded->isCarryingBody() );
    const vector<ShooterPlacement>& listLoaded = test::ReflectedFieldRead::readReference<vector<ShooterPlacement>>( *pLoaded, "_listPlacement" );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLoaded.size() );
    SW_EXPECT_TRUE( manager.resolveGameObject( listLoaded[0]._object ) == pMine );
    SW_EXPECT_EQUAL( 7u, listLoaded[0]._corpseNetID );
}

SW_TEST_FILE_END()
