#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCarcass.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternHorse.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternOutlaw.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternSurvival.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestWesternRules )
using namespace sw;

namespace
{
    /** @struct WesternHonorTestAccess @brief `WesternHonor` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WesternHonorTestAccess
    {
        static constexpr const utf8* kChangeValue = "changeValue";

        static int32 changeValue( WesternHonor& self, int32 delta ) { return test::ReflectedMethod<int32( int32 )>::call( self, kChangeValue, delta ); }
    };

    /** @struct LawStateTestAccess @brief `LawState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LawStateTestAccess
    {
        static constexpr const utf8* kSetSeenByLaw = "setSeenByLaw";

        static void setSeenByLaw( LawState& self, const hashed_string& regionID, bool bSeen ) { test::ReflectedMethod<void( const hashed_string&, bool )>::call( self, kSetSeenByLaw, regionID, bSeen ); }
    };

    /** @struct WesternSurvivalTestAccess @brief `WesternSurvival` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WesternSurvivalTestAccess
    {
        static constexpr const utf8* kComputeFeltTemperature = "computeFeltTemperature";
        static constexpr const utf8* kGetGauge = "getGauge";

        static float32     computeFeltTemperature( const WesternSurvival& self, float32 airTemperature ) { return test::ReflectedMethod<float32( float32 )>::call( self, kComputeFeltTemperature, airTemperature ); }
        static RegenGauge& getGauge( WesternSurvival& self, WesternCore core ) { return test::ReflectedMethod<RegenGauge&( WesternCore )>::call( self, kGetGauge, core ); }
    };

    /** @struct WesternCarcassTestAccess @brief `WesternCarcass` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WesternCarcassTestAccess
    {
        static constexpr const utf8* kComputePeltStars = "computePeltStars";
        static constexpr const utf8* kComputeCarcassStars = "computeCarcassStars";

        static int32 computePeltStars( const WesternCatalog& catalog, const ItemCatalog& items, const WesternCarcass::Kill& kill ) { return test::ReflectedMethod<int32( const WesternCatalog&, const ItemCatalog&, const WesternCarcass::Kill& )>::callStatic<WesternCarcass>( kComputePeltStars, catalog, items, kill ); }
        static int32 computeCarcassStars( const WesternCatalog& catalog, const WesternCarcass& carcass ) { return test::ReflectedMethod<int32( const WesternCatalog&, const WesternCarcass& )>::callStatic<WesternCarcass>( kComputeCarcassStars, catalog, carcass ); }
    };

    /** @brief 말의 비공개 규칙 상태를 리플렉션 칸으로 읽습니다(테스트만 부르는 getter 를 두지 않는다). */
    struct WesternHorseTestAccess
    {
        static constexpr const utf8* kGetHealthCore = "getHealthCore";
        static constexpr const utf8* kGetStaminaCore = "getStaminaCore";
        static constexpr const utf8* kBrush = "brush";
        static constexpr const utf8* kFeed = "feed";
        static constexpr const utf8* kCalm = "calm";
        static constexpr const utf8* kGetBondLevel = "getBondLevel";

        static constexpr const utf8* kHealthField = "_health";
        static constexpr const utf8* kDefField    = "_pDef";

        static float32                    getHealthCore( const sw::WesternHorse& horse ) { return test::ReflectedMethod<float32()>::call( horse, kGetHealthCore ); }
        static float32                    getStaminaCore( const sw::WesternHorse& horse ) { return test::ReflectedMethod<float32()>::call( horse, kGetStaminaCore ); }
        static const sw::RegenGauge&      getHealth( const sw::WesternHorse& horse ) { return sw::test::ReflectedFieldRead::readReference<sw::RegenGauge>( horse, kHealthField ); }
        static const sw::WesternHorseDef& getDef( const sw::WesternHorse& horse ) { return *sw::test::ReflectedFieldRead::readReference<const sw::WesternHorseDef*>( horse, kDefField ); }
        static bool                       brush( WesternHorse& self ) { return test::ReflectedMethod<bool()>::call( self, kBrush ); }
        static bool                       feed( WesternHorse& self, const hashed_string& foodID ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kFeed, foodID ); }
        static bool                       calm( WesternHorse& self ) { return test::ReflectedMethod<bool()>::call( self, kCalm ); }
        static int32                      getBondLevel( const WesternHorse& self ) { return test::ReflectedMethod<int32()>::call( self, kGetBondLevel ); }
    };
} // namespace

// 서부극 키트의 규칙: 법(목격 · 신고 시간 · 입막음 · 수배 상한과 식기 · 현상금), 명예, 말(유대 · 코어 · 겁 · 질주), 생존(온도 · 데드아이), 사냥(가죽 등급 · 부패 · 값), 카탈로그 오류와 상태 바이트의 범위 검사.
// 상태 바이트는 객체의 리플렉션 칸만 범위 밖 값으로 바꿔 리플렉션 코덱으로 쓴다(정상 값이 읽히는 것을 함께 본다). 키트 Game_OpenWorldWestern(nogpu).

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 치명 오류로 멈춘다).
    constexpr const utf8* kDisguisedField = "_bDisguised";

    bool isDisguised( const sw::LawState& law )
    {
        return sw::test::ReflectedFieldRead::read<uint8>( law, kDisguisedField ) != SW_FALSE;
    }

    constexpr const utf8* kWesternXML =R"(<WesternCatalog currency="Dollar" extraHitPenalty="1">
  <Crime id="theft" reportTime="10" bounty="5" wanted="1" reputation="-5"/>
  <Crime id="murder" reportTime="20" bounty="51" wanted="2" reputation="-40"/>
  <Crime id="littering" reportTime="0" bounty="1" wanted="0"/>
  <Region id="lemoyne" wantedCooldown="60" disguiseScale="2" maskedBountyScale="0.5" bountyDecayPerDay="1" maxWanted="3"/>
  <Pursuit level="3" name="Manhunt" lawmen="8" shootOnSight="true"/>
  <Pursuit level="1" name="Search" lawmen="2"/>
  <Honor min="-1000" max="1000" start="0">
    <Tier name="Outlaw" min="-1000" discount="-0.1" flag="honor_low"/>
    <Tier name="Neutral" min="-200"/>
    <Tier name="Hero" min="500" discount="0.2" flag="honor_high"/>
    <Action id="help" delta="300"/>
    <Action id="brand" delta="-900"/>
  </Honor>
  <Horse id="steady" health="100" stamina="100" courage="0.5" gallopDrain="12" coreDrain="2" gallopCoreDrain="6" fearDecay="0.25" buckChance="0" healthRegenRatio="0.02" healthRegenDelay="3" staminaRegenRatio="0.1" staminaRegenDelay="1" exhaustRatio="0.25"/>
  <Horse id="wild" courage="0" buckChance="1" healthRegenRatio="0.02" healthRegenDelay="3" staminaRegenRatio="0.1" staminaRegenDelay="1" exhaustRatio="0.25"/>
  <Horse id="coin" courage="0" buckChance="0.5" healthRegenRatio="0.02" healthRegenDelay="3" staminaRegenRatio="0.1" staminaRegenDelay="1" exhaustRatio="0.25"/>
  <Horse id="slowmend" health="100" stamina="100" gallopDrain="12" staminaRegenRatio="0.01" exhaustRatio="1" healthRegenRatio="0.02" healthRegenDelay="3" staminaRegenDelay="1"/>
  <Bond level="1" xp="0"/>
  <Bond level="2" xp="10" unlocks="rear" stamina="10" fearResist="0.1"/>
  <Bond level="3" xp="30" unlocks="drift,piaffe" stamina="20" health="5" fearResist="0.3"/>
  <Breeding bondLevel="2" maxBreed="1" upChance="1" bonusPerGeneration="0.1"/>
  <BondExperience ride="0.1" brush="15" feed="10" calm="5" brushCooldown="6"/>
  <Survival comfortMin="5" comfortMax="30" coreDrain="1.5" temperatureDrain="0.5" minRegenScale="0.2" staminaRegen="15" deadEyeDrain="20" deadEyeMinimum="10" healthRegenDelay="4" staminaRegenDelay="1" deadEyeRegenDelay="2" exhaustRatio="0.2"/>
  <SlowAim level="2" timeScale="0.4" marks="3" hunts="2"/>
  <SlowAim level="1" timeScale="0.5" marks="0"/>
  <Animal id="deer" size="Medium" quality="3" pelt="1.5" carcass="3" decayHours="48" loot="deer_parts"/>
  <Animal id="rabbit" size="Small" quality="1" pelt="1" carcass="1"/>
  <HitZone id="head" penalty="0"/>
  <HitZone id="body" penalty="1"/>
  <HitZone id="gut" penalty="5"/>
  <PeltGrade scales="0,0.3,0.6,1"/>
</WesternCatalog>)";

    // 음식 · 옷 · 사냥 무기는 공통 아이템 카탈로그의 조각이다.
    constexpr const utf8* kWesternItemsXML = R"(<ItemCatalog>
  <Item id="hay"><WesternFood healthCore="25" staminaCore="15" health="10" bond="5"/></Item>
  <Item id="apple"><WesternFood healthCore="5"/></Item>
  <Item id="stew"><WesternFood healthCore="30" staminaCore="40" deadEyeCore="50" health="10" stamina="20"/></Item>
  <Item id="coat"><WesternClothing warmth="15"/></Item>
  <Item id="rifle"><WesternHuntWeapon sizes="Medium,Large"/></Item>
  <Item id="varmint"><WesternHuntWeapon sizes="Small"/></Item>
  <Item id="dynamite"><WesternHuntWeapon ruinsPelt="true"/></Item>
  <Item id="rock"/>
