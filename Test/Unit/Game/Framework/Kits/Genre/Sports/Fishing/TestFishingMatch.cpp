// FishingMatchTest — 낚시 대회 규칙: 던진 세기가 깊이와 무게를 정하고, 감기만 하면 줄이 끊어지고 놓기만 하면 놓치며, 시간이 다하면 무게로 순위가 나고, 같은 시드는 같은 판이다(nogpu).
#include "pch.h"

#include "Core/Base/Constants.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingMatch.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"

SW_TEST_FILE_BEGIN( TestFishingMatch )

using namespace sw;

namespace
{
    constexpr const utf8* kFishingXML = R"(<Fishing>
  <Rules timeLimit="20" season="Spring" hour="8" rain="false" chargeTime="1" biteWindow="0.5" recastDelay="0.5"/>
  <Rod castDistance="10" reelSpeed="5" runSpeed="1" tiredPull="1" hookTension="0.5" easeRate="1" slackTension="0.1" slackTime="0.5"/>
  <Zone id="near" fromDistance="0" depth="0" minBiteDelay="0.2" maxBiteDelay="0.4" minSize="0" maxSize="0.5"/>
  <Zone id="far" fromDistance="5" depth="5" minBiteDelay="0.2" maxBiteDelay="0.4" minSize="0.5" maxSize="1"/>
  <Rival id="mira" castPower="0.2" castError="0.1" reactionTime="0.1" reactionError="0.1" easeTension="0.9" reelTension="0.3"/>
</Fishing>)";

    constexpr const utf8* kWeakFishXML = R"(<ItemCatalog>
  <Item id="glasscarp"><Fish/><FishFight minGram="100" maxGram="200" strength="0.1" stamina="5"/></Item>
  <Item id="stormgar"><Fish rainOnly="true"/></Item>
</ItemCatalog>)";

    constexpr const utf8* kStrongFishXML = R"(<ItemCatalog><Item id="ironpike"><Fish/><FishFight minGram="100" maxGram="200" strength="5" stamina="5"/></Item></ItemCatalog>)";

    constexpr float32 kStep   = constant::time::kDefaultFixedStepSeconds;
    constexpr uint32  kSeed   = 7;
    constexpr int32   kPlayer = 0;
    constexpr int32   kRival  = 1;

    /** @brief 카탈로그 둘과 판 하나입니다. 사람과 상대 모두 버튼에서 손을 뗀 채 시작합니다. */
    struct FishingMatchFixture
    {
        FishingCatalog       _catalog{};
        ItemCatalog          _items{};
        FishingMatch         _match{};
        vector<FishingEvent> _listEvent{};

        [[nodiscard]] bool open( const utf8* pItemXML )
        {
            const bool bLoaded = _catalog.loadFromDetachedText( kFishingXML, "FishingMatchTest" ) && _items.loadFromDetachedText( pItemXML, "FishingMatchTest" );
            if ( bLoaded == false || _match.initialize( _catalog, _items, kSeed ) == false )
                return false;
            _match.start();
            return true;
        }

        void run( bool bHeld, int32 stepCount )
        {
            _match.setInput( kPlayer, bHeld );
            for ( int32 index = 0; index < stepCount; ++index )
            {
                _match.update( GameSeconds{ kStep } );
            }
            for ( const FishingEvent& event : _match.takeEvents() )
            {
                _listEvent.push_back( event );
            }
        }

        const FishingParticipant& getPlayer() const { return _match.getParticipants()[static_cast<size_t>( kPlayer )]; }

        /** @brief 세기 @p power 로 던지고 입질까지 기다립니다. 입질이 오지 않으면 false 입니다. */
        [[nodiscard]] bool castUntilBite( float32 power )
        {
            run( true, 1 );
            while ( _match.getCastPower( kPlayer ) < power )
            {
                run( true, 1 );
            }
            run( false, 1 );
            while ( getPlayer()._phase == FishingPhase::Waiting && getPlayer()._bite.isOpen() == false )
            {
                run( false, 1 );
            }
            return getPlayer()._bite.isOpen();
        }

        /** @brief @p type 의 알림 가운데 사람의 것을 셉니다. */
        int32 countPlayerEvents( FishingEventType type ) const
        {
            int32 eventCount = 0;
            for ( const FishingEvent& event : _listEvent )
            {
                eventCount += event._player == kPlayer && event._type == type ? 1 : 0;
            }
            return eventCount;
        }
    };
} // namespace

