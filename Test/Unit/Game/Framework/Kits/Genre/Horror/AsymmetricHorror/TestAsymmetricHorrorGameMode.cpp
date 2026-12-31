// AsymmetricHorrorGameModeTest — 비대칭 공포 디렉터: 명령은 판이 열린 동안만 받고, 생존자 명령으로 수리 → 탈출구 → 탈출까지 이기며, 살인마 봇은 서 있는 생존자를 쓰러뜨려 갈고리에 걸고, 상태는 왕복한다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/Component/AsymmetricHorrorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Time/FixedStepTestRun.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestAsymmetricHorrorGameMode )

using namespace sw;

namespace
{
    /** @struct AsymmetricHorrorGameModeComponentTestAccess @brief `AsymmetricHorrorGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AsymmetricHorrorGameModeComponentTestAccess
    {
        static constexpr const utf8* kIsHuman = "isHuman";
        static constexpr const utf8* kGetCompletedGenerators = "getCompletedGenerators";
        static constexpr const utf8* kCountOpenGates = "countOpenGates";
        static constexpr const utf8* kCountEscaped = "countEscaped";
        static constexpr const utf8* kCountSacrificed = "countSacrificed";
        static constexpr const utf8* kIsEveryGatePowered = "isEveryGatePowered";
        static constexpr const utf8* kGetPlayerActivity = "getPlayerActivity";

        static bool             isHuman( const AsymmetricHorrorGameModeComponent& self, int32 survivor ) { return test::ReflectedMethod<bool( int32 )>::call( self, kIsHuman, survivor ); }
        static int32            getCompletedGenerators( const AsymmetricHorrorGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetCompletedGenerators ); }
        static int32            countOpenGates( const AsymmetricHorrorGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kCountOpenGates ); }
        static int32            countEscaped( const AsymmetricHorrorGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kCountEscaped ); }
        static int32            countSacrificed( const AsymmetricHorrorGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kCountSacrificed ); }
        static bool             isEveryGatePowered( const AsymmetricHorrorGameModeComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsEveryGatePowered ); }
        static SurvivorActivity getPlayerActivity( const AsymmetricHorrorGameModeComponent& self ) { return test::ReflectedMethod<SurvivorActivity()>::call( self, kGetPlayerActivity ); }
    };

    constexpr const utf8* kAsymmetricGameModeXML = R"(<AsymmetricHorrorRules survivorSpeed="4" interactRange="2" generatorsRequired="1">
  <Generator time="1" scales="1" skillCheckInterval="0" maxRepairers="2"/>
  <Hook stageTime="5" stages="3" wiggleTime="30"/>
  <Endgame gateTime="1" collapseTime="60" hatchRemaining="0"/>
  <Killer id="trapper" speedRatio="1.25" lungeRange="2" hitCooldown="0.5" missCooldown="0.5" abilityDuration="1" carrySpeedScale="1"/>
</AsymmetricHorrorRules>)";

    constexpr float32 kAsymmetricGameModeStep = 1.0f / 60.0f;

    /** @brief 카탈로그를 건 게임 범위와 디렉터 하나입니다. 테스트 본문이 `ScopedGameScope` 로 겁니다. */
    struct AsymmetricGameModeFixture
    {
        AsymmetricHorrorRulesCatalog _catalog{};
        RecordingSoundPlayer         _soundPlayer{};
        SubsystemCollection          _scope{};

        [[nodiscard]] bool setUp() { return _catalog.loadFromDetachedText( kAsymmetricGameModeXML, "AsymmetricHorrorGameModeTest" ) && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<AsymmetricHorrorRulesCatalog>( &_catalog ); }

        /** @brief 발전기 · 탈출구가 손 닿는 곳에 있는 무대입니다. 살인마는 @p killerStart 에 섭니다. */
        static AsymmetricHorrorMapLayout makeStage( const float3& killerStart )
        {
            AsymmetricHorrorMapLayout stage;
            stage._listSurvivorStart.push_back( float3{} );
            stage._listGenerator.push_back( float3{ 1.0f, 0.0f, 0.0f } );
            stage._listGate.push_back( float3{ -1.0f, 0.0f, 0.0f } );
            stage._listHook.push_back( float3{ 0.0f, 0.0f, 6.0f } );
            stage._killerStart = killerStart;
            stage._hatch       = float3{ 0.0f, 0.0f, 30.0f };
            stage._halfExtent  = float2{ 40.0f, 40.0f };
            return stage;
        }