</ItemCatalog>)";

    constexpr float32 kWesternTolerance = sw::MathUtil::kCoarseEpsilon;

    /** @brief 카탈로그만 읽어 둔 판입니다. 스위트마다 이것을 물려받습니다. */
    struct WesternCatalogBase
    {
        sw::WesternCatalog _catalog{};
        sw::ItemCatalog    _items{};

        WesternCatalogBase()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kWesternXML, "WesternTest" ) );
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( kWesternItemsXML, "WesternTest" ) );
        }
    };

    /** @brief 말을 만듭니다. 만들지 못하면 멈춥니다(`make` 가 nullopt 를 돌려주는 경우는 별도 테스트가 본다). */
    sw::WesternHorse requireHorse( const sw::WesternCatalog& catalog, const sw::ItemCatalog& items, const sw::hashed_string& horseID, uint32 seed )
    {
        return sw::WesternHorse::make( catalog, items, horseID, seed ).value( SW_FUNCTION_SIGNATURE );
    }

    /** @brief 생존을 만듭니다. 만들지 못하면 멈춥니다. */
    sw::WesternSurvival requireSurvival( const sw::WesternCatalog& catalog, const sw::ItemCatalog& items )
    {
        return sw::WesternSurvival::make( catalog, items ).value( SW_FUNCTION_SIGNATURE );
    }

    /** @brief 지정한 목격자만 못 보는 시야입니다. */
    class WesternTestSight final : public sw::ILawWitnessSight
    {
    public:
        sw::vector<uint64> _listBlind{};
        mutable int32      _queryCount{ 0 };

        bool canWitnessSee( const sw::LawWitness& witness, const sw::float3& crimePosition ) const override
        {
            (void)crimePosition;
            ++_queryCount;
            for ( const uint64 blindID : _listBlind )
            {
                if ( blindID == witness._id )
                    return false;
            }
            return true;
        }
    };

    struct WesternLawTest : WesternCatalogBase
    {
        sw::LawState _law{ _catalog.getLawCatalog() };
        WesternTestSight    _sight{};
        sw::hashed_string   _region{ "lemoyne" };

        static sw::LawWitness makeWitness( uint64 witnessID, bool bLawman )
        {
            sw::LawWitness witness;
            witness._id      = witnessID;
            witness._bLawman = bLawman ? SW_TRUE : SW_FALSE;
            return witness;
        }

        uint32 commit( const sw::hashed_string& crimeID, const sw::vector<sw::LawWitness>& listWitness, bool bMasked = false )
        {
            return _law.commitCrime( crimeID, _region, sw::float3{}, listWitness, _sight, bMasked );
        }

        /** @brief 쌓인 알림을 꺼내 @p type 의 수를 셉니다. */
        int32 popCount( sw::LawEvent::Type type )
        {
            sw::vector<sw::LawEvent> listEvent;
            _law.pollEvents( listEvent );
            int32 count = 0;
            for ( const sw::LawEvent& event : listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }

        bool readFixtureRecords( float32 unseenCycle, int32 bounty, int32 wantedLevel, bool bTwice )
        {
            // 리플렉션 상태 칸(기록, 다음 사건, 변장)은 법 상태 하나의 칸을 바꿔 리플렉션 코덱으로 쓴다. 머리 · 칸 순서를 베끼지 않는다
            sw::LawState::RegionRecord record;
            record._regionID              = _region;
            record._unseenCycle._fraction = unseenCycle;
            record._bounty                = bounty;
            record._wantedLevel           = wantedLevel;
            sw::LawState                            reflected{ _catalog.getLawCatalog() };
            sw::vector<sw::LawState::RegionRecord>& listRecord = sw::test::ReflectedFieldRead::edit<sw::vector<sw::LawState::RegionRecord>>( reflected, "_listRecord" );
            for ( int32 index = 0; index < ( bTwice ? 2 : 1 ); ++index )
            {
                listRecord.push_back( record );
            }
            sw::Archive written;
            sw::StateIO io( written );
            io.reflected( reflected );
            return sw::StateBytesTestUtil::readFrom( written, _law );
        }

        bool readFixturePending( uint32 incidentID, uint32 nextIncidentID )
        {
            sw::LawState       reflected{ _catalog.getLawCatalog() };
            // 다음 사건 번호는 칸의 값 그대로 싣는다(`IDAllocator::restore` 는 0 을 거절해서 0 을 못 싣는다)
            sw::test::ReflectedFieldRead::edit<uint32>( reflected, "_incidentIDAllocator" ) = nextIncidentID;
            sw::LawState::PendingReport report;
            report._crimeID    = "theft";
            report._regionID   = _region;
            report._witnessID  = 77;
            report._incidentID = incidentID;
            report._remaining  = sw::Countdown( sw::Duration::fromSeconds( 3 ) );
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::LawState::PendingReport>>( reflected, "_listPending" ).push_back( report );
            sw::Archive written;
            sw::StateIO io( written );
            io.reflected( reflected );
            return sw::StateBytesTestUtil::readFrom( written, _law );
        }
    };

    struct WesternHorseTest : WesternCatalogBase
    {
        sw::WesternHorse _horse{ requireHorse( _catalog, _items, "steady", 7 ) };

        int32 popCount( sw::WesternHorse& horse, sw::WesternHorse::Event::Type type )
        {
            sw::vector<sw::WesternHorse::Event> listEvent;
            horse.pollEvents( listEvent );
            int32 count = 0;
            for ( const sw::WesternHorse::Event& event : listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }

        bool readFixture( const sw::hashed_string& horseID, float32 healthCore, float32 staminaCore, float32 hoursSinceBrush, const sw::vector<sw::hashed_string>& listAbility = {}, int32 bondLevel = 1 )
        {
            // 품종 id(손) 뒤에 리플렉션 상태 칸(능력, 코어 둘, 유대, 나머지 수, 난수)은 말 하나의 칸을 바꿔 리플렉션 코덱으로 쓴다
            sw::WesternHorse          reflected = requireHorse( _catalog, _items, "steady", 7 );
            sw::test::ReflectedFieldRead::edit<sw::DeterministicRandom32>( reflected, "_random" ).setSeed( 7 );
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::hashed_string>>( reflected, "_listAbility" ) = listAbility;
            sw::NeedSet& needs         = sw::test::ReflectedFieldRead::edit<sw::NeedSet>( reflected, "_needs" );
            needs._listValue[0]._value = healthCore;
            needs._listValue[1]._value = staminaCore;
            sw::test::ReflectedFieldRead::edit<float32>( reflected, "_hoursSinceBrush" )                   = hoursSinceBrush;
            sw::BondValue bond;
            bond._value                                                                 = static_cast<int32>( _catalog.getBondCurve().computeTotalXP( bondLevel ) );
            sw::test::ReflectedFieldRead::edit<sw::BondValue>( reflected, "_bond" )     = bond;
            sw::test::ReflectedFieldRead::edit<sw::RegenGauge>( reflected, "_health" )  = WesternHorseTestAccess::getHealth( _horse );
            sw::test::ReflectedFieldRead::edit<sw::RegenGauge>( reflected, "_stamina" ) = _horse.getStamina();
            sw::Archive written;
            sw::StateIO::writeName( written, horseID );
            sw::StateIO io( written );
            io.reflected( reflected );
            return sw::StateBytesTestUtil::readFrom( written, _horse );
        }
    };

    struct WesternSurvivalTest : WesternCatalogBase
    {
        sw::WesternSurvival _survival{ requireSurvival( _catalog, _items ) };

        bool readFixture( float32 healthCore, uint8 bSlowAimActive, const sw::vector<uint64>& listMark = {}, int32 deadEyeLevel = 2 )
        {
            // 판 수 칸(옷, 표시, 코어, 단계, 켜짐)은 생존 하나의 칸을 바꿔 리플렉션 코덱으로 쓴다
            sw::WesternSurvival       reflected                                                    = requireSurvival( _catalog, _items );
            sw::test::ReflectedFieldRead::edit<sw::vector<uint64>>( reflected, "_listMark" ) = listMark;
            sw::test::ReflectedFieldRead::edit<sw::NeedSet>( reflected, "_needs" )._listValue.front()._value = healthCore; // 첫 수치가 체력 코어다
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_deadEyeLevel" )          = deadEyeLevel;
            sw::test::ReflectedFieldRead::edit<uint8>( reflected, "_bSlowAimActive" )        = bSlowAimActive;
            sw::RegenGauge* const pGauge                                                           = &sw::test::ReflectedFieldRead::edit<sw::RegenGauge>( reflected, "_arrGauge" ); // 고정 배열의 첫 칸
            for ( const sw::WesternCore core : { sw::WesternCore::Health, sw::WesternCore::Stamina, sw::WesternCore::SlowAim } )
            {
                pGauge[static_cast<size_t>( core )] = WesternSurvivalTestAccess::getGauge( _survival, core );
            }
            sw::Archive written;
            sw::StateIO io( written );
            io.reflected( reflected );
            return sw::StateBytesTestUtil::readFrom( written, _survival );
        }
    };

    struct WesternHuntingTest : WesternCatalogBase
    {
        int32 stars( const sw::hashed_string& animal, const sw::hashed_string& weapon, const sw::hashed_string& zone, int32 hitCount ) const
        {
            return WesternCarcassTestAccess::computePeltStars( _catalog, _items, sw::WesternCarcass::Kill{ animal, weapon, zone, hitCount } );
        }

        sw::WesternCarcass carcass( int32 carcassStars, float32 ageHours ) const
        {
            sw::WesternCarcass made;
            made._animalID = "deer";
            made._stars    = carcassStars;
            made._ageHours = ageHours;
            return made;
        }
    };

    struct WesternHonorTest : WesternCatalogBase
    {
        sw::ReputationState _reputation{ _catalog.getHonorReputation() };
        sw::WesternHonor    _honor{ _catalog, _reputation };
    };

    /** @brief 콘텐츠의 활동 차례(달래기 · 솔질 · 먹이)대로 되는 첫 돌봄 하나를 합니다. 한 것이 없으면 빈 id 입니다. */
    sw::hashed_string careOnce( sw::WesternHorse& horse, const utf8* pFoodID )
    {
        for ( const utf8* pActivity : sw::WesternHorse::kArrCareActivity )
        {
            if ( horse.applyCare( sw::hashed_string( pActivity ), sw::hashed_string( pFoodID ) ) )
                return sw::hashed_string( pActivity );
        }
        return {};
    }
} // namespace

/**
 * @brief [WesternLawTest] 범죄 · 지역을 모르면 번호를 쓰지 않는다. 아무도 못 보면 번호만 붙고 현상금은 없다
 */
SW_TEST_CASE_F( WesternLawTest, CrimeNumbersAndUnwitnessedCrimes )
{
    SW_EXPECT_EQUAL( uint32( 0 ), commit( "nothing", {} ) );
    SW_EXPECT_EQUAL( uint32( 0 ), _law.commitCrime( "theft", "nowhere", sw::float3{}, {}, _sight, false ) );

    SW_EXPECT_EQUAL( uint32( 1 ), commit( "theft", {} ) );
    SW_EXPECT_EQUAL( 1, popCount( sw::LawEvent::Type::Unwitnessed ) );

    _sight._listBlind.push_back( 9 );
    SW_EXPECT_EQUAL( uint32( 2 ), commit( "theft", { makeWitness( 9, true ) } ) ); // 보안관이어도 못 보면 없는 일이다
    SW_EXPECT_EQUAL( 1, popCount( sw::LawEvent::Type::Unwitnessed ) );

    _law.update( sw::GameSeconds{ 100.0f } );
    SW_EXPECT_EQUAL( 0, _law.getBounty( _region ) );
    SW_EXPECT_EQUAL( 0, _law.getWantedLevel( _region ) );
}

/**
 * @brief [WesternLawTest] 결함: 무법자가 자리를 남기려고 목격자마다 시야(레이캐스트)를 한 번 더 돌았다. 범죄 하나가 누가 보았는지까지 답하고 후보마다 많아야 한 번 본다
 */
SW_TEST_CASE_F( WesternLawTest, CommitCrimeAnswersWhetherAnyoneSawIt )
{
    bool bWitnessed = true;
    _sight._listBlind.push_back( 9 );
    SW_EXPECT_TRUE( _law.commitCrime( "theft", _region, sw::float3{}, { makeWitness( 9, false ) }, _sight, false, &bWitnessed ) != 0 );
    SW_EXPECT_FALSE( bWitnessed );
    SW_EXPECT_EQUAL( 1, _sight._queryCount );

    SW_EXPECT_TRUE( _law.commitCrime( "theft", _region, sw::float3{}, { makeWitness( 9, false ), makeWitness( 1, false ) }, _sight, false, &bWitnessed ) != 0 );
    SW_EXPECT_TRUE( bWitnessed );
    SW_EXPECT_EQUAL( 3, _sight._queryCount );

    SW_EXPECT_TRUE( _law.commitCrime( "theft", _region, sw::float3{}, { makeWitness( 2, true ) }, _sight, false, &bWitnessed ) != 0 ); // 보안관은 일찍 끝나는 길이다
    SW_EXPECT_TRUE( bWitnessed );

    SW_EXPECT_EQUAL( uint32( 0 ), _law.commitCrime( "nothing", _region, sw::float3{}, { makeWitness( 1, false ) }, _sight, false, &bWitnessed ) );
    SW_EXPECT_FALSE( bWitnessed ); // 죄가 아니면 본 사람도 없다
}

/**
 * @brief [WesternLawTest] 시민은 신고 시간이 다 되어야 신고하고, 여럿이 보았어도 한 번만 오른다. 멈춘 시간에는 신고가 다가오지 않는다
 */
SW_TEST_CASE_F( WesternLawTest, CitizensReportOnceAfterReportTime )
{
    const uint32 incident = commit( "theft", { makeWitness( 1, false ), makeWitness( 2, false ) } );
    SW_EXPECT_EQUAL( uint32( 1 ), incident );
    SW_EXPECT_EQUAL( 2, _law.countPendingReports() );

    _law.update( sw::GameSeconds{ 0.0f } );
    _law.update( sw::GameSeconds{ -5.0f } );
    _law.update( sw::GameSeconds{ 9.0f } );
    SW_EXPECT_EQUAL( 0, _law.getBounty( _region ) );
    SW_EXPECT_EQUAL( 2, _law.countPendingReports() );

    _law.update( sw::GameSeconds{ 1.0f } ); // 정확히 다 된 걸음
    SW_EXPECT_EQUAL( 5, _law.getBounty( _region ) );
    SW_EXPECT_EQUAL( 1, _law.getWantedLevel( _region ) );
    SW_EXPECT_EQUAL( 0, _law.countPendingReports() );
    SW_EXPECT_EQUAL( 1, popCount( sw::LawEvent::Type::Reported ) );
}

/**
 * @brief [WesternLawTest] 보안관은 목록 어디에 있어도 그 자리에서 신고하고, 먼저 줄 선 시민의 신고는 지운다. 같은 범죄가 두 번 오르지 않는다
 */
SW_TEST_CASE_F( WesternLawTest, LawmanReportsImmediatelyAndClearsCitizens )
{
    _law.setDisguised( true );
    commit( "murder", { makeWitness( 1, false ), makeWitness( 2, true ), makeWitness( 3, false ) } );
    SW_EXPECT_EQUAL( 51, _law.getBounty( _region ) );
    SW_EXPECT_EQUAL( 2, _law.getWantedLevel( _region ) );
    SW_EXPECT_EQUAL( 0, _law.countPendingReports() );
    SW_EXPECT_FALSE( isDisguised( _law ) ); // 새로 신고된 모습이다

    _law.update( sw::GameSeconds{ 100.0f } );
    SW_EXPECT_EQUAL( 51, _law.getBounty( _region ) );
}

/**
 * @brief [WesternLawTest] 복면 범죄의 현상금은 배율을 곱해 반올림한다. 수배가 없는 범죄는 수배를 올리지 않고, 신고 시간 0 은 다음 걸음에 신고한다
 */
SW_TEST_CASE_F( WesternLawTest, MaskedBountyAndWantedlessCrime )
{
    commit( "murder", { makeWitness( 1, true ) }, true );
    SW_EXPECT_EQUAL( 26, _law.getBounty( _region ) ); // 51 × 0.5 = 25.5

    sw::LawState other{ _catalog.getLawCatalog() };
    (void)other.commitCrime( "littering", _region, sw::float3{}, { makeWitness( 2, false ) }, _sight, false );
    SW_EXPECT_EQUAL( 1, other.countPendingReports() );
    other.update( sw::GameSeconds{ 0.01f } );
    SW_EXPECT_EQUAL( 1, other.getBounty( _region ) );
    SW_EXPECT_EQUAL( 0, other.getWantedLevel( _region ) );
}

/**
 * @brief [WesternLawTest] 목격자를 모두 입막음하면 없던 일이다. 하나만 막으면 나머지가 신고하고, 신고한 뒤에는 늦었다. 한 목격자가 본 사건 여럿이 함께 지워진다
 */
SW_TEST_CASE_F( WesternLawTest, SilencingWitnesses )
{
    commit( "theft", { makeWitness( 1, false ), makeWitness( 2, false ) } );
    (void)popCount( sw::LawEvent::Type::Witnessed );
    SW_EXPECT_TRUE( _law.silenceWitness( 1 ) );
    SW_EXPECT_EQUAL( 0, popCount( sw::LawEvent::Type::ReportPrevented ) );
    SW_EXPECT_TRUE( _law.silenceWitness( 2 ) );
    SW_EXPECT_EQUAL( 1, popCount( sw::LawEvent::Type::ReportPrevented ) );
    SW_EXPECT_FALSE( _law.silenceWitness( 2 ) );
    _law.update( sw::GameSeconds{ 100.0f } );
    SW_EXPECT_EQUAL( 0, _law.getBounty( _region ) );

    commit( "theft", { makeWitness( 3, false ), makeWitness( 4, false ) } );
    SW_EXPECT_TRUE( _law.silenceWitness( 3 ) );
    _law.update( sw::GameSeconds{ 10.0f } );
    SW_EXPECT_EQUAL( 5, _law.getBounty( _region ) );
    SW_EXPECT_FALSE( _law.silenceWitness( 4 ) ); // 이미 신고했다
    SW_EXPECT_EQUAL( 5, _law.getBounty( _region ) );

    commit( "theft", { makeWitness( 5, false ) } );
    commit( "theft", { makeWitness( 5, false ) } );
    (void)popCount( sw::LawEvent::Type::Witnessed );
    SW_EXPECT_TRUE( _law.silenceWitness( 5 ) );
    SW_EXPECT_EQUAL( 2, popCount( sw::LawEvent::Type::ReportPrevented ) );
    SW_EXPECT_EQUAL( 0, _law.countPendingReports() );
}

/**
 * @brief [WesternLawTest] 결함: 수배가 상한이면 오르지 않는데도 "수배가 올랐다" 를 알렸다. 상한에서는 현상금만 오르고 알리지 않는다
 */
SW_TEST_CASE_F( WesternLawTest, WantedStopsAtRegionMaxWithoutEvent )
{
    commit( "murder", { makeWitness( 1, true ) } );
    SW_EXPECT_EQUAL( 1, popCount( sw::LawEvent::Type::WantedRaised ) );
    commit( "murder", { makeWitness( 1, true ) } );
    SW_EXPECT_EQUAL( 3, _law.getWantedLevel( _region ) ); // 2 + 2 를 상한 3 으로
    SW_EXPECT_EQUAL( 1, popCount( sw::LawEvent::Type::WantedRaised ) );

    commit( "murder", { makeWitness( 1, true ) } );
    SW_EXPECT_EQUAL( 3, _law.getWantedLevel( _region ) );
    SW_EXPECT_EQUAL( 153, _law.getBounty( _region ) );
    SW_EXPECT_EQUAL( 0, popCount( sw::LawEvent::Type::WantedRaised ) );
}

/**
 * @brief [WesternLawTest] 수배는 안 보이는 시간만큼 식는다: 보이면 멈추고 처음부터 세며, 변장하면 빠르고, 긴 걸음은 여러 단계를 내린다. 추적 단계가 바뀔 때 알린다
 */
SW_TEST_CASE_F( WesternLawTest, WantedCoolsWhileUnseen )
{
    commit( "theft", { makeWitness( 1, true ) } );
    SW_REQUIRE_EQUAL( 1, _law.getWantedLevel( _region ) );

    LawStateTestAccess::setSeenByLaw( _law, _region, true );
    _law.update( sw::GameSeconds{ 500.0f } );
    SW_EXPECT_EQUAL( 1, _law.getWantedLevel( _region ) );

    LawStateTestAccess::setSeenByLaw( _law, _region, false );
    _law.update( sw::GameSeconds{ 59.0f } );
    SW_EXPECT_EQUAL( 1, _law.getWantedLevel( _region ) );
    LawStateTestAccess::setSeenByLaw( _law, _region, true ); // 다시 보이면 처음부터 센다
    LawStateTestAccess::setSeenByLaw( _law, _region, false );
    _law.update( sw::GameSeconds{ 59.0f } );
    SW_EXPECT_EQUAL( 1, _law.getWantedLevel( _region ) );

    _law.setDisguised( true );
    _law.update( sw::GameSeconds{ 1.0f } ); // 59 + 2 ≥ 60
    SW_EXPECT_EQUAL( 0, _law.getWantedLevel( _region ) );
    SW_EXPECT_TRUE( _law.findPursuit( _region ) == nullptr );

    sw::LawState fresh{ _catalog.getLawCatalog() };
    (void)fresh.commitCrime( "murder", _region, sw::float3{}, { makeWitness( 1, true ) }, _sight, false );
    (void)fresh.commitCrime( "murder", _region, sw::float3{}, { makeWitness( 1, true ) }, _sight, false );
    SW_REQUIRE_TRUE( fresh.findPursuit( _region ) != nullptr );
    SW_EXPECT_EQUAL( sw::hashed_string( "Manhunt" ), fresh.findPursuit( _region )->_name );
    sw::vector<sw::LawEvent> listPolled;
    fresh.pollEvents( listPolled );
    listPolled.clear();

    fresh.update( sw::GameSeconds{ 120.0f } );
    SW_EXPECT_EQUAL( 1, fresh.getWantedLevel( _region ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Search" ), fresh.findPursuit( _region )->_name );
    fresh.pollEvents( listPolled );
    int32 lowered = 0;
    int32 changed = 0;
    for ( const sw::LawEvent& event : listPolled )
    {
        lowered += event._type == sw::LawEvent::Type::WantedLowered ? 1 : 0;
        changed += event._type == sw::LawEvent::Type::PursuitChanged ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 2, lowered );
    SW_EXPECT_EQUAL( 1, changed ); // 3 → 2 에서 Manhunt 가 Search 로 바뀌고, 2 → 1 은 그대로 Search 다
}

/**
 * @brief [WesternLawTest] 현상금 지불의 모든 갈래. 하루마다 줄되 0 아래로 가지 않는다
 */
SW_TEST_CASE_F( WesternLawTest, PayingBounty )
{
    sw::Wallet wallet;
    SW_EXPECT_EQUAL( sw::LawPayResult::UnknownRegion, _law.payBounty( "nowhere", wallet ) );
    SW_EXPECT_EQUAL( sw::LawPayResult::NoBounty, _law.payBounty( _region, wallet ) );

    commit( "theft", { makeWitness( 1, true ) } );
    SW_EXPECT_EQUAL( sw::LawPayResult::ActivelyWanted, _law.payBounty( _region, wallet ) );
    _law.update( sw::GameSeconds{ 60.0f } );
    SW_REQUIRE_EQUAL( 0, _law.getWantedLevel( _region ) );

    wallet.add( "Dollar", 4 );
    SW_EXPECT_EQUAL( sw::LawPayResult::NotEnoughMoney, _law.payBounty( _region, wallet ) );
    SW_EXPECT_EQUAL( int64( 4 ), wallet.getBalance( "Dollar" ) );
    SW_EXPECT_EQUAL( 5, _law.getBounty( _region ) );

    _law.advanceDay();
    SW_EXPECT_EQUAL( 4, _law.getBounty( _region ) );
    SW_EXPECT_EQUAL( sw::LawPayResult::Ok, _law.payBounty( _region, wallet ) );
    SW_EXPECT_EQUAL( int64( 0 ), wallet.getBalance( "Dollar" ) );
    SW_EXPECT_EQUAL( 0, _law.getBounty( _region ) );
    SW_EXPECT_EQUAL( sw::LawPayResult::NoBounty, _law.payBounty( _region, wallet ) );

    _law.advanceDay();
    SW_EXPECT_EQUAL( 0, _law.getBounty( _region ) );
}

/**
 * @brief [WesternLawTest] 결함: 모르는 지역을 `setSeenByLaw` 하면 기록이 생겨, 쓴 상태를 `readState` 가 통째로 거절했다(세이브 하나가 이름 하나에 막힌다). 왕복은 신고 대기까지 잇는다
 */
SW_TEST_CASE_F( WesternLawTest, UnknownRegionDoesNotPoisonState )
{
    LawStateTestAccess::setSeenByLaw( _law, "nowhere", true );
    commit( "theft", { makeWitness( 1, false ) } );
    _law.update( sw::GameSeconds{ 4.0f } );

    sw::Archive written;
    _law.writeState( written );
    sw::LawState restored{ _catalog.getLawCatalog() };
    sw::Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_EXPECT_EQUAL( 1, restored.countPendingReports() );
    restored.update( sw::GameSeconds{ 5.0f } );
    SW_EXPECT_EQUAL( 0, restored.getBounty( _region ) );
    restored.update( sw::GameSeconds{ 1.0f } ); // 남은 시간을 이었다
    SW_EXPECT_EQUAL( 5, restored.getBounty( _region ) );
}

/**
 * @brief [WesternLawTest] 결함: NaN · 음수 · 한 주기 넘는 안 보인 몫(수배가 영영 안 식거나 고리가 끝나지 않는다), 같은 지역의 두 기록, 다음 사건 번호 밖의 신고 대기(새 사건과 한 사건이 된다)를 그대로 받았다 — 거절하고 상태를 둔다
 */
SW_TEST_CASE_F( WesternLawTest, ReadStateRefusesBrokenRecords )
{
    SW_REQUIRE_TRUE( readFixtureRecords( 0.5f, 8, 2, false ) ); // 형식은 맞다
    SW_EXPECT_EQUAL( 8, _law.getBounty( _region ) );

    SW_EXPECT_FALSE( readFixtureRecords( std::numeric_limits<float32>::quiet_NaN(), 9, 2, false ) );
    SW_EXPECT_FALSE( readFixtureRecords( -1.0f, 9, 2, false ) );
    SW_EXPECT_FALSE( readFixtureRecords( 1.0e9f, 9, 2, false ) ); // 빼기 고리가 끝나지 않던 큰 몫(1e9 - 1 == 1e9)
    SW_EXPECT_FALSE( readFixtureRecords( 0.5f, -9, 2, false ) );
    SW_EXPECT_FALSE( readFixtureRecords( 0.5f, 9, -2, false ) );
    SW_EXPECT_FALSE( readFixtureRecords( 0.5f, 9, 4, false ) ); // 지역의 최대 수배(3)를 넘는다
    SW_EXPECT_FALSE( readFixtureRecords( 0.5f, 9, 2, true ) );
    SW_EXPECT_EQUAL( 8, _law.getBounty( _region ) );

    SW_EXPECT_TRUE( readFixturePending( 4, 5 ) );
    SW_EXPECT_EQUAL( 1, _law.countPendingReports() );
    SW_EXPECT_FALSE( readFixturePending( 5, 5 ) );
    SW_EXPECT_FALSE( readFixturePending( 0, 5 ) );
    SW_EXPECT_FALSE( readFixturePending( 1, 0 ) );
    SW_EXPECT_EQUAL( 1, _law.countPendingReports() );
}

/**
 * @brief [WesternHonorTest] 행동과 범죄가 값을 바꾸고 범위에서 자른 실제 변화를 돌려준다. 단계에 따라 값 배율과 대사 플래그가 바뀌고, 다른 단계의 플래그는 지워진다
 */
SW_TEST_CASE_F( WesternHonorTest, TierDrivesPriceAndFlags )
{
    sw::GameFlags flags;
    SW_EXPECT_EQUAL( sw::hashed_string( "Neutral" ), _honor.getTierName() );
    SW_EXPECT_NEAR( 1.0f, _honor.computePriceScale(), kWesternTolerance );

    SW_EXPECT_EQUAL( 0, _honor.applyAction( "nothing" ) );
    SW_EXPECT_EQUAL( 0, _honor.applyCrime( "nothing" ) );
    SW_EXPECT_EQUAL( -40, _honor.applyCrime( "murder" ) );
    SW_EXPECT_EQUAL( 300, _honor.applyAction( "help" ) );
    SW_EXPECT_EQUAL( 300, _honor.applyAction( "help" ) );
    SW_EXPECT_EQUAL( 560, _honor.getValue() );
    SW_EXPECT_EQUAL( sw::hashed_string( "Hero" ), _honor.getTierName() );
    SW_EXPECT_NEAR( 0.8f, _honor.computePriceScale(), kWesternTolerance );
    _honor.applyDialogueFlags( flags );
    SW_EXPECT_EQUAL( 1, flags.getFlag( sw::test::TestRunner::declareTestFlag( "honor_high" ) ) );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "honor_low" ) ) );

    SW_EXPECT_EQUAL( -900, _honor.applyAction( "brand" ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Outlaw" ), _honor.getTierName() );
    SW_EXPECT_NEAR( 1.1f, _honor.computePriceScale(), kWesternTolerance ); // 음수 할인은 웃돈이다
    _honor.applyDialogueFlags( flags );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "honor_high" ) ) );
    SW_EXPECT_EQUAL( 1, flags.getFlag( sw::test::TestRunner::declareTestFlag( "honor_low" ) ) );

    SW_EXPECT_EQUAL( 1340, WesternHonorTestAccess::changeValue( _honor, 99999 ) );
    SW_EXPECT_EQUAL( 1000, _honor.getValue() );
    SW_EXPECT_EQUAL( -2000, WesternHonorTestAccess::changeValue( _honor, -99999 ) );
    SW_EXPECT_EQUAL( -1000, _honor.getValue() );
}

