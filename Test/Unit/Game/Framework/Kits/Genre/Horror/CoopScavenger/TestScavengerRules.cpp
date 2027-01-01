#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerInventory.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerExpedition.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerFacility.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerQuota.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerThreat.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestScavengerRules )
using namespace sw;

namespace
{
    /** @struct ScavengerExpeditionTestAccess @brief `ScavengerExpedition` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScavengerExpeditionTestAccess
    {
        static constexpr const utf8* kDropItem = "dropItem";
        static constexpr const utf8* kComputeSellValue = "computeSellValue";

        static ScavengerActionResult dropItem( ScavengerExpedition& self, int32 player, uint32 uid ) { return test::ReflectedMethod<ScavengerActionResult( int32, uint32 )>::call( self, kDropItem, player, uid ); }
        static int32                 computeSellValue( const ScavengerExpedition& self ) { return test::ReflectedMethod<int32()>::call( self, kComputeSellValue ); }
    };

    /** @struct ScavengerQuotaTestAccess @brief `ScavengerQuota` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScavengerQuotaTestAccess
    {
        static constexpr const utf8* kComputeIncrease = "computeIncrease";
        static constexpr const utf8* kIsMet = "isMet";

        static int32 computeIncrease( const ScavengerQuota& self, int32 cycleIndex, float32 randomValue ) { return test::ReflectedMethod<int32( int32, float32 )>::call( self, kComputeIncrease, cycleIndex, randomValue ); }
        static bool  isMet( const ScavengerQuota& self ) { return test::ReflectedMethod<bool()>::call( self, kIsMet ); }
    };

    /** @struct ScavengerInventoryTestAccess @brief `ScavengerInventory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScavengerInventoryTestAccess
    {
        static constexpr const utf8* kComputeWeight = "computeWeight";
        static constexpr const utf8* kIsHoldingTwoHanded = "isHoldingTwoHanded";

        static float32 computeWeight( const ScavengerInventory& self ) { return test::ReflectedMethod<float32()>::call( self, kComputeWeight ); }
        static bool    isHoldingTwoHanded( const ScavengerInventory& self ) { return test::ReflectedMethod<bool()>::call( self, kIsHoldingTwoHanded ); }
    };
} // namespace

// 협동 수집 공포 키트의 규칙: 할당량 주기, 운반 슬롯, 시설 생성과 잠긴 문, 한 판(위성 이동 · 하루 · 죽음과 시신 · 벌금 · 전멸 손실 · 매입 · 마감), 카탈로그 오류, 상태 바이트의 범위 검사.
// 상태 바이트는 형식을 맞춰 손으로 쓴 뒤(정상 값이 읽히는 것을 함께 본다) 범위 밖 값만 바꿔 넣는다. 위협 감독과 터미널 상점은 기반 쪽이라 여기서 보지 않는다(줄이 없는 데이터를 준다). 키트 Game_CoopScavenger(nogpu).

namespace
{
    constexpr const utf8* kScavengerXML = R"(<ScavengerCatalog terminalShop="terminal" currency="Credits" crewHealth="100">
  <Quota start="20" days="1" increase="50" steepness="16" randomness="0" overtime="5" credits="60"/>
  <BuyRate daysLeft="2" rate="0.5"/>
  <BuyRate daysLeft="0" rate="1"/>
  <Day dayLength="240" arrival="6" dusk="18" depart="24"/>
  <Carry slots="2" speedPerWeight="0.01" minSpeed="0.4" bodyWeight="60"/>
  <Penalty deathFine="0.2" recoveredFine="0.05" allDeadLoss="0.5" allDeadKeep="0"/>
  <Facility rooms="3" roomsMax="3" lockedChance="0" loopChance="0" fireExits="1"/>
  <Scrap id="bolt" min="10" max="10" weight="5"/>
  <Scrap id="bell" min="40" max="40" weight="20" spawnWeight="0" twoHanded="true"/>
  <Moon id="rust" name="Rust" cost="0" scrap="3" scrapMax="3"/>
  <Moon id="far" name="Far" cost="50" scrap="1" scrapMax="1"/>
  <Moon id="dear" name="Dear" cost="1000"/>
  <Moon id="company" name="Company" company="true"/>
  <Senses voiceRange="1" sightRange="2"/>
  <Threat id="lurker" step="1" health="2"/>
  <Threat id="statue" step="1" freezeWatched="true"/>
  <Threat id="blind" hunt="Noise" step="1"/>
  <Threat id="seer" hunt="Sight" step="1"/>
</ScavengerCatalog>)";

    constexpr const utf8* kScavengerLockedXML = R"(<ScavengerCatalog>
  <Facility rooms="3" roomsMax="3" lockedChance="1" loopChance="0" fireExits="0" unlockFlags="scavengerTest.unlocked.room1,scavengerTest.unlocked.room2"/>
  <Scrap id="bolt" min="10" max="10"/>
  <Moon id="rust" name="Rust" scrap="0" scrapMax="0"/>
</ScavengerCatalog>)";

    constexpr const utf8* kScavengerKeepXML = R"(<ScavengerCatalog>
  <Quota start="20" days="5" credits="0"/>
  <Penalty allDeadLoss="1" allDeadKeep="2"/>
  <Facility rooms="1" roomsMax="1" lockedChance="0" loopChance="0" fireExits="0"/>
  <Scrap id="bolt" min="10" max="10"/>
  <Moon id="rust" name="Rust" scrap="3" scrapMax="3"/>
</ScavengerCatalog>)";

    constexpr float32 kScavengerTolerance = sw::MathUtil::kCoarseEpsilon;

    // ScavengerFacility 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const utf8* kLockedDoorCountField = "_lockedDoorCount";
    constexpr const utf8* kRoomCountField        = "_roomCount";

    /** @brief 손으로 짠 상태 바이트의 조각입니다. 정상 경로로 만들 수 없는 판을 읽기에 넣을 때 씁니다(머리 · 본문은 `StateBytesTestUtil`). */
    struct ScavengerStateBytes
    {
        /** @brief 고철 목록입니다(리플렉션 칸 `ScavengerScrap` 의 선언 순서: 이름 둘, 무게, 번호, 가치, 시신, 날, 양손). */
        static void writeScraps( sw::Archive& outArchive, const sw::vector<sw::ScavengerScrap>& listScrap )
        {
            outArchive << static_cast<uint32>( listScrap.size() );
            for ( const sw::ScavengerScrap& scrap : listScrap )
            {
                sw::StateIO::writeName( outArchive, scrap._scrapID );
                sw::StateIO::writeName( outArchive, scrap._areaID );
                outArchive << scrap._weight;
                outArchive << scrap._uid;
                outArchive << scrap._value;
                outArchive << scrap._bodyOf;
                outArchive << scrap._day;
                outArchive << scrap._bTwoHanded;
            }
        }
    };

    /** @brief 카탈로그를 읽어 둔 판입니다. */
    struct ScavengerFacilityTest
    {
        sw::ScavengerCatalog  _catalog{};
        sw::GameFlags         _flags{};
        sw::ScavengerFacility _facility{ _catalog, _flags };