        static AsymmetricHorrorGameModeComponent* addDirector( GameObjectManager& manager, const AsymmetricHorrorMapLayout& stage, Duration killerReleaseSeconds )
        {
            AsymmetricHorrorGameModeComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<AsymmetricHorrorGameModeComponent>();
            if ( pDirector == nullptr )
                return nullptr;
            sw::test::ReflectedFieldRead::edit<AsymmetricHorrorMapLayout>( *pDirector, "_stage" )                  = stage;
            sw::test::ReflectedFieldRead::edit<CatalogKey<AsymmetricHorrorKillerDef>>( *pDirector, "_killer" ) = CatalogKey<AsymmetricHorrorKillerDef>( hashed_string( "trapper" ) );
            sw::test::ReflectedFieldRead::edit<Duration>( *pDirector, "_killerReleaseDuration" )               = killerReleaseSeconds;
            sw::test::ReflectedFieldRead::edit<Duration>( *pDirector, "_resultHold" )               = Duration::fromSeconds( 1000 ); // 미니게임 흐름이 없는 테스트다 — 끝내기를 부르지 않는다
            sw::test::ReflectedFieldRead::edit<int32>( *pDirector, "_escapeReward" )                           = 10;
            sw::test::ReflectedFieldRead::edit<hashed_string>( *pDirector, "_checkPassedSound" )               = hashed_string( "AsymmetricHorrorSkillCheckPassed" );
            sw::test::ReflectedFieldRead::edit<hashed_string>( *pDirector, "_checkFailedSound" )               = hashed_string( "AsymmetricHorrorSkillCheckFailed" );
            sw::test::ReflectedFieldRead::edit<hashed_string>( *pDirector, "_wonSound" )            = hashed_string( "AsymmetricHorrorWon" );
            sw::test::ReflectedFieldRead::edit<hashed_string>( *pDirector, "_lostSound" )           = hashed_string( "AsymmetricHorrorLost" );
            return pDirector;
        }

        static void advance( GameObjectManager& manager, float32 seconds )
        {
            test::FixedStepTestRun::run( seconds, kAsymmetricGameModeStep, [&manager]()
            { manager.update( GameSeconds{ kAsymmetricGameModeStep } ); } );
        }

        /** @brief 쓰기를 한 번 누르고 한 걸음 돕니다. */
        static bool pressUse( GameObjectManager& manager, AsymmetricHorrorGameModeComponent& director )
        {
            AsymmetricHorrorCommand command;
            command._bUseTriggered = SW_TRUE;
            const bool bAccepted   = director.submitSurvivorInput( 0, command );
            manager.update( GameSeconds{ kAsymmetricGameModeStep } );
            return bAccepted;
        }
    };
} // namespace

