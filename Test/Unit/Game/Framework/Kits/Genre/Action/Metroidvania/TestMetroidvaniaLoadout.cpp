#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaAbilitySet.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCharmLoadout.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMetroidvaniaLoadout )
using namespace sw;

namespace
{
    /** @struct MetroidvaniaCharmLoadoutTestAccess @brief `MetroidvaniaCharmLoadout` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MetroidvaniaCharmLoadoutTestAccess
    {
        static constexpr const utf8* kUnequip = "unequip";
        static constexpr const utf8* kComputeUsedNotches = "computeUsedNotches";
        static constexpr const utf8* kIsOvercharmed = "isOvercharmed";
        static constexpr const utf8* kIsOwned = "isOwned";
        static constexpr const utf8* kIsEquipped = "isEquipped";

        static MetroidvaniaCharmResult unequip( MetroidvaniaCharmLoadout& self, const hashed_string& charmID ) { return test::ReflectedMethod<MetroidvaniaCharmResult( const hashed_string& )>::call( self, kUnequip, charmID ); }
        static int32                   computeUsedNotches( const MetroidvaniaCharmLoadout& self ) { return test::ReflectedMethod<int32()>::call( self, kComputeUsedNotches ); }
        static bool                    isOvercharmed( const MetroidvaniaCharmLoadout& self ) { return test::ReflectedMethod<bool()>::call( self, kIsOvercharmed ); }
        static bool                    isOwned( const MetroidvaniaCharmLoadout& self, const hashed_string& charmID ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kIsOwned, charmID ); }
        static bool                    isEquipped( const MetroidvaniaCharmLoadout& self, const hashed_string& charmID ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kIsEquipped, charmID ); }
    };

    /** @struct MetroidvaniaAbilitySetTestAccess @brief `MetroidvaniaAbilitySet` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MetroidvaniaAbilitySetTestAccess
    {
        static constexpr const utf8* kHasAbility = "hasAbility";
        static constexpr const utf8* kApplyToSettings = "applyToSettings";
        static constexpr const utf8* kCanDash = "canDash";

        static bool hasAbility( const MetroidvaniaAbilitySet& self, const hashed_string& abilityID ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kHasAbility, abilityID ); }
        static void applyToSettings( const MetroidvaniaAbilitySet& self, PlatformerSettings& outSettings ) { test::ReflectedMethod<void( PlatformerSettings& )>::call( self, kApplyToSettings, outSettings ); }
        static bool canDash( const MetroidvaniaAbilitySet& self ) { return test::ReflectedMethod<bool()>::call( self, kCanDash ); }
    };
} // namespace

// MetroidvaniaCatalogTest — 카탈로그: 규칙을 기반 설정으로 옮기기, 패리 창 필수, 원소별 거절.
// MetroidvaniaAbilitySetTest — 능력 잠금: 잠긴 기본 설정, 값 더하기, 입력 거르기, 플래그 복원. 결함: 음수 값을 더하는 중에 잘라 결과가 얻은 순서에 달렸고, 복원한 몸이 세이브 전과 달라졌다.
// MetroidvaniaCharmLoadoutTest — 부적(아이템 조각): 슬롯 비용, 넘겨 끼기 조건과 배율, 능력치 합, 왕복, 조각 없는 부적을 주는 줍는 것 거절. 키트 Game_Metroidvania(nogpu).

namespace
{
    constexpr const utf8* kLoadoutXML = R"(<Metroidvania currency="soul"><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Rules charmNotches="3" overcharmDamageScale="2.5"/>
  <Health maxHealth="80" poiseMax="30"/>
  <Stamina max="60" regenRate="5" regenDelay="0.5" exhaustThreshold="10"/>
  <Defense><Parry><Window grade="Perfect" early="0.25" late="0.25"/></Parry></Defense>
  <Ability id="dash" name="Dash" flag="ability.dash"><Motor dash="1" airDashCount="1" runSpeed="2"/></Ability>
  <Ability id="wall" name="Wall" flag="ability.wall"><Motor wallJump="1"/></Ability>
  <Ability id="jump" name="Jump" flag="ability.jump"><Motor extraJumpCount="1"/></Ability>
  <Ability id="curse" name="Curse" flag="ability.curse"><Motor extraJumpCount="-1" runSpeed="-1"/></Ability>
  <Pickup id="lightPickup" area="a" charm="light"/>
</Metroidvania>)";

    /** @brief 부적은 공통 아이템 카탈로그의 `MetroidvaniaCharm` 조각이다. `plain` 은 조각이 없는 아이템이다. */
    constexpr const utf8* kTrinketItemsXML = R"(<ItemCatalog>
  <Item id="light" name="Light"><Stats damage="0.5"/><MetroidvaniaCharm cost="1"/></Item>
  <Item id="mid" name="Mid"><Stats damage="1" speed="2"/><MetroidvaniaCharm cost="2"/></Item>
  <Item id="heavy" name="Heavy"><MetroidvaniaCharm cost="3"/></Item>
  <Item id="free" name="Free"><MetroidvaniaCharm cost="0"/></Item>
  <Item id="plain" name="Plain"/>
</ItemCatalog>)";

    /** @brief `kLoadoutXML` 을 읽습니다. 능력의 플래그 칸이 읽는 플래그를 먼저 선언한다. */
    bool loadLoadoutCatalog( sw::MetroidvaniaCatalog& catalog, const utf8* pSourceName )
    {
        sw::test::TestRunner::declareTestFlags( { "ability.dash", "ability.wall", "ability.jump", "ability.curse" } );
        return catalog.loadFromDetachedText( kLoadoutXML, pSourceName );
    }

    const sw::hashed_string kDash{ "dash" };
    const sw::hashed_string kWall{ "wall" };
    const sw::hashed_string kJump{ "jump" };
    const sw::hashed_string kCurse{ "curse" };
    const sw::hashed_string kLight{ "light" };
    const sw::hashed_string kMid{ "mid" };
    const sw::hashed_string kHeavy{ "heavy" };
    const sw::hashed_string kFree{ "free" };

    constexpr float32 kLoadoutTolerance = sw::MathUtil::kCoarseEpsilon;

    struct MetroidvaniaLoadoutTestUtil
    {
        static void writeNames( sw::Archive& outArchive, const sw::vector<sw::hashed_string>& listName )
        {
            outArchive << static_cast<uint32>( listName.size() );
            for ( const sw::hashed_string& name : listName )
            {
                sw::StateIO::writeName( outArchive, name );
            }
        }

        /** @brief @p TState 의 정상 `writeState` 바이트에서 리플렉션 머리를 가져와 씁니다 — 손으로 짜면 머리가 달라 다른 이유로 거절되어 거짓 통과한다. */
        template <typename TState>
        static void writeHeader( sw::Archive& outArchive, const TState& state )
        {
            sw::StateBytesTestUtil::appendHeader( outArchive, state );
        }

        static void writeLoadoutBytes( sw::Archive& outArchive, const sw::MetroidvaniaCharmLoadout& state, const sw::vector<sw::hashed_string>& listOwned, const sw::vector<sw::hashed_string>& listEquipped,
                                       int32 notchCount )
        {
            writeHeader( outArchive, state );
            writeNames( outArchive, listOwned );
            writeNames( outArchive, listEquipped );
            outArchive << notchCount;
        }
    };

    // 카탈로그 없는 상태는 만들 수 없다(그래서 "열기 전" 케이스가 없다).
    static_assert( std::is_default_constructible_v<sw::MetroidvaniaAbilitySet> == false, "MetroidvaniaAbilitySet 은 카탈로그와 함께만 만든다" );
    static_assert( std::is_default_constructible_v<sw::MetroidvaniaCharmLoadout> == false, "MetroidvaniaCharmLoadout 은 두 카탈로그와 함께만 만든다" );
} // namespace