        ScavengerFacilityTest() { SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kScavengerXML, "ScavengerTest" ) ); }

        /** @brief 바닥 고철과 번호를 손으로 쓴 상태를 읽습니다. */
        bool readFixture( sw::ScavengerFacility& facility, uint32 seed, const sw::ScavengerScrap& scrap, uint32 nextUid )
        {
            sw::Archive written;
            sw::StateBytesTestUtil::appendHeader( written, facility );
            ScavengerStateBytes::writeScraps( written, { scrap } );
            sw::StateIO::writeName( written, "rust" );
            written << seed;
            written << nextUid;
            written << static_cast<int32>( 3 );
            written << static_cast<int32>( 0 );
            return sw::StateBytesTestUtil::readFrom( written, facility );
        }
    };

    /** @brief 날씨 · 위협 · 상점 줄이 없는 데이터입니다(기능을 데이터로 끈다). */
    struct ScavengerBareData
    {
        sw::WeatherCatalog _weather{};
        sw::SpawnTable     _threats{};
        sw::ShopCatalog    _shops{};
        sw::ItemCatalog    _items{};

        sw::ScavengerExpedition::Data make( const sw::ScavengerCatalog& catalog ) const { return sw::ScavengerExpedition::Data{ catalog, _weather, _threats, _shops, _items }; }
    };

    /** @brief 두 사람의 한 판입니다. 지갑 · 플래그 · 시계 · 날씨는 빌려 줍니다. */
    struct ScavengerExpeditionTest
    {
        ScavengerBareData                     _bare{};
        sw::ScavengerCatalog                  _catalog{};
        sw::Wallet                            _wallet{};
        sw::WorldClock                        _clock{};
        sw::WeatherState                      _weather{};
        sw::GameFlags                         _flags{};
        sw::Inventory                         _storage{ _bare._items, 0 }; ///< 슬롯이 없는 창고(아이템 정의는 빈 카탈로그)
        sw::optional<sw::ScavengerExpedition> _expedition{};
        sw::vector<sw::ScavengerEvent>        _listEvent{};

        ScavengerExpeditionTest()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kScavengerXML, "ScavengerTest" ) );
            SW_REQUIRE_TRUE( open( _expedition, _catalog, 11 ) );
        }

        /** @brief 새 원정을 열어 @p outExpedition 으로 삼습니다. 거절되면 앞 원정이 그대로입니다. */
        bool open( sw::optional<sw::ScavengerExpedition>& outExpedition, const sw::ScavengerCatalog& catalog, uint32 seed )
        {
            if ( _clock.initialize( sw::WorldClockRules{} ) == false )
                return false;
            sw::optional<sw::ScavengerExpedition> made = sw::ScavengerExpedition::make( _bare.make( catalog ), _wallet, _clock, _weather, _flags, _storage, seed, 2 );
            if ( made.has_value() == false )
                return false;
            outExpedition.emplace( std::move( *made ) );
            return true;
        }

        /** @brief 쌓인 알림을 `_listEvent` 뒤로 모으고 @p type 의 수를 셉니다. */
        int32 countEvents( sw::ScavengerEvent::Type type )
        {
            _expedition->pollEvents( _listEvent );
            return sw::VectorUtil::countBy<&sw::ScavengerEvent::_type>( _listEvent, type );
        }

        /** @brief 이어진 길을 찾아 그곳까지 한 칸씩 걷습니다. 길이 없으면 false 입니다(시설은 방 셋이라 전수로 찾는다). */
        bool walk( sw::ScavengerExpedition& expedition, int32 player, const sw::hashed_string& target )
        {
            const sw::hashed_string       arrArea[] = { "ship", "outside", "entrance", "room1", "room2" };
            sw::vector<sw::hashed_string> listVisited{ expedition.findCrewMember( player )->_areaID };
            sw::vector<int32>             listParent{ -1 };
            for ( size_t index = 0; index < listVisited.size(); ++index )
            {
                if ( listVisited[index] == target )
                {
                    sw::vector<sw::hashed_string> listPath;
                    for ( int32 step = static_cast<int32>( index ); step > 0; step = listParent[static_cast<size_t>( step )] )
                    {
                        listPath.insert( listPath.begin(), listVisited[static_cast<size_t>( step )] );
                    }
                    for ( const sw::hashed_string& area : listPath )
                    {
                        if ( expedition.movePlayer( player, area ) != sw::ScavengerActionResult::Ok )
                            return false;
                    }
                    return true;
                }
                for ( const sw::hashed_string& area : arrArea )
                {
                    bool bSeen = false;
                    for ( const sw::hashed_string& visited : listVisited )
                    {
                        bSeen = bSeen || visited == area;
                    }
                    if ( bSeen == false && expedition.getFacility().canTraverse( listVisited[index], area ) )
                    {
                        listVisited.push_back( area );
                        listParent.push_back( static_cast<int32>( index ) );
                    }
                }
            }
            return false;
        }

        /** @brief @p player 가 바닥 고철을 모두 우주선으로 나릅니다. */
        bool haulEverything( sw::ScavengerExpedition& expedition, int32 player )
        {
            while ( expedition.getFacility().getGroundScrap().empty() == false )
            {
                const sw::ScavengerScrap scrap = expedition.getFacility().getGroundScrap().front();
                if ( walk( expedition, player, scrap._areaID ) == false )
                    return false;
                if ( expedition.pickUp( player, scrap._uid ) != sw::ScavengerPickupResult::Ok )
                    return false;
                if ( walk( expedition, player, "ship" ) == false || expedition.depositToShip( player ) != 1 )
                    return false;
            }
            return true;
        }

        /** @brief 궤도 상태의 상태 바이트를 손으로 씁니다. 사람 0 이 @p carried 를 듭니다. */
        bool readFixture( const sw::ScavengerScrap& carried, float32 hoursOnMoon )
        {
            sw::ScavengerInventory carry;
            carry.initialize( _catalog.getCarrySettings() );
            (void)carry.add( carried );
            sw::DeterministicRandom32 random;
            random.setSeed( 3 );
            sw::SpawnDirector director;
            director.initialize( nullptr, 1u );
            const sw::ShopCatalog noShop{};
            const sw::ItemCatalog noItem{};
            sw::ShopManager       shop{ noShop, noItem };

            sw::Archive written;
            sw::StateBytesTestUtil::appendHeader( written, *_expedition );
            ScavengerStateBytes::writeScraps( written, {} ); // 우주선 고철
            written << static_cast<uint32>( 11 );            // 시드
            written << static_cast<int64>( sw::ScavengerPhase::InOrbit );           // 리플렉션 열거는 int64 로 놓인다
            written << static_cast<uint8>( SW_FALSE );                              // 해 질 녘 알림
            sw::StateBytesTestUtil::appendBody( written, _expedition->getQuota() ); // 할당량 · 시설은 반사 구조체 칸이라 머리 없이 안쪽 칸만 놓인다
            sw::StateBytesTestUtil::appendBody( written, _expedition->getFacility() );
            sw::StateIOTestAccess::writeRandom( written, random );
            written << hoursOnMoon;
            shop.writeState( written ); // 가게는 반사 칸의 끝이고 값 코덱이라 제 바이트 그대로 놓인다
            written << static_cast<uint32>( 2 );
            for ( int32 player = 0; player < 2; ++player )
            {
                _expedition->findCrewMember( player )->_healthStateMachine.writeState( written );
                ( player == 0 ? carry : _expedition->findCrewMember( player )->_carry ).writeState( written );
                sw::StateIO::writeName( written, "ship" );
                written << static_cast<uint8>( SW_FALSE ); // 시신 회수
                written << static_cast<uint8>( SW_FALSE ); // 손전등
                written << _expedition->findCrewMember( player )->_facing._x;
                written << _expedition->findCrewMember( player )->_facing._y;
                sw::StateIO::writeName( written, sw::hashed_string{} ); // 경고 받은 곳
                sw::StateIOTestAccess::writeCountdown( written, _expedition->findCrewMember( player )->_warnRemaining );
            }
            sw::StateIO::writeName( written, "rust" );
            director.writeState( written );
            director.writeState( written );
            return sw::StateBytesTestUtil::readFrom( written, *_expedition );
        }
    };

    /** @brief 고철 하나를 만듭니다. */
    struct ScavengerTestUtil
    {
        static sw::ScavengerScrap makeScrap( uint32 uid, int32 value, float32 weight, bool bTwoHanded )
        {
            sw::ScavengerScrap scrap;
            scrap._scrapID    = "bolt";
            scrap._uid        = uid;
            scrap._value      = value;
            scrap._weight     = weight;
            scrap._bTwoHanded = bTwoHanded ? SW_TRUE : SW_FALSE;
            return scrap;
        }

        static sw::ScavengerQuotaDef makeQuota( int32 startQuota, int32 days, float32 overtimeDivisor )
        {
            sw::ScavengerQuotaDef settings;
            settings._startQuota      = startQuota;
            settings._daysPerCycle    = days;
            settings._overtimeDivisor = overtimeDivisor;
            settings._increase        = 100.0f;
            settings._steepness       = 16.0f;
            settings._randomness      = 0.5f;
            return settings;
        }
    };

    /** @brief 원정과 빌려 준 지갑 · 시계 · 날씨 · 플래그 · 창고를 한 판으로 묶습니다. 지갑 · 시계는 원정 밖(주인이 저장한다)이라 결정성 테스트가 함께 싣습니다. */
    struct ScavengerDeterminismRun
    {
        sw::Wallet                            _wallet{};
        sw::WorldClock                        _clock{};
        sw::WeatherState                      _weather{};
        sw::GameFlags                         _flags{};
        sw::ItemCatalog                       _items{};
        sw::Inventory                         _storage{ _items, 0 }; ///< 슬롯이 없는 창고(아이템 정의는 빈 카탈로그)
        sw::optional<sw::ScavengerExpedition> _expedition{};

        /** @brief 원정과 지갑을 함께 싣습니다 — 벌금 · 매입이 지갑을 바꾸고, 벌금은 지갑 잔액에서 계산한다. 원정은 setup 이 연 뒤에만 싣는다. */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace )
        {
            io.value( _wallet );
            io.value( _clock );
            io.validate( _expedition.has_value() );
            io.value( *_expedition );
        }
    };
} // namespace

/**
 * @brief [ScavengerQuotaTest] 늘어나는 양은 주기의 제곱으로 가파르고 무작위 폭을 곱해 반올림한다. 무작위가 커도 음수가 되지 않는다
 */
SW_TEST_CASE( ScavengerQuotaTest, IncreaseFollowsCycleAndNoise )
{
    sw::ScavengerQuota    quota;
    sw::ScavengerQuotaDef settings = ScavengerTestUtil::makeQuota( 100, 3, 5.0f );
    quota.initialize( settings );
    SW_EXPECT_EQUAL( 106, ScavengerQuotaTestAccess::computeIncrease( quota, 0, 0.5f ) ); // 100 × (1 + 1/16)
    SW_EXPECT_EQUAL( 133, ScavengerQuotaTestAccess::computeIncrease( quota, 0, 1.0f ) ); // × 1.25
    SW_EXPECT_EQUAL( 80, ScavengerQuotaTestAccess::computeIncrease( quota, 0, 0.0f ) );  // × 0.75
    SW_EXPECT_EQUAL( 200, ScavengerQuotaTestAccess::computeIncrease( quota, 3, 0.5f ) ); // 100 × (1 + 16/16)

    settings._randomness = 2.0f;
    quota.initialize( settings );
    SW_EXPECT_EQUAL( 0, ScavengerQuotaTestAccess::computeIncrease( quota, 0, 0.0f ) ); // 1 + 2 × (−0.5) = 0
}

/**
 * @brief [ScavengerQuotaTest] 남은 날이 0 인 날의 끝에 판정한다. 같으면 채운 것이고 넘긴 만큼만 보너스다. 못 채우면 끝이고 그 뒤로는 아무것도 바뀌지 않는다
 */
SW_TEST_CASE( ScavengerQuotaTest, DeadlineCycle )
{
    sw::DeterministicRandom32 random;
    random.setSeed( 5 );
    sw::ScavengerQuota quota;
    quota.initialize( ScavengerTestUtil::makeQuota( 100, 1, 5.0f ) );

    int32 bonus = -1;
    quota.addFulfilled( 100 );
    quota.addFulfilled( 0 );
    quota.addFulfilled( -50 );
    SW_EXPECT_EQUAL( 100, quota.getFulfilled() );
    SW_EXPECT_TRUE( ScavengerQuotaTestAccess::isMet( quota ) );

    SW_EXPECT_EQUAL( sw::ScavengerDeadlineResult::NotDue, quota.finishDay( random, bonus ) );
    SW_EXPECT_EQUAL( 0, quota.getDaysLeft() );
    SW_EXPECT_EQUAL( 0, bonus );

    SW_EXPECT_EQUAL( sw::ScavengerDeadlineResult::QuotaMet, quota.finishDay( random, bonus ) );
    SW_EXPECT_EQUAL( 0, bonus ); // 딱 채웠다
    SW_EXPECT_EQUAL( 1, quota.getCycle() );
    SW_EXPECT_EQUAL( 0, quota.getFulfilled() );
    SW_EXPECT_EQUAL( 1, quota.getDaysLeft() );
    const int32 raised = quota.getQuota();
    SW_EXPECT_TRUE( 180 <= raised && raised <= 233 ); // 100 + 106 × 0.75..1.25

    quota.addFulfilled( raised + 12 );
    SW_EXPECT_EQUAL( sw::ScavengerDeadlineResult::NotDue, quota.finishDay( random, bonus ) );
    SW_EXPECT_EQUAL( sw::ScavengerDeadlineResult::QuotaMet, quota.finishDay( random, bonus ) );
    SW_EXPECT_EQUAL( 2, bonus ); // 12 / 5

    SW_EXPECT_EQUAL( sw::ScavengerDeadlineResult::NotDue, quota.finishDay( random, bonus ) );
    SW_EXPECT_EQUAL( sw::ScavengerDeadlineResult::QuotaMissed, quota.finishDay( random, bonus ) );
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, quota.getResult() );
    quota.addFulfilled( 999999 );
    SW_EXPECT_EQUAL( 0, quota.getFulfilled() );
    SW_EXPECT_EQUAL( sw::ScavengerDeadlineResult::QuotaMissed, quota.finishDay( random, bonus ) );

    sw::ScavengerQuota noBonus;
    noBonus.initialize( ScavengerTestUtil::makeQuota( 10, 0, 0.0f ) ); // 나누는 값 0 은 보너스 없음, 날 0 은 첫날이 마감
    noBonus.addFulfilled( 50 );
    SW_EXPECT_EQUAL( sw::ScavengerDeadlineResult::QuotaMet, noBonus.finishDay( random, bonus ) );
    SW_EXPECT_EQUAL( 0, bonus );
}

