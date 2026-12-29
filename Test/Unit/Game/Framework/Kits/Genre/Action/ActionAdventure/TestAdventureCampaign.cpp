// AdventureCampaignTest — 액션 어드벤처 한 판의 규칙(nogpu): 지역 표 읽기와 거절, 진입 → 봉화 → 클리어 → 퀘스트 보상(지갑 · 하트), 야영지 · 쓰러짐, 저장 왕복,
// 확장 팩 퀘스트가 든 일지를 확장 팩 없는 표로 불러도 기본 진행이 이어지는 승계.
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureCampaign.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitalsTestAccess.h"

SW_TEST_FILE_BEGIN( TestAdventureCampaign )

using namespace sw;

namespace
{
    constexpr const utf8* kRegionXML = R"(<AdventureRegionCatalog>
  <Region id="hearth" min="-10,-10" max="10,10" respawn="0,0" startQuest="oath" visitedFlag="adventureTest.visited.hearth"><Camp id="hearth_camp" at="0,2"/></Region>
  <Region id="ridge" min="10,-10" max="30,10" respawn="12,0" visitedFlag="adventureTest.visited.ridge" beaconFlag="adventureTest.beacon.ridge" clearedFlag="adventureTest.cleared.ridge">
    <Beacon id="ridge_beacon" at="20,6"/><Hall monster="imp" at="22,0"/><Boss monster="warden" at="26,0"/>
  </Region>
</AdventureRegionCatalog>)";

    constexpr const utf8* kBaseQuestXML = R"(<QuestCatalog>
  <Quest id="oath">
    <Stage id="reach" next="light"><Objective type="Enter" target="ridge"/></Stage>
    <Stage id="light" next="defeat"><Objective type="Light" target="ridge_beacon"/></Stage>
    <Stage id="defeat" next="done"><Objective type="DefeatSpecies" target="warden"/></Stage>
    <Stage id="done" complete="true"><Reward gold="50" heart="1"/></Stage>
  </Quest>
</QuestCatalog>)";

    /** @brief 확장 팩이 층으로 더한 뒤의 표(기본 퀘스트 + 확장 퀘스트)와 같은 내용입니다. */
    constexpr const utf8* kExpandedQuestXML = R"(<QuestCatalog>
  <Quest id="oath">
    <Stage id="reach" next="light"><Objective type="Enter" target="ridge"/></Stage>
    <Stage id="light" next="defeat"><Objective type="Light" target="ridge_beacon"/></Stage>
    <Stage id="defeat" next="done"><Objective type="DefeatSpecies" target="warden"/></Stage>
    <Stage id="done" complete="true"><Reward gold="50" heart="1"/></Stage>
  </Quest>
  <Quest id="tide" requires="oath">
    <Stage id="dive" next="done"><Objective type="DefeatSpecies" target="lurker"/></Stage>
    <Stage id="done" complete="true"><Reward gold="80"/></Stage>
  </Quest>
</QuestCatalog>)";

    struct AdventureCampaignTestInternal
    {
        static AdventureVitalsRules makeVitals()
        {
            AdventureVitalsRules settings;
            settings._maxHeartCount   = 10;
            settings._startHeartCount = 3;
            return settings;
        }

        /** @brief `kRegionXML` 을 읽습니다. 지역 깃발 칸이 읽는 플래그를 먼저 선언한다. */
        static bool loadRegions( AdventureRegionCatalog& outRegions )
        {
            test::declareTestFlags( { "adventureTest.visited.hearth", "adventureTest.visited.ridge", "adventureTest.beacon.ridge", "adventureTest.cleared.ridge" } );
            return outRegions.loadFromDetachedText( kRegionXML, "AdventureCampaignTest" );
        }
    };
} // namespace

