/**
 * @file TestStringBench.cpp
 * @brief `hashed_string` 읽기 · 리터럴 생성, `StringBuilder` 이어 붙이기(`ensureCapacity`), `formatTruncated` 리터럴 구간 쓰기, 서식 쓰기(`appendFormat` · `formatstring`) 한 번의 비용입니다. 값을 로그(`StringBenchTest.*`)로 남긴다.
 * @details 재는 법: 검사를 끈 Release(`Ninja-Release-NoChecks`)와 같은 구성에 `SW_ENABLE_STL_CONTAINER=ON` 을 더한 빌드에서 `App --test --test-run-disabled --test-filter=StringBenchTest.*` 5 번, 줄마다 중앙값.
 *          값은 연산 1000 번의 ns 다. 결과 합(`checksum`)을 함께 찍어 최적화가 루프를 지우지 못하게 한다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStringBench )
using namespace sw;

namespace
{
    struct StringBenchInternal
    {
        static constexpr uint32 kRepeatCount = 1000000;
        static constexpr uint32 kNameCount   = 1024;

        /** @brief 걸린 시간 @p elapsedNanos 를 연산 1000 번의 ns 로 바꿉니다. */
        static int64 toNanosPer1000( int64 elapsedNanos, uint64 opCount ) { return elapsedNanos * 1000 / static_cast<int64>( opCount ); }
    };
} // namespace

using namespace sw;

/**
 * @brief [StringBenchTest] intern 된 이름 1024 개를 돌며 `size` · `c_str` · `getHash` · `view` · `empty` 를 읽는 비용과, 같은 리터럴로 `hashed_string` 을 되풀이해 만드는 비용입니다.
 */
SW_TEST_CASE( StringBenchTest, HashedStringCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = StringBenchInternal;
    vector<hashed_string> listName;
    listName.reserve( Internal::kNameCount );
    static constexpr uint32 kTextSize = 32;
    utf8                    arrText[kTextSize];
    for ( uint32 index = 0; index < Internal::kNameCount; ++index )
    {
        formatTruncated( arrText, kTextSize, "StringBench_Name_%#", index );
        listName.emplace_back( string_view{ arrText } );
    }

    uint64 checksum = 0;
    {
        const Stopwatch watch;
        for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
        {
            checksum += listName[round % Internal::kNameCount].size();
        }
        const int64     sizeNanos = watch.getElapsed().toNanoseconds();
        const Stopwatch cstrWatch;
        for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
        {
            checksum += static_cast<uint64>( static_cast<uint8>( listName[round % Internal::kNameCount].c_str()[0] ) );
        }
        const int64     cstrNanos = cstrWatch.getElapsed().toNanoseconds();
        const Stopwatch hashWatch;
        for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
        {
            checksum += listName[round % Internal::kNameCount].getHash();
        }
        const int64     hashNanos = hashWatch.getElapsed().toNanoseconds();
        const Stopwatch viewWatch;
        for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
        {
            checksum += listName[round % Internal::kNameCount].view().size();
        }
        const int64     viewNanos = viewWatch.getElapsed().toNanoseconds();
        const Stopwatch emptyWatch;
        for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
        {
            checksum += listName[round % Internal::kNameCount].empty() ? 0u : 1u;
        }
        SW_LOG_INFO_ID( "StringBenchTest.HashedStringCost", "hashed_string read: size %# / c_str %# / getHash %# / view %# / empty %# ns per 1000",
                        Internal::toNanosPer1000( sizeNanos, Internal::kRepeatCount ), Internal::toNanosPer1000( cstrNanos, Internal::kRepeatCount ),
                        Internal::toNanosPer1000( hashNanos, Internal::kRepeatCount ), Internal::toNanosPer1000( viewNanos, Internal::kRepeatCount ),
                        Internal::toNanosPer1000( emptyWatch.getElapsed().toNanoseconds(), Internal::kRepeatCount ) );
    }
    {
        // 리터럴 생성은 intern 표를 찾는다(이미 있는 철자 — 공유 락 한 번). 짧은 이름과 긴 이름을 따로 잰다.
        const Stopwatch shortWatch;
        for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
        {
            const hashed_string name = "Jump";
            checksum += name.getIndex();
        }
        const int64     shortNanos = shortWatch.getElapsed().toNanoseconds();
        const Stopwatch longWatch;
        for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
        {
            const hashed_string name = "StringBenchTest_AFairlyLongComponentPropertyName";
            checksum += name.getIndex();
        }
        SW_LOG_INFO_ID( "StringBenchTest.HashedStringCost", "hashed_string literal: short %# / long %# ns per 1000 (checksum %#)",
                        Internal::toNanosPer1000( shortNanos, Internal::kRepeatCount ), Internal::toNanosPer1000( longWatch.getElapsed().toNanoseconds(), Internal::kRepeatCount ), checksum );
    }
    SW_EXPECT_EQUAL( listName.size(), static_cast<size_t>( Internal::kNameCount ) );
}

/**
 * @brief [StringBenchTest] `StringBuilder<256>` 에 문자 하나 · 짧은 글을 이어 붙이는 비용입니다(스택 버퍼 안 — `ensureCapacity` 의 빠른 길). 넘쳐 힙으로 늘어나는 비용도 함께 잰다.
 */