/**
 * @brief [ScavengerQuotaTest] 결함: 음수 할당량을 받아 빈손으로도 마감을 채웠다 — 거절하고 상태를 둔다. 왕복은 값을 지킨다
 */
SW_TEST_CASE( ScavengerQuotaTest, ReadStateChecksRange )
{
    sw::ScavengerQuota quota;
    quota.initialize( ScavengerTestUtil::makeQuota( 100, 2, 5.0f ) );
    quota.addFulfilled( 30 );

    sw::Archive written;
    quota.writeState( written );
    sw::ScavengerQuota restored;
    restored.initialize( ScavengerTestUtil::makeQuota( 1, 0, 0.0f ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 100, restored.getQuota() );
    SW_EXPECT_EQUAL( 30, restored.getFulfilled() );
    SW_EXPECT_EQUAL( 2, restored.getDaysLeft() );

    const auto readFixture = [&restored]( int32 quotaValue, int32 fulfilled, int32 daysLeft, int32 cycle, int64 result )
    {
        sw::Archive fixture;
        sw::StateBytesTestUtil::appendHeader<sw::ScavengerQuota>( fixture );
        fixture << quotaValue;
        fixture << fulfilled;
        fixture << daysLeft;
        fixture << cycle;
        fixture << result; // 리플렉션 열거는 int64 로 놓인다
        return sw::StateBytesTestUtil::readFrom( fixture, restored );
    };
    SW_EXPECT_TRUE( readFixture( 10, 0, 0, 0, 0 ) ); // 대조: 같은 도우미로 짠 맞는 바이트는 읽힌다
    SW_EXPECT_FALSE( readFixture( -1, 0, 0, 0, 0 ) );
    SW_EXPECT_FALSE( readFixture( 0, 0, 0, 0, 0 ) );
    SW_EXPECT_FALSE( readFixture( 10, -1, 0, 0, 0 ) );
    SW_EXPECT_FALSE( readFixture( 10, 0, -1, 0, 0 ) );
    SW_EXPECT_FALSE( readFixture( 10, 0, 0, -1, 0 ) );
    SW_EXPECT_TRUE( readFixture( 10, 0, 0, 0, static_cast<int64>( sw::MatchResult::Lose ) ) );
    SW_EXPECT_FALSE( readFixture( 10, 0, 0, 0, 99 ) ); // 선언되지 않은 결과
    SW_EXPECT_EQUAL( 10, restored.getQuota() );
}

/**
 * @brief [ScavengerCarryTest] 슬롯 수 · 양손 판정과 꺼내기. 양손 아이템은 빈 슬롯이 있으면 들 수 있고 그 뒤로는 아무것도 못 든다
 */
SW_TEST_CASE( ScavengerCarryTest, SlotsAndTwoHanded )
{
    sw::ScavengerInventoryDef settings;
    settings._slotCount      = 2;
    settings._speedPerWeight = 0.01f;
    settings._minSpeedScale  = 0.4f;
    sw::ScavengerInventory carry;
    carry.initialize( settings );

    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::Ok, carry.add( ScavengerTestUtil::makeScrap( 1, 10, 5.0f, false ) ) );
    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::Ok, carry.add( ScavengerTestUtil::makeScrap( 2, 20, 5.0f, false ) ) );
    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::SlotsFull, carry.add( ScavengerTestUtil::makeScrap( 3, 30, 5.0f, false ) ) );
    SW_EXPECT_EQUAL( 2, carry.getCount() );
    SW_EXPECT_EQUAL( 30, carry.computeValue() );

    sw::ScavengerScrap taken;
    SW_EXPECT_FALSE( carry.tryRemove( 99, taken ) );
    SW_REQUIRE_TRUE( carry.tryRemove( 2, taken ) );
    SW_EXPECT_EQUAL( 20, taken._value );

    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::Ok, carry.add( ScavengerTestUtil::makeScrap( 4, 40, 20.0f, true ) ) );
    SW_EXPECT_TRUE( ScavengerInventoryTestAccess::isHoldingTwoHanded( carry ) );
    SW_REQUIRE_TRUE( carry.tryRemove( 1, taken ) );
    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::HandsFull, carry.add( ScavengerTestUtil::makeScrap( 5, 50, 5.0f, false ) ) ); // 슬롯이 비어도

    sw::vector<sw::ScavengerScrap> listAll{ ScavengerTestUtil::makeScrap( 7, 1, 1.0f, false ) };
    carry.takeAll( listAll );
    SW_EXPECT_EQUAL( size_t( 2 ), listAll.size() ); // 뒤에 붙인다
    SW_EXPECT_EQUAL( 0, carry.getCount() );
    SW_EXPECT_FALSE( ScavengerInventoryTestAccess::isHoldingTwoHanded( carry ) );
}

/**
 * @brief [ScavengerCarryTest] 이동 속도는 무게만큼 줄고 최소에서 멈춘다. 상태는 슬롯 수를 넘거나 무게 · 가치가 범위 밖이면 거절한다(결함: NaN 무게가 속도를 깨뜨렸다)
 */
SW_TEST_CASE( ScavengerCarryTest, SpeedAndState )
{
    sw::ScavengerInventoryDef settings;
    settings._slotCount      = 2;
    settings._speedPerWeight = 0.01f;
    settings._minSpeedScale  = 0.4f;
    sw::ScavengerInventory carry;
    carry.initialize( settings );
    SW_EXPECT_NEAR( 1.0f, carry.computeSpeedScale(), kScavengerTolerance );
    (void)carry.add( ScavengerTestUtil::makeScrap( 1, 10, 25.0f, false ) );
    SW_EXPECT_NEAR( 0.75f, carry.computeSpeedScale(), kScavengerTolerance );
    (void)carry.add( ScavengerTestUtil::makeScrap( 2, 10, 1000.0f, false ) );
    SW_EXPECT_NEAR( 0.4f, carry.computeSpeedScale(), kScavengerTolerance );

    sw::Archive written;
    carry.writeState( written );
    sw::ScavengerInventory restored;
    restored.initialize( settings );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 2, restored.getCount() );
    SW_EXPECT_NEAR( 1025.0f, ScavengerInventoryTestAccess::computeWeight( restored ), kScavengerTolerance );

    const auto readFixture = [&restored]( const sw::vector<sw::ScavengerScrap>& listScrap )
    {
        sw::Archive fixture;
        sw::StateBytesTestUtil::appendHeader<sw::ScavengerInventory>( fixture );
        ScavengerStateBytes::writeScraps( fixture, listScrap );
        return sw::StateBytesTestUtil::readFrom( fixture, restored );
    };
    const sw::ScavengerScrap good = ScavengerTestUtil::makeScrap( 1, 10, 5.0f, false );
    SW_EXPECT_TRUE( readFixture( { good } ) );
    SW_EXPECT_FALSE( readFixture( { good, good, good } ) ); // 슬롯 둘
    SW_EXPECT_FALSE( readFixture( { ScavengerTestUtil::makeScrap( 1, 10, std::numeric_limits<float32>::quiet_NaN(), false ) } ) );
    SW_EXPECT_FALSE( readFixture( { ScavengerTestUtil::makeScrap( 1, 10, -1.0f, false ) } ) );
    SW_EXPECT_FALSE( readFixture( { ScavengerTestUtil::makeScrap( 1, -10, 5.0f, false ) } ) );
    SW_EXPECT_EQUAL( 1, restored.getCount() );
}

/**
 * @brief [ScavengerFacilityTest] 지도: 방 수를 지키고 모든 방이 정문에서 닿으며(잠금 없음) 화재 출구가 바깥으로 난다. 시드가 같으면 같고, 고철 가치는 배율을 곱한다
 */
SW_TEST_CASE_F( ScavengerFacilityTest, LayoutIsConnectedAndDeterministic )
{
    const sw::ScavengerMoonDef* pMoon = _catalog.findMoon( "rust" );
    SW_REQUIRE_TRUE( pMoon != nullptr );
    SW_REQUIRE_TRUE( _facility.createLayout( *pMoon, 7u, 1.0f ) );

    SW_EXPECT_EQUAL( 3, sw::test::ReflectedFieldRead::read<int32>( _facility, kRoomCountField ) );
    SW_EXPECT_EQUAL( 0, sw::test::ReflectedFieldRead::read<int32>( _facility, kLockedDoorCountField ) );
    SW_EXPECT_TRUE( _facility.canTraverse( "ship", "outside" ) );
    SW_EXPECT_TRUE( _facility.canTraverse( "outside", "entrance" ) );
    SW_EXPECT_TRUE( _facility.canTraverse( "entrance", "room1" ) ); // 첫 방의 부모는 정문뿐이다
    SW_EXPECT_TRUE( _facility.canTraverse( "entrance", "room2" ) || _facility.canTraverse( "room1", "room2" ) );
    SW_EXPECT_TRUE( _facility.canTraverse( "outside", "room1" ) || _facility.canTraverse( "outside", "room2" ) ); // 화재 출구
    SW_EXPECT_FALSE( _facility.canTraverse( "ship", "room1" ) );
    SW_EXPECT_FALSE( _facility.canTraverse( "ship", "nowhere" ) );

    SW_REQUIRE_EQUAL( size_t( 3 ), _facility.getGroundScrap().size() );
    SW_EXPECT_EQUAL( 30, _facility.computeGroundValue() );
    SW_EXPECT_NOT_EQUAL( _facility.getGroundScrap()[0]._uid, _facility.getGroundScrap()[1]._uid );

    sw::ScavengerFacility twin{ _catalog, _flags };
    SW_REQUIRE_TRUE( twin.createLayout( *pMoon, 7u, 2.0f ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), twin.getGroundScrap().size() );
    for ( size_t index = 0; index < 3; ++index )
    {
        SW_EXPECT_EQUAL( _facility.getGroundScrap()[index]._areaID, twin.getGroundScrap()[index]._areaID );
    }
    SW_EXPECT_EQUAL( 60, twin.computeGroundValue() ); // 날씨 배율 2

    sw::ScavengerFacility worthless{ _catalog, _flags };
    SW_REQUIRE_TRUE( worthless.createLayout( *pMoon, 7u, -3.0f ) );
    SW_EXPECT_EQUAL( 0, worthless.computeGroundValue() ); // 음수 배율은 0 으로 본다
}

/**
 * @brief [ScavengerFacilityTest] 회사 위성에는 바깥과 우주선만 있고 고철도 없다
 */
