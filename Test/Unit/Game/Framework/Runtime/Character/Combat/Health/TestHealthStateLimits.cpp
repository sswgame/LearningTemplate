#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"

#include "Framework/TestCaseRegistration.h"

#include <cmath>
#include <limits>

SW_TEST_FILE_BEGIN( TestHealthStateLimits )

// 결함: 상태 바이트의 값이 최대를 넘어도 받아 체력 · 자원이 그릇보다 많은 채로 복원됐다 - 키트마다 손으로 막던 것을 읽기 입구에서 막는다.
SW_TEST_CASE( HealthStateLimitsTest, VitalityRefusesHealthAboveItsMaximum )
{
    sw::HealthRules settings;
    settings._maxHealth = 100.0f;
    settings._maxShield = 10.0f;
    sw::HealthStateMachine written;
    SW_REQUIRE_TRUE( written.initialize( settings ) );
    sw::Archive archive;
    written.writeState( archive );

    sw::HealthStateMachine same;
    SW_REQUIRE_TRUE( same.initialize( settings ) );
    sw::Archive reading( archive.getData(), archive.getSize() );
    SW_EXPECT_TRUE( same.readState( reading ) );
    SW_EXPECT_EQUAL( same.getHealth(), 100.0f );

    sw::HealthRules smaller = settings;
    smaller._maxHealth      = 50.0f;
    sw::HealthStateMachine lowered;
    SW_REQUIRE_TRUE( lowered.initialize( smaller ) );
    sw::Archive readingLowered( archive.getData(), archive.getSize() );
    SW_EXPECT_FALSE( lowered.readState( readingLowered ) );
    SW_EXPECT_EQUAL( lowered.getHealth(), 50.0f ); // 거절하면 그대로다

    sw::HealthRules noShield = settings;
    noShield._maxShield      = 5.0f;
    sw::HealthStateMachine shieldLowered;
    SW_REQUIRE_TRUE( shieldLowered.initialize( noShield ) );
    sw::Archive readingShield( archive.getData(), archive.getSize() );
    SW_EXPECT_FALSE( shieldLowered.readState( readingShield ) );
}

// 결함: 설정을 받은 적 없는 체력 · 게이지(목록을 읽으며 새로 만든 원소, 새로 만든 판의 보스 체력)가 기본 설정의 상한으로 읽기를 거절해, 기본값보다 큰 체력을 가진 상태를 읽지 못했다.
// 상한은 주인이 읽은 뒤 거는 `replaceSettings` 가 본다.
SW_TEST_CASE( HealthStateLimitsTest, StateReadBeforeSettingsIsCheckedWhenTheSettingsArrive )
{
    SW_EXPECT_LOG( "HealthStateMachine.RestoredStateAboveSettings" );
    SW_EXPECT_LOG( "RegenGauge.RestoredStateAboveSettings" );
    sw::HealthRules settings;
    settings._maxHealth = 5000.0f; // 기본 설정보다 크다
    sw::HealthStateMachine written;
    SW_REQUIRE_TRUE( written.initialize( settings ) );
    SW_REQUIRE_TRUE( written.getHealth() > sw::HealthRules{}._maxHealth );
    sw::Archive archive;
    written.writeState( archive );

    sw::HealthStateMachine fresh;
    sw::Archive            reading( archive.getData(), archive.getSize() );
    SW_REQUIRE_TRUE( fresh.readState( reading ) );
    sw::HealthRules smaller = settings;
    smaller._maxHealth      = 50.0f;
    SW_EXPECT_FALSE( fresh.replaceSettings( smaller ) );
    SW_EXPECT_TRUE( fresh.replaceSettings( settings ) );
    SW_EXPECT_EQUAL( fresh.getHealth(), 5000.0f );

    sw::RegenGaugeRules gaugeSettings;
    gaugeSettings._max = 500.0f;
    sw::RegenGauge writtenGauge;
    SW_REQUIRE_TRUE( writtenGauge.initialize( gaugeSettings ) );
    SW_REQUIRE_TRUE( writtenGauge.getValue() > sw::RegenGaugeRules{}._max );
    sw::Archive gaugeArchive;
    writtenGauge.writeState( gaugeArchive );

    sw::RegenGauge freshGauge;
    sw::Archive    readingGauge( gaugeArchive.getData(), gaugeArchive.getSize() );
    SW_REQUIRE_TRUE( freshGauge.readState( readingGauge ) );
    sw::RegenGaugeRules smallerGauge = gaugeSettings;
    smallerGauge._max                = 50.0f;
    SW_EXPECT_FALSE( freshGauge.replaceSettings( smallerGauge ) );
    SW_EXPECT_TRUE( freshGauge.replaceSettings( gaugeSettings ) );
    SW_EXPECT_EQUAL( freshGauge.getValue(), 500.0f );
}