/**
 * @brief [WesternHorseTest] 유대 경험치는 소수를 쌓아 단계를 올리고, 능력 · 최대치 보너스 · 알림을 낸다. 한 번에 여러 단계를 건너도 능력을 빠뜨리지 않고 상한에서 멈춘다
 */
SW_TEST_CASE_F( WesternHorseTest, BondLevelsUnlockAbilities )
{
    SW_EXPECT_EQUAL( 1, WesternHorseTestAccess::getBondLevel( _horse ) );
    SW_EXPECT_FALSE( _horse.hasAbility( "rear" ) );

    _horse.addBondXP( 0.0f );
    _horse.addBondXP( -5.0f );
    SW_EXPECT_NEAR( 0.0f, _horse.getBondExperience(), kWesternTolerance );

    _horse.addBondXP( 9.5f );
    SW_EXPECT_EQUAL( 1, WesternHorseTestAccess::getBondLevel( _horse ) );
    SW_EXPECT_NEAR( 9.5f, _horse.getBondExperience(), kWesternTolerance );
    _horse.addBondXP( 0.5f );
    SW_EXPECT_EQUAL( 2, WesternHorseTestAccess::getBondLevel( _horse ) );
    SW_EXPECT_TRUE( _horse.hasAbility( "rear" ) );
    SW_EXPECT_NEAR( 110.0f, _horse.getStamina().getMax(), kWesternTolerance );
    SW_EXPECT_EQUAL( 1, popCount( _horse, sw::WesternHorse::Event::Type::AbilityUnlocked ) );

    _horse.addBondXP( 1000.0f );
    SW_EXPECT_EQUAL( 3, WesternHorseTestAccess::getBondLevel( _horse ) );
    SW_EXPECT_TRUE( _horse.hasAbility( "rear" ) );
    SW_EXPECT_TRUE( _horse.hasAbility( "drift" ) );
    SW_EXPECT_TRUE( _horse.hasAbility( "piaffe" ) );
    SW_EXPECT_NEAR( 120.0f, _horse.getStamina().getMax(), kWesternTolerance ); // 보너스는 그 단계의 값이고 쌓이지 않는다
    SW_EXPECT_NEAR( 105.0f, WesternHorseTestAccess::getHealth( _horse ).getMax(), kWesternTolerance );
    SW_EXPECT_EQUAL( 2, popCount( _horse, sw::WesternHorse::Event::Type::AbilityUnlocked ) );

    _horse.addBondXP( 1000.0f );
    SW_EXPECT_EQUAL( 3, WesternHorseTestAccess::getBondLevel( _horse ) );
}