SW_TEST_CASE_F( ScavengerFacilityTest, CompanyMoonHasNoFacility )
{
    SW_REQUIRE_TRUE( _facility.createLayout( *_catalog.findMoon( "company" ), 7u, 1.0f ) );
    SW_EXPECT_EQUAL( 0, sw::test::ReflectedFieldRead::read<int32>( _facility, kRoomCountField ) );
    SW_EXPECT_TRUE( _facility.getGroundScrap().empty() );
    SW_EXPECT_TRUE( _facility.canTraverse( "ship", "outside" ) );
    SW_EXPECT_FALSE( _facility.canTraverse( "outside", "entrance" ) );
}

/**
 * @brief [ScavengerFacilityTest] 바닥: 놓으면 번호를 주고(이미 있으면 지킨다) 다른 방에서는 집지 못한다. 시신은 가치에 들지 않는다
 */
SW_TEST_CASE_F( ScavengerFacilityTest, GroundScrapRules )
{
    const uint32 placed = _facility.placeScrap( ScavengerTestUtil::makeScrap( 0, 25, 1.0f, false ), "entrance" );
    SW_EXPECT_TRUE( placed > 0 );
    SW_EXPECT_EQUAL( 77u, _facility.placeScrap( ScavengerTestUtil::makeScrap( 77, 5, 1.0f, false ), "entrance" ) );

    sw::ScavengerScrap body = ScavengerTestUtil::makeScrap( 0, 500, 60.0f, true );
    body._bodyOf            = 1;
    const uint32 bodyUid    = _facility.placeScrap( body, "room1" );
    SW_EXPECT_EQUAL( 30, _facility.computeGroundValue() );
    SW_REQUIRE_TRUE( _facility.findGroundScrap( bodyUid ) != nullptr );
    SW_EXPECT_TRUE( _facility.findGroundScrap( bodyUid )->isBody() );

    sw::ScavengerScrap taken;
    SW_EXPECT_FALSE( _facility.tryTakeScrap( placed, "room1", taken ) );
    SW_EXPECT_FALSE( _facility.tryTakeScrap( 999, "entrance", taken ) );
    SW_REQUIRE_TRUE( _facility.tryTakeScrap( placed, "entrance", taken ) );
    SW_EXPECT_TRUE( taken._areaID.empty() );
    SW_EXPECT_EQUAL( 25, taken._value );
    SW_EXPECT_TRUE( _facility.findGroundScrap( placed ) == nullptr );
}

/**
 * @brief [ScavengerFacilityTest] 잠긴 문은 플래그로 연다. 안 잠긴 문 · 이미 연 문은 열리지 않는다. 하루가 끝나면 이 시설의 문만 다시 잠그고, 빌려준 쪽의 다른 플래그는 판 수명이어도 남긴다
 * @details 결함: 하루의 끝이 판의 끝으로 다뤄져, 시설을 비울 때마다 판 수명 플래그가 모두 지워지고 바깥 게임의 판 수명 월드가 만료됐다.
 */
SW_TEST_CASE_F( ScavengerFacilityTest, LockedDoorsUseBorrowedFlags )
{
    sw::test::TestRunner::declareTestFlags( { "scavengerTest.unlocked.room1", "scavengerTest.unlocked.room2" }, sw::FlagLifetime::Run );
    sw::ScavengerCatalog locked;
    SW_REQUIRE_TRUE( locked.loadFromDetachedText( kScavengerLockedXML, "ScavengerTest" ) );
    const sw::FlagName ofTheRun = sw::test::TestRunner::declareTestFlag( "scavengerTest.ofTheRun", sw::FlagLifetime::Run );
    sw::GameFlags      flags;
    flags.setFlag( sw::test::TestRunner::declareTestFlag( "story.beat" ) );
    flags.setFlag( ofTheRun );
    sw::ScavengerFacility facility{ locked, flags };
    SW_REQUIRE_TRUE( facility.createLayout( *locked.findMoon( "rust" ), 7u, 1.0f ) );
    SW_EXPECT_EQUAL( 2, sw::test::ReflectedFieldRead::read<int32>( facility, kLockedDoorCountField ) );

    SW_EXPECT_FALSE( facility.canTraverse( "entrance", "room1" ) );
    SW_EXPECT_FALSE( facility.unlockDoor( "entrance" ) ); // 잠기지 않았다
    SW_EXPECT_FALSE( facility.unlockDoor( "nowhere" ) );
    SW_EXPECT_TRUE( facility.unlockDoor( "room1" ) );
    SW_EXPECT_TRUE( facility.canTraverse( "entrance", "room1" ) );
    SW_EXPECT_FALSE( facility.unlockDoor( "room1" ) );                                              // 이미 열었다
    const sw::FlagName room1 = sw::test::TestRunner::declareTestFlag( "scavengerTest.unlocked.room1", sw::FlagLifetime::Run );
    const sw::FlagName room2 = sw::test::TestRunner::declareTestFlag( "scavengerTest.unlocked.room2", sw::FlagLifetime::Run );
    SW_EXPECT_TRUE( flags.hasFlag( room1 ) ); // 방 1 의 플래그는 카탈로그가 적은 첫 이름이다
    SW_EXPECT_FALSE( flags.hasFlag( room2 ) );
    SW_EXPECT_EQUAL( 1, facility.getOpenDoorCount() );

    facility.clear();
    SW_EXPECT_FALSE( flags.hasFlag( room1 ) );
    SW_EXPECT_EQUAL( 0, facility.getOpenDoorCount() );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "story.beat" ) ) );
    SW_EXPECT_TRUE( flags.hasFlag( ofTheRun ) );
}

/**
 * @brief [ScavengerFacilityTest] 결함: 상태를 읽은 뒤 지도를 다시 만들 때 빌린 플래그로 임시 시설을 지으면 방금 읽은 문 잠금 해제(판 수명 플래그)를 지운다.
 *        주인이 플래그를 먼저 읽은 뒤 시설을 읽어도 연 문은 열린 채다
 */
SW_TEST_CASE_F( ScavengerFacilityTest, ReadStateKeepsUnlockedDoors )
{
    const sw::FlagName room1 = sw::test::TestRunner::declareTestFlag( "scavengerTest.unlocked.room1", sw::FlagLifetime::Run );
    sw::test::TestRunner::declareTestFlags( { "scavengerTest.unlocked.room2" }, sw::FlagLifetime::Run );
    sw::ScavengerCatalog locked;
    SW_REQUIRE_TRUE( locked.loadFromDetachedText( kScavengerLockedXML, "ScavengerTest" ) );
    sw::GameFlags         flags;
    sw::ScavengerFacility facility{ locked, flags };
    SW_REQUIRE_TRUE( facility.createLayout( *locked.findMoon( "rust" ), 7u, 1.0f ) );
    SW_REQUIRE_TRUE( facility.unlockDoor( "room1" ) );
    sw::Archive written;
    facility.writeState( written );

    sw::GameFlags restoredFlags; // 주인(`ScavengerGameModeComponent::serializeState`)이 플래그를 시설보다 먼저 읽는다
    restoredFlags.setFlag( room1 );
    sw::ScavengerFacility restored{ locked, restoredFlags };
    sw::Archive           reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restoredFlags.hasFlag( room1 ) );
    SW_EXPECT_EQUAL( 1, restored.getOpenDoorCount() );
    SW_EXPECT_TRUE( restored.canTraverse( "entrance", "room1" ) );
}

/**
 * @brief [ScavengerCatalogUnlockFlagsTest] 결함: 잠긴 문의 플래그를 코드가 방 id 에 접두를 이어 지어(`unlocked.<방>`) 선언 표와 대조하지 않았다.
 *        잠길 수 있는 방마다 선언된 플래그를 데이터가 적어야 하고, 모자라거나 선언되지 않은 이름은 로드 오류다.
 *        판 수명(`Run`)이 아닌 플래그도 로드 오류다 — 하루가 끝날 때 시설이 지우므로 영구 플래그라는 선언은 거짓이 된다
 */
SW_TEST_CASE( ScavengerCatalogUnlockFlagsTest, LockedFacilityNeedsDeclaredFlagForEveryRoom )
{
    sw::test::TestRunner::declareTestFlags( { "scavengerTest.unlocked.room1" }, sw::FlagLifetime::Run );
    sw::test::TestRunner::declareTestFlags( { "scavengerTest.unlocked.permanent" } );
    SW_EXPECT_LOG( "ScavengerCatalog.UnlockFlagNotRun" );
    sw::ScavengerCatalog permanent;
    SW_EXPECT_FALSE( permanent.loadFromDetachedText( R"(<ScavengerCatalog><Facility rooms="2" roomsMax="2" lockedChance="0.5" unlockFlags="scavengerTest.unlocked.permanent"/>
  <Moon id="rust" name="Rust"/></ScavengerCatalog>)",
                                                     "ScavengerPermanent" ) );

    SW_EXPECT_LOG( "ScavengerCatalog.FacilityUnlockFlagsMissing" );
    sw::ScavengerCatalog shortList;
    SW_EXPECT_FALSE( shortList.loadFromDetachedText( R"(<ScavengerCatalog><Facility rooms="3" roomsMax="3" lockedChance="0.5" unlockFlags="scavengerTest.unlocked.room1"/>
  <Moon id="rust" name="Rust"/></ScavengerCatalog>)",
                                                     "ScavengerShort" ) );

    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" ); // 선언 안 된 이름이 든 목록은 칸 읽기가 통째로 거절한다
    sw::ScavengerCatalog typo;
    SW_EXPECT_FALSE( typo.loadFromDetachedText( R"(<ScavengerCatalog><Facility rooms="2" roomsMax="2" lockedChance="0.5" unlockFlags="scavengerTest.unlockd.room1"/>
  <Moon id="rust" name="Rust"/></ScavengerCatalog>)",
                                                "ScavengerTypo" ) );

    sw::ScavengerCatalog unlocked; // 잠기지 않는 시설은 플래그가 없어도 된다
    SW_EXPECT_TRUE( unlocked.loadFromDetachedText( R"(<ScavengerCatalog><Facility rooms="3" roomsMax="3"/><Moon id="rust" name="Rust"/></ScavengerCatalog>)", "ScavengerUnlocked" ) );
}

/**
 * @brief [ScavengerFacilityTest] 원격 조작은 보안 문만 여닫는다. `lockOne` 이면 확률이 낮아도 보안 문이 하나는 생긴다
 */
