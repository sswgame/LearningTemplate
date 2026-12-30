// ScavengerGameModeTest — 협동 수집 공포 디렉터: 명령은 판이 열린 동안만 받고, 봇 승무원 혼자 터미널에서 자물쇠 따개를 사고 잠긴 문을 열어 고철을 싣고 팔아 할당량을 채우며, 위협은 내려 있는 동안만 나오고, 상태는 왕복한다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestScavengerGameMode )

using namespace sw;

namespace
{
    /** @struct ScavengerNetSessionComponentTestAccess @brief `ScavengerNetSessionComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScavengerNetSessionComponentTestAccess
    {
        static constexpr const utf8* kComputeTalkGain = "computeTalkGain";

        static float32 computeTalkGain( bool bSpeakerDead, bool bListenerDead, bool bRadio, int32 areaSteps, float32 neighborGain ) { return test::ReflectedMethod<float32( bool, bool, bool, int32, float32 )>::callStatic<ScavengerNetSessionComponent>( kComputeTalkGain, bSpeakerDead, bListenerDead, bRadio, areaSteps, neighborGain ); }
    };

    /** @struct ScavengerGameModeComponentTestAccess @brief `ScavengerGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScavengerGameModeComponentTestAccess
    {
        static constexpr const utf8* kIsHuman = "isHuman";
        static constexpr const utf8* kGetPhase = "getPhase";
        static constexpr const utf8* kGetGroundScrapCount = "getGroundScrapCount";
        static constexpr const utf8* kIsPlayerInShip = "isPlayerInShip";

        static bool           isHuman( const ScavengerGameModeComponent& self, int32 player ) { return test::ReflectedMethod<bool( int32 )>::call( self, kIsHuman, player ); }
        static ScavengerPhase getPhase( const ScavengerGameModeComponent& self ) { return test::ReflectedMethod<ScavengerPhase()>::call( self, kGetPhase ); }
        static int32          getGroundScrapCount( const ScavengerGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetGroundScrapCount ); }
        static bool           isPlayerInShip( const ScavengerGameModeComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsPlayerInShip ); }
    };

    // 방으로 들어가는 문은 모두 잠겨 있고(lockedChance 1) 고철 셋은 값이 10 이다.
    constexpr const utf8* kScavengerGameModeXML = R"(<ScavengerCatalog terminalShop="terminal" currency="Credits" crewHealth="100">
  <Quota start="30" days="1" increase="50" steepness="16" randomness="0" overtime="5" credits="60"/>
  <BuyRate daysLeft="0" rate="1"/>
  <Day dayLength="4800" arrival="6" dusk="18" depart="24"/>
  <Carry slots="2" speedPerWeight="0.01" minSpeed="0.4" bodyWeight="60"/>
  <Facility rooms="4" roomsMax="4" lockedChance="1" loopChance="0" fireExits="0" unlockFlags="scavengerTest.unlocked.room1,scavengerTest.unlocked.room2,scavengerTest.unlocked.room3"/>
  <Scrap id="bolt" min="10" max="10" weight="5"/>
  <Moon id="rust" name="Rust" cost="0" scrap="3" scrapMax="3"/>
  <Moon id="far" name="Far" cost="25" scrap="5" scrapMax="5"/>
  <Moon id="company" name="Company" company="true"/>
  <Threat id="lurker"/>
  <Threat id="hound"/>
</ScavengerCatalog>)";

    constexpr const utf8* kScavengerGameModeThreats = R"(<SpawnTable budgetPerMinute="0" maxBudget="1" startBudget="0" refund="false"><Entry id="lurker" cost="1" weight="1" tags="Indoor"/></SpawnTable>)";
    constexpr const utf8* kScavengerGameModeItems   = R"(<ItemCatalog><Item id="lockpick" category="Tool"/><Item id="boots" category="Tool"/><Item id="flashlight" category="Tool"/><Item id="shovel" category="Tool"/><Item id="walkie" category="Tool"/></ItemCatalog>)";
    constexpr const utf8* kScavengerGameModeShops   = R"(<ShopCatalog><Shop id="terminal" currency="Credits" buybackLimit="0"><Stock item="lockpick" price="15" count="1"/><Stock item="boots" price="100"/></Shop></ShopCatalog>)";
    constexpr const utf8* kScavengerGameModeWeather = R"(<WeatherCatalog transition="1"><Weather id="clear" minDuration="86400" maxDuration="86400"><Values scrapValue="1" threat="1"/></Weather>
  <Weather id="eclipse" minDuration="86400" maxDuration="86400"><Season season="rust" weight="100000000"/><Values scrapValue="2" threat="3"/></Weather></WeatherCatalog>)";
    constexpr float32     kScavengerGameModeStep    = 1.0f / 30.0f;

    /** @brief 카탈로그를 건 게임 범위와 위협 표를 둔 임시 도메인입니다. 테스트 본문이 `ScopedGameScope` 로 겁니다. */
    struct ScavengerGameModeFixture
    {
        test::ScopedScratchDomain _domain{};
        ScavengerCatalog          _catalog{};
        ItemCatalog               _items{};
        RecordingSoundPlayer      _soundPlayer{};
        SubsystemCollection       _scope{};