/**
 * @brief [MetroidvaniaCatalogTest] 규칙을 기반 체력 · 스태미나 설정으로 옮기고, 소울라이크라 기절은 끈다
 */
SW_TEST_CASE( MetroidvaniaCatalogTest, RulesMoveIntoBaseSettings )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( catalog, "MetroidvaniaCatalogTest" ) );
    const sw::MetroidvaniaRules& rules = catalog.getRules();
    SW_EXPECT_EQUAL( sw::hashed_string( "soul" ), rules._currency );
    SW_EXPECT_NEAR( 80.0f, rules._health._maxHealth, kLoadoutTolerance );
    SW_EXPECT_NEAR( 30.0f, rules._health._poiseMax, kLoadoutTolerance );
    SW_EXPECT_TRUE( rules._health._bDownedEnabled == SW_FALSE );
    SW_EXPECT_NEAR( 60.0f, rules._stamina._max, kLoadoutTolerance );
    SW_EXPECT_NEAR( 10.0f, rules._stamina._exhaustThreshold, kLoadoutTolerance );
    SW_EXPECT_EQUAL( size_t( 1 ), rules._defense._parry.getWindows().size() );
    SW_EXPECT_EQUAL( size_t( 4 ), catalog.getAbilities().size() );
}

/**
 * @brief [MetroidvaniaCatalogTest] 패리 창이 없으면 규칙도 원소도 읽지 않고 실패한다(코드가 대신 정한 창이 없다)
 */
SW_TEST_CASE( MetroidvaniaCatalogTest, ParryWindowIsRequired )
{
    SW_EXPECT_LOG( "MetroidvaniaCatalog.NeedsParryLeastOne" );
    sw::MetroidvaniaCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/><Enemy id="a"/></Metroidvania>)", "noParry" ) );
    SW_EXPECT_TRUE( catalog.findEnemy( sw::hashed_string( "a" ) ) == nullptr );
}