SW_TEST_CASE_F( ScavengerFacilityTest, RemoteDoorToggle )
{
    sw::test::TestRunner::declareTestFlags( { "scavengerTest.unlocked.room1", "scavengerTest.unlocked.room2" }, sw::FlagLifetime::Run );
    sw::ScavengerCatalog locked;
    SW_REQUIRE_TRUE( locked.loadFromDetachedText( R"(<ScavengerCatalog>
  <Facility rooms="3" roomsMax="3" lockedChance="0.000001" lockOne="true" loopChance="0" fireExits="0" unlockFlags="scavengerTest.unlocked.room1,scavengerTest.unlocked.room2"/>
  <Moon id="rust" name="Rust" scrap="0" scrapMax="0"/>
</ScavengerCatalog>)",
                                                  "ScavengerLockOne" ) );
    sw::GameFlags         flags;
    sw::ScavengerFacility facility{ locked, flags };
    SW_REQUIRE_TRUE( facility.createLayout( *locked.findMoon( "rust" ), 7u, 1.0f ) );

    SW_EXPECT_TRUE( facility.getFirstSecurityDoor() == sw::hashed_string( "room2" ) );
    SW_EXPECT_FALSE( facility.toggleDoor( "room1" ) );
    SW_EXPECT_TRUE( facility.toggleDoor( "room2" ) );
    SW_EXPECT_EQUAL( 1, facility.getOpenDoorCount() );
    SW_EXPECT_TRUE( facility.toggleDoor( "room2" ) );
    SW_EXPECT_EQUAL( 0, facility.getOpenDoorCount() );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "scavengerTest.unlocked.room2", sw::FlagLifetime::Run ) ) );
}

/**
 * @brief [ScavengerFacilityUnknownScrapTest] 결함: 위성 목록의 모르는 고철은 읽을 때 오류만 내고 남아, 내리는 순간 빈 포인터를 읽었다. 로드가 실패하고 그 위성은 카탈로그에 남지 않는다
 */
SW_TEST_CASE( ScavengerFacilityUnknownScrapTest, UnknownMoonScrapIsNeverPicked )
{
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    constexpr const utf8* kUnknownScrapXML = R"(<ScavengerCatalog>
  <Facility rooms="2" roomsMax="2"/>
  <Scrap id="bolt" min="10" max="10"/>
  <Moon id="mixed" name="Mixed" scrap="4" scrapMax="4" scraps="ghost,bolt"/>
  <Moon id="haunted" name="Haunted" scrap="4" scrapMax="4" scraps="ghost"/>
</ScavengerCatalog>)";
    sw::ScavengerCatalog  catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kUnknownScrapXML, "ScavengerTest" ) ); // 필수 참조가 깨져 로드는 실패다
    // 진 읽기는 카탈로그를 부르기 전 값 그대로 둬 모르는 고철을 든 위성이 판에 닿지 않는다(새 카탈로그에 읽어 옮긴다).
    SW_EXPECT_TRUE( catalog.findMoon( "mixed" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findMoon( "haunted" ) == nullptr );
}

/**
 * @brief [ScavengerFacilityTest] 왕복은 그래프를 다시 만들고 바닥 · 다음 번호를 잇는다
 */
SW_TEST_CASE_F( ScavengerFacilityTest, StateRoundTripRebuildsGraph )
{
    SW_REQUIRE_TRUE( _facility.createLayout( *_catalog.findMoon( "rust" ), 7u, 1.0f ) );
    sw::Archive written;
    _facility.writeState( written );

    sw::GameFlags         flags;
    sw::ScavengerFacility restored{ _catalog, flags };
    sw::Archive           reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 3, sw::test::ReflectedFieldRead::read<int32>( restored, kRoomCountField ) );
    SW_EXPECT_EQUAL( 30, restored.computeGroundValue() );
    SW_EXPECT_TRUE( restored.canTraverse( "outside", "entrance" ) );
    SW_EXPECT_EQUAL( _facility.placeScrap( ScavengerTestUtil::makeScrap( 0, 1, 1.0f, false ), "entrance" ), restored.placeScrap( ScavengerTestUtil::makeScrap( 0, 1, 1.0f, false ), "entrance" ) );
}

/**
 * @brief [ScavengerFacilityTest] 결함: 번호가 0 이하이거나 다음 번호 이상인 고철(새로 놓는 것과 겹친다), 시드 0 의 지도(난수 단언), 음수 무게 · 가치를 받았다 — 거절한다
 */
SW_TEST_CASE_F( ScavengerFacilityTest, ReadStateRefusesBrokenScrap )
{
    sw::GameFlags            flags;
    sw::ScavengerFacility    restored{ _catalog, flags };
    const sw::ScavengerScrap good = ScavengerTestUtil::makeScrap( 4, 10, 5.0f, false );
    SW_REQUIRE_TRUE( readFixture( restored, 7u, good, 5 ) ); // 형식은 맞다
    SW_EXPECT_EQUAL( 10, restored.computeGroundValue() );

    SW_EXPECT_FALSE( readFixture( restored, 7u, good, 4 ) );
    SW_EXPECT_FALSE( readFixture( restored, 7u, ScavengerTestUtil::makeScrap( 0, 10, 5.0f, false ), 5 ) );
    SW_EXPECT_FALSE( readFixture( restored, 7u, ScavengerTestUtil::makeScrap( 4, -10, 5.0f, false ), 5 ) );
    SW_EXPECT_FALSE( readFixture( restored, 7u, ScavengerTestUtil::makeScrap( 4, 10, -5.0f, false ), 5 ) );
    SW_EXPECT_FALSE( readFixture( restored, 0u, good, 5 ) );
    SW_EXPECT_EQUAL( 10, restored.computeGroundValue() );
}

