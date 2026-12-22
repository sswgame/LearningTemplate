#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitalsTestAccess.h"

#include <cstring>
#include <limits>

SW_TEST_FILE_BEGIN( TestAdventureVitals )

// AdventureVitalsTest — 몸 상태: 4분의 1 하트 피해 · 회복 경계, 하트 조각 · 그릇 상한, 두 배 마법, 스태미나 바닥의 행동별 결과와 탈진 회복, 상태 왕복.
// 결함: 체력 · 마력 · 지구력이 최대를 넘는 상태 바이트를 받았다 · 체력 알림을 꺼낼 길이 없어 끝없이 쌓였다. 키트 Game_ActionAdventure(nogpu).

namespace
{
    constexpr float32 kVitalsTolerance = 1.0e-3f;

    struct AdventureVitalsTestUtil
    {
        /** @brief 마력 · 스태미나 게이지 칸(`PROPERTY( RuntimeState )`)을 고칠 수 있는 참조로 받습니다. */
        static sw::RegenGauge& editGauge( sw::AdventureVitals& vitals, const utf8* pField ) { return sw::test::ReflectedFieldRead::edit<sw::RegenGauge>( vitals, pField ); }
        static bool            trySpendMagic( sw::AdventureVitals& vitals, float32 amount ) { return editGauge( vitals, "_magic" ).trySpend( amount ); }
        static bool            trySpendStamina( sw::AdventureVitals& vitals, float32 amount ) { return editGauge( vitals, "_stamina" ).trySpend( amount ); }

        static constexpr const utf8* kHeartPieceCountField = "_heartPieceCount"; ///< `PROPERTY( RuntimeState )` 칸
        static constexpr const utf8* kMagicUpgradedField   = "_bMagicUpgraded";  ///< 같은 형식의 `PROPERTY( RuntimeState )` 칸

        static int32                 getHeartPieceCount( const sw::AdventureVitals& vitals ) { return sw::test::ReflectedFieldRead::read<int32>( vitals, kHeartPieceCountField ); }
        static const sw::RegenGauge& getMagic( const sw::AdventureVitals& vitals ) { return sw::test::ReflectedFieldRead::readReference<sw::RegenGauge>( vitals, "_magic" ); }
        static bool                  isMagicUpgraded( const sw::AdventureVitals& vitals ) { return sw::test::ReflectedFieldRead::read<uint8>( vitals, kMagicUpgradedField ) == SW_TRUE; }

        /** @brief 바이트의 @p offset 을 @p value 로 덮어쓴 상태를 @p target 에 읽고 그 결과를 돌려줍니다. */
        template <typename TValue>
        static bool readPatched( const sw::Archive& written, size_t offset, const TValue& value, sw::AdventureVitals& target )
        {
            sw::vector<uint8> listByte( written.getData(), written.getData() + static_cast<size_t>( written.getSize() ) );
            std::memcpy( listByte.data() + offset, &value, sizeof( TValue ) );
            sw::Archive reading( listByte.data(), listByte.size() );
            return target.readState( reading );
        }
    };
} // namespace

/**
 * @brief [AdventureVitalsTest] 범위 밖 설정은 맞추지 않고 거절하며 상태를 그대로 둔다(하트 시작 수는 최대 이하, 탈진 회복 수준은 스태미나 최대 이하)
 */
SW_TEST_CASE( AdventureVitalsTest, RefusesOutOfRangeSettingsInsteadOfClamping )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    sw::AdventureVitals vitals;
    SW_EXPECT_EQUAL( 3, vitals.getHeartCount() );
    SW_EXPECT_EQUAL( 12, vitals.computeHealthQuarters() );

    sw::AdventureVitalsRules moreThanMax;
    moreThanMax._startHeartCount = 21;
    SW_EXPECT_FALSE( vitals.initialize( moreThanMax ) );
    sw::AdventureVitalsRules noPieces;
    noPieces._piecesPerHeart = 0;
    SW_EXPECT_FALSE( vitals.initialize( noPieces ) );
    sw::AdventureVitalsRules recoverAboveMax;
    recoverAboveMax._staminaRecoverLevel = 101.0f;
    SW_EXPECT_FALSE( vitals.initialize( recoverAboveMax ) );
    SW_EXPECT_EQUAL( 3, vitals.getHeartCount() );
    SW_EXPECT_EQUAL( 4, sw::AdventureVitalsTestAccess::getSettings( vitals )._piecesPerHeart );

    sw::AdventureVitalsRules valid;
    valid._startHeartCount = 5;
    SW_REQUIRE_TRUE( vitals.initialize( valid ) );
    SW_EXPECT_EQUAL( 20, vitals.getMaxHealthQuarters() );
    SW_EXPECT_EQUAL( 20, vitals.computeHealthQuarters() );
}