/**
 * @brief [MetroidvaniaCatalogTest] 원소 자기 칸의 오류(모르는 몸 설정 · 플래그 없는 보스)는 원소마다 오류를 남기고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( MetroidvaniaCatalogTest, BrokenElementsAreSkipped )
{
    SW_EXPECT_LOG( "MetroidvaniaCatalog.AbilityChangesUnknownMotor" );
    SW_EXPECT_LOG( "MetroidvaniaCatalog.BossNeedsFlagSet" );

    sw::test::TestRunner::declareTestFlags( { "f", "g" } );
    sw::MetroidvaniaCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Defense><Parry><Window grade="Perfect"/></Parry></Defense>
  <Ability id="typo" name="t" flag="f"><Motor jumpp="1"/></Ability>
  <Ability id="fine" name="f" flag="g"><Motor runSpeed="1"/></Ability>
  <Pickup id="goodPickup" area="a" ability="fine"/>
  <Enemy id="flagless" boss="true"/>
  <Enemy id="plain"/>
</Metroidvania>)",
                                                   "broken" ) );
    SW_EXPECT_TRUE( catalog.getAbilities().empty() );
    SW_EXPECT_TRUE( catalog.getPickups().empty() );
    SW_EXPECT_TRUE( catalog.getEnemies().empty() );
}

/**
 * @brief [MetroidvaniaCatalogTest] 없는 능력을 주는 줍는 것은 로드 실패다(필수 참조 — `engine/settings/data_catalog_references.xml`). 부적은 아이템 카탈로그의 id 라 판을 열 때 본다
 */
SW_TEST_CASE( MetroidvaniaCatalogTest, PickupNamingAnUnknownGrantFailsTheLoad )
{
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    sw::test::TestRunner::declareTestFlags( { "g" } );
    sw::MetroidvaniaCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Defense><Parry><Window grade="Perfect"/></Parry></Defense>
  <Ability id="fine" name="f" flag="g"/>
  <Pickup id="badAbility" area="a" ability="ghost"/>
</Metroidvania>)",
                                                   "broken" ) );
    sw::MetroidvaniaCatalog clean;
    SW_EXPECT_TRUE( clean.loadFromDetachedText( R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Defense><Parry><Window grade="Perfect"/></Parry></Defense>
  <Ability id="fine" name="f" flag="g"/>
  <Pickup id="goodAbility" area="a" ability="fine"/>
  <Pickup id="otherFileCharm" area="a" charm="later"/>
</Metroidvania>)",
                                                "clean" ) );
}

/**
 * @brief [MetroidvaniaCatalogTest] 없는 패턴을 가리키는 적과 쏘는 상태(`fire`)는 로드 실패다(이 키트의 적은 쏘지 않는다)
 */
SW_TEST_CASE( MetroidvaniaCatalogTest, EnemyPatternMustExistAndNotFire )
{
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "MetroidvaniaCatalog.PatternFires" );
    const sw::string enemyXML( R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Defense><Parry><Window grade="Perfect"/></Parry></Defense>
  <Enemy id="moth" pattern="stalk"/>
</Metroidvania>)" );
    const auto       loadWithPattern = [&enemyXML]( sw::MetroidvaniaCatalog& catalog, const utf8* pPatternXML )
    {
        sw::string xml( enemyXML );
        xml.insert( xml.find( "</Metroidvania>" ), pPatternXML );
        return catalog.loadFromDetachedText( xml, "pattern" );
    };
    sw::MetroidvaniaCatalog missing;
    SW_EXPECT_FALSE( loadWithPattern( missing, "" ) );
    sw::MetroidvaniaCatalog firing;
    SW_EXPECT_FALSE( loadWithPattern( firing, R"(<Pattern id="stalk" start="walk"><State id="walk" fire="true"/></Pattern>)" ) );
    sw::MetroidvaniaCatalog clean;
    SW_REQUIRE_TRUE( loadWithPattern( clean, R"(<Pattern id="stalk" start="walk"><State id="walk" moveX="1"/></Pattern>)" ) );
    SW_EXPECT_TRUE( clean.findPattern( sw::hashed_string( "stalk" ) ) != nullptr );
}

/**
 * @brief [MetroidvaniaAbilitySetTest] 몸은 벽 점프 · 공중 점프 · 공중 대시 · 대시가 잠긴 채 시작하고, 능력이 그 값을 열며 수치는 더한다
 */