/**
 * @brief [ScavengerExpeditionTest] 시작 거절: 사람 0 명. 대신 시작하지 않는다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, InitializeRefusesBadInput )
{
    SW_EXPECT_LOG( "ScavengerExpedition.ScavengerExpeditionRefusedCrewCountNeeds" );
    static_assert( std::is_default_constructible<sw::ScavengerExpedition>::value == false, "원정은 카탈로그를 빌려야 만들어진다" );
    SW_EXPECT_FALSE( sw::ScavengerExpedition::make( _bare.make( _catalog ), _wallet, _clock, _weather, _flags, _storage, 1, 0 ).has_value() );
    SW_EXPECT_FALSE( sw::ScavengerExpedition::make( _bare.make( _catalog ), _wallet, _clock, _weather, _flags, _storage, 1, -3 ).has_value() );
}

/**
 * @brief [ScavengerExpeditionTest] 날씨 줄에 두 배율(scrapValue · threat)이 없으면 원정을 열지 않는다 — 이름을 잘못 적은 날씨가 배율 1 로 읽히지 않는다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, MissingWeatherScaleRefusesToOpen )
{
    SW_EXPECT_LOG( "ScavengerExpedition.WeatherValueMissing" );
    ScavengerBareData misnamed;
    SW_REQUIRE_TRUE( misnamed._weather.loadFromDetachedText( R"(<WeatherCatalog><Weather id="fog"><Values scrapValue="1.2" thraet="1"/></Weather></WeatherCatalog>)", "ScavengerTest" ) );
    SW_EXPECT_FALSE( sw::ScavengerExpedition::make( misnamed.make( _catalog ), _wallet, _clock, _weather, _flags, _storage, 1, 2 ).has_value() );

    ScavengerBareData complete;
    SW_REQUIRE_TRUE( complete._weather.loadFromDetachedText( R"(<WeatherCatalog><Weather id="fog"><Values scrapValue="1.2" threat="1"/></Weather></WeatherCatalog>)", "ScavengerTest" ) );
    SW_EXPECT_TRUE( sw::ScavengerExpedition::make( complete.make( _catalog ), _wallet, _clock, _weather, _flags, _storage, 1, 2 ).has_value() );
}

/**
 * @brief [ScavengerExpeditionTest] 다시 연 원정은 새 원정과 같은 상태다 — 앞 원정의 지도 · 고유 번호 · 위협이 남지 않고, 다른 카탈로그로 열어도 저장이 읽힌다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, ReinitializedExpeditionMatchesAFreshOne )
{
    SW_REQUIRE_TRUE( _expedition->land() == sw::ScavengerActionResult::Ok );
    SW_REQUIRE_TRUE( open( _expedition, _catalog, 11 ) );
    sw::optional<sw::ScavengerExpedition> fresh;
    SW_REQUIRE_TRUE( open( fresh, _catalog, 11 ) );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( *_expedition, *fresh ) );

    // 앞 원정의 위성이 없는 카탈로그로 다시 열어도 저장이 읽힌다.
    sw::ScavengerCatalog other;
    SW_REQUIRE_TRUE( other.loadFromDetachedText( R"(<ScavengerCatalog><Moon id="ice" name="Ice"/></ScavengerCatalog>)", "ScavengerOther" ) );
    SW_REQUIRE_TRUE( _expedition->land() == sw::ScavengerActionResult::Ok );
    SW_REQUIRE_TRUE( open( _expedition, other, 11 ) );
    sw::optional<sw::ScavengerExpedition> restored;
    SW_REQUIRE_TRUE( open( restored, other, 11 ) );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::roundTrips( *_expedition, *restored ) );
}

/**
 * @brief [ScavengerExpeditionTest] 위성 이동과 단계: 값을 내고 옮기며 모자라면 그대로다. 내린 뒤에는 옮기거나 다시 내릴 수 없고, 궤도에서는 뜰 수 없다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, RoutingAndPhases )
{
    SW_EXPECT_EQUAL( int64( 60 ), _expedition->getCredits() );
    SW_EXPECT_EQUAL( sw::hashed_string( "rust" ), _expedition->getMoon()->_id ); // 첫 위성
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::WrongPhase, _expedition->takeOff() );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::UnknownMoon, _expedition->routeTo( "nothing" ) );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::NotEnoughCredits, _expedition->routeTo( "dear" ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "rust" ), _expedition->getMoon()->_id );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::Ok, _expedition->routeTo( "rust" ) ); // 이미 있으면 공짜
    SW_EXPECT_EQUAL( int64( 60 ), _expedition->getCredits() );
    SW_EXPECT_EQUAL( 0, countEvents( sw::ScavengerEvent::Type::Routed ) );

    SW_EXPECT_EQUAL( sw::ScavengerActionResult::Ok, _expedition->routeTo( "far" ) );
    SW_EXPECT_EQUAL( int64( 10 ), _expedition->getCredits() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::Routed ) );

    SW_EXPECT_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_EXPECT_EQUAL( sw::ScavengerPhase::Landed, _expedition->getPhase() );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::WrongPhase, _expedition->land() );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::WrongPhase, _expedition->routeTo( "rust" ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::Landed ) );
}

/**
 * @brief [ScavengerExpeditionTest] 궤도에서는 몸을 움직일 수 없고, 없는 사람 · 막힌 길 · 없는 고철을 가린다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, ActionsCheckPhaseAndTargets )
{
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::WrongPhase, _expedition->movePlayer( 0, "outside" ) );
    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::Unavailable, _expedition->pickUp( 0, 1 ) );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::WrongPhase, ScavengerExpeditionTestAccess::dropItem( *_expedition, 0, 1 ) );
    SW_EXPECT_NEAR( 0.0f, _expedition->applyDamage( 0, 10.0f ), kScavengerTolerance );
    _expedition->killPlayer( 0 );
    SW_EXPECT_EQUAL( 2, _expedition->countAlive() );

    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::InvalidPlayer, _expedition->movePlayer( -1, "outside" ) );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::InvalidPlayer, _expedition->movePlayer( 2, "outside" ) );
    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::Unavailable, _expedition->pickUp( 2, 1 ) );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::Blocked, _expedition->movePlayer( 0, "entrance" ) ); // 우주선에서 정문으로 바로 못 간다
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::Blocked, _expedition->movePlayer( 0, "nowhere" ) );
    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::NotFound, _expedition->pickUp( 0, _expedition->getFacility().getGroundScrap()[0]._uid ) ); // 다른 방
    SW_EXPECT_TRUE( _expedition->findCrewMember( 2 ) == nullptr );
    SW_EXPECT_TRUE( _expedition->findCrewMember( -1 ) == nullptr );
    SW_EXPECT_NEAR( 0.0f, _expedition->applyDamage( 9, 10.0f ), kScavengerTolerance );
    SW_EXPECT_EQUAL( 0, _expedition->depositToShip( 9 ) );
}

/**
 * @brief [ScavengerExpeditionTest] 하루: 해 질 녘은 한 번만 알리고, 자정에 저절로 떠나 밖에 남은 사람이 죽는다. 우주선 안의 사람이 든 고철은 실린다. 다음 날 모두 되살아난다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, DayRunsToAutomaticDeparture )
{
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    const sw::ScavengerScrap scrap = _expedition->getFacility().getGroundScrap().front();
    SW_REQUIRE_TRUE( walk( *_expedition, 0, scrap._areaID ) );
    SW_REQUIRE_EQUAL( sw::ScavengerPickupResult::Ok, _expedition->pickUp( 0, scrap._uid ) );
    SW_REQUIRE_TRUE( walk( *_expedition, 0, "ship" ) );
    SW_REQUIRE_TRUE( walk( *_expedition, 1, "outside" ) );

    _expedition->update( sw::GameSeconds{ 0.0f } );
    _expedition->update( sw::GameSeconds{ -10.0f } );
    SW_EXPECT_NEAR( 0.0f, _expedition->getHoursOnMoon(), kScavengerTolerance );

    _expedition->update( sw::GameSeconds{ 100.0f } ); // 10 시간 — 16 시
    SW_EXPECT_NEAR( 10.0f, _expedition->getHoursOnMoon(), kScavengerTolerance );
    SW_EXPECT_EQUAL( 0, countEvents( sw::ScavengerEvent::Type::Dusk ) );
    _expedition->update( sw::GameSeconds{ 20.0f } ); // 18 시 — 경계에서 알린다
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::Dusk ) );
    _expedition->update( sw::GameSeconds{ 10.0f } );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::Dusk ) );
    SW_EXPECT_EQUAL( sw::ScavengerPhase::Landed, _expedition->getPhase() );

    _expedition->update( sw::GameSeconds{ 50.0f } ); // 24 시 — 떠난다
    SW_EXPECT_EQUAL( sw::ScavengerPhase::InOrbit, _expedition->getPhase() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::ShipDeparted ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::PlayerDied ) );
    SW_EXPECT_EQUAL( size_t( 1 ), _expedition->getShipScrap().size() );
    SW_EXPECT_EQUAL( 10, _expedition->computeShipValue() );
    SW_EXPECT_EQUAL( int64( 48 ), _expedition->getCredits() ); // 시신 없는 죽음 하나 — 20%
    SW_EXPECT_EQUAL( 2, _expedition->countAlive() );
    SW_EXPECT_EQUAL( sw::hashed_string( "ship" ), _expedition->findCrewMember( 1 )->_areaID );

    _expedition->update( sw::GameSeconds{ 10000.0f } ); // 궤도에서는 시간이 흐르지 않는다
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::ShipDeparted ) );
}

/**
 * @brief [ScavengerExpeditionTest] 죽으면 든 것이 그 자리에 떨어지고 시신이 남는다. 동료가 양손으로 들어 실으면 벌금이 줄어든다. 죽은 사람은 다시 맞거나 움직이지 못한다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, BodyRecoveryLowersFine )
{
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    const sw::ScavengerScrap scrap = _expedition->getFacility().getGroundScrap().front();
    SW_REQUIRE_TRUE( walk( *_expedition, 0, scrap._areaID ) );
    SW_REQUIRE_EQUAL( sw::ScavengerPickupResult::Ok, _expedition->pickUp( 0, scrap._uid ) );

    SW_EXPECT_NEAR( 40.0f, _expedition->applyDamage( 0, 40.0f ), kScavengerTolerance );
    SW_EXPECT_EQUAL( 2, _expedition->countAlive() );
    SW_EXPECT_NEAR( 60.0f, _expedition->applyDamage( 0, 500.0f ), kScavengerTolerance ); // 남은 체력만큼
    SW_EXPECT_EQUAL( 1, _expedition->countAlive() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::PlayerDied ) );
    SW_EXPECT_NEAR( 0.0f, _expedition->applyDamage( 0, 10.0f ), kScavengerTolerance );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::InvalidPlayer, _expedition->movePlayer( 0, "outside" ) );
    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::Unavailable, _expedition->pickUp( 0, scrap._uid ) );

    SW_EXPECT_TRUE( _expedition->getFacility().findGroundScrap( scrap._uid ) != nullptr ); // 든 것이 떨어졌다(번호 그대로)
    const sw::ScavengerScrap* pBody = nullptr;
    for ( const sw::ScavengerScrap& ground : _expedition->getFacility().getGroundScrap() )
    {
        pBody = ground.isBody() ? &ground : pBody;
    }
    SW_REQUIRE_TRUE( pBody != nullptr );
    SW_EXPECT_EQUAL( 0, pBody->_bodyOf );
    SW_EXPECT_EQUAL( scrap._areaID, pBody->_areaID );
    SW_EXPECT_EQUAL( 30, _expedition->getFacility().computeGroundValue() ); // 시신은 값이 없다
    const uint32 bodyUid = pBody->_uid;

    SW_REQUIRE_TRUE( walk( *_expedition, 1, scrap._areaID ) );
    SW_REQUIRE_EQUAL( sw::ScavengerPickupResult::Ok, _expedition->pickUp( 1, bodyUid ) );
    SW_EXPECT_TRUE( ScavengerInventoryTestAccess::isHoldingTwoHanded( _expedition->findCrewMember( 1 )->_carry ) );
    SW_EXPECT_EQUAL( sw::ScavengerPickupResult::HandsFull, _expedition->pickUp( 1, scrap._uid ) );
    SW_REQUIRE_TRUE( walk( *_expedition, 1, "ship" ) );
    SW_EXPECT_EQUAL( 1, _expedition->depositToShip( 1 ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::BodyRecovered ) );
    SW_EXPECT_TRUE( _expedition->getShipScrap().empty() ); // 시신은 고철이 아니다

    SW_EXPECT_EQUAL( sw::ScavengerActionResult::Ok, _expedition->takeOff() );
    SW_EXPECT_EQUAL( int64( 57 ), _expedition->getCredits() ); // 5%
    SW_EXPECT_EQUAL( 0, countEvents( sw::ScavengerEvent::Type::CrewWiped ) );
}

/**
 * @brief [ScavengerExpeditionTest] 결함: 시신을 든 채 우주선에서 죽으면 시신이 실린 알림이 없었다(내려놓기 · 이륙 길에는 있다). 모두 죽으면 저절로 떠나고, 우주선 안의 죽음은 시신이 실린 것이다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, DyingOnShipWithBodyRecoversIt )
{
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_REQUIRE_TRUE( walk( *_expedition, 0, "outside" ) );
    _expedition->killPlayer( 0 );
    const sw::ScavengerScrap* pBody = nullptr;
    for ( const sw::ScavengerScrap& ground : _expedition->getFacility().getGroundScrap() )
    {
        pBody = ground.isBody() ? &ground : pBody;
    }
    SW_REQUIRE_TRUE( pBody != nullptr );
    const uint32 bodyUid = pBody->_uid;

    SW_REQUIRE_TRUE( walk( *_expedition, 1, "outside" ) );
    SW_REQUIRE_EQUAL( sw::ScavengerPickupResult::Ok, _expedition->pickUp( 1, bodyUid ) );
    SW_REQUIRE_TRUE( walk( *_expedition, 1, "ship" ) );
    _expedition->killPlayer( 1 );

    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::BodyRecovered ) );
    SW_EXPECT_EQUAL( sw::ScavengerPhase::InOrbit, _expedition->getPhase() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::CrewWiped ) );
    SW_EXPECT_EQUAL( int64( 54 ), _expedition->getCredits() ); // 5% 둘
}

/**
 * @brief [ScavengerExpeditionTest] 전멸: 우주선 고철의 비율을 올림으로 잃고 남는 것은 실은 순서를 지킨다. 시드가 같으면 같은 것을 잃는다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, WipeLosesShipScrapDeterministically )
{
    sw::optional<sw::ScavengerExpedition> twin;
    SW_REQUIRE_TRUE( open( twin, _catalog, 11 ) );
    const auto secureZero = [this]( sw::ScavengerExpedition& expedition )
    {
        (void)expedition.land();
        (void)haulEverything( expedition, 0 );
        expedition.killPlayer( 0 );
        expedition.killPlayer( 1 );
    };
    secureZero( *_expedition );
    secureZero( *twin );

    SW_REQUIRE_EQUAL( size_t( 1 ), _expedition->getShipScrap().size() ); // 셋의 50% 를 올림해 둘을 잃는다
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::CrewWiped ) );
    for ( const sw::ScavengerEvent& event : _listEvent )
    {
        if ( event._type == sw::ScavengerEvent::Type::CrewWiped )
            SW_EXPECT_EQUAL( 2, event._value );
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), twin->getShipScrap().size() );
    SW_EXPECT_EQUAL( _expedition->getShipScrap()[0]._uid, twin->getShipScrap()[0]._uid );
}

/**
 * @brief [ScavengerExpeditionTest] 전멸해도 최소한 정한 수는 남긴다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, WipeKeepsMinimum )
{
    sw::ScavengerCatalog keep;
    SW_REQUIRE_TRUE( keep.loadFromDetachedText( kScavengerKeepXML, "ScavengerTest" ) );
    sw::optional<sw::ScavengerExpedition> expedition;
    SW_REQUIRE_TRUE( open( expedition, keep, 11 ) );
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, expedition->land() );
    SW_REQUIRE_TRUE( haulEverything( *expedition, 0 ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), expedition->getShipScrap().size() );
    expedition->killPlayer( 0 );
    expedition->killPlayer( 1 );
    SW_EXPECT_EQUAL( size_t( 2 ), expedition->getShipScrap().size() );
}

/**
 * @brief [ScavengerExpeditionTest] 회사에서만 판다. 값은 고철 합 × 마감에 가까운 매입률이고 할당량을 채운다. 넘긴 만큼 보너스를 받고 할당량이 오른다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, SellingFulfilsQuota )
{
    sw::ScavengerActionResult result = sw::ScavengerActionResult::Ok;
    SW_EXPECT_EQUAL( 0, _expedition->sellAllShipScrap( result ) );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::WrongPhase, result );

    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_REQUIRE_TRUE( haulEverything( *_expedition, 0 ) );
    SW_EXPECT_EQUAL( 0, _expedition->sellAllShipScrap( result ) );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::NotCompany, result );
    SW_EXPECT_EQUAL( 30, _expedition->computeShipValue() );
    SW_EXPECT_EQUAL( 22, ScavengerExpeditionTestAccess::computeSellValue( *_expedition ) ); // 남은 1 일 — 매입률 0.75, 22.5 를 버린다

    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->takeOff() );
    SW_EXPECT_EQUAL( 0, _expedition->getQuota().getDaysLeft() );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( _expedition->getShipScrap().size() ) );
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->routeTo( "company" ) );
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_EXPECT_EQUAL( 0, sw::test::ReflectedFieldRead::read<int32>( _expedition->getFacility(), kRoomCountField ) );

    SW_EXPECT_EQUAL( 30, _expedition->sellAllShipScrap( result ) );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::Ok, result );
    SW_EXPECT_TRUE( _expedition->getShipScrap().empty() );
    SW_EXPECT_EQUAL( 30, _expedition->getQuota().getFulfilled() );
    SW_EXPECT_EQUAL( int64( 90 ), _expedition->getCredits() );

    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->takeOff() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::QuotaMet ) );
    SW_EXPECT_EQUAL( int64( 92 ), _expedition->getCredits() ); // 넘긴 10 / 5
    SW_EXPECT_EQUAL( 73, _expedition->getQuota().getQuota() ); // 20 + 50 × (1 + 1/16)
    SW_EXPECT_EQUAL( 1, _expedition->getQuota().getDaysLeft() );
}

/**
 * @brief [ScavengerExpeditionTest] 마감에 못 채우면 판이 Lose 로 끝나 궤도에 머물고, 그 뒤로는 내리지도 옮기지도 사지도 못한다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, MissingQuotaEndsTheGame )
{
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->takeOff() );
    SW_EXPECT_EQUAL( sw::ScavengerPhase::InOrbit, _expedition->getPhase() );
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, _expedition->getQuota().getResult() );
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->takeOff() );
    SW_EXPECT_EQUAL( sw::ScavengerPhase::InOrbit, _expedition->getPhase() );
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, _expedition->getQuota().getResult() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::ScavengerEvent::Type::QuotaMissed ) );

    SW_EXPECT_EQUAL( sw::ScavengerActionResult::WrongPhase, _expedition->land() );
    SW_EXPECT_EQUAL( sw::ScavengerActionResult::WrongPhase, _expedition->routeTo( "rust" ) );
    SW_EXPECT_EQUAL( sw::ShopResult::UnknownShop, _expedition->buyFromTerminal( "bolt", 1 ) );
}

/**
 * @brief [ScavengerExpeditionTest] 내린 채로 쓰고 읽으면 사람 · 고철 · 지도 · 시간이 이어지고 같은 시각에 떠난다. 사람 수가 다르면 거절한다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, StateRoundTripsWhileLanded )
{
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    const sw::ScavengerScrap scrap = _expedition->getFacility().getGroundScrap().front();
    SW_REQUIRE_TRUE( walk( *_expedition, 0, scrap._areaID ) );
    SW_REQUIRE_EQUAL( sw::ScavengerPickupResult::Ok, _expedition->pickUp( 0, scrap._uid ) );
    _expedition->update( sw::GameSeconds{ 100.0f } );

    sw::Archive written;
    _expedition->writeState( written );

    sw::optional<sw::ScavengerExpedition> restored;
    SW_REQUIRE_TRUE( open( restored, _catalog, 99 ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored->readState( reading ) );
    SW_EXPECT_EQUAL( sw::ScavengerPhase::Landed, restored->getPhase() );
    SW_EXPECT_NEAR( 10.0f, restored->getHoursOnMoon(), kScavengerTolerance );
    SW_EXPECT_EQUAL( 1, restored->findCrewMember( 0 )->_carry.getCount() );
    SW_EXPECT_EQUAL( scrap._areaID, restored->findCrewMember( 0 )->_areaID );
    SW_EXPECT_EQUAL( _expedition->getFacility().computeGroundValue(), restored->getFacility().computeGroundValue() );
    SW_EXPECT_TRUE( restored->getFacility().canTraverse( "outside", "entrance" ) );

    restored->update( sw::GameSeconds{ 70.0f } ); // 내린 지 17 시간
    SW_EXPECT_EQUAL( sw::ScavengerPhase::Landed, restored->getPhase() );
    restored->update( sw::GameSeconds{ 10.0f } ); // 18 시간 — 6 시에 내렸으니 자정이다
    SW_EXPECT_EQUAL( sw::ScavengerPhase::InOrbit, restored->getPhase() );

    sw::optional<sw::ScavengerExpedition> solo = sw::ScavengerExpedition::make( _bare.make( _catalog ), _wallet, _clock, _weather, _flags, _storage, 1, 1 );
    SW_REQUIRE_TRUE( solo.has_value() );
    sw::Archive readingAgain( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( solo->readState( readingAgain ) );
}

/**
 * @brief [ScavengerExpeditionTest] 보면 멈추는 괴물 · 소리만 듣는 괴물 · 보는 것만 아는 괴물은 저마다 다르게 걷는다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, ThreatTypesHuntDifferently )
{
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_REQUIRE_TRUE( walk( *_expedition, 0, "entrance" ) );
    sw::ScavengerThreat threat;
    threat._areaID  = "room1"; // 방 1 의 부모는 늘 정문 방이다
    threat._bIndoor = SW_TRUE;
    sw::vector<sw::ScavengerNoise> listNoise;
    const auto                     next = [&]( const utf8* pType, uint32 movingMask )
    { return threat.computeNextArea( *_catalog.findThreat( sw::hashed_string( pType ) ), *_expedition, listNoise, movingMask ); };

    // 어두운 시설에서는 보고 있어도 멈추지 않고, 손전등으로 마주 보면 멈춘다.
    const sw::float2 facing = _expedition->getFacility().computeDirection( "entrance", "room1" );
    _expedition->setFacing( 0, facing );
    SW_EXPECT_TRUE( next( "statue", 0 ) == sw::hashed_string( "entrance" ) );
    _expedition->toggleLight( 0 );
    SW_EXPECT_TRUE( next( "statue", 0 ) == threat._areaID );
    _expedition->setFacing( 0, sw::float2{ -facing._x, -facing._y } );
    SW_EXPECT_TRUE( next( "statue", 0 ) == sw::hashed_string( "entrance" ) );
    _expedition->toggleLight( 0 );

    // 눈먼 괴물은 소리가 닿을 때만 간다.
    SW_EXPECT_TRUE( next( "blind", 0 ) == threat._areaID );
    sw::ScavengerNoise noise;
    noise._areaID = "entrance";
    noise._remaining.start( sw::Duration::fromSeconds( 1 ) );
    listNoise.push_back( noise );
    SW_EXPECT_TRUE( next( "blind", 0 ) == threat._areaID ); // 닿는 칸 0
    listNoise[0]._reach = 1;
    SW_EXPECT_TRUE( next( "blind", 0 ) == sw::hashed_string( "entrance" ) );

    // 불을 끄고 서 있으면 지나치고, 걷거나 켜면 보인다.
    SW_EXPECT_TRUE( next( "seer", 0 ) == threat._areaID );
    SW_EXPECT_TRUE( next( "seer", 1u ) == sw::hashed_string( "entrance" ) );
    _expedition->toggleLight( 0 );
    SW_EXPECT_TRUE( next( "seer", 0 ) == sw::hashed_string( "entrance" ) );
}

/**
 * @brief [ScavengerExpeditionTest] 같은 칸에 서 있어도 괴물은 저마다 알아챈 사람만 해친다. 보고 있는 괴물은 해치지 않는다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, ThreatsDamageOnlyWhomTheyNotice )
{
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_REQUIRE_TRUE( walk( *_expedition, 0, "entrance" ) );
    sw::ScavengerThreat threat;
    threat._areaID  = "entrance";
    threat._bIndoor = SW_TRUE;
    sw::vector<sw::ScavengerNoise> listNoise;
    const auto                     canThreatDamage = [&]( const utf8* pType, uint32 movingMask )
    { return threat.canDamage( *_catalog.findThreat( sw::hashed_string( pType ) ), *_expedition, listNoise, movingMask, 0 ); };
    SW_EXPECT_TRUE( canThreatDamage( "lurker", 0 ) );
    SW_EXPECT_TRUE( canThreatDamage( "statue", 0 ) );
    SW_EXPECT_FALSE( canThreatDamage( "blind", 0 ) );
    SW_EXPECT_FALSE( canThreatDamage( "seer", 0 ) );
    SW_EXPECT_TRUE( canThreatDamage( "seer", 1u ) );
    _expedition->toggleLight( 0 );
    SW_EXPECT_FALSE( canThreatDamage( "statue", 0 ) );
    SW_EXPECT_TRUE( canThreatDamage( "seer", 0 ) );
    sw::ScavengerNoise noise;
    noise._areaID = "entrance";
    noise._remaining.start( sw::Duration::fromSeconds( 1 ) );
    listNoise.push_back( noise );
    SW_EXPECT_TRUE( canThreatDamage( "blind", 0 ) );
    threat._areaID = "room1";
    SW_EXPECT_FALSE( canThreatDamage( "lurker", 0 ) );
}

/**
 * @brief [ScavengerExpeditionTest] 삽은 죽을 수 있는 괴물만 치고, 체력이 다하면 목록에서 뺀다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, ShovelKillsMortalThreats )
{
    sw::vector<sw::ScavengerThreat> listThreat( 2 );
    listThreat[0]._entryID = "statue";
    listThreat[0]._areaID  = "entrance";
    listThreat[1]._entryID = "lurker";
    listThreat[1]._areaID  = "entrance";
    listThreat[1]._health  = 2;
    sw::optional<sw::ScavengerThreat> killed;
    SW_EXPECT_TRUE( sw::ScavengerThreat::strike( listThreat, _catalog, "entrance", killed ) );
    SW_EXPECT_FALSE( killed.has_value() );
    SW_EXPECT_TRUE( sw::ScavengerThreat::strike( listThreat, _catalog, "entrance", killed ) );
    SW_EXPECT_TRUE( killed.has_value() );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listThreat.size() ) );
    SW_EXPECT_FALSE( sw::ScavengerThreat::strike( listThreat, _catalog, "entrance", killed ) ); // 죽지 않는 괴물만 남았다
}

/**
 * @brief [ScavengerExpeditionTest] 말은 옆 칸까지, 무전은 어디서나 들리고, 화면은 우주선에서는 고른 사람 · 죽으면 산 사람을 보인다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, RadioReachAndViewCrew )
{
    SW_REQUIRE_EQUAL( sw::ScavengerActionResult::Ok, _expedition->land() );
    SW_EXPECT_EQUAL( 1, _expedition->findViewCrew( 0, 1 ) ); // 우주선에서 안내
    SW_REQUIRE_TRUE( walk( *_expedition, 0, "entrance" ) );
    SW_EXPECT_EQUAL( 0, _expedition->findViewCrew( 0, 1 ) );
    const sw::vector<sw::hashed_string> listThreat{ "room1" };
    SW_EXPECT_EQUAL( 0, _expedition->warnCrew( 0, listThreat, false ) ); // 우주선은 두 칸 밖이다
    SW_EXPECT_EQUAL( 1, _expedition->warnCrew( 0, listThreat, true ) );
    SW_EXPECT_TRUE( _expedition->findCrewMember( 1 )->_warnedAreaID == sw::hashed_string( "room1" ) );
    // HUD 의 경고: 들은 이에게만, 기억한 위협까지의 칸 수다
    SW_EXPECT_FALSE( _expedition->computeWarningSteps( 0 ).has_value() );
    const sw::optional<int32> warningSteps = _expedition->computeWarningSteps( 1 );
    const sw::optional<int32> pathSteps    = _expedition->getFacility().computeStepDistance( "ship", "room1" );
    SW_REQUIRE_TRUE( warningSteps.has_value() && pathSteps.has_value() );
    SW_EXPECT_EQUAL( *pathSteps, *warningSteps );

    _expedition->toggleLight( 1 );
    sw::Archive written;
    _expedition->writeState( written );
    sw::optional<sw::ScavengerExpedition> restored;
    SW_REQUIRE_TRUE( open( restored, _catalog, 99 ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored->readState( reading ) );
    SW_EXPECT_EQUAL( SW_TRUE, restored->findCrewMember( 1 )->_bLightOn );
    SW_EXPECT_TRUE( restored->findCrewMember( 1 )->_warnRemaining.isActive() );
    SW_EXPECT_TRUE( restored->findCrewMember( 1 )->_warnedAreaID == sw::hashed_string( "room1" ) );

    // 죽은 사람에게는 경고가 없다 — 0 번이 살아 있어 원정은 내려 있는 채다
    SW_EXPECT_TRUE( restored->computeWarningSteps( 1 ).has_value() );
    restored->killPlayer( 1 );
    SW_EXPECT_EQUAL( sw::ScavengerPhase::Landed, restored->getPhase() );
    SW_EXPECT_FALSE( restored->computeWarningSteps( 1 ).has_value() );

    // 경고는 `warnTime`(기본 8 초)이 지나면 사라진다
    _expedition->update( sw::GameSeconds{ 9.0f } );
    SW_EXPECT_EQUAL( sw::ScavengerPhase::Landed, _expedition->getPhase() );
    SW_EXPECT_FALSE( _expedition->computeWarningSteps( 1 ).has_value() );

    _expedition->killPlayer( 0 );
    SW_EXPECT_EQUAL( 1, _expedition->findViewCrew( 0, 0 ) ); // 관전
}

/**
 * @brief [ScavengerExpeditionTest] 결함: 사람 수 밖의 시신 번호(시신을 싣는 순간 범위 밖을 쓴다)와 NaN · 음수 내린 시간(자정 비교가 늘 거짓이라 우주선이 뜨지 않는다)을 받았다 — 거절하고 상태를 둔다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, ReadStateRefusesBrokenBodiesAndTime )
{
    sw::ScavengerScrap body = ScavengerTestUtil::makeScrap( 5, 0, 60.0f, true );
    body._bodyOf            = 1;
    SW_REQUIRE_TRUE( readFixture( body, 0.0f ) ); // 형식은 맞다
    SW_EXPECT_EQUAL( 1, _expedition->findCrewMember( 0 )->_carry.getCount() );

    sw::ScavengerScrap stray = body;
    stray._bodyOf            = 2;
    SW_EXPECT_FALSE( readFixture( stray, 0.0f ) );
    stray._bodyOf = 9999;
    SW_EXPECT_FALSE( readFixture( stray, 0.0f ) );
    stray._bodyOf = -2;
    SW_EXPECT_FALSE( readFixture( stray, 0.0f ) );
    SW_EXPECT_FALSE( readFixture( body, std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_FALSE( readFixture( body, -1.0f ) );
    SW_EXPECT_NEAR( 0.0f, _expedition->getHoursOnMoon(), kScavengerTolerance );
}

/**
 * @brief [ScavengerFacilityTest] 매입률은 적은 순서와 상관없이 점 사이를 보간하고 끝 밖은 끝 값이다. 점이 없으면 1 이다
 */
