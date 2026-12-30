// LiveEventRulesTest — 라이브 이벤트 열림 판정: 한 번짜리는 반열림 [시작, 끝), 매일 반복은 UTC 회차 창 안에서만(정의 구간 밖은 닫힘), 대상(지역 · 최소 빌드 ·
// 출시 비율 0 과 전부), 정의 검사(id 형식 · 끝이 시작 뒤 · 반복 길이). 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveEventRules.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLiveEventRules )

using namespace sw;

namespace
{
    constexpr Duration         kMinute = Duration::fromSeconds( constant::time::kSecondsPerMinute );
    constexpr Duration         kDay    = Duration::fromSeconds( constant::time::kSecondsPerDay );
    constexpr UnixMilliseconds kEpoch{};

    LiveEventDef makeOnce( UnixMilliseconds start, UnixMilliseconds end )
    {
        LiveEventDef definition;
        definition._eventID = "spring.sale";
        definition._type    = "shop_sale";
        definition._start   = start;
        definition._end     = end;
        return definition;
    }
} // namespace

/** @brief [LiveEventRulesTest] 한 번짜리 이벤트는 시작 시각에 열리고 끝 시각에 닫힌다(반열림), 창의 끝은 정의의 끝이다 */
SW_TEST_CASE( LiveEventRulesTest, OnceEventIsOpenInsideItsHalfOpenRange )
{
    const LiveEventDef definition = makeOnce( UnixMilliseconds{ 1000 }, UnixMilliseconds{ 5000 } );
    SW_REQUIRE_TRUE( LiveEventRules::isValid( definition ) );
    UnixMilliseconds windowStart{};
    UnixMilliseconds windowEnd{};
    SW_EXPECT_FALSE( LiveEventRules::tryGetOpenSpan( definition, UnixMilliseconds{ 999 }, windowStart, windowEnd ) );
    SW_EXPECT_TRUE( LiveEventRules::tryGetOpenSpan( definition, UnixMilliseconds{ 1000 }, windowStart, windowEnd ) );
    SW_EXPECT_TRUE( windowStart == UnixMilliseconds{ 1000 } );
    SW_EXPECT_TRUE( windowEnd == UnixMilliseconds{ 5000 } );
    SW_EXPECT_TRUE( LiveEventRules::tryGetOpenSpan( definition, UnixMilliseconds{ 4999 }, windowStart, windowEnd ) );
    SW_EXPECT_FALSE( LiveEventRules::tryGetOpenSpan( definition, UnixMilliseconds{ 5000 }, windowStart, windowEnd ) );
}

/** @brief [LiveEventRulesTest] 매일 반복은 UTC 회차(시작 분 · 길이) 안에서만 열리고, 창의 시작 · 끝을 돌려주며, 정의 구간 밖의 회차는 열리지 않는다 */
SW_TEST_CASE( LiveEventRulesTest, DailyEventOpensOnlyInsideEachOccurrence )
{
    LiveEventDef definition       = makeOnce( kEpoch, kEpoch + 10 * kDay );
    definition._recurrence        = ResetPeriod::Daily;
    definition._activeMinuteOfDay = 60; // 01:00 UTC
    definition._activeDuration    = 30 * kMinute;
    SW_REQUIRE_TRUE( LiveEventRules::isValid( definition ) );

    const UnixMilliseconds dayTwo = kEpoch + 2 * kDay;
    UnixMilliseconds       windowStart{};
    UnixMilliseconds       windowEnd{};
    SW_EXPECT_FALSE( LiveEventRules::tryGetOpenSpan( definition, dayTwo + 59 * kMinute, windowStart, windowEnd ) );
    SW_REQUIRE_TRUE( LiveEventRules::tryGetOpenSpan( definition, dayTwo + 70 * kMinute, windowStart, windowEnd ) );
    SW_EXPECT_TRUE( windowStart == dayTwo + 60 * kMinute );
    SW_EXPECT_TRUE( windowEnd == dayTwo + 90 * kMinute );
    SW_EXPECT_FALSE( LiveEventRules::tryGetOpenSpan( definition, dayTwo + 90 * kMinute, windowStart, windowEnd ) );
    SW_EXPECT_FALSE( LiveEventRules::tryGetOpenSpan( definition, kEpoch + 11 * kDay + 70 * kMinute, windowStart, windowEnd ) ); // 정의가 끝났다
}

/** @brief [LiveEventRulesTest] 대상: 지역 목록이 있으면 그 지역만, 최소 빌드 미만은 안 보이고, 출시 비율 0 은 아무에게도 · 전부는 모두에게 보인다 */
SW_TEST_CASE( LiveEventRulesTest, AudienceMatchesRegionBuildAndRollout )
{
    LiveEventDef definition     = makeOnce( kEpoch, kEpoch + kDay );
    definition._listRegion      = { "eu" };
    definition._minBuildVersion = 5;
    SW_EXPECT_TRUE( LiveEventRules::isAudienceMatch( definition, 42, "eu", 5 ) );
    SW_EXPECT_FALSE( LiveEventRules::isAudienceMatch( definition, 42, "us", 5 ) );
    SW_EXPECT_FALSE( LiveEventRules::isAudienceMatch( definition, 42, "eu", 4 ) );

    definition._listRegion.clear();
    definition._rolloutBasisPoints = 0;
    for ( AccountID accountID = 1; accountID <= 64; ++accountID )
    {
        SW_EXPECT_FALSE( LiveEventRules::isAudienceMatch( definition, accountID, "us", 9 ) );
    }
    definition._rolloutBasisPoints = 10000;
    for ( AccountID accountID = 1; accountID <= 64; ++accountID )
    {
        SW_EXPECT_TRUE( LiveEventRules::isAudienceMatch( definition, accountID, "us", 9 ) );
    }
}

/** @brief [LiveEventRulesTest] 정의 검사: id 형식 · 끝이 시작 뒤 · 반복이면 회차 길이 · 출시 비율 범위를 본다 */
SW_TEST_CASE( LiveEventRulesTest, InvalidDefinitionsAreRejected )
{
    SW_EXPECT_TRUE( LiveEventRules::isValid( makeOnce( UnixMilliseconds{ 0 }, UnixMilliseconds{ 1 } ) ) );
    SW_EXPECT_FALSE( LiveEventRules::isValid( makeOnce( UnixMilliseconds{ 5 }, UnixMilliseconds{ 5 } ) ) );
    LiveEventDef badID = makeOnce( UnixMilliseconds{ 0 }, UnixMilliseconds{ 1 } );
    badID._eventID     = "Spring Sale";
    SW_EXPECT_FALSE( LiveEventRules::isValid( badID ) );
    LiveEventDef noDuration = makeOnce( kEpoch, kEpoch + kDay );
    noDuration._recurrence  = ResetPeriod::Daily;
    SW_EXPECT_FALSE( LiveEventRules::isValid( noDuration ) );
    LiveEventDef overRollout        = makeOnce( UnixMilliseconds{ 0 }, UnixMilliseconds{ 1 } );
    overRollout._rolloutBasisPoints = 10001;
    SW_EXPECT_FALSE( LiveEventRules::isValid( overRollout ) );
}

SW_TEST_FILE_END()
