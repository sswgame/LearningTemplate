// ShooterGameModeStateTest — 감독 상태에 실은 판 보기: 규칙이 틱 뒤에 적고 다음 틱(AI 감각 · 적의 틱)이 읽는 보기는 복원하면 저장할 때의 값이다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"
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

SW_TEST_FILE_END()
