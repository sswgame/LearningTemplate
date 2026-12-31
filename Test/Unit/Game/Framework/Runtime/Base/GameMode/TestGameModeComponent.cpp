// GameModeTest — 디렉터(`GameModeComponent`)가 판을 열 때 상태 칸(`PROPERTY( RuntimeState )`)을 기본값으로 되돌리고, 복원 바이트는 그 뒤에 적용한다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Time/IClock.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"

#include "Framework/TestCaseRegistration.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/GameModeTestComponent.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/MatchGameModeComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGameModeComponent )

using namespace sw;

namespace
{
    /** @struct GameModeComponentTestAccess @brief `GameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameModeComponentTestAccess
    {
        static constexpr const utf8* kIsBotHeld = "isBotHeld";

        static bool isBotHeld( const GameModeComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsBotHeld ); }

        static constexpr const utf8* kBotsHeldField = "_bBotsHeld";

        static void setBotsHeld( GameModeComponent& self, int32 held ) { test::ReflectedFieldRead::write<bool>( self, kBotsHeldField, held != 0 ); }
    };
} // namespace

/**
 * @brief [GameModeTest] 상태 바이트로 오는 컴포넌트(디렉터와 그 파생)의 상태 칸을 모두 `StateIO::reflected` 가 싣는다
 * @details 디렉터는 컴포넌트인데 상태 칸을 상태 바이트(`reflectedAs`)에도 싣는다. 그래서 오브젝트 상태가 나르는 핸들 칸도 여기서는 저장하는 순간 멈춘다.
 *          고르는 기준은 형식 정보의 표시(`Component::kStateBytesRoot` → `TypeDescFlag::StateBytesRoot`)다. 컴포넌트가 아닌 형식은
 *          StateIOReflectedTest.EveryRuntimeStateFieldIsCarried 가 본다.
 */
SW_TEST_CASE( GameModeTest, EveryRuntimeStateFieldIsCarried )
{
    const TypeRegistry& registry  = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
    const TypeInfo*     pGameMode = registry.findType( ReflectTypeName::typeFullyQualifiedName<GameModeComponent>() );
    const TypeInfo*     pDerived  = registry.findType( ReflectTypeName::typeFullyQualifiedName<GameModeTestComponent>() );
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_NOT_NULL( pDerived );
    // 표시가 형식 정보까지 실리고 파생이 물려받아야 아래 걷기가 디렉터를 고른다
    SW_EXPECT_TRUE( pGameMode->hasFlag( TypeDescFlag::StateBytesRoot ) );
    SW_EXPECT_TRUE( pDerived->hasFlag( TypeDescFlag::StateBytesRoot ) );
    ValidationContext context;
    registry.forEachType( [&]( const TypeInfo& type )
    {
        if ( type.hasFlag( TypeDescFlag::StateBytesRoot ) )
            StateIOTestAccess::validateStateLayout( type, context );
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

/** @brief [GameModeTest] 시작할 때는 모습을 한 조각에 하나씩 세우고, 그 사이 상태를 읽어 모습을 걷으면 그 자리에서 모두 다시 세워 남은 조각이 없다 */
SW_TEST_CASE( GameModeTest, OpeningSpawnsOneViewPerPiece )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    GameObjectManager                        manager;
    GameModeTestComponent*                   pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    pGameMode->_viewCount = 4;
    ManualClock     clock{ MonotonicMilliseconds{ 0 } };
    FrameTimeBudget spent = FrameTimeBudget::fromMicroseconds( 1, clock );
    spent.start();
    clock.advance( Duration::fromMilliseconds( 1 ) );
    manager.beginPlayInTicks( spent );
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 1u, pGameMode->_openedViewCount );
    manager.continueTickBeginPlay( spent );
    SW_EXPECT_EQUAL( 2u, pGameMode->_openedViewCount );

    Archive saved;
    pGameMode->writeState( saved );
    vector<uint8> bytes;
    saved.writeData( bytes );
    sw::ComponentStateCodec::restoreComponent( *pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 4u, pGameMode->_openedViewCount );
    manager.continueTickBeginPlay( spent );
    SW_EXPECT_EQUAL( 4u, pGameMode->_openedViewCount );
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
SW_TEST_CASE( GameModeTest, RestoreCallbackThatOverwritesCarriedStateIsAnError )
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
    const string                    id         = test::ScopedScratchDomain::makeID( "reload.contentrules.xml" ).str();
    const auto                      writeRules = [&domain]( string_view xml )
    { return FileUtil::writeFile( domain.makeDiskPath( "reload.contentrules.xml" ), xml ).has_value(); };
    SW_REQUIRE_TRUE( writeRules( R"(<ContentRuleCatalog><Rule id="marine" maxValue="3"/></ContentRuleCatalog>)" ) );

    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    pGameMode->_catalogPath = id;
    manager.beginPlay();
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    const ContentRuleCatalog* const pFirst      = pGameMode->_pBound;
    const ContentRuleDef* const     pFirstEntry = pGameMode->_pEntry;
    SW_REQUIRE_NOT_NULL( pFirstEntry );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 0u, pGameMode->_restoredCount );

    SW_REQUIRE_TRUE( writeRules( R"(<ContentRuleCatalog><Rule id="marine" maxValue="5"/></ContentRuleCatalog>)" ) );
    SW_REQUIRE_TRUE( SharedAssetCache<ContentRuleCatalog>::reloadShared( id ) );
    SW_EXPECT_TRUE( pGameMode->_pCatalog.get() == pFirst ); // 다시 읽혔지만 아직 묶지 않았다
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pGameMode->_restoredCount );
    SW_EXPECT_TRUE( pGameMode->_pBound != pFirst );
    SW_EXPECT_TRUE( pGameMode->_pCatalog.get() == pGameMode->_pBound );
    const shared_ptr<const ContentRuleCatalog> pSecond = pGameMode->_pCatalog.snapshot();
    SW_REQUIRE_NOT_NULL( pGameMode->_pEntry );
    SW_EXPECT_EQUAL( 5, pGameMode->_pEntry->_maxValue );
    SW_EXPECT_EQUAL( 3, pFirstEntry->_maxValue ); // 앞 판은 다음 판을 열 때까지 산다
    SW_EXPECT_EQUAL( 1, pGameMode->_roundCount );
    SW_EXPECT_EQUAL( 1, pGameMode->_winner );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pGameMode->_restoredCount ); // 한 번 읽기에 한 번

    SW_EXPECT_LOG( "GameMode.ReloadedAssetRefused" );
    SW_REQUIRE_TRUE( writeRules( R"(<ContentRuleCatalog><Rule id="tank" maxValue="5"/></ContentRuleCatalog>)" ) );
    SW_REQUIRE_TRUE( SharedAssetCache<ContentRuleCatalog>::reloadShared( id ) );
    const ContentRuleDef* const pKept = pGameMode->_pEntry;
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pGameMode->_refusedCount );
    SW_EXPECT_TRUE( pGameMode->_pEntry == pKept );
    SW_EXPECT_TRUE( pGameMode->_pCatalog.get() == pSecond.get() ); // 거절한 판을 뷰에도 보이지 않는다
    SW_EXPECT_TRUE( pGameMode->_pBound == pSecond.get() );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pGameMode->_refusedCount ); // 거절한 판은 다시 시도하지 않는다
    SW_EXPECT_EQUAL( 5, pKept->_maxValue );
    SW_EXPECT_EQUAL( 1, pGameMode->_winner );
    manager.endPlay();
}