/**
 * @brief [AdventureVitalsTest] 0 · 음수 피해와 회복은 무시하고, 회복은 빈 만큼만 차며, 치명타는 그 한 번만 "죽었다"고 알린다. 죽으면 회복되지 않는다
 */
SW_TEST_CASE( AdventureVitalsTest, DamageAndHealRespectBounds )
{
    sw::AdventureVitals vitals;
    SW_EXPECT_FALSE( vitals.applyDamage( 0 ) );
    SW_EXPECT_FALSE( vitals.applyDamage( -5 ) );
    SW_EXPECT_EQUAL( 12, vitals.computeHealthQuarters() );

    SW_EXPECT_FALSE( vitals.applyDamage( 3 ) );
    SW_EXPECT_EQUAL( 9, vitals.computeHealthQuarters() );
    SW_EXPECT_EQUAL( 0, vitals.heal( 0 ) );
    SW_EXPECT_EQUAL( 0, vitals.heal( -1 ) );
    SW_EXPECT_EQUAL( 3, vitals.heal( 100 ) );
    SW_EXPECT_EQUAL( 0, vitals.heal( 1 ) );

    SW_EXPECT_FALSE( vitals.applyDamage( 11 ) );
    SW_EXPECT_FALSE( sw::AdventureVitalsTestAccess::isDead( vitals ) );
    SW_EXPECT_TRUE( vitals.applyDamage( 1 ) );
    SW_EXPECT_TRUE( sw::AdventureVitalsTestAccess::isDead( vitals ) );
    SW_EXPECT_FALSE( vitals.applyDamage( 1 ) );
    SW_EXPECT_EQUAL( 0, vitals.heal( 4 ) );
}

/**
 * @brief [AdventureVitalsTest] 조각이 다 모이면 그릇이 되어 체력이 가득 차고, 최대에 닿으면 조각도 그릇도 받지 않는다. 죽은 몸은 그릇으로 살아나지 않는다
 */
SW_TEST_CASE( AdventureVitalsTest, HeartPiecesBecomeContainersUpToTheLimit )
{
    sw::AdventureVitalsRules settings;
    settings._startHeartCount = 2;
    settings._maxHeartCount   = 3;
    settings._piecesPerHeart  = 2;
    sw::AdventureVitals vitals;
    SW_REQUIRE_TRUE( vitals.initialize( settings ) );
    SW_EXPECT_FALSE( vitals.applyDamage( 5 ) );

    SW_EXPECT_FALSE( vitals.addHeartPiece() );
    SW_EXPECT_EQUAL( 1, AdventureVitalsTestUtil::getHeartPieceCount( vitals ) );
    SW_EXPECT_EQUAL( 3, vitals.computeHealthQuarters() );
    SW_EXPECT_TRUE( vitals.addHeartPiece() );
    SW_EXPECT_EQUAL( 0, AdventureVitalsTestUtil::getHeartPieceCount( vitals ) );
    SW_EXPECT_EQUAL( 3, vitals.getHeartCount() );
    SW_EXPECT_EQUAL( 12, vitals.computeHealthQuarters() );

    SW_EXPECT_FALSE( vitals.addHeartPiece() );
    SW_EXPECT_EQUAL( 0, AdventureVitalsTestUtil::getHeartPieceCount( vitals ) ); // 최대면 쌓이지 않는다
    SW_EXPECT_FALSE( vitals.addHeartContainer() );
    SW_EXPECT_EQUAL( 3, vitals.getHeartCount() );

    sw::AdventureVitals dead;
    SW_REQUIRE_TRUE( dead.initialize( sw::AdventureVitalsRules{} ) );
    SW_EXPECT_TRUE( dead.applyDamage( 100 ) );
    SW_EXPECT_TRUE( dead.addHeartContainer() );
    SW_EXPECT_TRUE( sw::AdventureVitalsTestAccess::isDead( dead ) );
    SW_EXPECT_EQUAL( 0, dead.computeHealthQuarters() );
}