/** @brief [AdventureCampaignTest] 지역 표: 경계 · 자리 · 전투를 읽고, 자리로 지역을 찾는다. 겹치거나 자리가 경계 밖인 지역이 있으면 표를 거절한다 */
SW_TEST_CASE( AdventureCampaignTest, RegionCatalogReadsAndRejects )
{
    AdventureRegionCatalog regions;
    SW_REQUIRE_TRUE( AdventureCampaignTestInternal::loadRegions( regions ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, regions.getCount() );
    const AdventureRegionDef* pRidge = regions.find( hashed_string( "ridge" ) );
    SW_REQUIRE_TRUE( pRidge != nullptr );
    SW_EXPECT_TRUE( pRidge->hasEncounter() );
    SW_EXPECT_EQUAL( size_t{ 1 }, pRidge->_bossSpawns.size() );
    SW_EXPECT_TRUE( regions.findAt( float2{ 25.0f, 0.0f } ) == pRidge );
    SW_EXPECT_TRUE( regions.findAt( float2{ 40.0f, 0.0f } ) == nullptr );
    SW_EXPECT_TRUE( regions.find( hashed_string( "hearth" ) )->_startQuests.size() == 1 );

    // 틀린 지역이 하나라도 있으면 표 전체가 로드 실패다. 맞는 앞 지역 a 도 남지 않는다
    AdventureRegionCatalog overlapping;
    SW_EXPECT_LOG( "Adventure.RegionOverlap" );
    SW_EXPECT_LOG( "Adventure.RegionSkipped" );
    SW_EXPECT_FALSE( overlapping.loadFromDetachedText( R"(<AdventureRegionCatalog>
      <Region id="a" min="0,0" max="10,10" respawn="1,1" visitedFlag="adventureTest.visited.hearth"/>
      <Region id="b" min="5,5" max="20,20" respawn="15,15" visitedFlag="adventureTest.visited.ridge"/>
    </AdventureRegionCatalog>)",
                                                       "AdventureCampaignTest" ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, overlapping.getCount() );

    AdventureRegionCatalog outside;
    SW_EXPECT_LOG( "Adventure.RegionPointOutside" );
    SW_EXPECT_LOG( "Adventure.RegionSkipped" );
    // 틀린 원소의 오류가 까닭을 말했으므로 빈 표 경고(XMLCatalog.NoEntries)는 따로 내지 않는다(XMLCatalogLoader::finishRoot)
    SW_EXPECT_FALSE( outside.loadFromDetachedText( R"(<AdventureRegionCatalog><Region id="a" min="0,0" max="10,10" respawn="1,1" visitedFlag="adventureTest.visited.hearth"><Camp id="c" at="50,50"/></Region></AdventureRegionCatalog>)",
                                                   "AdventureCampaignTest" ) );
}

/** @brief [AdventureCampaignTest] 진입이 퀘스트를 받고 세고, 봉화 · 클리어가 단계를 넘겨 끝내며, 끝 단계의 보상이 지갑과 하트 그릇으로 간다 */
SW_TEST_CASE( AdventureCampaignTest, RegionLoopCompletesTheQuest )
{
    AdventureRegionCatalog regions;
    QuestCatalog           quests;
    SW_REQUIRE_TRUE( AdventureCampaignTestInternal::loadRegions( regions ) );
    SW_REQUIRE_TRUE( quests.loadFromDetachedText( kBaseQuestXML, "AdventureCampaignTest" ) );
    QuestLog  log{ quests };
    GameFlags flags;
    Wallet    wallet;
    AdventureCampaign campaign;
    SW_REQUIRE_TRUE( campaign.initialize( AdventureCampaignTestInternal::makeVitals(), hashed_string( "hearth" ) ) );
    const AdventureRegionDef& hearth = *regions.find( hashed_string( "hearth" ) );
    const AdventureRegionDef& ridge  = *regions.find( hashed_string( "ridge" ) );

    SW_EXPECT_TRUE( campaign.enterRegion( hearth, log, flags ) ); // 받는다
    SW_EXPECT_TRUE( log.getStatus( hashed_string( "oath" ) ) == QuestStatus::Active );
    SW_EXPECT_FALSE( campaign.enterRegion( hearth, log, flags ) ); // 두 번째 진입은 처음이 아니다
    SW_EXPECT_TRUE( campaign.enterRegion( ridge, log, flags ) );
    SW_EXPECT_FALSE( campaign.lightBeacon( hearth, log, flags ) ); // 봉화가 없는 지역
    SW_EXPECT_TRUE( campaign.lightBeacon( ridge, log, flags ) );
    SW_EXPECT_FALSE( campaign.lightBeacon( ridge, log, flags ) ); // 이미 켰다
    SW_EXPECT_TRUE( ridge.isBeaconLit( flags ) );
    SW_EXPECT_FALSE( ridge.isEncounterCleared( flags ) );
    campaign.clearEncounter( ridge, log, flags );
    SW_EXPECT_TRUE( ridge.isEncounterCleared( flags ) );
    SW_EXPECT_TRUE( log.getStatus( hashed_string( "oath" ) ) == QuestStatus::Completed );

    vector<QuestEvent> events;
    log.pollEvents( events );
    SW_EXPECT_EQUAL( 1, campaign.applyQuestEvents( events, wallet, hashed_string( "Ruby" ) ) );
    SW_EXPECT_EQUAL( int64{ 50 }, wallet.getBalance( hashed_string( "Ruby" ) ) );
    SW_EXPECT_EQUAL( 4, campaign.getVitals().getHeartCount() );
}

/** @brief [AdventureCampaignTest] 퀘스트 보상의 지구력 그릇 · 두 배 마법이 몸에 들어가고, 더 늘릴 수 없으면 경고한다 */
SW_TEST_CASE( AdventureCampaignTest, StaminaAndMagicRewardsGrowTheBody )
{
    AdventureVitalsRules settings = AdventureCampaignTestInternal::makeVitals();
    settings._staminaVesselMax    = settings._staminaVessel * 2.0f;
    AdventureCampaign campaign;
    SW_REQUIRE_TRUE( campaign.initialize( settings, hashed_string( "hearth" ) ) );
    Wallet              wallet;
    const hashed_string stamina( AdventureCampaign::kRewardStamina );
    const hashed_string magic( AdventureCampaign::kRewardMagic );
    campaign.applyReward( stamina, 2, wallet, hashed_string( "Ruby" ), "AdventureCampaignTest" );
    const float32 grownMax = settings._staminaMax + settings._staminaVesselMax;
    SW_EXPECT_NEAR( grownMax, campaign.getVitals().getStaminaMax(), 0.001f );
    SW_EXPECT_LOG( "Adventure.StaminaAtLimit" );
    campaign.applyReward( stamina, 1, wallet, hashed_string( "Ruby" ), "AdventureCampaignTest" );
    SW_EXPECT_NEAR( grownMax, campaign.getVitals().getStaminaMax(), 0.001f );

    campaign.applyReward( magic, 1, wallet, hashed_string( "Ruby" ), "AdventureCampaignTest" );
    SW_EXPECT_LOG( "Adventure.MagicAtLimit" );
    campaign.applyReward( magic, 1, wallet, hashed_string( "Ruby" ), "AdventureCampaignTest" );
}

/** @brief [AdventureCampaignTest] 진행 깃발은 지역 표가 적은 선언된 플래그다. 클리어는 그 지역의 `clearedFlag` 를 세운다 */
SW_TEST_CASE( AdventureCampaignTest, RegionFlagsRecordProgress )
{
    AdventureRegionCatalog regions;
    QuestCatalog           quests;
    SW_REQUIRE_TRUE( AdventureCampaignTestInternal::loadRegions( regions ) );
    SW_REQUIRE_TRUE( quests.loadFromDetachedText( kBaseQuestXML, "AdventureCampaignTest" ) );
    QuestLog  log{ quests };
    GameFlags flags;
    AdventureCampaign campaign;
    SW_REQUIRE_TRUE( campaign.initialize( AdventureCampaignTestInternal::makeVitals(), hashed_string( "hearth" ) ) );
    const AdventureRegionDef& ridge = *regions.find( hashed_string( "ridge" ) );
    SW_EXPECT_TRUE( ridge._clearedFlag.getName() == hashed_string( "adventureTest.cleared.ridge" ) );
    campaign.clearEncounter( ridge, log, flags );
    SW_EXPECT_TRUE( flags.hasFlag( ridge._clearedFlag ) );
    SW_EXPECT_TRUE( ridge.isEncounterCleared( flags ) );
    SW_EXPECT_FALSE( ridge.isVisited( flags ) );
}

/**
 * @brief [AdventureCampaignTest] 지역 깃발 칸은 플래그 표에 선언된 이름만 읽힌다(오타는 로드 오류). 봉화 · 전투가 있는 지역은 그 깃발이 없으면 넣지 않는다
 */
SW_TEST_CASE( AdventureCampaignTest, RegionFlagsMustBeDeclaredAndPresent )
{
    test::declareTestFlags( { "adventureTest.visited.hearth" } );
    SW_EXPECT_LOG( "FlagRegistry.Undeclared" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Adventure.RegionBeaconFlagMissing" );
    SW_EXPECT_LOG( "Adventure.RegionClearedFlagMissing" );
    SW_EXPECT_LOG( "Adventure.RegionSkipped" );
    AdventureRegionCatalog regions;
    SW_EXPECT_FALSE( regions.loadFromDetachedText( R"(<AdventureRegionCatalog>
      <Region id="typo" min="0,0" max="10,10" respawn="1,1" visitedFlag="adventureTest.visited.heart"/>
      <Region id="beacon" min="10,0" max="20,10" respawn="11,1" visitedFlag="adventureTest.visited.hearth"><Beacon id="b" at="12,2"/></Region>
      <Region id="fight" min="20,0" max="30,10" respawn="21,1" visitedFlag="adventureTest.visited.hearth"><Boss monster="m" at="22,2"/></Region>
      <Region id="fine" min="30,0" max="40,10" respawn="31,1" visitedFlag="adventureTest.visited.hearth"/>
    </AdventureRegionCatalog>)",
                                                  "AdventureCampaignTest" ) );
    SW_EXPECT_TRUE( regions.find( hashed_string( "typo" ) ) == nullptr );
    SW_EXPECT_TRUE( regions.find( hashed_string( "beacon" ) ) == nullptr );
    SW_EXPECT_TRUE( regions.find( hashed_string( "fight" ) ) == nullptr );
    SW_EXPECT_TRUE( regions.find( hashed_string( "fine" ) ) == nullptr ); // 틀린 지역이 있으면 파일째 거절한다(전부 아니면 없음)

    // 선언된 깃발만 쓴 파일은 그대로 읽힌다
    AdventureRegionCatalog fineOnly;
    SW_REQUIRE_TRUE( fineOnly.loadFromDetachedText( R"(<AdventureRegionCatalog>
      <Region id="fine" min="30,0" max="40,10" respawn="31,1" visitedFlag="adventureTest.visited.hearth"/>
    </AdventureRegionCatalog>)",
                                                    "AdventureCampaignTest" ) );
    SW_REQUIRE_TRUE( fineOnly.find( hashed_string( "fine" ) ) != nullptr );
    SW_EXPECT_TRUE( fineOnly.find( hashed_string( "fine" ) )->_visitedFlag.getName() == hashed_string( "adventureTest.visited.hearth" ) );
}