/** @brief [FishingMatchTest] 세기는 가득 찬 뒤 도로 빠지고, 멀리 던지면 깊은 띠라 감을 줄이 길고 더 무거운 물고기가 문다 */
SW_TEST_CASE( FishingMatchTest, CastPowerPicksTheDepthAndTheWeight )
{
    FishingMatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.open( kWeakFishXML ) );
    SW_REQUIRE_TRUE( fixture.castUntilBite( 0.3f ) );
    SW_EXPECT_EQUAL( 0, fixture.getPlayer()._zone );
    SW_EXPECT_NEAR( 3.0f, fixture.getPlayer()._lineLength, 0.2f );
    fixture.run( true, 1 );
    SW_REQUIRE_TRUE( fixture.getPlayer()._phase == FishingPhase::Fighting );
    SW_EXPECT_TRUE( 100 <= fixture.getPlayer()._gram && fixture.getPlayer()._gram <= 150 );
    const int32 nearGram = fixture.getPlayer()._gram;
    fixture.run( true, 60 );
    SW_EXPECT_EQUAL( 1, fixture.getPlayer()._catchCount );
    SW_EXPECT_EQUAL( nearGram, fixture._match.getScore( kPlayer ) );

    fixture.run( false, 60 );
    SW_REQUIRE_TRUE( fixture.castUntilBite( 0.8f ) );
    SW_EXPECT_EQUAL( 1, fixture.getPlayer()._zone );
    SW_EXPECT_NEAR( 13.0f, fixture.getPlayer()._lineLength, 0.2f );
    fixture.run( true, 1 );
    SW_REQUIRE_TRUE( fixture.getPlayer()._phase == FishingPhase::Fighting );
    SW_EXPECT_TRUE( 150 <= fixture.getPlayer()._gram && fixture.getPlayer()._gram <= 200 );

    FishingMatchFixture fullCharge;
    SW_REQUIRE_TRUE( fullCharge.open( kWeakFishXML ) );
    fullCharge.run( true, 91 );
    SW_EXPECT_NEAR( 0.5f, fullCharge._match.getCastPower( kPlayer ), 0.02f );
}

/** @brief [FishingMatchTest] 힘센 물고기를 놓지 않고 감으면 장력이 넘쳐 줄이 끊어지고 점수가 없다 */
SW_TEST_CASE( FishingMatchTest, ReelingWithoutEaseSnapsTheLine )
{
    FishingMatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.open( kStrongFishXML ) );
    SW_REQUIRE_TRUE( fixture.castUntilBite( 0.8f ) );
    fixture.run( true, 30 );
    SW_EXPECT_EQUAL( 1, fixture.countPlayerEvents( FishingEventType::Hooked ) );
    SW_EXPECT_EQUAL( 1, fixture.countPlayerEvents( FishingEventType::Snapped ) );
    SW_EXPECT_TRUE( fixture.getPlayer()._phase == FishingPhase::Idle );
    SW_EXPECT_EQUAL( 0, fixture._match.getScore( kPlayer ) );
}

/** @brief [FishingMatchTest] 걸린 뒤 줄을 놓아 두면 느슨해져 물고기가 바늘을 털고, 입질 전에 누르거나 입질을 흘려보내도 놓친다 */
SW_TEST_CASE( FishingMatchTest, SlackLineAndBadTimingLoseTheFish )
{
    FishingMatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.open( kWeakFishXML ) );
    SW_REQUIRE_TRUE( fixture.castUntilBite( 0.8f ) );
    fixture.run( true, 1 );
    fixture.run( false, 45 );
    SW_EXPECT_EQUAL( 0, fixture.countPlayerEvents( FishingEventType::Escaped ) );
    fixture.run( false, 15 );
    SW_EXPECT_EQUAL( 1, fixture.countPlayerEvents( FishingEventType::Escaped ) );

    fixture.run( false, 60 );
    SW_REQUIRE_TRUE( fixture.castUntilBite( 0.8f ) );
    fixture.run( false, 40 );
    SW_EXPECT_EQUAL( 1, fixture.countPlayerEvents( FishingEventType::Missed ) );

    fixture.run( false, 60 );
    fixture.run( true, 10 );
    fixture.run( false, 1 );
    fixture.run( true, 1 );
    SW_EXPECT_EQUAL( 2, fixture.countPlayerEvents( FishingEventType::Missed ) );
    SW_EXPECT_EQUAL( 0, fixture._match.getScore( kPlayer ) );
}

/** @brief [FishingMatchTest] 시간이 다하면 끝나고 잡은 무게의 합으로 순위가 난다. 잡은 무게는 모두 정한 범위 안이고, 아무도 잡지 못하면 비긴다 */
SW_TEST_CASE( FishingMatchTest, TimeOverRanksByWeight )
{
    FishingMatchFixture fixture;
    SW_REQUIRE_TRUE( fixture.open( kWeakFishXML ) );
    fixture._match.setBot( kRival );
    fixture.run( false, 1180 );
    SW_EXPECT_FALSE( fixture._match.isOver() );
    fixture.run( false, 40 );
    SW_REQUIRE_TRUE( fixture._match.isOver() );
    SW_EXPECT_TRUE( fixture._match.getMatch().getWinningTeam() == optional<int32>{ kRival } );
    SW_EXPECT_EQUAL( 1, fixture._match.computePlacement( kRival ) );
    SW_EXPECT_EQUAL( 2, fixture._match.computePlacement( kPlayer ) );
    int32 landedGram = 0;
    for ( const FishingEvent& event : fixture._listEvent )
    {
        if ( event._type != FishingEventType::Landed )
            continue;
        SW_EXPECT_TRUE( 100 <= event._gram && event._gram <= 200 );
        landedGram += event._gram;
    }
    SW_EXPECT_TRUE( landedGram > 0 );
    SW_EXPECT_EQUAL( landedGram, fixture._match.getScore( kRival ) );

    FishingMatchFixture idle;
    SW_REQUIRE_TRUE( idle.open( kWeakFishXML ) );
    idle.run( false, 1220 );
    SW_REQUIRE_TRUE( idle._match.isOver() );
    SW_EXPECT_FALSE( idle._match.getMatch().getWinningTeam().has_value() );
    SW_EXPECT_EQUAL( 1, idle._match.computePlacement( kPlayer ) );
    SW_EXPECT_EQUAL( 1, idle._match.computePlacement( kRival ) );
}