/**
 * @brief [WesternHorseTest] 탄 시간은 소수 경험치로 쌓이고, 내리면 멈춘다. 손질은 대기 시간이 지나야 한다(첫 손질은 바로 된다). 먹이의 유대가 없으면 기본값이다
 */
SW_TEST_CASE_F( WesternHorseTest, BondSourcesFollowTheirRules )
{
    _horse.update( sw::GameSeconds{ 5.0f }, 0.0f );
    SW_EXPECT_NEAR( 0.0f, _horse.getBondExperience(), kWesternTolerance );
    _horse.setRidden( true );
    _horse.update( sw::GameSeconds{ 5.0f }, 0.0f );
    SW_EXPECT_NEAR( 0.5f, _horse.getBondExperience(), kWesternTolerance );
    _horse.update( sw::GameSeconds{ 0.0f }, 1.0f ); // 게임 시간만 흐르면 탄 경험치는 없다
    SW_EXPECT_NEAR( 0.5f, _horse.getBondExperience(), kWesternTolerance );
    _horse.setRidden( false );

    SW_EXPECT_TRUE( WesternHorseTestAccess::brush( _horse ) );
    SW_EXPECT_NEAR( 15.5f, _horse.getBondExperience(), kWesternTolerance );
    SW_EXPECT_FALSE( WesternHorseTestAccess::brush( _horse ) );
    _horse.update( sw::GameSeconds{ 0.0f }, 5.0f );
    SW_EXPECT_FALSE( WesternHorseTestAccess::brush( _horse ) );
    _horse.update( sw::GameSeconds{ 0.0f }, 1.0f );
    SW_EXPECT_TRUE( WesternHorseTestAccess::brush( _horse ) );
    SW_EXPECT_NEAR( 30.5f, _horse.getBondExperience(), kWesternTolerance );

    _horse.addBondXP( 100.0f ); // 최고 단계에서는 더 쌓이지 않는다
    SW_EXPECT_NEAR( 30.5f, _horse.getBondExperience(), kWesternTolerance );

    sw::WesternHorse fed = requireHorse( _catalog, _items, "steady", 1 );
    SW_EXPECT_TRUE( WesternHorseTestAccess::feed( fed, "hay" ) );
    SW_EXPECT_NEAR( 5.0f, fed.getBondExperience(), kWesternTolerance );
    SW_EXPECT_TRUE( WesternHorseTestAccess::feed( fed, "apple" ) );
    SW_EXPECT_NEAR( 15.0f, fed.getBondExperience(), kWesternTolerance );
    SW_EXPECT_FALSE( WesternHorseTestAccess::feed( fed, "nothing" ) );
}

/**
 * @brief [WesternHorseTest] 돌봄 한 번은 겁이 있으면 달래고, 아니면 솔질하고, 아니면 한 몫이 낭비 없이 들어갈 때만 먹인다 — 키를 계속 눌러도 유대 경험치를 모을 수 없다
 */
SW_TEST_CASE_F( WesternHorseTest, CareDoesOneThingAndCannotBeFarmed )
{
    SW_EXPECT_FALSE( WesternHorseTestAccess::calm( _horse ) ); // 겁이 없으면 달랠 것이 없다
    SW_EXPECT_NEAR( 0.0f, _horse.getBondExperience(), kWesternTolerance );

    SW_EXPECT_TRUE( careOnce( _horse, "apple" ) == sw::hashed_string( sw::WesternHorse::kBrushActivity ) ); // 코어가 가득 차 먹이지 않고, 첫 손질은 바로 된다
    SW_EXPECT_NEAR( 15.0f, _horse.getBondExperience(), kWesternTolerance );
    SW_EXPECT_TRUE( careOnce( _horse, "apple" ).empty() ); // 손질 대기 중이고 코어도 가득
    SW_EXPECT_NEAR( 15.0f, _horse.getBondExperience(), kWesternTolerance );

    _horse.update( sw::GameSeconds{ 0.0f }, 5.0f );                          // 코어 둘이 2 × 5 줄어 90, 손질은 아직 대기(6 시간)
    SW_EXPECT_TRUE( careOnce( _horse, "nothing" ).empty() ); // 모르는 먹이는 먹이지 않는다
    SW_EXPECT_TRUE( careOnce( _horse, "apple" ) == sw::hashed_string( sw::WesternHorse::kFeedActivity ) );
    SW_EXPECT_NEAR( 95.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );
    SW_EXPECT_NEAR( 25.0f, _horse.getBondExperience(), kWesternTolerance );
    SW_EXPECT_TRUE( careOnce( _horse, "apple" ) == sw::hashed_string( sw::WesternHorse::kFeedActivity ) );
    SW_EXPECT_NEAR( 100.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );
    SW_EXPECT_TRUE( careOnce( _horse, "apple" ).empty() ); // 한 몫(5)이 남은 칸(0)에 들어가지 않는다
    SW_EXPECT_NEAR( 100.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );

    sw::WesternHorse spooked = requireHorse( _catalog, _items, "steady", 3 );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, spooked.frighten( 1.0f ) ); // 용기 0.5 라 겁 0.5
    SW_EXPECT_TRUE( careOnce( spooked, "apple" ) == sw::hashed_string( sw::WesternHorse::kCalmActivity ) );      // 손질이 되는 말도 겁이 먼저다
    SW_EXPECT_NEAR( 0.0f, spooked.getFear(), kWesternTolerance );
    SW_EXPECT_NEAR( 5.0f, spooked.getBondExperience(), kWesternTolerance );
    SW_EXPECT_TRUE( careOnce( spooked, "apple" ) == sw::hashed_string( sw::WesternHorse::kBrushActivity ) );
    SW_EXPECT_NEAR( 20.0f, spooked.getBondExperience(), kWesternTolerance );
}