SW_TEST_CASE( StringBenchTest, StringBuilderAppendCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                       = StringBenchInternal;
    static constexpr uint32 kAppendCount = 200;
    const uint32            rounds       = Internal::kRepeatCount / 100;
    uint64                  checksum     = 0;

    const Stopwatch charWatch;
    for ( uint32 round = 0; round < rounds; ++round )
    {
        StringBuilder<256> builder;
        for ( uint32 index = 0; index < kAppendCount; ++index )
        {
            builder.append( static_cast<utf8>( 'a' + ( index % 26 ) ) );
        }
        checksum += builder.view().size();
    }
    const int64     charNanos = charWatch.getElapsed().toNanoseconds();
    const Stopwatch textWatch;
    for ( uint32 round = 0; round < rounds; ++round )
    {
        StringBuilder<256> builder;
        for ( uint32 index = 0; index < kAppendCount / 4; ++index )
        {
            builder.append( string_view{ "abc," } );
        }
        checksum += builder.view().size();
    }
    const int64     textNanos = textWatch.getElapsed().toNanoseconds();
    const Stopwatch growWatch;
    for ( uint32 round = 0; round < rounds; ++round )
    {
        StringBuilder<32> builder;
        for ( uint32 index = 0; index < kAppendCount; ++index )
        {
            builder.append( static_cast<utf8>( 'a' + ( index % 26 ) ) );
        }
        checksum += builder.view().size();
    }
    const uint64 opCount = static_cast<uint64>( rounds ) * kAppendCount;
    SW_LOG_INFO_ID( "StringBenchTest.StringBuilderAppendCost", "StringBuilder append: char %# / text %# / char with heap growth %# ns per 1000 appends (checksum %#)",
                    Internal::toNanosPer1000( charNanos, opCount ), Internal::toNanosPer1000( textNanos, opCount / 4 ),
                    Internal::toNanosPer1000( growWatch.getElapsed().toNanoseconds(), opCount ), checksum );
    SW_EXPECT_EQUAL( checksum, static_cast<uint64>( rounds ) * ( kAppendCount + kAppendCount + kAppendCount ) );
}

/**
 * @brief [StringBenchTest] `formatTruncated` 의 리터럴 구간(플레이스홀더 앞뒤 글) 쓰기 비용입니다 — 긴 앞 구간 + 정수 하나, 인자 없는 긴 글, `%%` 가 낀 글.
 */
SW_TEST_CASE( StringBenchTest, FormatPrefixCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                      = StringBenchInternal;
    static constexpr uint32 kBufferSize = 256;
    utf8                    arrBuffer[kBufferSize];
    uint64                  checksum = 0;

    const Stopwatch prefixWatch;
    for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
    {
        formatTruncated( arrBuffer, kBufferSize, "a fairly long literal prefix that a log line carries before the value %# and a tail", round );
        checksum += static_cast<uint64>( static_cast<uint8>( arrBuffer[70] ) );
    }
    const int64     prefixNanos = prefixWatch.getElapsed().toNanoseconds();
    const Stopwatch plainWatch;
    for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
    {
        formatTruncated( arrBuffer, kBufferSize, "a fairly long literal text without any placeholder that a log line carries" );
        checksum += static_cast<uint64>( static_cast<uint8>( arrBuffer[round % 64] ) );
    }
    const int64     plainNanos = plainWatch.getElapsed().toNanoseconds();
    const Stopwatch percentWatch;
    for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
    {
        formatTruncated( arrBuffer, kBufferSize, "progress %# %% of the long literal tail that follows the escaped percent sign", round % 100 );
        checksum += static_cast<uint64>( static_cast<uint8>( arrBuffer[12] ) );
    }
    SW_LOG_INFO_ID( "StringBenchTest.FormatPrefixCost", "formatTruncated: prefix+int %# / plain %# / escaped percent %# ns per 1000 (checksum %#)",
                    Internal::toNanosPer1000( prefixNanos, Internal::kRepeatCount ), Internal::toNanosPer1000( plainNanos, Internal::kRepeatCount ),
                    Internal::toNanosPer1000( percentWatch.getElapsed().toNanoseconds(), Internal::kRepeatCount ), checksum );
    SW_EXPECT_TRUE( checksum > 0 );
}

/**
 * @brief [StringBenchTest] 서식 쓰기 한 번의 비용입니다 — `StringBuilder<256>::appendFormat`(스택 안), 넘쳐 힙으로 한 번 늘려 다시 쓰는 `StringBuilder<16>`,
 *        `formatstring( fixed_string& )`. C14 관문(10 % 넘게 느려지면 멈춤)의 기준 줄입니다.
 */
SW_TEST_CASE( StringBenchTest, FormatAppendCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                       = StringBenchInternal;
    static constexpr string_view kFormat = "entity %# at (%.2f, %.2f) state=%#";
    uint64                       checksum{ 0 };

    const Stopwatch stackWatch;
    for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
    {
        StringBuilder<256> builder;
        builder.appendFormat( kFormat, round, 1.5f, -2.25f, "Idle" );
        checksum += builder.size();
    }
    const int64     stackNanos = stackWatch.getElapsed().toNanoseconds();
    const Stopwatch growWatch;
    for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
    {
        StringBuilder<16> builder;
        builder.appendFormat( kFormat, round, 1.5f, -2.25f, "Idle" );
        checksum += builder.size();
    }
    const int64      growNanos = growWatch.getElapsed().toNanoseconds();
    fixed_string<64> text;
    const Stopwatch  fixedWatch;
    for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
    {
        formatstring( text, kFormat, round, 1.5f, -2.25f, "Idle" );
        checksum += text.size();
    }
    SW_LOG_INFO_ID( "StringBenchTest.FormatAppendCost", "format: StringBuilder stack %# / StringBuilder heap retry %# / fixed_string formatstring %# ns per 1000 (checksum %#)",
                    Internal::toNanosPer1000( stackNanos, Internal::kRepeatCount ), Internal::toNanosPer1000( growNanos, Internal::kRepeatCount ),
                    Internal::toNanosPer1000( fixedWatch.getElapsed().toNanoseconds(), Internal::kRepeatCount ), checksum );
    SW_EXPECT_TRUE( checksum > 0 );
}

SW_TEST_FILE_END()