        [[nodiscard]] bool setUp()
        {
            sw::test::TestRunner::declareTestFlags( { "scavengerTest.unlocked.room1", "scavengerTest.unlocked.room2", "scavengerTest.unlocked.room3" }, FlagLifetime::Run ); // 잠긴 문의 플래그(`unlockFlags`, 판 수명)
            (void)_domain.makeDiskFolder( "scavenger/data" );                                                                                                    // 폴더만 만든다
            return FileUtil::writeFile( _domain.makeDiskPath( "scavenger/data/threats.spawns.xml" ), kScavengerGameModeThreats ).has_value() &&
                   FileUtil::writeFile( _domain.makeDiskPath( "scavenger/data/terminal.shops.xml" ), kScavengerGameModeShops ).has_value() &&
                   FileUtil::writeFile( _domain.makeDiskPath( "scavenger/data/moon.weather.xml" ), kScavengerGameModeWeather ).has_value() &&
                   _items.loadFromDetachedText( kScavengerGameModeItems, "ScavengerGameModeTest" ) && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<ItemCatalog>( &_items ) &&
                   _catalog.loadFromDetachedText( kScavengerGameModeXML, "ScavengerGameModeTest" ) && _scope.registerBorrowed<ScavengerCatalog>( &_catalog );
        }