/** @brief [WesternHorseTest] 말은 표의 돌봄만 안다 — 씬이 잘못 적은 활동 id 를 가려낸다 */
SW_TEST_CASE_F( WesternHorseTest, OnlyListedCareActivitiesAreKnown )
{
    for ( const utf8* pActivity : sw::WesternHorse::kArrCareActivity )
    {
        SW_EXPECT_TRUE( sw::WesternHorse::isCareActivity( sw::hashed_string( pActivity ) ) );
    }
    SW_EXPECT_FALSE( sw::WesternHorse::isCareActivity( "brsuh" ) );
    SW_EXPECT_FALSE( _horse.canCare( "brsuh", "apple" ) );
}

/**
 * @brief [WesternHorseTest] 코어는 게임 시간으로 줄어 바닥에 멈추고 먹이로 차되 최대를 넘지 않는다. 회복 배율은 코어에 비례하고 범위 밖 코어를 자른다
 */
SW_TEST_CASE_F( WesternHorseTest, CoresDrainFeedAndScaleRegen )
{
    _horse.update( sw::GameSeconds{ 0.0f }, 20.0f );
    SW_EXPECT_NEAR( 60.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );
    _horse.update( sw::GameSeconds{ 0.0f }, -5.0f );
    SW_EXPECT_NEAR( 60.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );

    _horse.takeDamage( 30.0f );
    SW_EXPECT_TRUE( WesternHorseTestAccess::feed( _horse, "hay" ) );
    SW_EXPECT_NEAR( 85.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );
    SW_EXPECT_NEAR( 75.0f, WesternHorseTestAccess::getStaminaCore( _horse ), kWesternTolerance );
    SW_EXPECT_NEAR( 80.0f, WesternHorseTestAccess::getHealth( _horse ).getValue(), kWesternTolerance );
    SW_EXPECT_TRUE( WesternHorseTestAccess::feed( _horse, "hay" ) );
    SW_EXPECT_NEAR( 100.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );

    _horse.update( sw::GameSeconds{ 0.0f }, 1000.0f );
    SW_EXPECT_NEAR( 0.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );

    const sw::WesternSurvivalDef& survival = _catalog.getSurvival(); // 말과 사람이 같은 회복 곡선을 쓴다
    SW_EXPECT_NEAR( 0.2f, survival.computeRegenScale( 0.0f ), kWesternTolerance );
    SW_EXPECT_NEAR( 0.6f, survival.computeRegenScale( 50.0f ), kWesternTolerance );
    SW_EXPECT_NEAR( 1.0f, survival.computeRegenScale( 100.0f ), kWesternTolerance );
    SW_EXPECT_NEAR( 1.0f, survival.computeRegenScale( 150.0f ), kWesternTolerance );
    SW_EXPECT_NEAR( 0.2f, survival.computeRegenScale( -10.0f ), kWesternTolerance );
}

/**
 * @brief [WesternHorseTest] 질주한 걸음은 코어가 더 줄고 다음 걸음에는 풀린다. 바닥나면 한 번 알리고 탈진한다. 결함: 탈진해 달리지 못한 걸음도 질주로 쳐 코어가 더 줄었다
 */
SW_TEST_CASE_F( WesternHorseTest, GallopDrainsAndExhausts )
{
    SW_EXPECT_TRUE( _horse.gallop( 1.0f ) );
    SW_EXPECT_NEAR( 88.0f, _horse.getStamina().getValue(), kWesternTolerance );
    _horse.update( sw::GameSeconds{ 0.0f }, 1.0f );
    SW_EXPECT_NEAR( 92.0f, WesternHorseTestAccess::getStaminaCore( _horse ), kWesternTolerance ); // 2 + 6
    _horse.update( sw::GameSeconds{ 0.0f }, 1.0f );
    SW_EXPECT_NEAR( 90.0f, WesternHorseTestAccess::getStaminaCore( _horse ), kWesternTolerance ); // 2

    SW_EXPECT_FALSE( _horse.gallop( 10.0f ) );
    SW_EXPECT_TRUE( _horse.getStamina().isExhausted() );
    SW_EXPECT_EQUAL( 1, popCount( _horse, sw::WesternHorse::Event::Type::Exhausted ) );
    _horse.update( sw::GameSeconds{ 0.0f }, 1.0f );
    SW_EXPECT_NEAR( 82.0f, WesternHorseTestAccess::getStaminaCore( _horse ), kWesternTolerance ); // 바닥에 닿은 걸음까지는 달렸다

    SW_EXPECT_FALSE( _horse.gallop( 1.0f ) );
    SW_EXPECT_EQUAL( 0, popCount( _horse, sw::WesternHorse::Event::Type::Exhausted ) );
    _horse.update( sw::GameSeconds{ 0.0f }, 1.0f );
    SW_EXPECT_NEAR( 80.0f, WesternHorseTestAccess::getStaminaCore( _horse ), kWesternTolerance ); // 달리지 못한 걸음
    SW_EXPECT_TRUE( _horse.getStamina().isExhausted() );

    _horse.update( sw::GameSeconds{ 10.0f }, 0.0f );
    SW_EXPECT_FALSE( _horse.getStamina().isExhausted() );
    SW_EXPECT_TRUE( _horse.gallop( 0.1f ) );
}

/**
 * @brief [WesternHorseTest] 겁은 용기와 유대만큼 덜 쌓이고 시간에 식는다. 한계를 넘으면 지워지며, 탄 사람이 없으면 떨어뜨릴 수 없고 떨어뜨리면 내린 상태다
 */
SW_TEST_CASE_F( WesternHorseTest, FearBuildsAndThrowsRider )
{
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, _horse.frighten( 0.0f ) );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, _horse.frighten( -1.0f ) );
    SW_EXPECT_NEAR( 0.0f, _horse.getFear(), kWesternTolerance );

    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, _horse.frighten( 1.0f ) ); // 용기 0.5
    SW_EXPECT_NEAR( 0.5f, _horse.getFear(), kWesternTolerance );
    _horse.update( sw::GameSeconds{ 1.0f }, 0.0f );
    SW_EXPECT_NEAR( 0.25f, _horse.getFear(), kWesternTolerance );
    WesternHorseTestAccess::calm( _horse );
    SW_EXPECT_NEAR( 0.0f, _horse.getFear(), kWesternTolerance );
    SW_EXPECT_NEAR( 5.0f, _horse.getBondExperience(), kWesternTolerance );

    _horse.addBondXP( 100.0f ); // 3 단계 — 저항 0.5 + 0.3
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, _horse.frighten( 1.0f ) );
    SW_EXPECT_NEAR( 0.2f, _horse.getFear(), kWesternTolerance );

    sw::WesternHorse wild = requireHorse( _catalog, _items, "wild", 3 );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Rearing, wild.frighten( 1.0f ) ); // 탄 사람이 없다
    SW_EXPECT_NEAR( 0.0f, wild.getFear(), kWesternTolerance );
    SW_EXPECT_EQUAL( 1, popCount( wild, sw::WesternHorse::Event::Type::Spooked ) );
    wild.setRidden( true );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Bucked, wild.frighten( 1.0f ) );
    SW_EXPECT_EQUAL( 1, popCount( wild, sw::WesternHorse::Event::Type::ThrewRider ) );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Rearing, wild.frighten( 1.0f ) ); // 이미 떨어뜨렸다

    sw::WesternHorse tame = requireHorse( _catalog, _items, "steady", 3 );
    tame.setRidden( true );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, tame.frighten( 1.0f ) );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Rearing, tame.frighten( 1.0f ) ); // 확률 0 이면 떨어뜨리지 않는다
}

/**
 * @brief [WesternHorseTest] 탔는지와 상관없이 난수를 하나씩 써서 같은 시드의 수열이 어긋나지 않는다
 */
SW_TEST_CASE_F( WesternHorseTest, RandomStreamIgnoresRider )
{
    sw::WesternHorse ridden = requireHorse( _catalog, _items, "coin", 11 );
    sw::WesternHorse empty  = requireHorse( _catalog, _items, "coin", 11 );
    for ( int32 fright = 0; fright < 8; ++fright )
    {
        ridden.setRidden( true );
        (void)ridden.frighten( 1.0f );
        (void)empty.frighten( 1.0f );
    }
    ridden.setRidden( true );
    empty.setRidden( true );
    for ( int32 fright = 0; fright < 16; ++fright )
    {
        SW_EXPECT_EQUAL( ridden.frighten( 1.0f ), empty.frighten( 1.0f ) );
        ridden.setRidden( true );
        empty.setRidden( true );
    }
}

/**
 * @brief [WesternHorseTest] 품종이 다른 말에 읽어도 그 품종으로 바뀌고 유대 · 능력 · 난수 수열을 잇는다. 모르는 품종은 거절한다
 */
SW_TEST_CASE_F( WesternHorseTest, StateRoundTripsAcrossBreeds )
{
    sw::WesternHorse coin = requireHorse( _catalog, _items, "coin", 5 );
    coin.addBondXP( 12.5f );
    coin.setRidden( true );

    sw::Archive written;
    coin.writeState( written );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( _horse.readState( reading ) );

    SW_EXPECT_EQUAL( sw::hashed_string( "coin" ), WesternHorseTestAccess::getDef( _horse )._id );
    SW_EXPECT_EQUAL( 2, WesternHorseTestAccess::getBondLevel( _horse ) );
    SW_EXPECT_TRUE( _horse.hasAbility( "rear" ) );
    SW_EXPECT_NEAR( 12.5f, _horse.getBondExperience(), kWesternTolerance );
    SW_EXPECT_NEAR( 110.0f, _horse.getStamina().getMax(), kWesternTolerance );
    for ( int32 fright = 0; fright < 8; ++fright )
    {
        SW_EXPECT_EQUAL( coin.frighten( 1.0f ), _horse.frighten( 1.0f ) );
    }
    SW_EXPECT_FALSE( readFixture( "nothing", 50.0f, 50.0f, 0.0f ) );
}

/**
 * @brief [WesternHorseTest] 결함: 코어와 손질 시간은 범위를 보지 않아 NaN 코어(회복 배율이 영영 NaN) · 음수 손질 시간을 그대로 받았다 — 거절하고 상태를 둔다
 */
SW_TEST_CASE_F( WesternHorseTest, ReadStateRefusesOutOfRangeValues )
{
    SW_REQUIRE_TRUE( readFixture( "steady", 50.0f, 60.0f, 1.0f ) ); // 형식은 맞다
    SW_EXPECT_NEAR( 50.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );

    const float32 nan = std::numeric_limits<float32>::quiet_NaN();
    SW_EXPECT_FALSE( readFixture( "steady", nan, 60.0f, 1.0f ) );
    SW_EXPECT_FALSE( readFixture( "steady", -1.0f, 60.0f, 1.0f ) );
    SW_EXPECT_FALSE( readFixture( "steady", 100.5f, 60.0f, 1.0f ) );
    SW_EXPECT_FALSE( readFixture( "steady", 50.0f, nan, 1.0f ) );
    SW_EXPECT_FALSE( readFixture( "steady", 50.0f, -1.0f, 1.0f ) );
    SW_EXPECT_FALSE( readFixture( "steady", 50.0f, 60.0f, nan ) );
    SW_EXPECT_FALSE( readFixture( "steady", 50.0f, 60.0f, -1.0f ) );
    SW_EXPECT_NEAR( 50.0f, WesternHorseTestAccess::getHealthCore( _horse ), kWesternTolerance );
    SW_EXPECT_NEAR( 60.0f, WesternHorseTestAccess::getStaminaCore( _horse ), kWesternTolerance );
}

