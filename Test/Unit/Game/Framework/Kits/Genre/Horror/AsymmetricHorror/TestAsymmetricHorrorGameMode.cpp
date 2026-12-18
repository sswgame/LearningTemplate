// AsymmetricHorrorGameModeTest — 비대칭 공포 디렉터: 명령은 판이 열린 동안만 받고, 생존자 명령으로 수리 → 탈출구 → 탈출까지 이기며, 살인마 봇은 서 있는 생존자를 쓰러뜨려 갈고리에 걸고, 상태는 왕복한다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/Component/AsymmetricHorrorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/Presentation/RecordingSoundPlayer.h"

SW_TEST_FILE_BEGIN( TestAsymmetricHorrorGameMode )

using namespace sw;

namespace
{
    constexpr const utf8* kAsymmetricGameModeXML = R"(<AsymmetricHorrorRules survivorSpeed="4" interactRange="2" generatorsRequired="1">
  <Generator time="1" scales="1" skillCheckInterval="0" maxRepairers="2"/>
  <Hook stageTime="5" stages="1" wiggleTime="30"/>
  <Endgame gateTime="1" collapseTime="60" hatchRemaining="0"/>
  <Killer id="trapper" speedRatio="1.25" lungeRange="2" hitCooldown="0.5" missCooldown="0.5" abilityDuration="1" carrySpeedScale="1"/>
</AsymmetricHorrorRules>)";

    constexpr float32 kAsymmetricGameModeStep = 1.0f / 60.0f;

    /** @brief 카탈로그를 건 게임 범위와 디렉터 하나입니다. 테스트 본문이 `ScopedGameScope` 로 겁니다. */
    struct AsymmetricGameModeBench
    {
        AsymmetricHorrorRulesCatalog _catalog{};
        RecordingSoundPlayer         _soundPlayer{};
        SubsystemCollection          _scope{};

        [[nodiscard]] bool setUp() { return _catalog.loadFromDetachedText( kAsymmetricGameModeXML, "AsymmetricHorrorGameModeTest" ) && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<AsymmetricHorrorRulesCatalog>( &_catalog ); }

        /** @brief 발전기 · 탈출구가 손 닿는 곳에 있는 무대입니다. 살인마는 @p killerStart 에 섭니다. */
        static AsymmetricHorrorStage makeStage( const float3& killerStart )
        {
            AsymmetricHorrorStage stage;
            stage._listSurvivorStart.push_back( float3{} );
            stage._listGenerator.push_back( float3{ 1.0f, 0.0f, 0.0f } );
            stage._listGate.push_back( float3{ -1.0f, 0.0f, 0.0f } );
            stage._listHook.push_back( float3{ 0.0f, 0.0f, 6.0f } );
            stage._killerStart = killerStart;
            stage._hatch       = float3{ 0.0f, 0.0f, 30.0f };
            stage._halfExtent  = float2{ 40.0f, 40.0f };
            return stage;
        }

        static AsymmetricHorrorGameModeComponent* addDirector( GameObjectManager& manager, const AsymmetricHorrorStage& stage, Duration killerReleaseSeconds )
        {
            AsymmetricHorrorGameModeComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<AsymmetricHorrorGameModeComponent>();
            if ( pDirector == nullptr )
                return nullptr;
            const TypeInfo* const pType                                                                            = AsymmetricHorrorGameModeComponent::StaticType();
            *pType->findProperty( "_stage" )->getValuePointer<AsymmetricHorrorStage>( pDirector )                  = stage;
            *pType->findProperty( "_killer" )->getValuePointer<CatalogKey<AsymmetricHorrorKillerDef>>( pDirector ) = CatalogKey<AsymmetricHorrorKillerDef>( hashed_string( "trapper" ) );
            *pType->findProperty( "_killerReleaseDuration" )->getValuePointer<Duration>( pDirector )               = killerReleaseSeconds;
            *pType->findPropertyInHierarchy( "_resultHold" )->getValuePointer<Duration>( pDirector )               = Duration::fromSeconds( 1000 ); // 미니게임 흐름이 없는 테스트다 — 끝내기를 부르지 않는다
            *pType->findProperty( "_escapeReward" )->getValuePointer<int32>( pDirector )                           = 10;
            *pType->findProperty( "_checkPassedSound" )->getValuePointer<hashed_string>( pDirector )               = hashed_string( "AsymmetricHorrorSkillCheckPassed" );
            *pType->findProperty( "_checkFailedSound" )->getValuePointer<hashed_string>( pDirector )               = hashed_string( "AsymmetricHorrorSkillCheckFailed" );
            *pType->findProperty( "_wonSound" )->getValuePointer<hashed_string>( pDirector )                       = hashed_string( "AsymmetricHorrorWon" );
            *pType->findProperty( "_lostSound" )->getValuePointer<hashed_string>( pDirector )                      = hashed_string( "AsymmetricHorrorLost" );
            return pDirector;
        }

        static void advance( GameObjectManager& manager, float32 seconds )
        {
            const int32 stepCount = MathUtil::roundToInt<int32>( seconds / kAsymmetricGameModeStep );
            for ( int32 step = 0; step < stepCount; ++step )
            {
                manager.update( GameSeconds{ kAsymmetricGameModeStep } );
            }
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
    SW_EXPECT_LOG( "AsymmetricHorrorStage.Incomplete" );
    AsymmetricGameModeBench bench;
    SW_REQUIRE_TRUE( bench.setUp() );
    game::ScopedGameScope              scopedScope( bench._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeBench::addDirector( manager, AsymmetricHorrorStage{}, Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_EXPECT_FALSE( pDirector->isStarted() );
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 갈고리 없는 무대는 열지 않는다. 열렸다면 사물함에서 든 생존자를 걸 곳이 없어 살인마가 멈췄다(AH-08) */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StageWithoutHookDoesNotOpen )
{
    SW_EXPECT_LOG( "AsymmetricHorrorStage.Incomplete" );
    AsymmetricGameModeBench bench;
    SW_REQUIRE_TRUE( bench.setUp() );
    game::ScopedGameScope scopedScope( bench._scope );
    GameObjectManager     manager;
    AsymmetricHorrorStage stage = AsymmetricGameModeBench::makeStage( float3{ 0.0f, 0.0f, -39.0f } );
    stage._listHook.clear();
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeBench::addDirector( manager, stage, Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_EXPECT_FALSE( pDirector->isStarted() );
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 쓰기 명령만으로 수리 → 탈출구 → 탈출해 이기고, 탈출한 수만큼 돈을 결과로 낸다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, SurvivorRepairsOpensTheGateAndEscapes )
{
    AsymmetricGameModeBench bench;
    SW_REQUIRE_TRUE( bench.setUp() );
    game::ScopedGameScope              scopedScope( bench._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeBench::addDirector( manager, AsymmetricGameModeBench::makeStage( float3{ 0.0f, 0.0f, -39.0f } ), Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_FALSE( pDirector->submitSurvivorInput( 1, AsymmetricHorrorCommand{} ) ); // 생존자는 하나다

    SW_EXPECT_TRUE( AsymmetricGameModeBench::pressUse( manager, *pDirector ) );
    SW_EXPECT_EQUAL( SurvivorActivity::Repairing, pDirector->getPlayerActivity() );
    AsymmetricGameModeBench::advance( manager, 1.5f );
    SW_EXPECT_EQUAL( 1, pDirector->getCompletedGenerators() );
    SW_EXPECT_TRUE( pDirector->isEveryGatePowered() );

    SW_EXPECT_TRUE( AsymmetricGameModeBench::pressUse( manager, *pDirector ) );
    SW_EXPECT_EQUAL( SurvivorActivity::OpeningGate, pDirector->getPlayerActivity() );
    AsymmetricGameModeBench::advance( manager, 1.5f );
    SW_EXPECT_EQUAL( 1, pDirector->countOpenGates() );

    SW_EXPECT_TRUE( AsymmetricGameModeBench::pressUse( manager, *pDirector ) );
    SW_EXPECT_EQUAL( 1, pDirector->countEscaped() );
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
    AsymmetricGameModeBench bench;
    SW_REQUIRE_TRUE( bench.setUp() );
    game::ScopedGameScope              scopedScope( bench._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeBench::addDirector( manager, AsymmetricGameModeBench::makeStage( float3{ 0.0f, 0.0f, -4.0f } ), Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    AsymmetricGameModeBench::advance( manager, 20.0f );
    SW_EXPECT_EQUAL( 1, pDirector->countSacrificed() );
    SW_EXPECT_EQUAL( MatchResult::Lose, pDirector->getMatchResult() );
    vector<MinigameResultValue> listValue;
    pDirector->collectMinigameResult( listValue );
    SW_EXPECT_TRUE( listValue.empty() );
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 수리 중인 판의 상태를 다른 디렉터가 받으면 같은 바이트를 낸다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StateRoundTrips )
{
    AsymmetricGameModeBench bench;
    SW_REQUIRE_TRUE( bench.setUp() );
    game::ScopedGameScope              scopedScope( bench._scope );
    const AsymmetricHorrorStage        stage = AsymmetricGameModeBench::makeStage( float3{ 0.0f, 0.0f, -39.0f } );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeBench::addDirector( manager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_TRUE( AsymmetricGameModeBench::pressUse( manager, *pDirector ) );
    AsymmetricGameModeBench::advance( manager, 0.5f );
    Archive written;
    pDirector->writeState( written );

    GameObjectManager                  restoredManager;
    AsymmetricHorrorGameModeComponent* pRestored = AsymmetricGameModeBench::addDirector( restoredManager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_EQUAL( SurvivorActivity::Repairing, pRestored->getPlayerActivity() );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 쫓는 중에 뜬 상태를 받은 디렉터는 살인마의 기억까지 같아 다음 걸음도 같은 바이트를 낸다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StateRoundTripsKillerMemoryIntoTheNextStep )
{
    AsymmetricGameModeBench bench;
    SW_REQUIRE_TRUE( bench.setUp() );
    game::ScopedGameScope              scopedScope( bench._scope );
    const AsymmetricHorrorStage        stage = AsymmetricGameModeBench::makeStage( float3{ 0.0f, 0.0f, -10.0f } );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeBench::addDirector( manager, stage, Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    AsymmetricGameModeBench::advance( manager, 0.5f );
    Archive written;
    pDirector->writeState( written );

    GameObjectManager                  restoredManager;
    AsymmetricHorrorGameModeComponent* pRestored = AsymmetricGameModeBench::addDirector( restoredManager, stage, Duration::zero() );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    AsymmetricGameModeBench::advance( manager, 0.5f );
    AsymmetricGameModeBench::advance( restoredManager, 0.5f );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 걸음이 쓰기 전의 누름이 남은 채 뜬 상태를 받은 디렉터는 다음 걸음에 그 누름을 써 수리를 시작한다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, StateRoundTripsPendingPressIntoTheNextStep )
{
    AsymmetricGameModeBench bench;
    SW_REQUIRE_TRUE( bench.setUp() );
    game::ScopedGameScope              scopedScope( bench._scope );
    const AsymmetricHorrorStage        stage = AsymmetricGameModeBench::makeStage( float3{ 0.0f, 0.0f, -39.0f } );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeBench::addDirector( manager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    AsymmetricHorrorCommand press;
    press._bUseTriggered = SW_TRUE;
    SW_REQUIRE_TRUE( pDirector->submitSurvivorInput( 0, press ) );
    Archive written;
    pDirector->writeState( written );

    GameObjectManager                  restoredManager;
    AsymmetricHorrorGameModeComponent* pRestored = AsymmetricGameModeBench::addDirector( restoredManager, stage, Duration::fromSeconds( 1000 ) );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    manager.update( GameSeconds{ kAsymmetricGameModeStep } );
    restoredManager.update( GameSeconds{ kAsymmetricGameModeStep } );
    SW_EXPECT_EQUAL( SurvivorActivity::Repairing, pRestored->getPlayerActivity() );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [AsymmetricHorrorGameModeTest] 살인마 봇은 보이는데 닿지 않는 생존자를 쫓으면서 능력을 쓴다 */
SW_TEST_CASE( AsymmetricHorrorGameModeTest, KillerBotUsesItsAbilityInAChase )
{
    AsymmetricGameModeBench bench;
    SW_REQUIRE_TRUE( bench.setUp() );
    game::ScopedGameScope              scopedScope( bench._scope );
    GameObjectManager                  manager;
    AsymmetricHorrorGameModeComponent* pDirector = AsymmetricGameModeBench::addDirector( manager, AsymmetricGameModeBench::makeStage( float3{ 0.0f, 0.0f, -10.0f } ), Duration::zero() );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_FALSE( pDirector->getMatch().getKiller()._abilityCooldown.isActive() );
    AsymmetricGameModeBench::advance( manager, 0.5f );
    SW_EXPECT_TRUE( pDirector->getMatch().getKiller()._abilityRemaining.isActive() );
    manager.endPlay();
}

SW_TEST_FILE_END()
