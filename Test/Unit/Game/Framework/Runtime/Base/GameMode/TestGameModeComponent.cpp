// GameModeTest — 디렉터(`GameModeComponent`)가 판을 열 때 상태 칸(`PROPERTY( RuntimeState )`)을 기본값으로 되돌리고, 복원 바이트는 그 뒤에 적용한다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"

#include "Framework/TestCaseRegistration.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/GameModeTestComponent.h"

SW_TEST_FILE_BEGIN( TestGameModeComponent )

using namespace sw;

/**
 * @brief [GameModeTest] 상태 바이트로 오는 컴포넌트(디렉터와 그 파생)의 상태 칸을 모두 `StateIO::reflected` 가 싣는다
 * @details 디렉터는 컴포넌트인데 상태 칸을 상태 바이트(`reflectedAs`)에도 싣는다. 그래서 오브젝트 상태가 나르는 핸들 칸도 여기서는 저장하는 순간 멈춘다.
 *          고르는 기준은 형식 정보의 표시(`Component::kStateBytesRoot` → `TypeDescFlag::kStateBytesRoot`)다. 컴포넌트가 아닌 형식은
 *          StateIOReflectedTest.EveryRuntimeStateFieldIsCarried 가 본다.
 */
SW_TEST_CASE( GameModeTest, EveryRuntimeStateFieldIsCarried )
{
    const TypeRegistry& registry  = engine::getSubsystem<TypeRegistry>();
    const TypeInfo*     pGameMode = registry.findType( typeFqn<GameModeComponent>() );
    const TypeInfo*     pDerived  = registry.findType( typeFqn<GameModeTestComponent>() );
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_NOT_NULL( pDerived );
    // 표시가 형식 정보까지 실리고 파생이 물려받아야 아래 걷기가 디렉터를 고른다
    SW_EXPECT_TRUE( pGameMode->hasFlag( TypeDescFlag::kStateBytesRoot ) );
    SW_EXPECT_TRUE( pDerived->hasFlag( TypeDescFlag::kStateBytesRoot ) );
    ValidationContext context;
    registry.forEachType( [&]( const TypeInfo& type )
    {
        if ( type.hasFlag( TypeDescFlag::kStateBytesRoot ) )
            StateIO::validateStateLayout( type, context );
    } );
    for ( const ValidationIssue& issue : context.getIssues() )
    {
        SW_EXPECT_TRUE_MSG( false, issue._message.c_str() );
    }
    SW_EXPECT_EQUAL( size_t{ 0 }, context.getIssues().size() );
}

/** @brief [GameModeTest] 두 번 열면 앞 판의 값이 남지 않는다 — 더하기만 하는 칸도, 조건이 맞을 때만 적는 칸(수 · 비트필드 · 목록)도 */
SW_TEST_CASE( GameModeTest, ReopenedGameStartsFromTheDefaultState )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 1, pGameMode->_roundCount );
    SW_EXPECT_EQUAL( 1, pGameMode->_winner );
    SW_EXPECT_EQUAL( size_t{ 1 }, pGameMode->_listScore.size() );
    SW_EXPECT_TRUE( pGameMode->_bBonus == SW_TRUE );
    manager.endPlay();

    pGameMode->_bWins = SW_FALSE;
    manager.beginPlay();
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 1, pGameMode->_roundCount );
    SW_EXPECT_EQUAL( -1, pGameMode->_winner );
    SW_EXPECT_TRUE( pGameMode->_listScore.empty() );
    SW_EXPECT_TRUE( pGameMode->_bBonus == SW_FALSE );
    SW_EXPECT_TRUE( pGameMode->_bWins == SW_FALSE ); // 같은 바이트의 상태 아닌 비트는 그대로다
    manager.endPlay();
}

/** @brief [GameModeTest] 시작 전에 받은 복원 바이트는 되돌림 뒤에 적용된다 — 저장한 판의 값이 이긴다 */
SW_TEST_CASE( GameModeTest, RestoredStateIsAppliedAfterTheReset )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    Archive unopened;
    pGameMode->writeState( unopened );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( unopened.getSize() ) ); // 열리지 않은 판(편집 중인 씬)에는 실을 상태가 없다
    manager.beginPlay();
    pGameMode->_roundCount = 7;
    pGameMode->_winner     = 3;
    Archive saved;
    pGameMode->writeState( saved );
    manager.endPlay();
    vector<uint8> bytes;
    saved.writeData( bytes );
    sw::ComponentStateCodec::restoreComponent( *pGameMode, std::move( bytes ) );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 7, pGameMode->_roundCount );
    SW_EXPECT_EQUAL( 3, pGameMode->_winner );
    manager.endPlay();
}

/** @brief [GameModeTest] 멤버에 바로 읽다 거절한 상태는 베이스가 읽기 전 값으로 되돌린다 — 상태 칸도 손 본문도(디렉터마다 사본을 두지 않는다) */
SW_TEST_CASE( GameModeTest, RefusedStateLeavesTheGameAsItWas )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    pGameMode->_roundCount = 9;
    pGameMode->_handValue  = -1;
    Archive saved;
    pGameMode->writeState( saved );
    vector<uint8> bytes;
    saved.writeData( bytes );
    pGameMode->_roundCount = 2;
    pGameMode->_handValue  = 5;
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    sw::ComponentStateCodec::restoreComponent( *pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1u, pGameMode->_refusedCount );
    SW_EXPECT_EQUAL( 2, pGameMode->_roundCount );
    SW_EXPECT_EQUAL( 5, pGameMode->_handValue );
    manager.endPlay();
}