/** @brief [AsymmetricHorrorGameModeTest] 판이 열리기 전의 명령과 없는 생존자의 명령은 거절한다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, CommandsBeforeTheMatchOpensAreRefused )
{
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<AsymmetricHorrorGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_EXPECT_FALSE( pDirector->isAcceptingInput() );
    SW_EXPECT_FALSE( pDirector->submitSurvivorInput( 0, AsymmetricHorrorCommand{} ) );
    SW_EXPECT_EQUAL( MatchResult::Ongoing, pDirector->getMatchResult() );
}

/** @brief [AsymmetricHorrorGameModeTest] 무대가 비었으면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, EmptyStageDoesNotOpen )
{
    SW_EXPECT_LOG( "AsymmetricHorrorMapLayout.Incomplete" );
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope              scopedScope( fixture._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, AsymmetricHorrorMapLayout{}, Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_EXPECT_FALSE( pDirector->isStarted() );
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 갈고리 없는 무대는 열지 않는다. 열렸다면 사물함에서 든 생존자를 걸 곳이 없어 살인마가 멈췄다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StageWithoutHookDoesNotOpen )
{
    SW_EXPECT_LOG( "AsymmetricHorrorMapLayout.Incomplete" );
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope scopedScope( fixture._scope );
    GameObjectManager     manager;
    AsymmetricHorrorMapLayout stage = AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -39.0f } );
    stage._listHook.clear();
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, stage, Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_EXPECT_FALSE( pDirector->isStarted() );
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 쓰기 명령만으로 수리 → 탈출구 → 탈출해 이기고, 탈출한 수만큼 돈을 결과로 낸다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, SurvivorRepairsOpensTheGateAndEscapes )
{
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope              scopedScope( fixture._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -39.0f } ), Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_FALSE( pDirector->submitSurvivorInput( 1, AsymmetricHorrorCommand{} ) ); // 생존자는 하나다

    SW_EXPECT_TRUE( AsymmetricGameModeFixture::pressUse( manager, *pDirector ) );
    SW_EXPECT_EQUAL( SurvivorActivity::Repairing, AsymmetricHorrorGameModeComponentTestAccess::getPlayerActivity( *pDirector ) );
    AsymmetricGameModeFixture::advance( manager, 1.5f );
    SW_EXPECT_EQUAL( 1, AsymmetricHorrorGameModeComponentTestAccess::getCompletedGenerators( *pDirector ) );
    SW_EXPECT_TRUE( AsymmetricHorrorGameModeComponentTestAccess::isEveryGatePowered( *pDirector ) );

    SW_EXPECT_TRUE( AsymmetricGameModeFixture::pressUse( manager, *pDirector ) );
    SW_EXPECT_EQUAL( SurvivorActivity::OpeningGate, AsymmetricHorrorGameModeComponentTestAccess::getPlayerActivity( *pDirector ) );
    AsymmetricGameModeFixture::advance( manager, 1.5f );
    SW_EXPECT_EQUAL( 1, AsymmetricHorrorGameModeComponentTestAccess::countOpenGates( *pDirector ) );

    SW_EXPECT_TRUE( AsymmetricGameModeFixture::pressUse( manager, *pDirector ) );
    SW_EXPECT_EQUAL( 1, AsymmetricHorrorGameModeComponentTestAccess::countEscaped( *pDirector ) );
    SW_EXPECT_EQUAL( MatchResult::Win, pDirector->getMatchResult() );
    SW_EXPECT_FALSE( pDirector->isAcceptingInput() );
    vector<MinigameResultValue> listValue;
    pDirector->collectMinigameResult( listValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listValue.size() );
    SW_EXPECT_EQUAL( int64{ 10 }, listValue[0]._amount );
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 풀려난 살인마 봇이 서 있는 생존자를 두 번 쳐 쓰러뜨리고 갈고리에 걸어 희생시킨다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, KillerBotHooksAStandingSurvivor )
{
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope              scopedScope( fixture._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -4.0f } ), Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    AsymmetricGameModeFixture::advance( manager, 20.0f );
    SW_EXPECT_EQUAL( 1, AsymmetricHorrorGameModeComponentTestAccess::countSacrificed( *pDirector ) );
    SW_EXPECT_EQUAL( MatchResult::Lose, pDirector->getMatchResult() );
    vector<MinigameResultValue> listValue;
    pDirector->collectMinigameResult( listValue );
    SW_EXPECT_TRUE( listValue.empty() );
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 수리 중인 판의 상태를 다른 디렉터가 받으면 같은 바이트를 낸다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StateRoundTrips )
{
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope              scopedScope( fixture._scope );
    const AsymmetricHorrorMapLayout        stage = AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -39.0f } );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_TRUE( AsymmetricGameModeFixture::pressUse( manager, *pDirector ) );
    AsymmetricGameModeFixture::advance( manager, 0.5f );
    Archive written;
    pDirector->writeState( written );

    GameObjectManager                  restoredManager;
    AsymmetricHorrorGameModeComponent* pRestored = AsymmetricGameModeFixture::addDirector( restoredManager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_EQUAL( SurvivorActivity::Repairing, AsymmetricHorrorGameModeComponentTestAccess::getPlayerActivity( *pRestored ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 쫓는 중에 뜬 상태를 받은 디렉터는 살인마의 기억까지 같아 다음 걸음도 같은 바이트를 낸다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StateRoundTripsKillerMemoryIntoTheNextStep )
{
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope              scopedScope( fixture._scope );
    const AsymmetricHorrorMapLayout        stage = AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -10.0f } );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, stage, Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    AsymmetricGameModeFixture::advance( manager, 0.5f );
    Archive written;
    pDirector->writeState( written );

    GameObjectManager                  restoredManager;
    AsymmetricHorrorGameModeComponent* pRestored = AsymmetricGameModeFixture::addDirector( restoredManager, stage, Duration::zero() );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    AsymmetricGameModeFixture::advance( manager, 0.5f );
    AsymmetricGameModeFixture::advance( restoredManager, 0.5f );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 걸음이 쓰기 전의 누름이 남은 채 뜬 상태를 받은 디렉터는 다음 걸음에 그 누름을 써 수리를 시작한다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StateRoundTripsPendingPressIntoTheNextStep )
{
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope              scopedScope( fixture._scope );
    const AsymmetricHorrorMapLayout        stage = AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -39.0f } );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    AsymmetricHorrorCommand press;
    press._bUseTriggered = SW_TRUE;
    SW_REQUIRE_TRUE( pDirector->submitSurvivorInput( 0, press ) );
    Archive written;
    pDirector->writeState( written );

    GameObjectManager                  restoredManager;
    AsymmetricHorrorGameModeComponent* pRestored = AsymmetricGameModeFixture::addDirector( restoredManager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    manager.update( GameSeconds{ kAsymmetricGameModeStep } );
    restoredManager.update( GameSeconds{ kAsymmetricGameModeStep } );
    SW_EXPECT_EQUAL( SurvivorActivity::Repairing, AsymmetricHorrorGameModeComponentTestAccess::getPlayerActivity( *pRestored ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 사람이 떠난 생존자는 받아 둔 이동을 버리고 봇이 이어받아 수리하러 간다. 다시 입력이 오면 사람이 되찾고, 생존자 0 은 넘기지 않는다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, ReleasedSurvivorIsPlayedByTheBot )
{
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope     scopedScope( fixture._scope );
    AsymmetricHorrorMapLayout stage = AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -39.0f } );
    stage._listSurvivorStart.push_back( float3{ 10.0f, 0.0f, 10.0f } );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    AsymmetricHorrorCommand away;
    away._move = float2{ 1.0f, 0.0f }; // 발전기(1,0,0)에서 멀어진다
    SW_REQUIRE_TRUE( pDirector->submitSurvivorInput( 1, away ) );
    AsymmetricGameModeFixture::advance( manager, 0.5f );
    SW_EXPECT_TRUE( AsymmetricHorrorGameModeComponentTestAccess::isHuman( *pDirector, 1 ) );
    const float32 leftX = pDirector->getMatch().findSurvivor( 1 )->_position._x;
    SW_EXPECT_TRUE( leftX > 10.0f );

    pDirector->releaseSurvivor( 1 );
    pDirector->releaseSurvivor( 0 );
    pDirector->releaseSurvivor( 2 ); // 없는 생존자는 아무 일도 없다
    SW_EXPECT_FALSE( AsymmetricHorrorGameModeComponentTestAccess::isHuman( *pDirector, 1 ) );
    SW_EXPECT_TRUE( AsymmetricHorrorGameModeComponentTestAccess::isHuman( *pDirector, 0 ) );
    AsymmetricGameModeFixture::advance( manager, 1.0f );
    SW_EXPECT_TRUE( pDirector->getMatch().findSurvivor( 1 )->_position._x < leftX );

    SW_EXPECT_TRUE( pDirector->submitSurvivorInput( 1, away ) );
    SW_EXPECT_TRUE( AsymmetricHorrorGameModeComponentTestAccess::isHuman( *pDirector, 1 ) );
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 살인마 봇은 보이는데 닿지 않는 생존자를 쫓으면서 능력을 쓴다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, KillerBotUsesItsAbilityInAChase )
{
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope              scopedScope( fixture._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -10.0f } ), Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_FALSE( pDirector->getMatch().getKiller()._abilityCooldown.isActive() );
    AsymmetricGameModeFixture::advance( manager, 0.5f );
    SW_EXPECT_TRUE( pDirector->getMatch().getKiller()._abilityRemaining.isActive() );
    manager.endPlay();
}
/** @brief [AsymmetricHorrorGameModeTest] 문을 열고도 나가지 않으면 붕괴가 끝날 때 희생되고, 탈출한 사람이 없어 판을 진다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StayingThroughTheCollapseLoses )
{
    AsymmetricGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope              scopedScope( fixture._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeFixture::addDirector( manager, AsymmetricGameModeFixture::makeStage( float3{ 0.0f, 0.0f, -39.0f } ), Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_TRUE( AsymmetricGameModeFixture::pressUse( manager, *pDirector ) );
    AsymmetricGameModeFixture::advance( manager, 1.5f );
    SW_EXPECT_TRUE( AsymmetricGameModeFixture::pressUse( manager, *pDirector ) );
    AsymmetricGameModeFixture::advance( manager, 1.5f );
    SW_REQUIRE_EQUAL( 1, AsymmetricHorrorGameModeComponentTestAccess::countOpenGates( *pDirector ) );

    AsymmetricGameModeFixture::advance( manager, 55.0f ); // 붕괴는 60 초다
    SW_EXPECT_EQUAL( MatchResult::Ongoing, pDirector->getMatchResult() );
    AsymmetricGameModeFixture::advance( manager, 6.0f );
    SW_EXPECT_EQUAL( 1, AsymmetricHorrorGameModeComponentTestAccess::countSacrificed( *pDirector ) );
    SW_EXPECT_EQUAL( 0, AsymmetricHorrorGameModeComponentTestAccess::countEscaped( *pDirector ) );
    SW_EXPECT_EQUAL( MatchResult::Lose, pDirector->getMatchResult() );
    manager.endPlay();
}

SW_TEST_FILE_END()