SW_TEST_CASE_F( ScavengerFacilityTest, BuyRateInterpolates )
{
    SW_EXPECT_NEAR( 1.0f, _catalog.computeBuyRate( -5 ), kScavengerTolerance );
    SW_EXPECT_NEAR( 1.0f, _catalog.computeBuyRate( 0 ), kScavengerTolerance );
    SW_EXPECT_NEAR( 0.75f, _catalog.computeBuyRate( 1 ), kScavengerTolerance );
    SW_EXPECT_NEAR( 0.5f, _catalog.computeBuyRate( 2 ), kScavengerTolerance );
    SW_EXPECT_NEAR( 0.5f, _catalog.computeBuyRate( 99 ), kScavengerTolerance );

    sw::ScavengerCatalog empty;
    SW_EXPECT_NEAR( 1.0f, empty.computeBuyRate( 3 ), kScavengerTolerance );
}

/**
 * @brief [ScavengerCatalogTest] 깨진 원소를 모두 알리고 파일째 거절한다(카탈로그는 전부 아니면 없음): 같은 날의 매입률, 범위 밖 값, 모르는 원소, 위성 없음
 */
SW_TEST_CASE( ScavengerCatalogTest, ReportsBrokenElements )
{
    SW_EXPECT_LOG( "ScavengerCatalog.BuyRateDaysLeft" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "ScavengerCatalog.NoMoonsNowhereLand" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    constexpr const utf8* kBrokenXML = R"(<ScavengerCatalog>
  <Quota start="50"/>
  <Quota start="0"/>
  <BuyRate daysLeft="1" rate="0.25"/>
  <BuyRate daysLeft="1" rate="0.75"/>
  <Scrap id="bolt" max="30"/>
  <Mystery/>
</ScavengerCatalog>)";
    sw::ScavengerCatalog  catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kBrokenXML, "ScavengerTest" ) );
    SW_EXPECT_EQUAL( sw::ScavengerQuotaDef{}._startQuota, catalog.getQuotaSettings()._startQuota );
    SW_EXPECT_NEAR( 1.0f, catalog.computeBuyRate( 1 ), kScavengerTolerance ); // 매입률 점이 없다
    SW_EXPECT_TRUE( catalog.getScraps().empty() );
}