/** @brief [GameModeTest] 복원 뒤 다시 세우기(`onStateRestored`)가 실린 칸을 덮으면 오류다. 키 복원 뒤 다음 틱이 기록과 갈리는 모양이다 */
SW_TEST_CASE( GameModeTest, RestoreHookThatOverwritesCarriedStateIsAnError )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    pGameMode->_roundCount = 7;
    Archive saved;
    pGameMode->writeState( saved );
    vector<uint8> keptBytes;
    saved.writeData( keptBytes );
    vector<uint8> resetBytes = keptBytes;

    sw::ComponentStateCodec::restoreComponent( *pGameMode, std::move( keptBytes ) ); // 덮지 않는 다시 세우기는 조용하다
    SW_EXPECT_EQUAL( 1u, pGameMode->_restoredCount );
    SW_EXPECT_EQUAL( 7, pGameMode->_roundCount );

    SW_EXPECT_LOG( "GameMode.StateRestoreOverwroteState" );
    pGameMode->_bResetOnRestore = SW_TRUE;
    sw::ComponentStateCodec::restoreComponent( *pGameMode, std::move( resetBytes ) );
    SW_EXPECT_EQUAL( 2u, pGameMode->_restoredCount );
    manager.endPlay();
}

/** @brief [GameModeTest] 플레이어 상태 오브젝트를 가리키지 않은 디렉터는 찾을 때 오류다 — 디렉터 오브젝트의 것으로 대신하지 않는다 */
SW_TEST_CASE( GameModeTest, MissingPlayerStateIsAnError )
{
    SW_EXPECT_LOG( "GameMode.PlayerStateMissing" );
    GameObjectManager            manager;
    const GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_NULL( pGameMode->findPlayerState() );
    SW_EXPECT_NULL( pGameMode->requirePlayerStateForTest() );
}

/**
 * @brief [GameModeTest] 받은 카탈로그가 다시 읽히면 상태를 왕복시켜 규칙 객체를 새 판에 묶는다 — 판은 새로 열지 않고(라운드 · 우승자 그대로) 앞 판의 날 포인터도 끊기지 않는다
 * @details 새 판이 지금 판에 맞지 않으면(빌린 항목이 없다) 복원 실패로 알리고 앞 판에 묶인 채로 돈다. 디렉터의 참조(뷰가 읽는 것)는 늘 규칙 객체가 묶인 판이다 — 다시 읽힌 뒤 묶기 전에도, 묶지 못한 뒤에도.
 */
SW_TEST_CASE( GameModeTest, ReloadedCatalogRebindsTheRunningGame )
{
    const test::ScopedScratchDomain domain;
    const string                    id         = test::ScopedScratchDomain::makeID( "reload.views.xml" ).str();
    const auto                      writeViews = [&domain]( string_view xml )
    { return FileUtil::writeFile( domain.makeDiskPath( "reload.views.xml" ), xml ).has_value(); };
    SW_REQUIRE_TRUE( writeViews( R"(<RuleViewCatalog><View id="marine" mesh="game/x/a.mesh" width="3"/></RuleViewCatalog>)" ) );

    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    pGameMode->_viewPath = id;
    manager.beginPlay();
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    const RuleViewCatalog* const pFirst     = pGameMode->_pBound;
    const RuleViewDef* const     pFirstView = pGameMode->_pView;
    SW_REQUIRE_NOT_NULL( pFirstView );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 0u, pGameMode->_restoredCount );

    SW_REQUIRE_TRUE( writeViews( R"(<RuleViewCatalog><View id="marine" mesh="game/x/a.mesh" width="5"/></RuleViewCatalog>)" ) );
    SW_REQUIRE_TRUE( SharedAssetCache<RuleViewCatalog>::reloadShared( id ) );
    SW_EXPECT_TRUE( pGameMode->_pViews.get() == pFirst ); // 다시 읽혔지만 아직 묶지 않았다
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pGameMode->_restoredCount );
    SW_EXPECT_TRUE( pGameMode->_pBound != pFirst );
    SW_EXPECT_TRUE( pGameMode->_pViews.get() == pGameMode->_pBound );
    const shared_ptr<const RuleViewCatalog> pSecond = pGameMode->_pViews.snapshot();
    SW_REQUIRE_NOT_NULL( pGameMode->_pView );
    SW_EXPECT_NEAR( 5.0f, pGameMode->_pView->_width, 1.0e-5f );
    SW_EXPECT_NEAR( 3.0f, pFirstView->_width, 1.0e-5f ); // 앞 판은 다음 판을 열 때까지 산다
    SW_EXPECT_EQUAL( 1, pGameMode->_roundCount );
    SW_EXPECT_EQUAL( 1, pGameMode->_winner );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pGameMode->_restoredCount ); // 한 번 읽기에 한 번

    SW_EXPECT_LOG( "GameMode.ReloadedAssetRefused" );
    SW_REQUIRE_TRUE( writeViews( R"(<RuleViewCatalog><View id="tank" mesh="game/x/a.mesh" width="5"/></RuleViewCatalog>)" ) );
    SW_REQUIRE_TRUE( SharedAssetCache<RuleViewCatalog>::reloadShared( id ) );
    const RuleViewDef* const pKept = pGameMode->_pView;
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pGameMode->_refusedCount );
    SW_EXPECT_TRUE( pGameMode->_pView == pKept );
    SW_EXPECT_TRUE( pGameMode->_pViews.get() == pSecond.get() ); // 거절한 판을 뷰에도 보이지 않는다
    SW_EXPECT_TRUE( pGameMode->_pBound == pSecond.get() );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pGameMode->_refusedCount ); // 거절한 판은 다시 시도하지 않는다
    SW_EXPECT_NEAR( 5.0f, pKept->_width, 1.0e-5f );
    SW_EXPECT_EQUAL( 1, pGameMode->_winner );
    manager.endPlay();
}

SW_TEST_FILE_END()