/**
 * @brief [GameModeTest] 뷰 판 번호는 열기 전 0 이고, 판을 열 때 · 상태를 복원할 때 · 디렉터가 알릴 때 오른다. 상태 바이트에는 실리지 않는다
 * @details 변이: `resetAndStartGame` 의 `markViewChanged` 를 지우면 다시 연 판의 단언이, `onStateApplied` 의 것을 지우면 복원 단언이 진다.
 */
SW_TEST_CASE( GameModeTest, ViewRevisionRisesWhenTheViewMustBeRebuilt )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_EQUAL( 0u, pGameMode->getViewRevision() ); // 뷰가 맞출 판이 없다
    manager.beginPlay();
    const uint32 opened = pGameMode->getViewRevision();
    SW_EXPECT_TRUE( opened >= 1u );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( opened, pGameMode->getViewRevision() ); // 걸음만으로는 오르지 않는다

    pGameMode->markViewChangedForTest();
    const uint32 marked = pGameMode->getViewRevision();
    SW_EXPECT_TRUE( marked != opened );

    Archive saved;
    pGameMode->writeState( saved );
    vector<uint8> bytes;
    saved.writeData( bytes );
    sw::ComponentStateCodec::restoreComponent( *pGameMode, std::move( bytes ) );
    const uint32 restored = pGameMode->getViewRevision();
    SW_EXPECT_TRUE( restored != marked ); // 읽은 상태는 뷰가 맞춘 모습과 다를 수 있다

    manager.endPlay();
    manager.beginPlay();
    SW_EXPECT_TRUE( pGameMode->getViewRevision() != restored ); // 새 판
    manager.endPlay();
}

/**
 * @brief [GameModeTest] 판 디렉터는 도는 판에서만 입력을 받고, 자동 플레이면 사람의 명령을 기다리지 않는다
 * @details 변이: `MatchGameModeComponent::isAcceptingInput` 을 `isStarted()` 로 되돌리면 끝난 판의 단언이 진다.
 */