/** @brief [FishingMatchTest] 같은 시드와 같은 입력은 같은 상태를 내고, 도중에 저장한 판은 읽은 뒤 똑같이 이어진다 */
SW_TEST_CASE( FishingMatchTest, SameSeedReplaysAndResumes )
{
    FishingCatalog catalog;
    ItemCatalog    items;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kFishingXML, "FishingMatchTest" ) );
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kWeakFishXML, "FishingMatchTest" ) );
    const bool bDeterministic = StateBytesTestUtil::isDeterministic<FishingMatch>(
        [&]( FishingMatch& match )
        {
            if ( match.initialize( catalog, items, kSeed ) == false )
                return false;
            match.start();
            match.setBot( kRival );
            return true;
        },
        []( FishingMatch& match, int32 stepIndex )
        {
            constexpr int32 kPeriod = 100;
            constexpr int32 kHold   = 60;
            match.setInput( kPlayer, stepIndex % kPeriod < kHold );
            match.update( GameSeconds{ kStep } );
        },
        1000 );
    SW_EXPECT_TRUE( bDeterministic );
}

/** @brief [FishingMatchTest] 대회 날에 낚이는 물고기가 없거나 싸움 수치가 없는 물고기가 낚이면 판을 준비하지 않는다 */
SW_TEST_CASE( FishingMatchTest, RefusesAContestWithoutPlayableFish )
{
    FishingCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kFishingXML, "FishingMatchTest" ) );
    FishingMatch match;
    ItemCatalog  winterFish;
    SW_REQUIRE_TRUE( winterFish.loadFromDetachedText( R"(<ItemCatalog><Item id="snowtail"><Fish season="Winter"/></Item></ItemCatalog>)", "FishingMatchTest" ) );
    SW_EXPECT_LOG( "Fishing.NoFish" );
    SW_EXPECT_FALSE( match.initialize( catalog, winterFish, kSeed ) );
    ItemCatalog bareFish;
    SW_REQUIRE_TRUE( bareFish.loadFromDetachedText( R"(<ItemCatalog><Item id="glasscarp"><Fish/></Item></ItemCatalog>)", "FishingMatchTest" ) );
    SW_EXPECT_LOG( "Fishing.FishNeedsFight" );
    SW_EXPECT_FALSE( match.initialize( catalog, bareFish, kSeed ) );
}

/** @brief [FishingMatchTest] 가장 무거운 값이 가장 가벼운 값보다 작은 싸움 조각은 읽지 않는다 */
SW_TEST_CASE( FishingMatchTest, FishFightRefusesAReversedWeightRange )
{
    SW_EXPECT_LOG( "Fishing.GramRangeReversed" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );
    ItemCatalog items;
    SW_EXPECT_FALSE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="glasscarp"><FishFight minGram="200" maxGram="100" strength="0.1" stamina="5"/></Item></ItemCatalog>)", "FishingMatchTest" ) );
}

/** @brief [FishingMatchTest] 띠가 물가에서 시작하지 않거나 차례가 어긋나거나 범위가 뒤집힌 데이터, 상대가 없는 데이터는 읽지 않는다 */
SW_TEST_CASE( FishingMatchTest, CatalogRefusesBrokenZones )
{
    SW_EXPECT_LOG( "Fishing.NoRival" );
    SW_EXPECT_LOG( "Fishing.ZoneNotFromShore" );
    SW_EXPECT_LOG( "Fishing.ZoneOrder" );
    SW_EXPECT_LOG( "Fishing.ZoneRangeReversed" );
    FishingCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<Fishing>
  <Rules timeLimit="20" season="Spring" hour="8" rain="false" chargeTime="1" biteWindow="0.5" recastDelay="0.5"/>
  <Rod castDistance="10" reelSpeed="5" runSpeed="1" tiredPull="1" hookTension="0.5" easeRate="1" slackTension="0.1" slackTime="0.5"/>
  <Zone id="far" fromDistance="5" depth="5" minBiteDelay="0.4" maxBiteDelay="0.2" minSize="0" maxSize="1"/>
  <Zone id="near" fromDistance="2" depth="0" minBiteDelay="0.2" maxBiteDelay="0.4" minSize="0" maxSize="1"/>
</Fishing>)",
                                                   "FishingMatchTest" ) );
}

SW_TEST_FILE_END()