/**
 * @brief [AdventureVitalsTest] 마법은 남은 만큼만 쓰고 저절로 차지 않으며, 두 배 마법은 한 번만 받고 그만큼 함께 찬다
 */
SW_TEST_CASE( AdventureVitalsTest, MagicSpendsAndUpgradesOnce )
{
    sw::AdventureVitals vitals;
    SW_EXPECT_FALSE( AdventureVitalsTestUtil::trySpendMagic( vitals, 49.0f ) );
    SW_EXPECT_FALSE( AdventureVitalsTestUtil::trySpendMagic( vitals, -1.0f ) );
    SW_EXPECT_TRUE( AdventureVitalsTestUtil::trySpendMagic( vitals, 48.0f ) );
    SW_EXPECT_NEAR( 0.0f, AdventureVitalsTestUtil::getMagic( vitals ).getValue(), kVitalsTolerance );
    (void)vitals.updateStamina( sw::AdventureStaminaAction::Idle, sw::GameSeconds{ 100.0f } );
    SW_EXPECT_NEAR( 0.0f, AdventureVitalsTestUtil::getMagic( vitals ).getValue(), kVitalsTolerance );

    SW_EXPECT_TRUE( vitals.upgradeMagic() );
    SW_EXPECT_TRUE( AdventureVitalsTestUtil::isMagicUpgraded( vitals ) );
    SW_EXPECT_NEAR( 96.0f, AdventureVitalsTestUtil::getMagic( vitals ).getMax(), kVitalsTolerance );
    SW_EXPECT_NEAR( 48.0f, AdventureVitalsTestUtil::getMagic( vitals ).getValue(), kVitalsTolerance );
    SW_EXPECT_FALSE( vitals.upgradeMagic() );
    SW_EXPECT_NEAR( 96.0f, AdventureVitalsTestUtil::getMagic( vitals ).getMax(), kVitalsTolerance );

    AdventureVitalsTestUtil::editGauge( vitals, "_magic" ).restore( 1000.0f );
    SW_EXPECT_NEAR( 96.0f, AdventureVitalsTestUtil::getMagic( vitals ).getValue(), kVitalsTolerance );
}

/**
 * @brief [AdventureVitalsTest] 스태미나가 바닥나면 오르기 · 활공은 떨어지고 질주는 멈추며, 수영은 피해를 입고 다시 찬다. 쉬면 계속이고 남아 있으면 계속이다
 */
SW_TEST_CASE( AdventureVitalsTest, StaminaResultDependsOnTheAction )
{
    struct Case
    {
        sw::AdventureStaminaAction _action;
        sw::AdventureStaminaResult _result;
    };
    const Case arrCase[] = {
        { sw::AdventureStaminaAction::Climb,  sw::AdventureStaminaResult::Fall},
        { sw::AdventureStaminaAction::Glide,  sw::AdventureStaminaResult::Fall},
        {sw::AdventureStaminaAction::Sprint,  sw::AdventureStaminaResult::Stop},
        {  sw::AdventureStaminaAction::Swim, sw::AdventureStaminaResult::Drown},
    };
    for ( const Case& testCase : arrCase )
    {
        sw::AdventureVitals vitals;
        SW_EXPECT_TRUE( vitals.updateStamina( testCase._action, sw::GameSeconds{ 1.0f } ) == sw::AdventureStaminaResult::Continue );
        SW_EXPECT_TRUE( sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue() < 100.0f );
        SW_EXPECT_TRUE( vitals.updateStamina( testCase._action, sw::GameSeconds{ 1000.0f } ) == testCase._result );
    }

    sw::AdventureVitals vitals;
    SW_EXPECT_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Climb, sw::GameSeconds{ 1.0f } ) == sw::AdventureStaminaResult::Continue );
    SW_EXPECT_NEAR( 90.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue(), kVitalsTolerance );
    SW_EXPECT_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Sprint, sw::GameSeconds{ 1.0f } ) == sw::AdventureStaminaResult::Continue );
    SW_EXPECT_NEAR( 75.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue(), kVitalsTolerance );
    SW_EXPECT_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Idle, sw::GameSeconds{ 100.0f } ) == sw::AdventureStaminaResult::Continue );
    SW_EXPECT_NEAR( 100.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue(), kVitalsTolerance );
}