SW_TEST_CASE( MetroidvaniaAbilitySetTest, AbilitiesUnlockTheLockedBase )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( catalog, "MetroidvaniaAbilitySetTest" ) );
    sw::MetroidvaniaAbilitySet    abilities{ catalog };
    const sw::PlatformerSettings& base = catalog.getBaseMotor(); // 데이터는 벽 점프 · 공중 대시를 켜 두었지만 능력 집합이 잠근다
    SW_REQUIRE_TRUE( base._bWallJump && base._airDashCount > 0 );

    sw::PlatformerSettings settings;
    MetroidvaniaAbilitySetTestAccess::applyToSettings( abilities, settings );
    SW_EXPECT_EQUAL( 0, settings._extraJumpCount );
    SW_EXPECT_EQUAL( 0, settings._airDashCount );
    SW_EXPECT_TRUE( settings._bWallJump == SW_FALSE );
    SW_EXPECT_NEAR( base._runSpeed, settings._runSpeed, kLoadoutTolerance );
    SW_EXPECT_FALSE( MetroidvaniaAbilitySetTestAccess::canDash( abilities ) );

    sw::GameFlags flags;
    SW_EXPECT_TRUE( abilities.grantAbility( kDash, flags ) );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "ability.dash" ) ) );
    SW_EXPECT_FALSE( abilities.grantAbility( kDash, flags ) );
    SW_EXPECT_FALSE( abilities.grantAbility( sw::hashed_string( "ghost" ), flags ) );
    SW_EXPECT_TRUE( abilities.grantAbility( kWall, flags ) );
    SW_EXPECT_TRUE( abilities.grantAbility( kJump, flags ) );
    SW_EXPECT_EQUAL( size_t( 3 ), abilities.getAbilities().size() );
    SW_EXPECT_TRUE( MetroidvaniaAbilitySetTestAccess::hasAbility( abilities, kWall ) );
    SW_EXPECT_FALSE( MetroidvaniaAbilitySetTestAccess::hasAbility( abilities, kCurse ) );
    SW_EXPECT_TRUE( MetroidvaniaAbilitySetTestAccess::canDash( abilities ) );

    MetroidvaniaAbilitySetTestAccess::applyToSettings( abilities, settings );
    SW_EXPECT_EQUAL( 1, settings._extraJumpCount );
    SW_EXPECT_EQUAL( 1, settings._airDashCount );
    SW_EXPECT_TRUE( settings._bWallJump == SW_TRUE );
    SW_EXPECT_NEAR( base._runSpeed + 2.0f, settings._runSpeed, kLoadoutTolerance );

    sw::PlatformerMotor2D motor;
    abilities.applyToMotor( motor );
    SW_EXPECT_EQUAL( 1, motor.getSettings()._extraJumpCount );
}

/**
 * @brief [MetroidvaniaAbilitySetTest] 대시를 얻기 전에는 대시 입력을 지우고, 다른 입력은 그대로 둔다
 */
SW_TEST_CASE( MetroidvaniaAbilitySetTest, InputIsFilteredUntilDashIsOwned )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( catalog, "MetroidvaniaAbilitySetTest" ) );
    sw::MetroidvaniaAbilitySet abilities{ catalog };

    sw::PlatformerInput input;
    input._move                  = sw::float2{ 0.5f, 0.0f };
    input._bDashPressed          = SW_TRUE;
    input._bJumpPressed          = SW_TRUE;
    sw::PlatformerInput filtered = abilities.filterInput( input );
    SW_EXPECT_TRUE( filtered._bDashPressed == SW_FALSE );
    SW_EXPECT_TRUE( filtered._bJumpPressed == SW_TRUE );
    SW_EXPECT_NEAR( 0.5f, filtered._move._x, kLoadoutTolerance );

    sw::GameFlags flags;
    SW_REQUIRE_TRUE( abilities.grantAbility( kDash, flags ) );
    filtered = abilities.filterInput( input );
    SW_EXPECT_TRUE( filtered._bDashPressed == SW_TRUE );
}

/**
 * @brief [MetroidvaniaAbilitySetTest] 결함: 음수 값을 더하는 중에 0 으로 잘라 결과가 얻은 순서에 달렸다(공중 점프 없음 + 하나 잃기 + 하나 얻기). 같은 능력이면 어떤 순서로 얻어도, 플래그로 복원해도 같은 몸이다
 */