        static ScavengerGameModeComponent* addDirector( GameObjectManager& manager, const utf8* pCompanyMoon, bool bAutoPlay )
        {
            GameObject* const           pObject   = manager.createGameObject( hashed_string( "Director" ) );
            const bool                  bState    = pObject->addComponent<GameStateComponent>() != nullptr; // 시계 · 날씨는 디렉터 앞에 붙은 월드 상태의 것이다
            ScavengerGameModeComponent* pDirector = pObject->addComponent<ScavengerGameModeComponent>();
            const bool                  bSet      = bState && pDirector != nullptr && PropertyTestUtil::applyText( *pDirector, "_companyMoon", pCompanyMoon ) &&
                              PropertyTestUtil::applyText( *pDirector, "_threatTable", test::ScopedScratchDomain::makeID( "scavenger/data/threats.spawns.xml" ).str() ) && PropertyTestUtil::applyText( *pDirector, "_crewCount", "1" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_weatherCatalog", test::ScopedScratchDomain::makeID( "scavenger/data/moon.weather.xml" ).str() ) &&
                              PropertyTestUtil::applyText( *pDirector, "_shopCatalog", test::ScopedScratchDomain::makeID( "scavenger/data/terminal.shops.xml" ).str() ) && PropertyTestUtil::applyText( *pDirector, "_unlockItem", "lockpick" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_speedItem", "boots" ) && PropertyTestUtil::applyText( *pDirector, "_speedItemStepScale", "0.5" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_step", "0.1" ) && PropertyTestUtil::applyText( *pDirector, "_resultHold", "1000" ) && PropertyTestUtil::applyText( *pDirector, "_bAutoPlay", bAutoPlay ? "true" : "false" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_pickupSound", "ScavengerPickup" ) && PropertyTestUtil::applyText( *pDirector, "_loadedSound", "ScavengerLoaded" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_unlockedSound", "ScavengerUnlocked" ) && PropertyTestUtil::applyText( *pDirector, "_boughtSound", "ScavengerBought" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_refusedSound", "ScavengerRefused" ) && PropertyTestUtil::applyText( *pDirector, "_wonSound", "ScavengerWon" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_talkSound", "ScavengerTalk" ) && PropertyTestUtil::applyText( *pDirector, "_radioSound", "ScavengerRadio" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_lightSound", "ScavengerLight" ) && PropertyTestUtil::applyText( *pDirector, "_hitSound", "ScavengerHit" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_killSound", "ScavengerKill" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_lostSound", "ScavengerLost" ) && PropertyTestUtil::applyText( *pDirector, "_talkSound", "ScavengerBought" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_hitSound", "ScavengerLoaded" ) && PropertyTestUtil::applyText( *pDirector, "_lightItem", "flashlight" ) &&
                              PropertyTestUtil::applyText( *pDirector, "_weaponItem", "shovel" ) && PropertyTestUtil::applyText( *pDirector, "_radioItem", "walkie" );
            return bSet ? pDirector : nullptr; // 결과 유지 시간이 길어 미니게임 흐름이 없는 테스트가 끝내기를 부르지 않는다
        }
    };
} // namespace

/** @brief [ScavengerGameModeTest] 말은 이웃한 곳까지만 들리고, 무전기는 거리를 없애며, 죽은 이의 말은 죽은 이만 듣는다 */
SW_TEST_CASE( ScavengerGameModeTest, TalkReachFollowsDistanceRadioAndDeath )
{
    SW_EXPECT_EQUAL( 1.0f, ScavengerNetSessionComponentTestAccess::computeTalkGain( false, false, false, 0, 0.5f ) );
    SW_EXPECT_EQUAL( 0.5f, ScavengerNetSessionComponentTestAccess::computeTalkGain( false, false, false, 1, 0.5f ) );
    SW_EXPECT_EQUAL( 0.0f, ScavengerNetSessionComponentTestAccess::computeTalkGain( false, false, false, 2, 0.5f ) );
    SW_EXPECT_EQUAL( 0.0f, ScavengerNetSessionComponentTestAccess::computeTalkGain( false, false, false, -1, 0.5f ) );
    SW_EXPECT_EQUAL( 1.0f, ScavengerNetSessionComponentTestAccess::computeTalkGain( false, false, true, -1, 0.5f ) );
    SW_EXPECT_EQUAL( 0.0f, ScavengerNetSessionComponentTestAccess::computeTalkGain( true, false, true, 0, 0.5f ) );
    SW_EXPECT_EQUAL( 1.0f, ScavengerNetSessionComponentTestAccess::computeTalkGain( true, true, false, 3, 0.5f ) );
    SW_EXPECT_EQUAL( 1.0f, ScavengerNetSessionComponentTestAccess::computeTalkGain( false, true, false, 3, 0.5f ) );
}

/** @brief [ScavengerGameModeTest] 판이 열리기 전의 명령은 거절한다 */
SW_TEST_CASE( ScavengerGameModeTest, CommandsBeforeTheExpeditionOpensAreRefused )
{
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<ScavengerGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_EXPECT_FALSE( pDirector->isAcceptingInput() );
    SW_EXPECT_FALSE( pDirector->submitCrewCommand( 0, ScavengerCommand{} ) );
}

/** @brief [ScavengerGameModeTest] 회사 위성이 아닌 위성을 회사로 적으면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( ScavengerGameModeTest, CompanyMustBeACompanyMoon )
{
    SW_EXPECT_LOG( "Scavenger.NoCompanyMoon" );
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "rust", false );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_EXPECT_FALSE( pDirector->isStarted() );
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 레버로 내리고, 이웃 칸으로만 걸으며, 지도에 없는 쪽의 이웃은 없다 */
SW_TEST_CASE( ScavengerGameModeTest, CrewLandsAndWalksToNeighbours )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", false );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    ScavengerCommand lever;
    lever._bLeverTriggered = SW_TRUE;
    SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, lever ) );
    SW_EXPECT_FALSE( pDirector->submitCrewCommand( 1, lever ) ); // 승무원은 하나다
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_EQUAL( ScavengerPhase::Landed, ScavengerGameModeComponentTestAccess::getPhase( *pDirector ) );
    SW_EXPECT_EQUAL( 3, ScavengerGameModeComponentTestAccess::getGroundScrapCount( *pDirector ) );
    SW_EXPECT_TRUE( ScavengerGameModeComponentTestAccess::isPlayerInShip( *pDirector ) );
    SW_EXPECT_TRUE( pDirector->findNeighborToward( 0, float2{ -1.0f, 0.0f } ).empty() );
    ScavengerCommand walk;
    walk._moveTo = pDirector->findNeighborToward( 0, float2{ 1.0f, 0.0f } );
    SW_EXPECT_TRUE( walk._moveTo == ScavengerFacility::getOutsideAreaID() );
    SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, walk ) );
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_FALSE( ScavengerGameModeComponentTestAccess::isPlayerInShip( *pDirector ) );
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 로컬 사용자가 떠난 승무원은 봇이 이어받는다. 승무원 0 은 늘 사람이고, 접속한 사람이 잡은 승무원의 받아 둔 명령은 지우지 않는다 */
SW_TEST_CASE( ScavengerGameModeTest, ReleasedCrewIsPlayedByTheBot )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", false );
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pDirector, "_crewCount", "2" ) );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    ScavengerCommand talk;
    talk._bTalkTriggered = SW_TRUE;
    SW_REQUIRE_TRUE( pDirector->submitCrewCommand( 1, talk ) );
    SW_EXPECT_TRUE( ScavengerGameModeComponentTestAccess::isHuman( *pDirector, 1 ) );
    pDirector->releaseCrew( 1 );
    pDirector->releaseCrew( 0 );
    pDirector->releaseCrew( 2 ); // 없는 승무원은 아무 일도 없다
    SW_EXPECT_FALSE( ScavengerGameModeComponentTestAccess::isHuman( *pDirector, 1 ) );
    SW_EXPECT_TRUE( ScavengerGameModeComponentTestAccess::isHuman( *pDirector, 0 ) );
    SW_EXPECT_TRUE( pDirector->takeCrewCommand( 1 ).isIdle() );

    pDirector->setRemoteSeats( 1u << 1u );
    SW_REQUIRE_TRUE( pDirector->submitCrewCommand( 1, talk ) );
    pDirector->releaseCrew( 1 ); // 이 화면의 둘째 패드가 없다 — 접속한 사람의 자리다
    SW_EXPECT_TRUE( ScavengerGameModeComponentTestAccess::isHuman( *pDirector, 1 ) );
    SW_EXPECT_FALSE( pDirector->takeCrewCommand( 1 ).isIdle() );
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 자동 플레이 봇 혼자 자물쇠 따개를 사고 잠긴 문을 열어 고철을 모두 싣고 회사에 팔아 할당량을 채우면 이기고, 번 돈이 결과로 나간다 */
SW_TEST_CASE( ScavengerGameModeTest, BotFillsTheQuota )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", true );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    constexpr int32 kMaxSteps = 3000;
    for ( int32 step = 0; step < kMaxSteps && pDirector->getMatchResult() == MatchResult::Ongoing; ++step )
    {
        manager.update( GameSeconds{ kScavengerGameModeStep } );
    }
    SW_EXPECT_EQUAL( MatchResult::Win, pDirector->getMatchResult() );
    vector<MinigameResultValue> listValue;
    pDirector->collectMinigameResult( listValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listValue.size() );
    SW_EXPECT_EQUAL( int64{ 51 }, listValue[0]._amount ); // 날씨로 두 배가 된 볼트 셋(60) + 넘긴 30 의 보너스(6) - 자물쇠 따개(15)
    SW_EXPECT_TRUE( pDirector->canUnlockDoor() );
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 착륙해 짐을 나르는 판의 상태를 다른 디렉터가 받으면 같은 바이트를 내고 이어서 이긴다 */
SW_TEST_CASE( ScavengerGameModeTest, StateRoundTripsMidExpedition )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", true );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    constexpr int32 kMidSteps = 40;
    for ( int32 step = 0; step < kMidSteps; ++step )
    {
        manager.update( GameSeconds{ kScavengerGameModeStep } );
    }
    Archive written;
    pDirector->writeState( written );

    GameObjectManager           restoredManager;
    ScavengerGameModeComponent* pRestored = ScavengerGameModeFixture::addDirector( restoredManager, "company", true );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_EQUAL( ScavengerPhase::Landed, ScavengerGameModeComponentTestAccess::getPhase( *pRestored ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    constexpr int32 kMaxSteps = 3000;
    for ( int32 step = 0; step < kMaxSteps && pRestored->getMatchResult() == MatchResult::Ongoing; ++step )
    {
        restoredManager.update( GameSeconds{ kScavengerGameModeStep } );
    }
    SW_EXPECT_EQUAL( MatchResult::Win, pRestored->getMatchResult() );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 걸음 전에 받아 둔 레버 누름은 상태와 함께 실려 복원한 디렉터의 다음 걸음이 착륙시킨다 */
SW_TEST_CASE( ScavengerGameModeTest, StateRoundTripsPendingPressIntoTheNextStep )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", false );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    ScavengerCommand lever;
    lever._bLeverTriggered = SW_TRUE;
    SW_REQUIRE_TRUE( pDirector->submitCrewCommand( 0, lever ) );
    Archive written;
    pDirector->writeState( written );

    GameObjectManager           restoredManager;
    ScavengerGameModeComponent* pRestored = ScavengerGameModeFixture::addDirector( restoredManager, "company", false );
    SW_REQUIRE_NOT_NULL( pRestored );
    restoredManager.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    restoredManager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_EQUAL( ScavengerPhase::Landed, ScavengerGameModeComponentTestAccess::getPhase( *pRestored ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *pDirector, *pRestored ) );
    restoredManager.endPlay();
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 궤도의 터미널은 크레딧으로 팔고, 모자라거나 재고가 없으면 거절하며, 자물쇠 따개가 없으면 잠긴 문이 열리지 않는다 */
SW_TEST_CASE( ScavengerGameModeTest, TerminalSellsInOrbit )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", false );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    SW_EXPECT_FALSE( pDirector->canUnlockDoor() );
    ScavengerCommand buy;
    buy._buyItemID = hashed_string( "boots" ); // 100 — 시작 크레딧 60 으로 모자란다
    SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, buy ) );
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_EQUAL( 60, pDirector->getCredits() );
    for ( int32 press = 0; press < 2; ++press )
    {
        buy._buyItemID = hashed_string( "lockpick" ); // 하나뿐이라 두 번째는 거절한다
        SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, buy ) );
        manager.update( GameSeconds{ kScavengerGameModeStep } );
        SW_EXPECT_EQUAL( 45, pDirector->getCredits() );
    }
    SW_EXPECT_TRUE( pDirector->canUnlockDoor() );
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 궤도의 터미널은 비용을 받고 다른 위성으로 돌리고, 모르는 위성은 거절하며, 레버는 고른 위성에 내린다 */
SW_TEST_CASE( ScavengerGameModeTest, TerminalRoutesToAnotherMoon )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", false );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    ScavengerCommand route;
    route._routeMoonID = hashed_string( "nowhere" );
    SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, route ) );
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_EQUAL( 60, pDirector->getCredits() );
    for ( int32 press = 0; press < 2; ++press )
    {
        route._routeMoonID = hashed_string( "far" ); // 이미 그 위성이면 값을 다시 받지 않는다
        SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, route ) );
        manager.update( GameSeconds{ kScavengerGameModeStep } );
        SW_EXPECT_EQUAL( 35, pDirector->getCredits() );
    }
    ScavengerCommand lever;
    lever._bLeverTriggered = SW_TRUE;
    SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, lever ) );
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_EQUAL( 5, ScavengerGameModeComponentTestAccess::getGroundScrapCount( *pDirector ) );
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 시계는 내려 있는 동안만 흐르고 이륙하면 다음 날 도착 시각이며, 위성의 날씨가 고철 값과 위협에 걸린다 */
SW_TEST_CASE( ScavengerGameModeTest, ClockRunsOnlyOnTheMoonAndWeatherScalesTheScrap )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", false );
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    const GameStateComponent* const pState = GameStateComponent::findOnOwner( *pDirector );
    SW_REQUIRE_NOT_NULL( pState );
    constexpr int32 kSteps = 30;
    for ( int32 step = 0; step < kSteps; ++step )
    {
        manager.update( GameSeconds{ kScavengerGameModeStep } );
    }
    SW_EXPECT_NEAR( 6.0f, pState->getClock().getHour(), 1.0e-3f );
    ScavengerCommand lever;
    lever._bLeverTriggered = SW_TRUE;
    SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, lever ) );
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_TRUE( pState->getWeather().getCurrent() == hashed_string( "eclipse" ) );
    SW_EXPECT_EQUAL( 200, pDirector->computeWeatherPercent( ScavengerExpedition::getScrapValueWeatherName() ) );
    SW_EXPECT_EQUAL( 300, pDirector->computeWeatherPercent( ScavengerExpedition::getThreatWeatherName() ) );
    SW_EXPECT_EQUAL( 60, pDirector->getExpedition().getFacility().computeGroundValue() ); // 볼트 셋 × 10 × 2
    for ( int32 step = 0; step < kSteps; ++step )
    {
        manager.update( GameSeconds{ kScavengerGameModeStep } );
    }
    SW_EXPECT_TRUE( pState->getClock().getHour() > 6.0f );
    SW_EXPECT_TRUE( pDirector->submitCrewCommand( 0, lever ) ); // 우주선을 떠나지 않았다
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_EQUAL( ScavengerPhase::InOrbit, ScavengerGameModeComponentTestAccess::getPhase( *pDirector ) );
    SW_EXPECT_EQUAL( 1, pState->getClock().getDay() );
    SW_EXPECT_NEAR( 6.0f, pState->getClock().getHour(), 1.0e-2f );
    manager.endPlay();
}