SW_TEST_CASE( GameModeTest, MatchAcceptsInputOnlyWhileInProgress )
{
    GameObjectManager           manager;
    MatchGameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MatchGameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() ); // 열기 전
    SW_EXPECT_FALSE( MatchGameModeComponentTestAccess::isAwaitingPlayerCommand( *pGameMode ) );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pGameMode->isStarted() );
    SW_EXPECT_TRUE( pGameMode->isAcceptingInput() );
    SW_EXPECT_TRUE( MatchGameModeComponentTestAccess::isAwaitingPlayerCommand( *pGameMode ) );

    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pGameMode, "_bAutoPlay", "true" ) );
    SW_EXPECT_TRUE( pGameMode->isAcceptingInput() ); // 입력은 받는다(자동 플레이가 사람을 대신하는 디렉터만 덮는다)
    SW_EXPECT_FALSE( MatchGameModeComponentTestAccess::isAwaitingPlayerCommand( *pGameMode ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pGameMode, "_bAutoPlay", "false" ) );

    pGameMode->finishMatchForTest( MatchResult::Draw );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() ); // 끝난 판은 걸음이 돌지 않아 명령을 쓸 곳이 없다
    SW_EXPECT_FALSE( MatchGameModeComponentTestAccess::isAwaitingPlayerCommand( *pGameMode ) );
    manager.endPlay();
}

/**
 * @brief [GameModeTest] 자동 플레이의 수는 켜져 있을 때만, 씬 칸 간격마다 한 번 온다. 첫 수도 한 간격 뒤이고 판을 다시 열면 간격을 다시 건다
 * @details 변이: `resetAndStartGame` 의 `_autoPlayTimer.start` 를 지우면 첫 걸음에 수가 와 "첫 수도 한 간격 뒤" 단언이 진다.
 */
SW_TEST_CASE( GameModeTest, AutoPlayStepComesOncePerInterval )
{
    constexpr GameSeconds kFrame{ 1.0f / 60.0f };

    GameObjectManager           manager;
    MatchGameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MatchGameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pGameMode, "_autoPlayInterval", "0.1" ) ); // 여섯 프레임
    manager.beginPlay();
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        manager.update( kFrame );
    }
    SW_EXPECT_EQUAL( 0u, pGameMode->_autoPlayStepCount ); // 자동 플레이가 꺼져 있으면 시간도 흘리지 않는다

    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pGameMode, "_bAutoPlay", "true" ) );
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 0u, pGameMode->_autoPlayStepCount ); // 첫 수도 한 간격 뒤다
    for ( int32 frame = 0; frame < 29; ++frame )
    {
        manager.update( kFrame );
    }
    // 0.5 초에 0.1 초 간격이면 다섯 번이다(프레임 합의 반올림으로 하나 모자랄 수 있다).
    SW_EXPECT_TRUE( 4u <= pGameMode->_autoPlayStepCount && pGameMode->_autoPlayStepCount <= 5u );
    manager.endPlay();

    pGameMode->_autoPlayStepCount = 0;
    manager.beginPlay();
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 0u, pGameMode->_autoPlayStepCount ); // 다시 연 판도 한 간격 뒤부터다
    manager.endPlay();
}

/** @brief [GameModeTest] 봇 세워 두기(`gamemode.holdbots`)는 디렉터 베이스의 깃발 하나이고 판을 다시 열어도 남는다 */
SW_TEST_CASE( GameModeTest, HeldBotsStayHeldAcrossAReopen )
{
    GameObjectManager      manager;
    GameModeTestComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( GameModeComponentTestAccess::isBotHeld( *pGameMode ) );
    manager.beginPlay();
    GameModeComponentTestAccess::setBotsHeld( *pGameMode, 1 );
    SW_EXPECT_TRUE( GameModeComponentTestAccess::isBotHeld( *pGameMode ) );
    manager.endPlay();
    manager.beginPlay();
    SW_EXPECT_TRUE( GameModeComponentTestAccess::isBotHeld( *pGameMode ) ); // 판 상태가 아니다 — 시나리오가 판마다 다시 걸지 않는다
    GameModeComponentTestAccess::setBotsHeld( *pGameMode, 0 );
    SW_EXPECT_FALSE( GameModeComponentTestAccess::isBotHeld( *pGameMode ) );
    manager.endPlay();
}

/** @brief [GameModeTest] 팀 판의 결과는 이 화면의 팀에서 본다. 이긴 팀이 없으면 무승부다. */
SW_TEST_CASE( GameModeTest, TeamResultIsSeenFromTheLocalTeam )
{
    SW_EXPECT_TRUE( MatchGameModeComponentTestAccess::computeTeamResult( 1, 1 ) == MatchResult::Win );
    SW_EXPECT_TRUE( MatchGameModeComponentTestAccess::computeTeamResult( 0, 1 ) == MatchResult::Lose );
    SW_EXPECT_TRUE( MatchGameModeComponentTestAccess::computeTeamResult( nullopt, 1 ) == MatchResult::Draw );
}

SW_TEST_FILE_END()
