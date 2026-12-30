#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternEncounter.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWesternEncounter )

// WesternEncounterTest — 매복 구성 표(SpawnTable)가 누가 몇이나 서는지 정하고, 카탈로그의 <Raider> 가 피해와 값을 정한다. 씬 없이 돈다. 키트 Game_OpenWorldWestern(nogpu).

using namespace sw;

namespace
{
    constexpr const utf8* kEncounterCatalogXML = R"(<WesternCatalog currency="Dollar">
  <Raider id="rustler" damage="2" reward="12"/>
  <Raider id="gunhand" damage="4" reward="26"/>
</WesternCatalog>)";

    // 시작 예산 4 가 상한까지의 비용 합(1 + 1 + 2)과 같아, 감독이 어느 차례로 고르든 소몰이 도둑 둘과 총잡이 하나가 선다. 더 쌓이는 예산은 없다.
    constexpr const utf8* kEncounterTableXML = R"(<SpawnTable budgetPerMinute="0" maxBudget="4" startBudget="4">
  <Entry id="rustler" cost="1" weight="3" max="2"/>
  <Entry id="gunhand" cost="2" weight="1" max="1"/>
</SpawnTable>)";

    constexpr const utf8* kStrangerTableXML = R"(<SpawnTable budgetPerMinute="0" maxBudget="1" startBudget="1">
  <Entry id="stranger" cost="1"/>
</SpawnTable>)";

    /** @brief 카탈로그와 구성 표를 빌려 주는 판입니다. */
    struct EncounterFixture
    {
        WesternCatalog _catalog{};
        SpawnTable     _table{};

        explicit EncounterFixture( const utf8* pTableXML = kEncounterTableXML )
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kEncounterCatalogXML, "WesternEncounterTest" ) );
            SW_REQUIRE_TRUE( _table.loadFromDetachedText( pTableXML, "WesternEncounterTestTable" ) );
        }
    };
} // namespace

/** @brief [WesternEncounterTest] 터지기 전에는 아무도 서지 않고, 터지면 구성 표대로 서서 종류마다의 피해를 합쳐 준다. 쓰러뜨린 값의 합은 구성이 정한다 */
SW_TEST_CASE( WesternEncounterTest, CompositionTableSetsWhoStandsAndWhatTheyCost )
{
    EncounterFixture               fixture;
    optional<WesternEncounter> encounter = WesternEncounter::make( fixture._catalog, fixture._table, 7 );
    SW_REQUIRE_TRUE( encounter.has_value() );
    SW_EXPECT_FALSE( encounter->isTriggered() );
    SW_EXPECT_EQUAL( 0, encounter->getAliveCount() );
    SW_EXPECT_FALSE( encounter->defeatOne().has_value() );

    // 소몰이 도둑 둘(초당 2)과 총잡이 하나(초당 4)가 반 초 동안
    SW_EXPECT_NEAR( 4.0f, encounter->update( GameSeconds{ 0.5f } ), 0.001f );
    SW_EXPECT_TRUE( encounter->isTriggered() );
    SW_EXPECT_EQUAL( 3, encounter->getAliveCount() );

    int32 rewardTotal = 0;
    for ( int32 defeatIndex = 0; defeatIndex < 3; ++defeatIndex )
    {
        const optional<int32> reward = encounter->defeatOne();
        SW_REQUIRE_TRUE( reward.has_value() );
        SW_EXPECT_TRUE( *reward == 12 || *reward == 26 );
        rewardTotal += *reward;
    }
    SW_EXPECT_EQUAL( 50, rewardTotal );
    SW_EXPECT_EQUAL( 0, encounter->getAliveCount() );
    SW_EXPECT_FALSE( encounter->defeatOne().has_value() );
    // 예산이 다시 쌓이지 않는 표라 쓰러진 뒤에는 아무도 다시 서지 않는다
    SW_EXPECT_NEAR( 0.0f, encounter->update( GameSeconds{ 60.0f } ), 0.001f );
    SW_EXPECT_EQUAL( 0, encounter->getAliveCount() );
}

/** @brief [WesternEncounterTest] 감독은 살아 있는 스폰 id 의 표 항목을 답하고, 사라졌다고 알린 id 는 모른다(쓰러뜨린 종류를 알림에서 읽지 않는 길) */
SW_TEST_CASE( WesternEncounterTest, DirectorAnswersTheEntryOfALiveSpawn )
{
    EncounterFixture fixture;
    SpawnDirector    director;
    director.initialize( &fixture._table, 7 );
    (void)director.update( 0.5f );
    vector<uint32> listAlive;
    director.collectAliveSpawnIDs( listAlive );
    SW_REQUIRE_TRUE( listAlive.size() == 3 );
    int32 cheapEntryCount = 0;
    for ( const uint32 spawnID : listAlive )
    {
        const SpawnEntryDef* const pEntry = director.findAliveEntry( spawnID );
        SW_REQUIRE_TRUE( pEntry != nullptr );
        cheapEntryCount += pEntry->_id == hashed_string( "rustler" ) ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 2, cheapEntryCount );
    SW_REQUIRE_TRUE( director.notifyDespawned( listAlive.front() ) );
    SW_EXPECT_TRUE( director.findAliveEntry( listAlive.front() ) == nullptr );
}