SW_TEST_CASE( MetroidvaniaAbilitySetTest, SettingsDoNotDependOnGrantOrder )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( catalog, "MetroidvaniaAbilitySetTest" ) );

    sw::GameFlags              flagsA;
    sw::MetroidvaniaAbilitySet curseFirst{ catalog };
    SW_REQUIRE_TRUE( curseFirst.grantAbility( kCurse, flagsA ) );
    SW_REQUIRE_TRUE( curseFirst.grantAbility( kJump, flagsA ) );

    sw::GameFlags              flagsB;
    sw::MetroidvaniaAbilitySet jumpFirst{ catalog };
    SW_REQUIRE_TRUE( jumpFirst.grantAbility( kJump, flagsB ) );
    SW_REQUIRE_TRUE( jumpFirst.grantAbility( kCurse, flagsB ) );

    sw::MetroidvaniaAbilitySet restored{ catalog };
    SW_REQUIRE_TRUE( restored.grantAbility( kDash, flagsB ) ); // 복원은 지금 능력을 비운다
    sw::GameFlags flagsC = flagsA;
    SW_EXPECT_EQUAL( 2, restored.restoreFromFlags( flagsC ) );
    SW_EXPECT_FALSE( MetroidvaniaAbilitySetTestAccess::hasAbility( restored, kDash ) );
    SW_EXPECT_EQUAL( kJump, restored.getAbilities()[0] ); // 카탈로그 순서

    sw::PlatformerSettings settingsA;
    sw::PlatformerSettings settingsB;
    sw::PlatformerSettings settingsC;
    MetroidvaniaAbilitySetTestAccess::applyToSettings( curseFirst, settingsA );
    MetroidvaniaAbilitySetTestAccess::applyToSettings( jumpFirst, settingsB );
    MetroidvaniaAbilitySetTestAccess::applyToSettings( restored, settingsC );
    SW_EXPECT_EQUAL( 0, settingsA._extraJumpCount );
    SW_EXPECT_EQUAL( settingsA._extraJumpCount, settingsB._extraJumpCount );
    SW_EXPECT_EQUAL( settingsA._extraJumpCount, settingsC._extraJumpCount );
    SW_EXPECT_NEAR( settingsA._runSpeed, settingsC._runSpeed, kLoadoutTolerance );

    sw::GameFlags              flagsD;
    sw::MetroidvaniaAbilitySet onlyCurse{ catalog };
    SW_REQUIRE_TRUE( onlyCurse.grantAbility( kCurse, flagsD ) );
    MetroidvaniaAbilitySetTestAccess::applyToSettings( onlyCurse, settingsA );
    SW_EXPECT_EQUAL( 0, settingsA._extraJumpCount ); // 음수로 내려가지 않는다
}

/**
 * @brief [MetroidvaniaAbilitySetTest] 카탈로그 없는 집합은 만들 수 없다(기본 생성이 없다). 기본 몸 규칙이 없는 카탈로그는 읽기 실패다. 몸 설정 이름 표는 대시 · 벽 점프까지 안다
 */
SW_TEST_CASE( MetroidvaniaAbilitySetTest, WithoutCatalogNothingChanges )
{
    SW_EXPECT_LOG( "MetroidvaniaCatalog.BaseMotorMissing" );
    sw::MetroidvaniaCatalog bare;
    SW_EXPECT_FALSE( bare.loadFromDetachedText( R"(<Metroidvania><Defense><Parry><Window grade="Perfect"/></Parry></Defense><Enemy id="plain"/></Metroidvania>)", "noBaseMotor" ) );

    SW_EXPECT_TRUE( sw::MetroidvaniaAbilitySet::isMotorSettingName( sw::hashed_string( "dash" ) ) );
    SW_EXPECT_TRUE( sw::MetroidvaniaAbilitySet::isMotorSettingName( sw::hashed_string( "wallJump" ) ) );
    SW_EXPECT_TRUE( sw::MetroidvaniaAbilitySet::isMotorSettingName( sw::hashed_string( "runSpeed" ) ) );
    SW_EXPECT_TRUE( sw::MetroidvaniaAbilitySet::isMotorSettingName( sw::hashed_string( "airDashCount" ) ) );
    SW_EXPECT_FALSE( sw::MetroidvaniaAbilitySet::isMotorSettingName( sw::hashed_string( "fly" ) ) );
}

/**
 * @brief [MetroidvaniaCharmLoadoutTest] 모르는 부적 · 안 가진 부적 · 이미 낀 부적은 이유를 돌려주고, 슬롯 안이면 끼며, 벗으면 비용이 돌아온다
 */
SW_TEST_CASE( MetroidvaniaCharmLoadoutTest, EquipReportsWhyItFails )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( catalog, "MetroidvaniaCharmLoadoutTest" ) );
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kTrinketItemsXML, "MetroidvaniaCharmLoadoutTest" ) );
    sw::optional<sw::MetroidvaniaCharmLoadout> made = sw::MetroidvaniaCharmLoadout::make( catalog, items );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MetroidvaniaCharmLoadout& loadout = *made;
    SW_EXPECT_EQUAL( 3, loadout.getNotchCount() );

    SW_EXPECT_TRUE( loadout.equip( sw::hashed_string( "ghost" ) ) == sw::MetroidvaniaCharmResult::UnknownCharm );
    SW_EXPECT_TRUE( loadout.equip( sw::hashed_string( "plain" ) ) == sw::MetroidvaniaCharmResult::UnknownCharm ); // 조각 없는 아이템
    SW_EXPECT_FALSE( loadout.grantCharm( sw::hashed_string( "plain" ) ) );
    SW_EXPECT_TRUE( loadout.equip( kLight ) == sw::MetroidvaniaCharmResult::NotOwned );
    SW_EXPECT_FALSE( loadout.grantCharm( sw::hashed_string( "ghost" ) ) );
    SW_EXPECT_TRUE( loadout.grantCharm( kLight ) );
    SW_EXPECT_FALSE( loadout.grantCharm( kLight ) );
    SW_EXPECT_TRUE( loadout.equip( kLight ) == sw::MetroidvaniaCharmResult::Equipped );
    SW_EXPECT_TRUE( loadout.equip( kLight ) == sw::MetroidvaniaCharmResult::AlreadyEquipped );
    SW_EXPECT_EQUAL( 1, MetroidvaniaCharmLoadoutTestAccess::computeUsedNotches( loadout ) );
    SW_EXPECT_TRUE( MetroidvaniaCharmLoadoutTestAccess::isEquipped( loadout, kLight ) );

    SW_EXPECT_TRUE( MetroidvaniaCharmLoadoutTestAccess::unequip( loadout, kMid ) == sw::MetroidvaniaCharmResult::NotEquipped );
    SW_EXPECT_TRUE( MetroidvaniaCharmLoadoutTestAccess::unequip( loadout, kLight ) == sw::MetroidvaniaCharmResult::Unequipped );
    SW_EXPECT_EQUAL( 0, MetroidvaniaCharmLoadoutTestAccess::computeUsedNotches( loadout ) );
    SW_EXPECT_TRUE( MetroidvaniaCharmLoadoutTestAccess::unequip( loadout, kLight ) == sw::MetroidvaniaCharmResult::NotEquipped );

    loadout.addNotches( 2 );
    loadout.addNotches( -5 );
    loadout.addNotches( 0 );
    SW_EXPECT_EQUAL( 5, loadout.getNotchCount() );
}