/**
 * @brief [WesternHorseTest] 결함: 능력 목록을 그대로 받아 유대 없이 능력을 열 수 있었다. 겹친 능력, 모르는 능력, 지금 단계보다 뒤에 열리는 능력을 거절하고 상태를 둔다
 */
SW_TEST_CASE_F( WesternHorseTest, ReadStateRefusesAbilitiesNotUnlocked )
{
    SW_REQUIRE_TRUE( readFixture( "steady", 50.0f, 60.0f, 1.0f, { "rear" }, 2 ) ); // 형식은 맞다
    SW_EXPECT_TRUE( _horse.hasAbility( "rear" ) );

    SW_EXPECT_FALSE( readFixture( "steady", 50.0f, 60.0f, 1.0f, { "rear", "rear" }, 2 ) );
    SW_EXPECT_FALSE( readFixture( "steady", 50.0f, 60.0f, 1.0f, { "fly" }, 2 ) );
    SW_EXPECT_FALSE( readFixture( "steady", 50.0f, 60.0f, 1.0f, { "drift" }, 2 ) ); // 3 단계에서 열린다
    SW_EXPECT_FALSE( readFixture( "steady", 50.0f, 60.0f, 1.0f, { "rear" }, 1 ) );
    SW_EXPECT_TRUE( _horse.hasAbility( "rear" ) );
    SW_EXPECT_FALSE( _horse.hasAbility( "drift" ) );
}

/**
 * @brief [WesternSurvivalTest] 편한 범위 안(경계 포함)에서는 기본 감소만, 추우면 체력 코어가, 더우면 스태미나 코어가 벗어난 만큼 더 준다. 옷은 체감 온도를 올린다. 바닥 아래로 가지 않는다
 */