/**
 * @brief [ScavengerCatalogTest] 나머지가 맞아도 같은 날의 매입률 하나로 파일째 거절한다. 결함: 뒤의 점만 버리고 로드가 성공했다
 */
SW_TEST_CASE( ScavengerCatalogTest, DuplicateBuyRateFailsTheLoad )
{
    SW_EXPECT_LOG( "ScavengerCatalog.BuyRateDaysLeft" );
    constexpr const utf8* kDuplicateXML = R"(<ScavengerCatalog>
  <BuyRate daysLeft="1" rate="0.25"/>
  <BuyRate daysLeft="1" rate="0.75"/>
  <Scrap id="bolt" min="10" max="10"/>
  <Moon id="rust" name="Rust" scrap="3" scrapMax="3"/>
</ScavengerCatalog>)";
    sw::ScavengerCatalog  catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kDuplicateXML, "ScavengerTest" ) );
    SW_EXPECT_TRUE( catalog.getScraps().empty() );
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( kScavengerKeepXML, "ScavengerTest" ) );
}

/**
 * @brief [ScavengerExpeditionTest] 결정성: 같은 입력이면 시설 생성(시드 난수) · 줍기 · 죽음 · 시신 · 자정 이륙 · 벌금이 같은 바이트를 내고, 중간 저장에서 이어도 같다
 */
SW_TEST_CASE_F( ScavengerExpeditionTest, ExpeditionDeterminism )
{
    const auto setup = [this]( ScavengerDeterminismRun& run ) -> bool
    {
        if ( run._clock.initialize( sw::WorldClockRules{} ) == false )
            return false;
        sw::optional<sw::ScavengerExpedition> made = sw::ScavengerExpedition::make( _bare.make( _catalog ), run._wallet, run._clock, run._weather, run._flags, run._storage, 11, 2 );
        if ( made.has_value() == false )
            return false;
        run._expedition.emplace( std::move( *made ) );
        return true;
    };
    const auto step = []( ScavengerDeterminismRun& run, int32 stepIndex )
    {
        sw::ScavengerExpedition& expedition = *run._expedition;
        const sw::hashed_string  arrRoute[] = { "outside", "entrance", "room1", "room2" };
        if ( stepIndex == 0 )
            (void)expedition.land();
        if ( 2 <= stepIndex && stepIndex < 6 )
            (void)expedition.movePlayer( 1, arrRoute[stepIndex - 2] ); // 시설 연결은 시드가 정한다 — 막힌 문은 거절된다
        if ( 20 <= stepIndex && stepIndex < 22 )
            (void)expedition.movePlayer( 0, arrRoute[stepIndex - 20] );
        for ( int32 player = 0; player < 2; ++player )
        {
            const sw::ScavengerExpedition::CrewMember* pMember = expedition.findCrewMember( player );
            for ( const sw::ScavengerScrap& scrap : expedition.getFacility().getGroundScrap() )
            {
                if ( stepIndex % 3 == player && scrap._areaID == pMember->_areaID )
                {
                    (void)expedition.pickUp( player, scrap._uid );
                    break;
                }
            }
        }
        if ( stepIndex == 30 )
            (void)expedition.applyDamage( 0, 30.0f );
        if ( stepIndex == 40 )
            (void)expedition.applyDamage( 1, 500.0f ); // 든 것이 떨어지고 시신이 남는다
        if ( 50 <= stepIndex && stepIndex < 52 )
            (void)expedition.movePlayer( 0, arrRoute[51 - stepIndex] );
        if ( stepIndex == 52 )
        {
            (void)expedition.movePlayer( 0, sw::ScavengerFacility::getShipAreaID() );
            (void)expedition.depositToShip( 0 );
        }
        expedition.update( sw::GameSeconds{ 2.0f } ); // 하루 240 초 — 내린 지 90 걸음에 자정이라 저절로 뜬다
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<ScavengerDeterminismRun>( setup, step, 160 ) );
}

SW_TEST_FILE_END()