/**
 * @brief [MetroidvaniaCharmLoadoutTest] 슬롯을 다 채웠으면 넘겨 끼지 못하고, 빈 슬롯이 하나라도 있으면 한 번 넘겨 끼어 배율이 붙으며, 벗으면 풀린다. 규칙이 끄면 넘겨 끼지 못한다
 */
SW_TEST_CASE( MetroidvaniaCharmLoadoutTest, OvercharmNeedsAFreeNotch )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( catalog, "MetroidvaniaCharmLoadoutTest" ) );
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kTrinketItemsXML, "MetroidvaniaCharmLoadoutTest" ) );
    sw::optional<sw::MetroidvaniaCharmLoadout> made = sw::MetroidvaniaCharmLoadout::make( catalog, items );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MetroidvaniaCharmLoadout& loadout = *made;
    for ( const sw::hashed_string& charm : { kLight, kMid, kHeavy, kFree } )
    {
        SW_REQUIRE_TRUE( loadout.grantCharm( charm ) );
    }

    SW_EXPECT_TRUE( loadout.equip( kLight ) == sw::MetroidvaniaCharmResult::Equipped );
    SW_EXPECT_TRUE( loadout.equip( kMid ) == sw::MetroidvaniaCharmResult::Equipped ); // 정확히 3
    SW_EXPECT_FALSE( MetroidvaniaCharmLoadoutTestAccess::isOvercharmed( loadout ) );
    SW_EXPECT_TRUE( loadout.equip( kHeavy ) == sw::MetroidvaniaCharmResult::NotEnoughNotches ); // 빈 슬롯이 없다
    SW_EXPECT_TRUE( loadout.equip( kFree ) == sw::MetroidvaniaCharmResult::Equipped );          // 비용 0 은 슬롯이 꽉 차도 든다

    SW_EXPECT_TRUE( MetroidvaniaCharmLoadoutTestAccess::unequip( loadout, kLight ) == sw::MetroidvaniaCharmResult::Unequipped );
    SW_EXPECT_TRUE( loadout.equip( kHeavy ) == sw::MetroidvaniaCharmResult::Overcharmed ); // 2 + 3 > 3
    SW_EXPECT_TRUE( MetroidvaniaCharmLoadoutTestAccess::isOvercharmed( loadout ) );
    SW_EXPECT_NEAR( 2.5f, loadout.computeDamageTakenScale(), kLoadoutTolerance );
    SW_EXPECT_TRUE( loadout.equip( kLight ) == sw::MetroidvaniaCharmResult::NotEnoughNotches ); // 이미 넘겼다

    SW_EXPECT_TRUE( MetroidvaniaCharmLoadoutTestAccess::unequip( loadout, kHeavy ) == sw::MetroidvaniaCharmResult::Unequipped );
    SW_EXPECT_FALSE( MetroidvaniaCharmLoadoutTestAccess::isOvercharmed( loadout ) );
    SW_EXPECT_NEAR( 1.0f, loadout.computeDamageTakenScale(), kLoadoutTolerance );

    catalog.getRules()._bAllowOvercharm = false;
    SW_EXPECT_TRUE( loadout.equip( kHeavy ) == sw::MetroidvaniaCharmResult::NotEnoughNotches );
}

/**
 * @brief [MetroidvaniaCharmLoadoutTest] 조합은 두 부적을 함께 낄 때만 배율이 붙고, 나침반 조각을 낀 동안만 나침반이 있다
 */
