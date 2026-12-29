// GrowthLogTest — 성장 기록: 고정 용량 링(넘치면 가장 오래된 줄을 덮고 누적 수는 이어 센다), 종류별 수(nogpu). 디버그 줄은 TacticsSRPG 키트의 Dev 테스트가 본다.
#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/GrowthLog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestGrowthLog )

using namespace sw;

namespace
{
    /** @struct GrowthLogTestAccess @brief `GrowthLog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GrowthLogTestAccess
    {
        static constexpr const utf8* kRecordedCountField = "_recordedCount";

        static uint32 getRecordedCount( const GrowthLog& self ) { return test::ReflectedFieldRead::read<uint32>( self, kRecordedCountField ); }
    };
} // namespace

/** @brief [GrowthLogTest] 기록한 수와 종류별 수를 센다 */
SW_TEST_CASE( GrowthLogTest, CountsRecordsByType )
{
    GrowthLog log;
    log.record( GrowthEventType::Experience, "Geralt", "xp", 40, "contract griffin" );
    log.record( GrowthEventType::LevelUp, "Geralt", "level", 3, "contract griffin" );
    log.record( GrowthEventType::SkillRank, "Geralt", "power", 2, "" );
    SW_EXPECT_EQUAL( 3u, log.getCount() );
    SW_EXPECT_EQUAL( 1u, log.countOfType( GrowthEventType::LevelUp ) );
}

/** @brief [GrowthLogTest] 용량을 넘으면 가장 오래된 줄이 사라지고 누적 수는 이어 센다 — 오래 돌아도 기록이 늘지 않는다 */
SW_TEST_CASE( GrowthLogTest, RingKeepsTheNewestEntries )
{
    GrowthLog log;
    for ( int64 index = 0; index < static_cast<int64>( GrowthLog::kCapacity ) + 3; ++index )
    {
        log.record( GrowthEventType::Gained, "party", "gold", index, "chest" );
    }
    SW_EXPECT_EQUAL( GrowthLog::kCapacity, log.getCount() );
    SW_EXPECT_EQUAL( GrowthLog::kCapacity + 3, GrowthLogTestAccess::getRecordedCount( log ) );
    SW_EXPECT_EQUAL( int64{ 3 }, log.getEntry( 0 )._value );
    SW_EXPECT_EQUAL( static_cast<int64>( GrowthLog::kCapacity ) + 2, log.getEntry( GrowthLog::kCapacity - 1 )._value );

    log.clear();
    SW_EXPECT_EQUAL( 0u, log.getCount() );
}

SW_TEST_FILE_END()