/**
 * @brief [AdventureVitalsTest] 탈진하면 회복 수준까지 다시 찰 때까지 어떤 행동도 못 쓰고, 그동안 쓰려 해도 깎이지 않는다
 */
SW_TEST_CASE( AdventureVitalsTest, ExhaustionLocksUntilRecovered )
{
    sw::AdventureVitals vitals;
    SW_REQUIRE_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Sprint, sw::GameSeconds{ 1000.0f } ) == sw::AdventureStaminaResult::Stop );
    SW_EXPECT_TRUE( sw::AdventureVitalsTestAccess::getStamina( vitals ).isExhausted() );
    SW_EXPECT_FALSE( AdventureVitalsTestUtil::trySpendStamina( vitals, 1.0f ) );

    // 지연 0.5 초 뒤 초당 40: 2 초 쉬면 60 이고 아직 잠겨 있다(회복 수준 100).
    (void)vitals.updateStamina( sw::AdventureStaminaAction::Idle, sw::GameSeconds{ 2.0f } );
    SW_EXPECT_NEAR( 60.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue(), kVitalsTolerance );
    SW_EXPECT_TRUE( sw::AdventureVitalsTestAccess::getStamina( vitals ).isExhausted() );
    SW_EXPECT_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Climb, sw::GameSeconds{ 0.1f } ) == sw::AdventureStaminaResult::Fall );
    SW_EXPECT_NEAR( 60.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue(), kVitalsTolerance ); // 잠겨 있으면 깎이지도 않는다

    (void)vitals.updateStamina( sw::AdventureStaminaAction::Idle, sw::GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 100.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue(), kVitalsTolerance );
    SW_EXPECT_FALSE( sw::AdventureVitalsTestAccess::getStamina( vitals ).isExhausted() );
    SW_EXPECT_TRUE( AdventureVitalsTestUtil::trySpendStamina( vitals, 1.0f ) );
}

/**
 * @brief [AdventureVitalsTest] 물에 빠지면 정해진 피해를 입고 스태미나가 가득 차 잠금이 풀린다. 탈진한 채 들어가도 바로 빠진다
 */
SW_TEST_CASE( AdventureVitalsTest, DrowningDamagesAndRefills )
{
    sw::AdventureVitals vitals;
    SW_REQUIRE_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Sprint, sw::GameSeconds{ 1000.0f } ) == sw::AdventureStaminaResult::Stop );
    SW_EXPECT_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Swim, sw::GameSeconds{ 0.1f } ) == sw::AdventureStaminaResult::Drown );
    SW_EXPECT_EQUAL( 8, vitals.computeHealthQuarters() );
    SW_EXPECT_FALSE( sw::AdventureVitalsTestAccess::getStamina( vitals ).isExhausted() );
    SW_EXPECT_NEAR( 100.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue(), kVitalsTolerance );

    SW_EXPECT_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Swim, sw::GameSeconds{ 1000.0f } ) == sw::AdventureStaminaResult::Drown );
    SW_EXPECT_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Swim, sw::GameSeconds{ 1000.0f } ) == sw::AdventureStaminaResult::Drown );
    SW_EXPECT_TRUE( sw::AdventureVitalsTestAccess::isDead( vitals ) );
    SW_EXPECT_TRUE( vitals.updateStamina( sw::AdventureStaminaAction::Swim, sw::GameSeconds{ 1000.0f } ) == sw::AdventureStaminaResult::Drown ); // 결과만 알리고 더 깎을 것이 없다
    SW_EXPECT_EQUAL( 0, vitals.computeHealthQuarters() );
}