/** @brief [AdventureCampaignTest] 야영지에서 쉬면 체력이 차고 일어설 지역이 그곳이 된다. 쓰러진 뒤 일어서면 체력이 다시 찬다. 몸 · 일어설 지역은 저장 왕복한다 */
SW_TEST_CASE( AdventureCampaignTest, CampFallAndStateRoundTrip )
{
    AdventureRegionCatalog regions;
    SW_REQUIRE_TRUE( AdventureCampaignTestInternal::loadRegions( regions ) );
    AdventureCampaign campaign;
    SW_REQUIRE_TRUE( campaign.initialize( AdventureCampaignTestInternal::makeVitals(), hashed_string( "ridge" ) ) );
    const int32 fullQuarters = AdventureVitalsTestAccess::getMaxHealthQuarters( campaign.getVitals() );
    SW_EXPECT_FALSE( campaign.getVitals().applyDamage( 5 ) );
    SW_EXPECT_EQUAL( fullQuarters - 5, campaign.getVitals().computeHealthQuarters() );
    SW_EXPECT_FALSE( campaign.restAtCamp( *regions.find( hashed_string( "ridge" ) ) ) ); // 야영지가 없다
    SW_REQUIRE_TRUE( campaign.restAtCamp( *regions.find( hashed_string( "hearth" ) ) ) );
    SW_EXPECT_EQUAL( fullQuarters, campaign.getVitals().computeHealthQuarters() );
    SW_EXPECT_TRUE( campaign.getRespawnRegion() == hashed_string( "hearth" ) );

    SW_EXPECT_TRUE( campaign.getVitals().applyDamage( fullQuarters ) );
    SW_EXPECT_TRUE( AdventureVitalsTestAccess::isDead( campaign.getVitals() ) );
    SW_REQUIRE_TRUE( campaign.getVitals().revive() );
    SW_EXPECT_EQUAL( fullQuarters, campaign.getVitals().computeHealthQuarters() );
    SW_EXPECT_FALSE( campaign.getVitals().applyDamage( 3 ) );

    Archive archive;
    campaign.writeState( archive );
    AdventureCampaign restored;
    SW_REQUIRE_TRUE( restored.initialize( AdventureCampaignTestInternal::makeVitals(), hashed_string( "ridge" ) ) );
    Archive reading( archive.getData(), archive.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( fullQuarters - 3, restored.getVitals().computeHealthQuarters() );
    SW_EXPECT_TRUE( restored.getRespawnRegion() == hashed_string( "hearth" ) );
}

/**
 * @brief [AdventureCampaignTest] 승계: 기본 판의 일지를 확장 팩이 더한 표로 열면 기본 진행이 그대로이고 확장 퀘스트는 처음부터 받을 수 있다.
 *        확장 판의 일지를 확장 팩 없는 표로 열면 확장 퀘스트만 경고와 함께 버리고 기본 진행은 이어진다(일지 전체를 막지 않는다).
 */
SW_TEST_CASE( AdventureCampaignTest, QuestLogCarriesAcrossTheExpansion )
{
    QuestCatalog baseQuests;
    QuestCatalog expandedQuests;
    SW_REQUIRE_TRUE( baseQuests.loadFromDetachedText( kBaseQuestXML, "AdventureCampaignTest" ) );
    SW_REQUIRE_TRUE( expandedQuests.loadFromDetachedText( kExpandedQuestXML, "AdventureCampaignTest" ) );

    QuestLog baseLog{ baseQuests };
    SW_REQUIRE_TRUE( baseLog.start( hashed_string( "oath" ), 0 ) == QuestStartResult::Ok );
    (void)baseLog.notify( hashed_string( "Enter" ), hashed_string( "ridge" ) );
    (void)baseLog.notify( hashed_string( "Light" ), hashed_string( "ridge_beacon" ) );
    (void)baseLog.notify( hashed_string( "DefeatSpecies" ), hashed_string( "warden" ) );
    SW_REQUIRE_TRUE( baseLog.getStatus( hashed_string( "oath" ) ) == QuestStatus::Completed );
    Archive baseSave;
    baseLog.writeState( baseSave );

    QuestLog expandedLog{ expandedQuests };
    Archive baseReading( baseSave.getData(), baseSave.getSize() );
    SW_REQUIRE_TRUE( expandedLog.readState( baseReading ) );
    SW_EXPECT_TRUE( expandedLog.getStatus( hashed_string( "oath" ) ) == QuestStatus::Completed );
    SW_REQUIRE_TRUE( expandedLog.start( hashed_string( "tide" ), 0 ) == QuestStartResult::Ok ); // 선행 퀘스트(oath)가 이어져 받을 수 있다
    Archive expandedSave;
    expandedLog.writeState( expandedSave );

    QuestLog backLog{ baseQuests };
    Archive readingExpanded( expandedSave.getData(), expandedSave.getSize() );
    SW_EXPECT_LOG( "QuestLog.QuestLogSavedQuestNot" );
    SW_REQUIRE_TRUE( backLog.readState( readingExpanded ) );
    SW_EXPECT_TRUE( backLog.getStatus( hashed_string( "oath" ) ) == QuestStatus::Completed );
    SW_EXPECT_TRUE( backLog.getStatus( hashed_string( "tide" ) ) == QuestStatus::NotStarted );
}

SW_TEST_FILE_END()