/** @brief [ScavengerGameModeTest] 위협은 내려 있는 동안만 스폰 표에서 실내 · 실외에 하나씩 나오고, 이륙하면 사라진다 */
SW_TEST_CASE( ScavengerGameModeTest, ThreatsComeOutOfTheTableOnlyOnTheMoon )
{
    ScavengerGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    constexpr const utf8* kQuickThreats = R"(<SpawnTable budgetPerMinute="60" maxBudget="1" startBudget="0" refund="false"><Entry id="lurker" cost="1" weight="1" max="1" tags="Indoor"/><Entry id="hound" cost="1" weight="1" max="1" tags="Outdoor"/></SpawnTable>)"; // 1 초 안에 하나씩
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._domain.makeDiskPath( "scavenger/data/quick.spawns.xml" ), kQuickThreats ).has_value() );
    game::ScopedGameScope       scopedScope( fixture._scope );
    GameObjectManager           manager;
    ScavengerGameModeComponent* pDirector = ScavengerGameModeFixture::addDirector( manager, "company", false );
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pDirector, "_threatTable", test::ScopedScratchDomain::makeID( "scavenger/data/quick.spawns.xml" ).str() ) );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->isStarted() );
    constexpr int32 kSteps = 60;
    for ( int32 step = 0; step < kSteps; ++step )
    {
        manager.update( GameSeconds{ kScavengerGameModeStep } );
    }
    SW_EXPECT_TRUE( pDirector->getThreats().empty() ); // 궤도에서는 나오지 않는다

    ScavengerCommand lever;
    lever._bLeverTriggered = SW_TRUE;
    SW_REQUIRE_TRUE( pDirector->submitCrewCommand( 0, lever ) );
    for ( int32 step = 0; step < kSteps; ++step )
    {
        manager.update( GameSeconds{ kScavengerGameModeStep } );
    }
    SW_REQUIRE_EQUAL( size_t{ 2 }, pDirector->getThreats().size() );
    for ( const ScavengerThreat& threat : pDirector->getThreats() )
    {
        SW_EXPECT_EQUAL( threat._entryID == hashed_string( "lurker" ), threat._bIndoor == SW_TRUE );
        SW_EXPECT_EQUAL( threat._bIndoor == SW_FALSE, threat._areaID == ScavengerFacility::getOutsideAreaID() );
    }

    SW_REQUIRE_TRUE( pDirector->submitCrewCommand( 0, lever ) ); // 우주선을 떠나지 않았다
    manager.update( GameSeconds{ kScavengerGameModeStep } );
    SW_EXPECT_EQUAL( ScavengerPhase::InOrbit, ScavengerGameModeComponentTestAccess::getPhase( *pDirector ) );
    SW_EXPECT_TRUE( pDirector->getThreats().empty() );
    manager.endPlay();
}

SW_TEST_FILE_END()