SW_TEST_CASE_F( WesternSurvivalTest, TemperatureDrainsTheRightCore )
{
    _survival.update( sw::GameSeconds{ 0.0f }, 2.0f, 5.0f ); // 편한 범위의 아래 경계
    SW_EXPECT_NEAR( 97.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
    SW_EXPECT_NEAR( 97.0f, _survival.getCore( sw::WesternCore::Stamina ), kWesternTolerance );
    _survival.update( sw::GameSeconds{ 0.0f }, 2.0f, 30.0f ); // 위 경계
    SW_EXPECT_NEAR( 94.0f, _survival.getCore( sw::WesternCore::Stamina ), kWesternTolerance );
    SW_EXPECT_NEAR( 94.0f, _survival.getCore( sw::WesternCore::SlowAim ), kWesternTolerance );

    _survival.update( sw::GameSeconds{ 0.0f }, 2.0f, 0.0f ); // 5 도 춥다 — 체력만 5 더
    SW_EXPECT_NEAR( 86.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
    SW_EXPECT_NEAR( 91.0f, _survival.getCore( sw::WesternCore::Stamina ), kWesternTolerance );
    _survival.update( sw::GameSeconds{ 0.0f }, 2.0f, 40.0f ); // 10 도 덥다 — 스태미나만 10 더
    SW_EXPECT_NEAR( 83.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
    SW_EXPECT_NEAR( 78.0f, _survival.getCore( sw::WesternCore::Stamina ), kWesternTolerance );

    SW_EXPECT_FALSE( _survival.setClothing( { "coat", "nothing" } ) );
    SW_EXPECT_NEAR( 0.0f, _survival.computeWarmth(), kWesternTolerance ); // 바뀌지 않았다
    SW_REQUIRE_TRUE( _survival.setClothing( { "coat" } ) );
    SW_EXPECT_NEAR( 15.0f, _survival.computeWarmth(), kWesternTolerance );
    SW_EXPECT_NEAR( 5.0f, WesternSurvivalTestAccess::computeFeltTemperature( _survival, -10.0f ), kWesternTolerance );
    _survival.update( sw::GameSeconds{ 0.0f }, 2.0f, -10.0f ); // 옷 덕분에 춥지 않다
    SW_EXPECT_NEAR( 80.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );

    _survival.update( sw::GameSeconds{ 0.0f }, -2.0f, -10.0f );
    SW_EXPECT_NEAR( 80.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
    _survival.update( sw::GameSeconds{ 0.0f }, 9999.0f, -10.0f );
    SW_EXPECT_NEAR( 0.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
}

/**
 * @brief [WesternSurvivalTest] 먹으면 코어가 범위 안에서 차고 게이지가 바로 찬다. 게이지 회복 속도는 코어에 비례한다
 */
SW_TEST_CASE_F( WesternSurvivalTest, EatingAndRegenScale )
{
    SW_EXPECT_FALSE( _survival.eat( "nothing" ) );
    _survival.setCore( sw::WesternCore::Health, 50.0f );
    _survival.setCore( sw::WesternCore::Stamina, 80.0f );
    _survival.setCore( sw::WesternCore::SlowAim, 0.0f );
    (void)WesternSurvivalTestAccess::getGauge( _survival, sw::WesternCore::Health ).reduce( 30.0f );
    SW_EXPECT_TRUE( _survival.eat( "stew" ) );
    SW_EXPECT_NEAR( 80.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
    SW_EXPECT_NEAR( 100.0f, _survival.getCore( sw::WesternCore::Stamina ), kWesternTolerance ); // 120 을 자른다
    SW_EXPECT_NEAR( 50.0f, _survival.getCore( sw::WesternCore::SlowAim ), kWesternTolerance );
    SW_EXPECT_NEAR( 80.0f, WesternSurvivalTestAccess::getGauge( _survival, sw::WesternCore::Health ).getValue(), kWesternTolerance );

    _survival.setCore( sw::WesternCore::Health, -5.0f );
    SW_EXPECT_NEAR( 0.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
    _survival.setCore( sw::WesternCore::Health, 500.0f );
    SW_EXPECT_NEAR( 100.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );

    _survival.setCore( sw::WesternCore::Stamina, 0.0f );
    SW_EXPECT_NEAR( 0.2f, _catalog.getSurvival().computeRegenScale( _survival.getCore( sw::WesternCore::Stamina ) ), kWesternTolerance );
    (void)WesternSurvivalTestAccess::getGauge( _survival, sw::WesternCore::Stamina ).reduce( 50.0f );
    _survival.update( sw::GameSeconds{ 2.0f }, 0.0f, 20.0f ); // 지연 1 초 뒤 1 초 × 15 × 0.2
    SW_EXPECT_NEAR( 53.0f, WesternSurvivalTestAccess::getGauge( _survival, sw::WesternCore::Stamina ).getValue(), kWesternTolerance );
}

/**
 * @brief [WesternSurvivalTest] 데드아이: 최소량(같아도 된다) · 겹쳐 켜기 · 단계의 표시 개수와 시간 배율. 켠 동안은 차지 않고, 바닥나면 저절로 꺼져 표시를 지운다
 */
SW_TEST_CASE_F( WesternSurvivalTest, SlowAimLifecycle )
{
    SW_EXPECT_NEAR( 1.0f, _survival.getTimeScale(), kWesternTolerance );
    SW_EXPECT_FALSE( _survival.markTarget( 1 ) ); // 꺼져 있다

    SW_REQUIRE_TRUE( _survival.activateSlowAim() );
    SW_EXPECT_FALSE( _survival.activateSlowAim() );
    SW_EXPECT_NEAR( 0.5f, _survival.getTimeScale(), kWesternTolerance );
    SW_EXPECT_FALSE( _survival.markTarget( 1 ) ); // 1 단계는 표시가 없다

    _survival.setSlowAimLevel( 99 ); // 그 단계 이하에서 가장 높은 것
    SW_EXPECT_NEAR( 0.4f, _survival.getTimeScale(), kWesternTolerance );
    SW_EXPECT_EQUAL( 3, _survival.getMarkLimit() );
    SW_EXPECT_TRUE( _survival.markTarget( 1 ) );
    SW_EXPECT_TRUE( _survival.markTarget( 1 ) ); // 같은 대상에 또 표시해도 된다
    SW_EXPECT_TRUE( _survival.markTarget( 2 ) );
    SW_EXPECT_FALSE( _survival.markTarget( 3 ) );

    _survival.update( sw::GameSeconds{ 1.0f }, 0.0f, 20.0f );
    SW_EXPECT_NEAR( 80.0f, WesternSurvivalTestAccess::getGauge( _survival, sw::WesternCore::SlowAim ).getValue(), kWesternTolerance );
    SW_EXPECT_TRUE( _survival.isSlowAimActive() );

    _survival.update( sw::GameSeconds{ 10.0f }, 0.0f, 20.0f );
    SW_EXPECT_FALSE( _survival.isSlowAimActive() );
    SW_EXPECT_TRUE( _survival.getMarks().empty() );
    SW_EXPECT_NEAR( 1.0f, _survival.getTimeScale(), kWesternTolerance );

    _survival.setSlowAimLevel( 0 );
    SW_EXPECT_EQUAL( 0, _survival.getMarkLimit() );
}

/**
 * @brief [WesternSurvivalTest] 게이지가 최소량보다 적으면 켜지 못하고, 최소량과 같으면 켠다
 */
SW_TEST_CASE_F( WesternSurvivalTest, SlowAimNeedsMinimum )
{
    sw::RegenGauge& gauge = WesternSurvivalTestAccess::getGauge( _survival, sw::WesternCore::SlowAim );
    (void)gauge.reduce( 95.0f );
    SW_EXPECT_FALSE( _survival.activateSlowAim() );
    gauge.restore( 5.0f );
    SW_EXPECT_TRUE( _survival.activateSlowAim() );
}

/**
 * @brief [WesternSurvivalTest] 상태는 범위 밖 코어와 깨진 깃발을 거절하고 그대로 둔다
 */
SW_TEST_CASE_F( WesternSurvivalTest, InitializeAndStateChecks )
{
    SW_REQUIRE_TRUE( readFixture( 40.0f, SW_TRUE ) ); // 형식은 맞다
    SW_EXPECT_NEAR( 40.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
    SW_EXPECT_TRUE( _survival.isSlowAimActive() );

    SW_EXPECT_FALSE( readFixture( std::numeric_limits<float32>::quiet_NaN(), SW_FALSE ) );
    SW_EXPECT_FALSE( readFixture( -1.0f, SW_FALSE ) );
    SW_EXPECT_FALSE( readFixture( 101.0f, SW_FALSE ) );
    SW_EXPECT_FALSE( readFixture( 50.0f, 2 ) );
    SW_EXPECT_FALSE( readFixture( 50.0f, SW_TRUE, {}, -1 ) );         // 음수 단계
    SW_EXPECT_FALSE( readFixture( 50.0f, SW_FALSE, { 1 } ) );         // 꺼져 있는데 표시가 있다
    SW_EXPECT_FALSE( readFixture( 50.0f, SW_TRUE, { 1, 2, 3, 4 } ) ); // 2 단계는 셋까지다
    SW_EXPECT_FALSE( readFixture( 50.0f, SW_TRUE, { 1 }, 1 ) );       // 1 단계는 표시가 없다
    SW_EXPECT_NEAR( 40.0f, _survival.getCore( sw::WesternCore::Health ), kWesternTolerance );
    SW_EXPECT_TRUE( _survival.isSlowAimActive() );
    SW_EXPECT_TRUE( _survival.getMarks().empty() );

    SW_REQUIRE_TRUE( readFixture( 50.0f, SW_TRUE, { 1, 1, 2 } ) ); // 같은 대상에 또 표시해도 된다
    SW_EXPECT_EQUAL( size_t( 3 ), _survival.getMarks().size() );
}

/**
 * @brief [WesternHuntingTest] 가죽 등급 계산: 크기에 안 맞는 무기 · 부위 · 더 쏜 발 · 폭발물 · 모르는 이름, 0 과 품질로 자르기
 */
SW_TEST_CASE_F( WesternHuntingTest, PeltStarsFromKill )
{
    SW_EXPECT_EQUAL( 3, stars( "deer", "rifle", "head", 1 ) );
    SW_EXPECT_EQUAL( 2, stars( "deer", "varmint", "head", 1 ) ); // 크기가 안 맞는다
    SW_EXPECT_EQUAL( 2, stars( "deer", "rifle", "body", 1 ) );
    SW_EXPECT_EQUAL( 1, stars( "deer", "varmint", "body", 1 ) );
    SW_EXPECT_EQUAL( 1, stars( "deer", "rifle", "head", 3 ) );
    SW_EXPECT_EQUAL( 0, stars( "deer", "rifle", "gut", 1 ) ); // 음수로 가지 않는다
    SW_EXPECT_EQUAL( 0, stars( "deer", "dynamite", "head", 1 ) );
    SW_EXPECT_EQUAL( 3, stars( "deer", "nothing", "nothing", 1 ) ); // 모르는 무기 · 부위는 벌점이 없다
    SW_EXPECT_EQUAL( 3, stars( "deer", "rifle", "head", 0 ) );      // 맞힌 발이 없어도 등급은 품질을 넘지 않는다
    SW_EXPECT_EQUAL( 3, stars( "deer", "rifle", "head", -9 ) );
    SW_EXPECT_EQUAL( 0, stars( "nothing", "rifle", "head", 1 ) );
    SW_EXPECT_EQUAL( 1, stars( "rabbit", "varmint", "head", 1 ) ); // 품질 1
    SW_EXPECT_EQUAL( 0, stars( "rabbit", "rifle", "head", 1 ) );

    const sw::WesternCarcass made = sw::WesternCarcass::makeCarcass( _catalog, _items, sw::WesternCarcass::Kill{ "deer", "rifle", "body", 1 } );
    SW_EXPECT_EQUAL( 2, made._stars );
    SW_EXPECT_EQUAL( sw::hashed_string( "deer" ), made._animalID );
}

/**
 * @brief [WesternHuntingTest] 사체는 부패 시간의 반에서(같아도) 한 등급 떨어지고 다 되면(같아도) 썩는다. 시간은 되돌리지 못한다
 */
SW_TEST_CASE_F( WesternHuntingTest, CarcassDecayBoundaries )
{
    sw::WesternCarcass fresh = carcass( 3, 0.0f );
    sw::WesternCarcass::ageCarcass( fresh, -100.0f );
    SW_EXPECT_NEAR( 0.0f, fresh._ageHours, kWesternTolerance );
    sw::WesternCarcass::ageCarcass( fresh, 23.5f );
    SW_EXPECT_EQUAL( 3, WesternCarcassTestAccess::computeCarcassStars( _catalog, fresh ) );

    SW_EXPECT_EQUAL( 2, WesternCarcassTestAccess::computeCarcassStars( _catalog, carcass( 3, 24.0f ) ) );
    SW_EXPECT_EQUAL( 0, WesternCarcassTestAccess::computeCarcassStars( _catalog, carcass( 0, 24.0f ) ) ); // 음수로 가지 않는다
    SW_EXPECT_FALSE( sw::WesternCarcass::isRotten( _catalog, carcass( 3, 47.5f ) ) );
    SW_EXPECT_TRUE( sw::WesternCarcass::isRotten( _catalog, carcass( 3, 48.0f ) ) );
    SW_EXPECT_EQUAL( 0, WesternCarcassTestAccess::computeCarcassStars( _catalog, carcass( 3, 48.0f ) ) );

    sw::WesternCarcass unknown;
    unknown._animalID = "nothing";
    SW_EXPECT_TRUE( sw::WesternCarcass::isRotten( _catalog, unknown ) );
}

/**
 * @brief [WesternHuntingTest] 벗기기: 지금 등급의 가죽과 전리품을 주고, 다시 벗기거나 썩은 것을 벗기면 아무것도 내지 않는다
 */
SW_TEST_CASE_F( WesternHuntingTest, SkinningOnceWithLoot )
{
    sw::LootCatalog       loot;
    constexpr const utf8* kLootXML = R"(<LootCatalog><Table id="deer_parts"><Entry item="meat" weight="1"/></Table></LootCatalog>)";
    SW_REQUIRE_TRUE( loot.loadFromDetachedText( kLootXML, "WesternTest" ) );
    sw::DeterministicRandom32 random;
    random.setSeed( 3 );
    sw::ItemStackList items;
    sw::WesternPelt   pelt;

    sw::WesternCarcass aged = carcass( 3, 30.0f );
    SW_REQUIRE_TRUE( sw::WesternCarcass::skin( _catalog, aged, &loot, nullptr, random, pelt, items ) );
    SW_EXPECT_EQUAL( 2, pelt._stars );
    SW_EXPECT_EQUAL( sw::hashed_string( "deer" ), pelt._animalID );
    SW_EXPECT_EQUAL( 1, items.getItemCount( "meat" ) );
    SW_EXPECT_TRUE( aged._bSkinned != SW_FALSE );

    SW_EXPECT_FALSE( sw::WesternCarcass::skin( _catalog, aged, &loot, nullptr, random, pelt, items ) );
    SW_EXPECT_EQUAL( 1, items.getItemCount( "meat" ) );

    sw::WesternCarcass rotten = carcass( 3, 48.0f );
    SW_EXPECT_FALSE( sw::WesternCarcass::skin( _catalog, rotten, &loot, nullptr, random, pelt, items ) );
    SW_EXPECT_TRUE( rotten._bSkinned == SW_FALSE );

    sw::WesternCarcass noLoot = carcass( 1, 0.0f );
    SW_EXPECT_LOG( "WesternCarcass.LootCatalogMissing" ); // 전리품을 적은 동물이다
    SW_EXPECT_FALSE( sw::WesternCarcass::skin( _catalog, noLoot, nullptr, nullptr, random, pelt, items ) );
    SW_EXPECT_TRUE( noLoot._bSkinned == SW_FALSE );
    SW_EXPECT_EQUAL( 1, items.getItemCount( "meat" ) );
}

/**
 * @brief [WesternHuntingTest] 값(센트): 가죽은 등급 배율을 곱하고 범위 밖 등급을 자른다. 사체는 고기 값이 있어 0 성도 1 성 값이며 벗기면 절반, 썩으면 0 이다
 */
SW_TEST_CASE_F( WesternHuntingTest, PricesInCents )
{
    SW_EXPECT_EQUAL( 150, sw::WesternCarcass::computePeltPrice( _catalog, sw::WesternPelt{ "deer", 3 } ) );
    SW_EXPECT_EQUAL( 90, sw::WesternCarcass::computePeltPrice( _catalog, sw::WesternPelt{ "deer", 2 } ) );
    SW_EXPECT_EQUAL( 45, sw::WesternCarcass::computePeltPrice( _catalog, sw::WesternPelt{ "deer", 1 } ) );
    SW_EXPECT_EQUAL( 0, sw::WesternCarcass::computePeltPrice( _catalog, sw::WesternPelt{ "deer", 0 } ) );
    SW_EXPECT_EQUAL( 0, sw::WesternCarcass::computePeltPrice( _catalog, sw::WesternPelt{ "deer", -1 } ) );
    SW_EXPECT_EQUAL( 150, sw::WesternCarcass::computePeltPrice( _catalog, sw::WesternPelt{ "deer", 9 } ) );
    SW_EXPECT_EQUAL( 0, sw::WesternCarcass::computePeltPrice( _catalog, sw::WesternPelt{ "nothing", 3 } ) );

    SW_EXPECT_EQUAL( 300, sw::WesternCarcass::computeCarcassPrice( _catalog, carcass( 3, 0.0f ) ) );
    SW_EXPECT_EQUAL( 180, sw::WesternCarcass::computeCarcassPrice( _catalog, carcass( 3, 24.0f ) ) );
    SW_EXPECT_EQUAL( 90, sw::WesternCarcass::computeCarcassPrice( _catalog, carcass( 0, 0.0f ) ) );
    sw::WesternCarcass skinned = carcass( 3, 0.0f );
    skinned._bSkinned          = SW_TRUE;
    SW_EXPECT_EQUAL( 150, sw::WesternCarcass::computeCarcassPrice( _catalog, skinned ) );
    SW_EXPECT_EQUAL( 0, sw::WesternCarcass::computeCarcassPrice( _catalog, carcass( 3, 48.0f ) ) );
}

/**
 * @brief [WesternCatalogBase] 단계표는 적은 순서와 상관없이 그 단계 이하에서 가장 높은 것을 찾는다. 0 이하의 수배는 추적이 없다
 */
SW_TEST_CASE_F( WesternCatalogBase, LevelTablesAreSorted )
{
    SW_EXPECT_TRUE( _catalog.getLawCatalog().findPursuit( 0 ) == nullptr );
    SW_EXPECT_TRUE( _catalog.getLawCatalog().findPursuit( -1 ) == nullptr );
    SW_REQUIRE_TRUE( _catalog.getLawCatalog().findPursuit( 2 ) != nullptr );
    SW_EXPECT_EQUAL( sw::hashed_string( "Search" ), _catalog.getLawCatalog().findPursuit( 2 )->_name );
    SW_EXPECT_EQUAL( sw::hashed_string( "Manhunt" ), _catalog.getLawCatalog().findPursuit( 9 )->_name );
    SW_EXPECT_TRUE( _catalog.findSlowAimLevel( 0 ) == nullptr );
    SW_EXPECT_EQUAL( 1, _catalog.findSlowAimLevel( 1 )->_level );
    SW_EXPECT_EQUAL( 2, _catalog.findSlowAimLevel( 2 )->_level );
    SW_EXPECT_NEAR( 0.0f, _catalog.getGradeScale( -1 ), kWesternTolerance );
    SW_EXPECT_NEAR( 1.0f, _catalog.getGradeScale( 9 ), kWesternTolerance );
    SW_EXPECT_EQUAL( 3, _catalog.getBondCurve().getMaxLevel() );
}

/**
 * @brief [WesternCatalogTest] 결함: 뒤집힌 명예 범위도 세력을 만들어 값을 뒤집힌 범위로 잘랐으므로 파일째 거절한다(카탈로그는 전부 아니면 없음). 이름 없는 단계도 찾기에서 빈 이름에 걸렸다 — 필수다
 */
SW_TEST_CASE( WesternCatalogTest, BrokenHonorIsNotAdded )
{
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    sw::WesternCatalog    inverted;
    constexpr const utf8* kInvertedXML = R"(<WesternCatalog currency="Dollar"><Honor min="5" max="1"/><Crime id="theft"/></WesternCatalog>)";
    SW_EXPECT_FALSE( inverted.loadFromDetachedText( kInvertedXML, "WesternTest" ) );
    SW_EXPECT_TRUE( inverted.getHonorReputation().find( sw::hashed_string( sw::WesternCatalog::kHonorFactionID ) ) == nullptr );
    SW_EXPECT_TRUE( inverted.getLawCatalog().findCrime( "theft" ) == nullptr );
}

/**
 * @brief [WesternCatalogTest] 이름 없는 명예 단계는 알리고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( WesternCatalogTest, HonorTierNeedsName )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    sw::WesternCatalog    catalog;
    constexpr const utf8* kNamelessXML = R"(<WesternCatalog currency="Dollar"><Honor><Tier min="0"/><Tier name="Known" min="10"/></Honor><Crime id="theft"/></WesternCatalog>)";
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kNamelessXML, "WesternTest" ) );
    SW_EXPECT_TRUE( catalog.findHonorTier( "Known" ) == nullptr );
    SW_EXPECT_TRUE( catalog.getHonorReputation().find( sw::hashed_string( sw::WesternCatalog::kHonorFactionID ) ) == nullptr );
}

/**
 * @brief [WesternCatalogTest] 결함: 음수 가죽 배율은 음수 값을, 오르지 않는 유대 경험치는 조용히 1 칸을 만들었다 — 오류로 알린다. 모자란 배율 · 모르는 크기 · 모르는 원소도 알리고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( WesternCatalogTest, ReportsBrokenTables )
{
    SW_EXPECT_LOG( "WesternCatalog.PeltGradeScalesNeedsExactly" );
    SW_EXPECT_LOG( "WesternCatalog.PeltGradeScalesNegative" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "WesternCatalog.BondExperienceNotRising" );
    sw::WesternCatalog    catalog;
    constexpr const utf8* kBrokenXML = R"(<WesternCatalog currency="Dollar">
  <PeltGrade scales="0,0.3,0.6"/>
  <PeltGrade scales="0,-0.3,0.6,1"/>
  <Bond level="1" xp="50"/>
  <Bond level="2" xp="50"/>
  <Mystery/>
  <Crime id="theft"/>
</WesternCatalog>)";
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kBrokenXML, "WesternTest" ) );
    SW_EXPECT_TRUE( catalog.getBondLevels().empty() );
    SW_EXPECT_TRUE( catalog.getLawCatalog().findCrime( "theft" ) == nullptr );
}

/**
 * @brief [WesternCatalogTest] 나머지가 맞아도 오르지 않는 유대 경험치 하나로 파일째 거절한다. 결함: 1 칸으로 채우고 로드가 성공했다
 */
SW_TEST_CASE( WesternCatalogTest, BondExperienceNotRisingFailsTheLoad )
{
    SW_EXPECT_LOG( "WesternCatalog.BondExperienceNotRising" );
    sw::WesternCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<WesternCatalog currency="Dollar"><Bond level="1" xp="50"/><Bond level="2" xp="50"/><Crime id="theft"/></WesternCatalog>)", "WesternTest" ) );
    SW_EXPECT_TRUE( catalog.getLawCatalog().findCrime( "theft" ) == nullptr );
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( R"(<WesternCatalog currency="Dollar"><Bond level="1" xp="50"/><Bond level="2" xp="80"/><Crime id="theft"/></WesternCatalog>)", "WesternTest" ) );
    SW_EXPECT_EQUAL( size_t( 2 ), catalog.getBondLevels().size() );
}

/**
 * @brief [WesternCatalogTest] 데드아이 단계는 사냥 수가 찰 때 열린다(`hunts`) — 그 수 이하에서 가장 높은 단계 번호이고, 앞 단계보다 적은 사냥 수는 파일째 거절한다
 */
SW_TEST_CASE( WesternCatalogTest, SlowAimLevelsOpenByHunts )
{
    sw::WesternCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kWesternXML, "WesternTest" ) );
    SW_EXPECT_EQUAL( 1, catalog.findSlowAimLevelForHuntCount( 0 ) );
    SW_EXPECT_EQUAL( 1, catalog.findSlowAimLevelForHuntCount( 1 ) );
    SW_EXPECT_EQUAL( 2, catalog.findSlowAimLevelForHuntCount( 2 ) );
    SW_EXPECT_EQUAL( 2, catalog.findSlowAimLevelForHuntCount( 99 ) );

    SW_EXPECT_LOG( "WesternCatalog.SlowAimHuntsFalling" );
    sw::WesternCatalog falling;
    SW_EXPECT_FALSE( falling.loadFromDetachedText( R"(<WesternCatalog currency="Dollar"><SlowAim level="1" timeScale="0.5" hunts="3"/><SlowAim level="2" timeScale="0.4" hunts="1"/><Crime id="theft"/></WesternCatalog>)", "WesternTest" ) );
}

/**
 * @brief [WesternHorseTest] 총상은 탄 말의 체력이 바닥나 쓰러질 때만 기수를 떨어뜨린다(`Bucked`, 이벤트 `ThrewRider`) — 서 있는 동안 · 타지 않았을 때는 `Calm` 이고, 이미 내렸으면 다시 떨어뜨리지 않는다
 */
SW_TEST_CASE_F( WesternHorseTest, GunshotsDropTheRiderOnlyWhenTheHorseCollapses )
{
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, _horse.takeDamage( 1000.0f ) ); // 타지 않았다 — 쓰러져도 떨어뜨릴 사람이 없다

    sw::WesternHorse ridden = requireHorse( _catalog, _items, "steady", 7 );
    ridden.setRidden( true );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, ridden.takeDamage( 10.0f ) ); // 체력 100 에서 90 — 서 있다
    SW_EXPECT_EQUAL( 0, popCount( ridden, sw::WesternHorse::Event::Type::ThrewRider ) );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Bucked, ridden.takeDamage( 1000.0f ) );
    SW_EXPECT_EQUAL( 1, popCount( ridden, sw::WesternHorse::Event::Type::ThrewRider ) );
    SW_EXPECT_EQUAL( sw::WesternHorseReaction::Calm, ridden.takeDamage( 1000.0f ) ); // 이미 내렸다
}

/** @brief [WesternSurvivalTest] 사냥 무기 조각의 모르는 크기는 오류이고 그 아이템을 넣지 않는다. 조각 없는 아이템은 먹지도 입지도 못한다 */
SW_TEST_CASE_F( WesternSurvivalTest, FragmentsDecideFoodClothingAndWeapon )
{
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" ); // `sizes` 는 `WesternAnimalSize` 목록 칸이다
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );
    sw::ItemCatalog broken;
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<ItemCatalog><Item id="tiny"><WesternHuntWeapon sizes="Tiny"/></Item></ItemCatalog>)", "WesternTest" ) );
    SW_EXPECT_TRUE( broken.find( "tiny" ) == nullptr );

    SW_EXPECT_FALSE( _survival.eat( "rock" ) );
    SW_EXPECT_FALSE( _survival.setClothing( { sw::hashed_string( "rock" ) } ) );
    SW_EXPECT_TRUE( _survival.setClothing( { sw::hashed_string( "coat" ) } ) );
    SW_EXPECT_NEAR( 15.0f, _survival.computeWarmth(), kWesternTolerance );
    const sw::WesternHuntWeaponFragment* pSmallWeapon = _items.findFragment<sw::WesternHuntWeaponFragment>( "varmint" );
    SW_REQUIRE_TRUE( pSmallWeapon != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pSmallWeapon->_listSize.size() );
    SW_EXPECT_TRUE( pSmallWeapon->_listSize[0] == sw::WesternAnimalSize::Small );
}

