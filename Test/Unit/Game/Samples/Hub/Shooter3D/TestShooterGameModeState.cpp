// ShooterGameModeStateTest — 감독 상태에 실은 판 보기: 규칙이 틱 뒤에 적고 다음 틱(AI 감각 · 적의 틱)이 읽는 보기는 복원하면 저장할 때의 값이다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBlockerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Samples/Hub/Shooter3D/ShooterServerTestWorld.h"

SW_TEST_FILE_BEGIN( TestShooterGameModeState )

using namespace sw;

/**
 * @brief [ShooterGameModeStateTest] 복원한 플레이어 보기는 저장할 때의 발 자리다. 복원 뒤 지금 자리로 다시 만들면 첫 틱의 AI 가 기록보다 한 프레임 앞선 자리를 읽는다
 * @details 리플레이 키 복원 뒤 적 AI 블랙보드(`PlayerFeet` · `PlayerDistance`)가 기록과 갈리던 자리다. 보기의 오브젝트는 이 판의 플레이어로 다시 짝짓는다.
 */
SW_TEST_CASE( ShooterGameModeStateTest, RestoredPlayerViewIsTheWrittenOne )
{
    SW_EXPECT_LOG( "ShooterPlayer.NoWeaponCatalogGameService" ); // 무기 표 · 효과 프리팹이 없다(에셋 없는 테스트)
    SW_EXPECT_LOG( "PrefabPool.PrefabPoolCannotSpawn" );
    ShooterServerTestWorld world{ ShooterServerTestWorld::WeaponTable::Absent };
    game::ScopedGameScope  scopedScope( world._scope );
    world._manager.beginPlay();
    world.advance();
    GameObject* const               pGameModeObject = world._manager.findGameObjectByName( hashed_string( "GameMode" ) );
    ShooterGameModeComponent* const pGameMode       = pGameModeObject != nullptr ? pGameModeObject->getComponent<ShooterGameModeComponent>() : nullptr;
    ShooterBodyMovementComponent*   pBody           = world._pPlayer->getComponent<ShooterBodyMovementComponent>();
    SW_REQUIRE_TRUE( pGameMode != nullptr && pBody != nullptr );
    const AbsolutePosition   from( float3( 0.0f, 0.0f, 0.0f ) );
    const ShooterPlayerView* pWritten = pGameMode->findNearestPlayer( from );
    SW_REQUIRE_NOT_NULL( pWritten );
    const float3 writtenFeet = pWritten->_feet._value;
    Archive      state;
    pGameMode->writeState( state );
    vector<uint8> bytes;
    state.writeData( bytes );

    // 몸을 옮기고 규칙 틱을 돌려 보기가 새 자리가 되게 한다 — 복원이 이것을 저장할 때의 보기로 되돌려야 한다.
    const AbsolutePosition moved( writtenFeet + float3( 3.0f, 0.0f, 0.0f ) );
    pBody->teleport( moved );
    world.advanceFrame();
    SW_REQUIRE_FALSE( pGameMode->findNearestPlayer( from )->_feet._value == writtenFeet );

    sw::ComponentStateCodec::restoreComponent( *pGameMode, std::move( bytes ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pGameMode->getPlayerViews().size() );
    const ShooterPlayerView& restored = pGameMode->getPlayerViews()[0];
    SW_EXPECT_TRUE( restored._feet._value == writtenFeet );
    SW_EXPECT_TRUE( restored._bAlive == SW_TRUE );
    SW_EXPECT_TRUE( restored._object == world._pPlayer->getHandle() );
}

/** @brief [ShooterGameModeStateTest] 판을 다시 열면 지난 판이 결과로 정해 둔 처치 수를 버린다 — 남으면 다시 연 판의 결과가 지난 처치 수를 낸다 */
SW_TEST_CASE( ShooterGameModeStateTest, RestartForgetsTheResultKillCount )
{
    SW_EXPECT_LOG( "ShooterPlayer.NoWeaponCatalogGameService" ); // 무기 표 · 효과 프리팹이 없다(에셋 없는 테스트)
    SW_EXPECT_LOG( "PrefabPool.PrefabPoolCannotSpawn" );
    ShooterServerTestWorld world{ ShooterServerTestWorld::WeaponTable::Absent };
    game::ScopedGameScope  scopedScope( world._scope );
    world._manager.beginPlay();
    GameObject* const               pGameModeObject = world._manager.findGameObjectByName( hashed_string( "GameMode" ) );
    ShooterGameModeComponent* const pGameMode       = pGameModeObject != nullptr ? pGameModeObject->getComponent<ShooterGameModeComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pGameMode );
    pGameMode->setResultKillCount( 7 );
    world._manager.endPlay();
    world._manager.beginPlay();
    vector<MinigameResultValue> listValue;
    pGameMode->collectExtraResult( listValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listValue.size() );
    SW_EXPECT_EQUAL( int64{ 0 }, listValue[0]._amount );
}

/** @brief [ShooterGameModeStateTest] 한 프레임에 막는 소품 하나가 꺼지고 하나가 켜져 수가 같아도 감독은 상자를 다시 모은다 */
SW_TEST_CASE( ShooterGameModeStateTest, SwappedBlockersAreCollectedAgain )
{
    SW_EXPECT_LOG( "ShooterPlayer.NoWeaponCatalogGameService" ); // 무기 표 · 효과 프리팹이 없다(에셋 없는 테스트)
    SW_EXPECT_LOG( "PrefabPool.PrefabPoolCannotSpawn" );
    ShooterServerTestWorld world{ ShooterServerTestWorld::WeaponTable::Absent };
    game::ScopedGameScope  scopedScope( world._scope );
    const auto             addBlocker = [&world]( const utf8* pName, float32 x )
    {
        GameObject* const pObject = world._manager.createGameObject( hashed_string( pName ) );
        pObject->addComponent<SceneComponent>()->setWorldPosition( float3{ x, 0.5f, 40.0f } ); // 플레이어가 서는 곳에서 멀다
        (void)pObject->addComponent<ShooterBlockerComponent>();
        return pObject;
    };
    GameObject* const pLeaving   = addBlocker( "Leaving", -10.0f );
    GameObject* const pReturning = addBlocker( "Returning", 10.0f );
    pReturning->setActive( false );
    world._manager.beginPlay();
    world.advance();
    GameObject* const               pGameModeObject = world._manager.findGameObjectByName( hashed_string( "GameMode" ) );
    ShooterGameModeComponent* const pGameMode       = pGameModeObject != nullptr ? pGameModeObject->getComponent<ShooterGameModeComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pGameMode->getBoxes().size() );
    SW_REQUIRE_TRUE( pGameMode->getBoxes()[0]._ownerID == pLeaving->getObjectID() );

    pLeaving->setActive( false );
    pReturning->setActive( true );
    world.advanceFrame();
    SW_REQUIRE_EQUAL( size_t{ 1 }, pGameMode->getBoxes().size() );
    SW_EXPECT_TRUE( pGameMode->getBoxes()[0]._ownerID == pReturning->getObjectID() );
}

SW_TEST_FILE_END()