// 결함: 음수를 0 으로 자르던 `max( 0, amount )` 가 NaN 을 그대로 넘겨 체력 · 실드가 NaN 이 되고(다시는 죽지 않는다), `heal( NaN )` 은 `amount <= 0` 을 지나 가득 채웠다.
SW_TEST_CASE( HealthStateLimitsTest, NaNAmountsChangeNothing )
{
    const float32   nan = std::numeric_limits<float32>::quiet_NaN();
    sw::HealthRules settings;
    settings._maxHealth = 100.0f;
    settings._maxShield = 10.0f;
    sw::HealthStateMachine health;
    SW_REQUIRE_TRUE( health.initialize( settings ) );
    const float32 shieldBefore = health.getShield();

    (void)health.applyDamage( nan, nan );
    SW_EXPECT_EQUAL( health.getHealth(), 100.0f );
    SW_EXPECT_EQUAL( health.getShield(), shieldBefore );

    (void)health.applyDamage( 50.0f );
    const float32 hurt = health.getHealth();
    SW_REQUIRE_TRUE( hurt < 100.0f );
    SW_EXPECT_EQUAL( health.heal( nan ), 0.0f );
    SW_EXPECT_EQUAL( health.getHealth(), hurt );
    SW_EXPECT_EQUAL( health.addShield( nan ), 0.0f );

    health.setMaxHealth( nan, true );
    SW_EXPECT_EQUAL( health.getSettings()._maxHealth, 100.0f );
    SW_EXPECT_EQUAL( health.getHealth(), hurt );

    (void)health.applyDamage( 1000.0f );
    SW_EXPECT_FALSE( health.isAlive() );
}

SW_TEST_CASE( HealthStateLimitsTest, GaugeRefusesValueAboveItsMaximum )
{
    sw::RegenGaugeRules settings;
    settings._max = 100.0f;
    sw::RegenGauge written;
    SW_REQUIRE_TRUE( written.initialize( settings ) );
    sw::Archive archive;
    written.writeState( archive );

    sw::RegenGauge same;
    SW_REQUIRE_TRUE( same.initialize( settings ) );
    sw::Archive reading( archive.getData(), archive.getSize() );
    SW_EXPECT_TRUE( same.readState( reading ) );
    SW_EXPECT_EQUAL( same.getValue(), written.getValue() );

    sw::RegenGaugeRules smaller = settings;
    smaller._max                = written.getValue() / 2.0f;
    sw::RegenGauge lowered;
    SW_REQUIRE_TRUE( lowered.initialize( smaller ) );
    const float32 before = lowered.getValue();
    sw::Archive   readingLowered( archive.getData(), archive.getSize() );
    SW_EXPECT_FALSE( lowered.readState( readingLowered ) );
    SW_EXPECT_EQUAL( lowered.getValue(), before );
}

// 결함: 상태 바이트의 음수 재생 배율을 받아 재생이 게이지를 깎았다(`setRegenScale` 은 0 아래를 막는데 읽기 입구는 열려 있었다).
SW_TEST_CASE( HealthStateLimitsTest, GaugeRefusesNegativeRegenScale )
{
    sw::RegenGaugeRules settings;
    settings._max = 100.0f;
    sw::RegenGauge gauge;
    SW_REQUIRE_TRUE( gauge.initialize( settings ) );
    // 배율만 다른 두 상태를 써서 배율 칸의 자리를 찾는다(바이트 배치를 테스트가 손으로 적지 않는다).
    const float32 kOne     = 1.0f;
    const float32 kNextOne = std::nextafter( kOne, 2.0f );
    gauge.setRegenScale( kOne );
    sw::Archive one;
    gauge.writeState( one );
    gauge.setRegenScale( kNextOne );
    sw::Archive next;
    gauge.writeState( next );
    SW_REQUIRE_EQUAL( one.getSize(), next.getSize() );

    sw::vector<uint8> byteList( one.getData(), one.getData() + one.getSize() );
    uint8             oneArray[sizeof( float32 )]; // 상태 바이트끼리 견준다
    uint8             nextOneArray[sizeof( float32 )];
    sw::Memory::copy( oneArray, &kOne, sizeof( oneArray ) );
    sw::Memory::copy( nextOneArray, &kNextOne, sizeof( nextOneArray ) );
    size_t scaleOffset = byteList.size();
    for ( size_t offset = 0; offset + sizeof( float32 ) <= byteList.size(); ++offset )
    {
        const bool bOne  = sw::Memory::compare( one.getData() + offset, oneArray, sizeof( oneArray ) ) == 0;
        const bool bNext = sw::Memory::compare( next.getData() + offset, nextOneArray, sizeof( nextOneArray ) ) == 0;
        if ( bOne && bNext )
        {
            scaleOffset = offset;
            break;
        }
    }
    SW_REQUIRE_TRUE( scaleOffset < byteList.size() );
    const float32 kNegative = -1.0f;
    sw::Memory::copy( byteList.data() + scaleOffset, &kNegative, sizeof( float32 ) );

    gauge.setRegenScale( kOne );
    sw::Archive reading( byteList.data(), byteList.size() );
    SW_EXPECT_FALSE( gauge.readState( reading ) );
    SW_EXPECT_EQUAL( gauge.getRegenScale(), kOne );
}

SW_TEST_FILE_END()