/**
 * @brief [AdventureVitalsTest] 스태미나 그릇은 상한까지만 늘고 늘어난 만큼 찬다. 탈진 회복 수준은 그대로다
 */
SW_TEST_CASE( AdventureVitalsTest, StaminaVesselsStopAtTheLimit )
{
    sw::AdventureVitalsRules settings;
    settings._staminaVessel    = 20.0f;
    settings._staminaVesselMax = 40.0f;
    sw::AdventureVitals vitals;
    SW_REQUIRE_TRUE( vitals.initialize( settings ) );
    SW_EXPECT_TRUE( vitals.addStaminaVessel() );
    SW_EXPECT_NEAR( 120.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getValue(), kVitalsTolerance );
    SW_EXPECT_TRUE( vitals.addStaminaVessel() );
    SW_EXPECT_FALSE( vitals.addStaminaVessel() );
    SW_EXPECT_NEAR( 140.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getMax(), kVitalsTolerance );
    SW_EXPECT_NEAR( 100.0f, sw::AdventureVitalsTestAccess::getStamina( vitals ).getSettings()._exhaustThreshold, kVitalsTolerance );
}

/**
 * @brief [AdventureVitalsTest] 결함: 체력 알림을 꺼낼 길이 없어 맞을 때마다 끝없이 쌓였다. 꺼내면 맞음 · 찬 양 · 죽음이 순서대로 나오고 비워진다
 */
SW_TEST_CASE( AdventureVitalsTest, HealthEventsCanBeDrained )
{
    sw::AdventureVitals vitals;
    SW_EXPECT_FALSE( vitals.applyDamage( 2 ) );
    (void)vitals.heal( 1 );
    SW_EXPECT_TRUE( vitals.applyDamage( 100 ) );

    sw::vector<sw::HealthEvent> listEvent;
    vitals.pollHealthEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t( 4 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == sw::HealthEventKind::Damaged );
    SW_EXPECT_TRUE( listEvent[1]._type == sw::HealthEventKind::Healed );
    SW_EXPECT_TRUE( listEvent[2]._type == sw::HealthEventKind::Damaged );
    SW_EXPECT_TRUE( listEvent[3]._type == sw::HealthEventKind::Died );

    listEvent.clear();
    vitals.pollHealthEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );
}

/**
 * @brief [AdventureVitalsTest] 쓰고 읽으면 하트 · 조각 · 두 배 마법 · 체력 · 게이지와 탈진 잠금까지 이어지고, 체력 최대는 하트 수로 다시 정한다
 */
SW_TEST_CASE( AdventureVitalsTest, StateRoundTripKeepsEverything )
{
    sw::AdventureVitals original;
    SW_REQUIRE_TRUE( original.addHeartContainer() );
    SW_EXPECT_FALSE( original.addHeartPiece() );
    SW_EXPECT_FALSE( original.applyDamage( 5 ) );
    SW_EXPECT_TRUE( original.upgradeMagic() );
    SW_EXPECT_TRUE( AdventureVitalsTestUtil::trySpendMagic( original, 10.0f ) );
    SW_EXPECT_TRUE( original.addStaminaVessel() );
    SW_REQUIRE_TRUE( original.updateStamina( sw::AdventureStaminaAction::Sprint, sw::GameSeconds{ 1000.0f } ) == sw::AdventureStaminaResult::Stop );

    sw::Archive written;
    original.writeState( written );
    sw::AdventureVitals restored;
    sw::Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_EXPECT_EQUAL( 4, restored.getHeartCount() );
    SW_EXPECT_EQUAL( 1, AdventureVitalsTestUtil::getHeartPieceCount( restored ) );
    SW_EXPECT_EQUAL( 11, restored.computeHealthQuarters() );
    SW_EXPECT_EQUAL( 16, restored.getMaxHealthQuarters() );
    SW_EXPECT_NEAR( 16.0f, sw::AdventureVitalsTestAccess::getHealth( restored ).getSettings()._maxHealth, kVitalsTolerance );
    SW_EXPECT_TRUE( AdventureVitalsTestUtil::isMagicUpgraded( restored ) );
    SW_EXPECT_NEAR( 86.0f, AdventureVitalsTestUtil::getMagic( restored ).getValue(), kVitalsTolerance );
    SW_EXPECT_NEAR( 96.0f, AdventureVitalsTestUtil::getMagic( restored ).getMax(), kVitalsTolerance );
    SW_EXPECT_TRUE( sw::AdventureVitalsTestAccess::getStamina( restored ).isExhausted() );
    SW_EXPECT_NEAR( 120.0f, sw::AdventureVitalsTestAccess::getStamina( restored ).getMax(), kVitalsTolerance );
    SW_EXPECT_EQUAL( 5, restored.heal( 100 ) );
}