/**
 * @brief [WesternEncounterTest] 결함: 감독 상태가 살아 있는 것과 골라 둔 것을 표의 자리로 들어, 항목 차례만 바뀐 표로 읽으면 다른 종류가 되었다
 * @details 항목 수가 같아 읽기 검사도 지나갔다. 차례가 바뀌고 항목이 늘어도 스폰 id 마다 같은 종류여야 하고, 들고 있는 항목이 빠진 표는 거절한다.
 */
SW_TEST_CASE( WesternEncounterTest, LiveSpawnsKeepTheirEntryWhenTheTableIsReordered )
{
    EncounterFixture fixture;
    SpawnDirector    director;
    director.initialize( &fixture._table, 7 );
    (void)director.update( 0.5f );
    vector<uint32> listAlive;
    director.collectAliveSpawnIDs( listAlive );
    SW_REQUIRE_TRUE( listAlive.size() == 3 );
    Archive written;
    director.writeState( written );

    EncounterFixture reordered{ R"(<SpawnTable budgetPerMinute="0" maxBudget="4" startBudget="4">
  <Entry id="stranger" cost="1"/>
  <Entry id="gunhand" cost="2" weight="1" max="1"/>
  <Entry id="rustler" cost="1" weight="3" max="2"/>
</SpawnTable>)" };
    SpawnDirector loaded;
    loaded.initialize( &reordered._table, 7 );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( loaded.readState( reading ) );
    for ( const uint32 spawnID : listAlive )
    {
        const SpawnEntryDef* const pSaved  = director.findAliveEntry( spawnID );
        const SpawnEntryDef* const pLoaded = loaded.findAliveEntry( spawnID );
        SW_REQUIRE_TRUE( pSaved != nullptr && pLoaded != nullptr );
        SW_EXPECT_TRUE( pSaved->_id == pLoaded->_id );
    }
    SW_EXPECT_EQUAL( 2, loaded.getAliveCount( hashed_string( "rustler" ) ) );
    SW_EXPECT_EQUAL( 1, loaded.getAliveCount( hashed_string( "gunhand" ) ) );

    EncounterFixture withoutEntry{ kStrangerTableXML };
    SpawnDirector    refused;
    refused.initialize( &withoutEntry._table, 7 );
    Archive readingAgain( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( refused.readState( readingAgain ) );
    SW_EXPECT_EQUAL( 0, refused.getTotalAliveCount() );
}

/** @brief [WesternEncounterTest] 선 습격자는 상태 왕복 뒤에도 서 있고, 씨앗이 같으면 쓰러지는 차례의 값도 같다 */
SW_TEST_CASE( WesternEncounterTest, StandingRaidersSurviveAStateRoundTrip )
{
    EncounterFixture               fixture;
    optional<WesternEncounter> saved = WesternEncounter::make( fixture._catalog, fixture._table, 7 );
    SW_REQUIRE_TRUE( saved.has_value() );
    (void)saved->update( GameSeconds{ 0.5f } );
    SW_REQUIRE_TRUE( saved->defeatOne().has_value() );
    Archive written;
    saved->writeState( written );

    optional<WesternEncounter> loaded = WesternEncounter::make( fixture._catalog, fixture._table, 7 );
    SW_REQUIRE_TRUE( loaded.has_value() );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( loaded->readState( reading ) );
    SW_EXPECT_TRUE( loaded->isTriggered() );
    SW_EXPECT_EQUAL( 2, loaded->getAliveCount() );
    const optional<int32> savedReward  = saved->defeatOne();
    const optional<int32> loadedReward = loaded->defeatOne();
    SW_REQUIRE_TRUE( savedReward.has_value() );
    SW_REQUIRE_TRUE( loadedReward.has_value() );
    SW_EXPECT_EQUAL( *savedReward, *loadedReward );
}

/** @brief [WesternEncounterTest] 구성 표의 항목이 카탈로그의 습격자가 아니면 매복을 열지 않는다 */
SW_TEST_CASE( WesternEncounterTest, EntryThatIsNoRaiderRefusesToOpen )
{
    SW_EXPECT_LOG( "WesternEncounter.EntryNotRaider" );
    EncounterFixture fixture{ kStrangerTableXML };
    SW_EXPECT_FALSE( WesternEncounter::make( fixture._catalog, fixture._table, 7 ).has_value() );
}

/**
 * @brief [WesternEncounterTest] 결함: 카탈로그 표의 칸으로 읽는 스키마 정의 줄(구성 표의 `<Entry>`)에 적힌 자식 원소가 말없이 버려졌다 — 칸이 아닌 자식은 오류이고 표를 읽지 않는다
 * @details 표의 칸 읽기(`GameDataValueReader`)가 보는 판정이라 스키마로 읽는 모든 표 칸 줄에 같다. 자식이 없는 같은 줄은 위 테스트들이 읽는다.
 */
SW_TEST_CASE( WesternEncounterTest, UnknownChildOfATableRowFailsTheRead )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "SpawnDirector.SpawnTableInvalidParams" );
    SpawnTable table;
    SW_EXPECT_FALSE( table.loadFromDetachedText( R"(<SpawnTable budgetPerMinute="0" maxBudget="1" startBudget="1"><Entry id="stranger" cost="1"><Reward gold="3"/></Entry></SpawnTable>)",
                                                 "WesternEncounterTestTable" ) );
    SW_EXPECT_TRUE( table.getEntries().empty() );
}

SW_TEST_FILE_END()