SW_TEST_CASE( MetroidvaniaCharmLoadoutTest, SynergyNeedsBothCharmsAndCompassNeedsToBeWorn )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText(
        R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Defense><Parry><Window grade="Perfect"/></Parry></Defense>
  <Synergy id="pair" first="a" second="b" damageScale="1.5"/>
</Metroidvania>)",
        "synergy" ) );
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="a" name="A"><MetroidvaniaCharm cost="1"/></Item><Item id="b" name="B"><MetroidvaniaCharm cost="1" compass="true"/></Item></ItemCatalog>)", "synergy" ) );
    sw::optional<sw::MetroidvaniaCharmLoadout> made = sw::MetroidvaniaCharmLoadout::make( catalog, items );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MetroidvaniaCharmLoadout& loadout = *made;
    const sw::hashed_string         first{ "a" };
    const sw::hashed_string         second{ "b" };
    SW_REQUIRE_TRUE( loadout.grantCharm( first ) );
    SW_REQUIRE_TRUE( loadout.grantCharm( second ) );

    SW_EXPECT_TRUE( loadout.equip( first ) == sw::MetroidvaniaCharmResult::Equipped );
    SW_EXPECT_NEAR( 1.0f, loadout.computeSynergyDamageScale(), kLoadoutTolerance );
    SW_EXPECT_FALSE( loadout.hasCompass() );
    SW_EXPECT_TRUE( loadout.equip( second ) == sw::MetroidvaniaCharmResult::Equipped );
    SW_EXPECT_NEAR( 1.5f, loadout.computeSynergyDamageScale(), kLoadoutTolerance );
    SW_EXPECT_TRUE( loadout.hasCompass() );
    SW_EXPECT_TRUE( loadout.toggle( second ) == sw::MetroidvaniaCharmResult::Unequipped );
    SW_EXPECT_TRUE( loadout.toggle( second ) == sw::MetroidvaniaCharmResult::Equipped );

    // 조합이 없는 부적을 가리키면 만들지 않는다
    SW_EXPECT_LOG( "MetroidvaniaCharmLoadout.CharmNotTrinket" );
    sw::ItemCatalog onlyFirst;
    SW_REQUIRE_TRUE( onlyFirst.loadFromDetachedText( R"(<ItemCatalog><Item id="a" name="A"><MetroidvaniaCharm cost="1"/></Item></ItemCatalog>)", "synergy" ) );
    SW_EXPECT_FALSE( sw::MetroidvaniaCharmLoadout::make( catalog, onlyFirst ).has_value() );
}

/**
 * @brief [MetroidvaniaCharmLoadoutTest] 낀 부적의 능력치를 더하고(먼저 비우지 않는다), 벗은 것은 빠진다
 */
SW_TEST_CASE( MetroidvaniaCharmLoadoutTest, StatsMergeFromEquippedCharms )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( catalog, "MetroidvaniaCharmLoadoutTest" ) );
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kTrinketItemsXML, "MetroidvaniaCharmLoadoutTest" ) );
    sw::optional<sw::MetroidvaniaCharmLoadout> made = sw::MetroidvaniaCharmLoadout::make( catalog, items );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MetroidvaniaCharmLoadout& loadout = *made;
    SW_REQUIRE_TRUE( loadout.grantCharm( kLight ) );
    SW_REQUIRE_TRUE( loadout.grantCharm( kMid ) );
    SW_REQUIRE_TRUE( loadout.equip( kLight ) == sw::MetroidvaniaCharmResult::Equipped );
    SW_REQUIRE_TRUE( loadout.equip( kMid ) == sw::MetroidvaniaCharmResult::Equipped );

    const sw::hashed_string damage{ "damage" };
    sw::StatBlock           stats;
    stats.merge( items.find( kLight )->_stats ); // 앞서 있던 값 0.5
    loadout.mergeStats( stats );
    SW_EXPECT_NEAR( 2.0f, stats.getValue( damage ), kLoadoutTolerance );
    SW_EXPECT_NEAR( 2.0f, stats.getValue( sw::hashed_string( "speed" ) ), kLoadoutTolerance );

    SW_REQUIRE_TRUE( MetroidvaniaCharmLoadoutTestAccess::unequip( loadout, kMid ) == sw::MetroidvaniaCharmResult::Unequipped );
    sw::StatBlock fresh;
    loadout.mergeStats( fresh );
    SW_EXPECT_NEAR( 0.5f, fresh.getValue( damage ), kLoadoutTolerance );
    SW_EXPECT_NEAR( 0.0f, fresh.getValue( sw::hashed_string( "speed" ) ), kLoadoutTolerance );
}

/**
 * @brief [MetroidvaniaCharmLoadoutTest] 쓰고 읽으면 낀 순서 · 슬롯 수까지 이어지고, 모르는 부적 · 겹침 · 안 가진 부적을 낌 · 음수 슬롯 · 잘린 바이트는 거절해 그대로 둔다
 */