/**
 * @brief [AdventureVitalsTest] 결함: 최대를 넘는 체력 · 마력 · 지구력, 상한을 넘거나 음수인 보너스, 받지 않은 두 배 마법의 보너스를 받아들였다. 하트 수 · 조각 범위와 함께 거절하고 상태는 그대로다
 */
SW_TEST_CASE( AdventureVitalsTest, ReadRejectsValuesAboveTheirMax )
{
    sw::AdventureVitals source;
    sw::Archive         written;
    source.writeState( written );
    const size_t size = static_cast<size_t>( written.getSize() );
    // 자리는 부분 바이트의 길이에서 센다. 앞: 리플렉션 머리 뒤 하트 수(4) 조각(4) 두 배 마법(1), 다음이 체력(첫 칸이 체력 값). 뒤: 마력, 지구력 게이지 순이고
    // 게이지는 값(4) 보너스(4) 순이다. 체력 · 게이지는 안쪽 구조체라 머리 없이 놓인다 — 따로 쓴 바이트에서 머리를 뺀 길이가 그 칸의 길이다.
    sw::Archive magicBytes;
    AdventureVitalsTestUtil::getMagic( source ).writeState( magicBytes );
    sw::Archive staminaBytes;
    sw::AdventureVitalsTestAccess::getStamina( source ).writeState( staminaBytes );
    const size_t header      = sw::StateIO::kReflectedHeaderBytes;
    const size_t healthAt    = header + 9;
    const size_t magicSize   = static_cast<size_t>( magicBytes.getSize() ) - header;
    const size_t staminaSize = static_cast<size_t>( staminaBytes.getSize() ) - header;
    SW_REQUIRE_TRUE( size > healthAt + magicSize + staminaSize );
    const size_t magicAt   = size - magicSize - staminaSize;
    const size_t staminaAt = size - staminaSize;

    sw::AdventureVitals target;
    SW_EXPECT_FALSE( target.applyDamage( 1 ) );
    const auto expectRejected = [&]( size_t offset, auto value )
    {
        SW_EXPECT_FALSE( AdventureVitalsTestUtil::readPatched( written, offset, value, target ) );
        SW_EXPECT_EQUAL( 11, target.computeHealthQuarters() );
        SW_EXPECT_EQUAL( 3, target.getHeartCount() );
    };
    const float32 huge = 1.0e6f;
    expectRejected( healthAt, huge );       // 체력 > 하트 × 4
    expectRejected( magicAt, huge );        // 마력 > 최대
    expectRejected( staminaAt, huge );      // 지구력 > 최대
    expectRejected( magicAt + 4, 5.0f );    // 받지 않은 두 배 마법의 보너스
    expectRejected( magicAt + 4, -1.0f );   // 음수 보너스
    expectRejected( staminaAt + 4, huge );  // 그릇 상한 초과
    expectRejected( staminaAt + 4, -1.0f ); // 음수 보너스
    expectRejected( staminaAt + 4, std::numeric_limits<float32>::quiet_NaN() );
    expectRejected( header, static_cast<int32>( 0 ) );     // 하트 수 0
    expectRejected( header, static_cast<int32>( 21 ) );    // 최대 초과
    expectRejected( header + 4, static_cast<int32>( 4 ) ); // 조각 = 그릇 하나 분량
    expectRejected( header + 4, static_cast<int32>( -1 ) );
    expectRejected( header + 8, static_cast<uint8>( 2 ) );

    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( target.readState( truncated ) );
    SW_EXPECT_EQUAL( 11, target.computeHealthQuarters() );
}

SW_TEST_FILE_END()