/** @brief [WesternHorseTest] 회복 빠르기와 탈진 문턱은 품종 데이터다 — 느리게 차고 가득 차야 풀리는 품종은 보통 품종이 풀리는 10 초 뒤에도 탈진이다 */
SW_TEST_CASE_F( WesternHorseTest, RecoveryRatesComeFromTheBreed )
{
    sw::WesternHorse slow = requireHorse( _catalog, _items, "slowmend", 7 );
    SW_EXPECT_FALSE( slow.gallop( 10.0f ) );
    SW_EXPECT_TRUE( slow.getStamina().isExhausted() );
    slow.update( sw::GameSeconds{ 10.0f }, 0.0f );
    SW_EXPECT_TRUE( slow.getStamina().isExhausted() ); // 보통 품종(steady)은 같은 10 초에 풀린다(GallopDrainsAndExhausts)
}

/** @brief [WesternAuthorityTest] 자동 탑승과 낙마는 서버 월드만 한다 — 접속한 클라이언트의 월드는 좌석을 바꾸지 않는다(탑승은 복제되는 상태다) */
SW_TEST_CASE( WesternAuthorityTest, OnlyTheAuthorityWorldMountsAndThrowsTheRider )
{
    for ( const sw::NetPeerRole role : { sw::NetPeerRole::Client, sw::NetPeerRole::Server } )
    {
        sw::GameObjectManager       manager;
        sw::SceneNetLinkTestBinding link( manager, role );
        sw::GameObject* const       pRider = manager.createGameObject( sw::hashed_string( "Rider" ) );
        (void)pRider->addComponent<sw::SceneComponent>();
        sw::PawnComponent* const pRiderPawn = pRider->addComponent<sw::PawnComponent>();
        sw::GameObject* const    pHorse     = manager.createGameObject( sw::hashed_string( "Horse" ) );
        (void)pHorse->addComponent<sw::SceneComponent>();
        sw::VehicleSeatComponent* const pSeat = pHorse->addComponent<sw::VehicleSeatComponent>();
        pSeat->setDriverSeat( false ); // 승객석은 조종자 없이 탄다
        sw::WesternHorseComponent* const    pWesternHorse = pHorse->addComponent<sw::WesternHorseComponent>();
        sw::WesternGameModeComponent* const pGameMode     = manager.createGameObject( sw::hashed_string( "Director" ) )->addComponent<sw::WesternGameModeComponent>();
        sw::test::ReflectedFieldRead::edit<sw::GameObjectHandle>( *pGameMode, "_player" ) = pRider->getHandle();
        const bool bServer                                                     = role == sw::NetPeerRole::Server;

        // beginPlay 없이 부른다 — 디렉터가 판을 열지 않고(카탈로그가 없다) 좌석 색인은 등록이 만든다.
        sw::test::ReflectedMethod<void()>::call( *pGameMode, "mountNearestHorse" );
        SW_EXPECT_EQUAL( bServer, pSeat->isFree() == false );

        if ( bServer == false )
            SW_REQUIRE_TRUE( sw::VehicleSeatComponent::mount( *pRiderPawn, *pSeat ) == sw::MountResult::Mounted ); // 서버 상태를 따라 태운 것
        sw::test::ReflectedMethod<void()>::call( *pWesternHorse, "throwRiders" );
        SW_EXPECT_EQUAL( bServer, pSeat->isFree() );
    }
}

/** @brief [WesternAuthorityTest] 판을 다시 열면 지난 판의 자동 탑승 요청 표시를 지운다 — 남으면 자동 플레이가 말 타기를 청하지 않는다 */
SW_TEST_CASE( WesternAuthorityTest, RestartForgetsTheAutoMountRequest )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );              // 데이터 경로가 없어 판은 열리지 않는다 — 초기화는 그 앞이다
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" ); // 말 먹이 · 명예 소리(씬이 적는 필수 칸)도 없다
    sw::GameObjectManager               manager;
    sw::WesternGameModeComponent* const pGameMode = manager.createGameObject( sw::hashed_string( "Director" ) )->addComponent<sw::WesternGameModeComponent>();
    sw::test::ReflectedFieldRead::write<bool>( *pGameMode, "_bAutoMountRequested", true );
    manager.beginPlay();
    SW_EXPECT_FALSE( sw::test::ReflectedFieldRead::read<bool>( *pGameMode, "_bAutoMountRequested" ) );
    manager.endPlay();
}

/** @brief [WesternRulesTest] 유대 2 단계인 두 말은 다음 세대를 낳고, 세대마다 기력이 늘며 교배 횟수가 차면 거절한다 */
SW_TEST_CASE( WesternRulesTest, BondedHorsesBreedANextGeneration )
{
    sw::WesternCatalog catalog;
    sw::ItemCatalog    items;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kWesternXML, "WesternTest" ) );
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kWesternItemsXML, "WesternTest" ) );
    sw::optional<sw::WesternHorse> horse = sw::WesternHorse::make( catalog, items, sw::hashed_string( "steady" ), 1 );
    sw::optional<sw::WesternHorse> partner = sw::WesternHorse::make( catalog, items, sw::hashed_string( "steady" ), 2 );
    SW_REQUIRE_TRUE( horse.has_value() && partner.has_value() );

    SW_EXPECT_FALSE( horse->breed( *partner ) ); // 유대 1 단계
    horse->addBondXP( 10.0f );
    partner->addBondXP( 10.0f );
    SW_EXPECT_FALSE( horse->breed( *horse ) );
    SW_REQUIRE_TRUE( horse->breed( *partner ) );
    SW_EXPECT_EQUAL( 2, horse->getGeneration() );
    SW_EXPECT_EQUAL( 1, WesternHorseTestAccess::getBondLevel( *horse ) );
    SW_EXPECT_EQUAL( 1, partner->getBreedCount() );
    SW_EXPECT_NEAR( 110.0f, horse->getStamina().getMax(), 0.01f ); // 세대 하나에 10%

    horse->addBondXP( 10.0f );
    SW_EXPECT_FALSE( horse->breed( *partner ) ); // 상대의 교배 횟수가 찼다
}

SW_TEST_FILE_END()