SW_TEST_CASE( MetroidvaniaCharmLoadoutTest, StateRoundTripAndRejection )
{
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( catalog, "MetroidvaniaCharmLoadoutTest" ) );
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kTrinketItemsXML, "MetroidvaniaCharmLoadoutTest" ) );
    sw::optional<sw::MetroidvaniaCharmLoadout> madeOriginal = sw::MetroidvaniaCharmLoadout::make( catalog, items );
    SW_REQUIRE_TRUE( madeOriginal.has_value() );
    sw::MetroidvaniaCharmLoadout& original = *madeOriginal;
    SW_REQUIRE_TRUE( original.grantCharm( kLight ) );
    SW_REQUIRE_TRUE( original.grantCharm( kMid ) );
    SW_REQUIRE_TRUE( original.equip( kMid ) == sw::MetroidvaniaCharmResult::Equipped );
    SW_REQUIRE_TRUE( original.equip( kLight ) == sw::MetroidvaniaCharmResult::Equipped );
    original.addNotches( 4 );
    sw::Archive written;
    original.writeState( written );

    sw::optional<sw::MetroidvaniaCharmLoadout> madeRestored = sw::MetroidvaniaCharmLoadout::make( catalog, items );
    SW_REQUIRE_TRUE( madeRestored.has_value() );
    sw::MetroidvaniaCharmLoadout& restored = *madeRestored;
    SW_REQUIRE_TRUE( restored.grantCharm( kHeavy ) );
    const auto expectRejected = [&restored]( const sw::vector<sw::hashed_string>& listOwned, const sw::vector<sw::hashed_string>& listEquipped, int32 notchCount )
    {
        sw::Archive bytes;
        MetroidvaniaLoadoutTestUtil::writeLoadoutBytes( bytes, restored, listOwned, listEquipped, notchCount );
        sw::Archive reading( bytes.getData(), bytes.getSize() );
        SW_EXPECT_FALSE( restored.readState( reading ) );
        SW_EXPECT_TRUE( MetroidvaniaCharmLoadoutTestAccess::isOwned( restored, kHeavy ) );
        SW_EXPECT_EQUAL( 3, restored.getNotchCount() );
    };
    expectRejected( { sw::hashed_string( "ghost" ) }, {}, 3 );
    expectRejected( { sw::hashed_string( "plain" ) }, {}, 3 ); // 조각 없는 아이템
    expectRejected( { kLight, kLight }, {}, 3 );
    expectRejected( { kLight }, { kMid }, 3 );
    expectRejected( { kLight }, { kLight, kLight }, 3 );
    expectRejected( { kLight }, {}, -1 );
    // 대조: 같은 도우미로 짠 맞는 판은 읽힌다.
    sw::optional<sw::MetroidvaniaCharmLoadout> madeControl = sw::MetroidvaniaCharmLoadout::make( catalog, items );
    SW_REQUIRE_TRUE( madeControl.has_value() );
    sw::MetroidvaniaCharmLoadout& control = *madeControl;
    sw::Archive                     controlBytes;
    MetroidvaniaLoadoutTestUtil::writeLoadoutBytes( controlBytes, control, { kLight, kMid }, { kMid }, 3 );
    sw::Archive controlReading( controlBytes.getData(), controlBytes.getSize() );
    SW_EXPECT_TRUE( control.readState( controlReading ) );
    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( restored.readState( truncated ) );

    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 7, restored.getNotchCount() );
    SW_EXPECT_FALSE( MetroidvaniaCharmLoadoutTestAccess::isOwned( restored, kHeavy ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), restored.getEquipped().size() );
    SW_EXPECT_EQUAL( kMid, restored.getEquipped()[0] );
    SW_EXPECT_EQUAL( 3, MetroidvaniaCharmLoadoutTestAccess::computeUsedNotches( restored ) );
}

/**
 * @brief [MetroidvaniaCharmLoadoutTest] 줍는 것이 주는 부적이 아이템 카탈로그에 없거나 `MetroidvaniaCharm` 조각이 없으면 판을 열지 않는다(주워도 끼지 못하는 부적)
 */
SW_TEST_CASE( MetroidvaniaCharmLoadoutTest, PickupCharmMustBeATrinketItem )
{
    SW_EXPECT_LOG( "MetroidvaniaCharmLoadout.CharmNotTrinket" );
    sw::MetroidvaniaCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Defense><Parry><Window grade="Perfect"/></Parry></Defense>
  <Pickup id="good" area="a" charm="light"/>
  <Pickup id="bare" area="a" charm="plain"/>
  <Pickup id="missing" area="a" charm="ghost"/>
</Metroidvania>)",
                                                   "badCharms" ) );
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kTrinketItemsXML, "MetroidvaniaCharmLoadoutTest" ) );
    SW_EXPECT_FALSE( sw::MetroidvaniaCharmLoadout::make( catalog, items ).has_value() );

    sw::MetroidvaniaCatalog clean;
    SW_REQUIRE_TRUE( loadLoadoutCatalog( clean, "MetroidvaniaCharmLoadoutTest" ) );
    SW_EXPECT_TRUE( sw::MetroidvaniaCharmLoadout::make( clean, items ).has_value() );
}

SW_TEST_FILE_END()
