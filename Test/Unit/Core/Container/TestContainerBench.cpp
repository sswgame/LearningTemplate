/**
 * @file TestContainerBench.cpp
 * @brief 기본 해시(`DefaultHash`) · 해시 표 · vector · small_vector 한 연산의 비용입니다. 시간 문턱은 두지 않고 값을 로그(`ContainerBenchTest.*`)로 남긴다.
 * @details 재는 법: 검사를 끈 Release(`Ninja-Release-NoChecks`)와 std 구성(`Ninja-Release-STL`)에서 `App --test --test-run-disabled --test-filter=ContainerBenchTest.*` 5 번, 줄마다 중앙값.
 *          값은 연산 1000 번의 ns 다(한 번이 1 ns 아래라 ns 로 적으면 0 이 된다). 결과 합(`checksum`)을 함께 찍어 최적화가 루프를 지우지 못하게 한다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    namespace
    {
        /** @brief 열거형 키 해시를 잴 열거형입니다. */
        enum class ContainerBenchKind : uint32
        {
            First,
        };

        struct ContainerBenchInternal
        {
            static constexpr uint32 kHashCount   = 10000000;
            static constexpr uint32 kKeyCount    = 100000;
            static constexpr uint32 kRepeatCount = 1000000;

            /** @brief 걸린 시간 @p elapsedNanos 를 연산 1000 번의 ns 로 바꿉니다. */
            static int64 toNanosPer1000( int64 elapsedNanos, uint64 opCount ) { return elapsedNanos * 1000 / static_cast<int64>( opCount ); }

            /** @brief `DefaultHash<T>` 를 @p makeKey( i ) 로 만든 키 `kHashCount` 개에 부른 시간을 로그로 남깁니다. */
            template <typename T, typename TMakeKey>
            static void measureDefaultHash( const utf8* pKeyName, TMakeKey&& makeKey )
            {
                const DefaultHash<T> hasher{};
                uint64               checksum = 0;
                const Stopwatch      watch;
                for ( uint32 index = 0; index < kHashCount; ++index )
                {
                    checksum += static_cast<uint64>( hasher( makeKey( index ) ) );
                }
                SW_LOG_INFO_ID( "ContainerBenchTest.DefaultHashCost", "DefaultHash %#: %# ns per 1000 (checksum %#)", pKeyName, toNanosPer1000( watch.getElapsed().toNanoseconds(), kHashCount ),
                                checksum );
            }

            /** @brief 키 형식 @p TKey 로 넣기 · 찾기 · 지우기 · clear 를 잽니다. @p makeKey( i ) 가 i 번째 키입니다. */
            template <typename TKey, typename TMakeKey>
            static void measureHashTable( const utf8* pKeyName, TMakeKey&& makeKey )
            {
                uint64 checksum = 0;
                {
                    unordered_map<TKey, uint64> mapValue;
                    const Stopwatch             watch;
                    for ( uint32 index = 0; index < kKeyCount; ++index )
                    {
                        mapValue.emplace( makeKey( index ), index );
                    }
                    const int64 insertNanos = watch.getElapsed().toNanoseconds();

                    const Stopwatch findWatch;
                    for ( uint32 index = 0; index < kKeyCount; ++index )
                    {
                        const auto iter = mapValue.find( makeKey( index ) );
                        checksum += iter != mapValue.end() ? iter->second : 0;
                    }
                    const int64 findNanos = findWatch.getElapsed().toNanoseconds();

                    const Stopwatch eraseWatch;
                    for ( uint32 index = 0; index < kKeyCount; ++index )
                    {
                        checksum += mapValue.erase( makeKey( index ) );
                    }
                    const int64 eraseNanos = eraseWatch.getElapsed().toNanoseconds();
                    SW_LOG_INFO_ID( "ContainerBenchTest.HashTableCost", "unordered_map<%#> %# keys: insert %# / find %# / erase %# ns per 1000", pKeyName, kKeyCount,
                                    toNanosPer1000( insertNanos, kKeyCount ), toNanosPer1000( findNanos, kKeyCount ), toNanosPer1000( eraseNanos, kKeyCount ) );
                }
                {
                    // 작은 표를 채우고 비우기를 되풀이한다(프레임마다 비우는 임시 맵). 빈 표 clear 도 함께 잰다.
                    static constexpr uint32     kSmallCount = 16;
                    unordered_map<TKey, uint64> mapValue;
                    const Stopwatch             watch;
                    for ( uint32 round = 0; round < kRepeatCount / 10; ++round )
                    {
                        for ( uint32 index = 0; index < kSmallCount; ++index )
                        {
                            mapValue.emplace( makeKey( index ), index );
                        }
                        checksum += mapValue.size();
                        mapValue.clear();
                    }
                    const int64     refillNanos = watch.getElapsed().toNanoseconds();
                    const Stopwatch emptyWatch;
                    for ( uint32 round = 0; round < kRepeatCount; ++round )
                    {
                        mapValue.clear();
                        checksum += mapValue.size();
                    }
                    SW_LOG_INFO_ID( "ContainerBenchTest.HashTableCost", "unordered_map<%#> fill %# + clear: %# ns per 1000 rounds, empty clear: %# ns per 1000 (checksum %#)", pKeyName,
                                    kSmallCount, toNanosPer1000( refillNanos, kRepeatCount / 10 ), toNanosPer1000( emptyWatch.getElapsed().toNanoseconds(), kRepeatCount ), checksum );
                }
            }

            /** @brief 원소 @p elementCount 개짜리 @p TVector 를 복사 · 이동 생성하는 비용을 잽니다. 결과 합을 돌려줍니다(0 이 아니다). */
            template <typename TVector>
            static uint64 measureVectorCopy( const utf8* pName, uint32 elementCount, uint32 roundCount )
            {
                TVector source;
                for ( uint32 index = 0; index < elementCount; ++index )
                {
                    source.push_back( index );
                }
                uint64          checksum = 0;
                const Stopwatch copyWatch;
                for ( uint32 round = 0; round < roundCount; ++round )
                {
                    const TVector copied( source );
                    checksum += copied[round % elementCount];
                }
                const int64 copyNanos = copyWatch.getElapsed().toNanoseconds();
                // 옮길 벡터는 시계 밖에서 만든다. 안에서 만들면 복사 한 번이 이동 값에 섞인다(65536 개면 이동 1000 번보다 크다).
                TVector         moving( source );
                const Stopwatch moveWatch;
                for ( uint32 round = 0; round < roundCount; ++round )
                {
                    TVector moved( std::move( moving ) );
                    checksum += moved.size();
                    moving = std::move( moved );
                }
                SW_LOG_INFO_ID( "ContainerBenchTest.VectorCopyCost", "%# %# elements: copy %# / move %# ns per 1000 (checksum %#)", pName, elementCount,
                                toNanosPer1000( copyNanos, roundCount ), toNanosPer1000( moveWatch.getElapsed().toNanoseconds(), roundCount ), checksum );
                return checksum;
            }

            /**
             * @brief 원소 @p elementCount 개짜리 @p TVector 복사를 할당 · 해제와 바이트 복사로 나눠 잽니다. 결과 합을 돌려줍니다(0 이 아니다).
             * @details 할당 · 해제는 빈 벡터에 `reserve` 만 하고 버린다. 바이트 복사는 용량을 잡아 둔 벡터에 복사 대입한다(할당이 없다). 복사 생성이 느리면 어느 쪽인지 가른다.
             */
            template <typename TVector>
            static uint64 measureVectorAllocateAndAssign( const utf8* pName, uint32 elementCount, uint32 roundCount )
            {
                TVector source;
                for ( uint32 index = 0; index < elementCount; ++index )
                {
                    source.push_back( index );
                }
                uint64          checksum = 0;
                const Stopwatch allocateWatch;
                for ( uint32 round = 0; round < roundCount; ++round )
                {
                    TVector reserved;
                    reserved.reserve( elementCount );
                    checksum += reserved.capacity();
                }
                const int64 allocateNanos = allocateWatch.getElapsed().toNanoseconds();
                TVector     target;
                target.reserve( elementCount );
                const Stopwatch assignWatch;
                for ( uint32 round = 0; round < roundCount; ++round )
                {
                    target = source;
                    checksum += target[round % elementCount];
                }
                SW_LOG_INFO_ID( "ContainerBenchTest.VectorCopyCost", "%# %# elements: allocate+free %# / copy-assign into reserved %# ns per 1000 (checksum %#)", pName, elementCount,
                                toNanosPer1000( allocateNanos, roundCount ), toNanosPer1000( assignWatch.getElapsed().toNanoseconds(), roundCount ), checksum );
                return checksum;
            }
        };
    } // namespace
} // namespace sw

using namespace sw;

/**
 * @brief [ContainerBenchTest] 정수(int32 · uint64) · 포인터 · 열거형 키의 `DefaultHash` 한 번 비용입니다(1000 번의 ns).
 */
SW_TEST_CASE( ContainerBenchTest, DefaultHashCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = ContainerBenchInternal;
    Internal::measureDefaultHash<int32>( "int32", []( uint32 index )
    { return static_cast<int32>( index ); } );
    Internal::measureDefaultHash<uint64>( "uint64", []( uint32 index )
    { return static_cast<uint64>( index ) << 3; } );
    vector<uint64> listStorage( Internal::kKeyCount );
    const uint64*  pBase = listStorage.data();
    Internal::measureDefaultHash<const uint64*>( "pointer", [pBase]( uint32 index )
    { return pBase + ( index % Internal::kKeyCount ); } );
    Internal::measureDefaultHash<ContainerBenchKind>( "enum", []( uint32 index )
    { return static_cast<ContainerBenchKind>( index ); } );
    SW_EXPECT_EQUAL( listStorage.size(), static_cast<size_t>( Internal::kKeyCount ) );
}

/**
 * @brief [ContainerBenchTest] `unordered_map` 의 넣기 · 찾기 · 지우기(키 10 만 개)와 작은 표 채우고 비우기 · 빈 표 clear 의 비용입니다. 정수 · 포인터 키입니다.
 */
SW_TEST_CASE( ContainerBenchTest, HashTableCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = ContainerBenchInternal;
    Internal::measureHashTable<uint32>( "uint32", []( uint32 index )
    { return index; } );
    Internal::measureHashTable<uint64>( "uint64", []( uint32 index )
    { return static_cast<uint64>( index ) * 4096u; } );
    vector<uint64> listStorage( Internal::kKeyCount );
    const uint64*  pBase = listStorage.data();
    Internal::measureHashTable<const uint64*>( "pointer", [pBase]( uint32 index )
    { return pBase + index; } );
    SW_EXPECT_EQUAL( listStorage.size(), static_cast<size_t>( Internal::kKeyCount ) );
}

/**
 * @brief [ContainerBenchTest] `vector<uint32>` 복사 · 이동(원소 16 · 1024 · 65536 개)과 가운데 넣기 · 지우기(원소를 밀고 당기는 바이트 이동)의 비용입니다.
 */
SW_TEST_CASE( ContainerBenchTest, VectorCopyCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = ContainerBenchInternal;
    SW_EXPECT_TRUE( Internal::measureVectorCopy<vector<uint32>>( "vector<uint32>", 16, Internal::kRepeatCount ) > 0 );
    SW_EXPECT_TRUE( Internal::measureVectorCopy<vector<uint32>>( "vector<uint32>", 1024, Internal::kRepeatCount / 10 ) > 0 );
    SW_EXPECT_TRUE( Internal::measureVectorCopy<vector<uint32>>( "vector<uint32>", 65536, Internal::kRepeatCount / 1000 ) > 0 );
    SW_EXPECT_TRUE( Internal::measureVectorAllocateAndAssign<vector<uint32>>( "vector<uint32>", 65536, Internal::kRepeatCount / 1000 ) > 0 );
    // 할당 헤더(48 B)를 더해도 256 KiB 안에 드는 크기다. 위 줄보다 할당 · 해제가 크게 싸면 헤더가 블록을 힙의 큰 크기 등급 너머로 민 것이다.
    SW_EXPECT_TRUE( Internal::measureVectorAllocateAndAssign<vector<uint32>>( "vector<uint32>", 65524, Internal::kRepeatCount / 1000 ) > 0 );

    vector<uint32>  listValue( 1024, 7u );
    uint64          checksum = 0;
    const Stopwatch watch;
    for ( uint32 round = 0; round < Internal::kRepeatCount; ++round )
    {
        listValue.insert( listValue.begin() + 512, round );
        checksum += listValue[512];
        listValue.erase( listValue.begin() + 512 );
    }
    SW_LOG_INFO_ID( "ContainerBenchTest.VectorCopyCost", "vector<uint32> 1024 elements: insert+erase middle %# ns per 1000 (checksum %#)",
                    Internal::toNanosPer1000( watch.getElapsed().toNanoseconds(), Internal::kRepeatCount ), checksum );
    SW_EXPECT_EQUAL( listValue.size(), size_t( 1024 ) );
}

/**
 * @brief [ContainerBenchTest] `small_vector` 복사 · 이동의 비용입니다 — 인라인 버퍼 안(원소 4 개, N = 8 · 32)과 넘친 것(원소 64 개, N = 8). std 구성은 인라인 버퍼 없는 vector 다.
 */
SW_TEST_CASE( ContainerBenchTest, SmallVectorCopyCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal     = ContainerBenchInternal;
    using SmallVector8  = small_vector<uint32, 8>;
    using SmallVector32 = small_vector<uint32, 32>;
    SW_EXPECT_TRUE( Internal::measureVectorCopy<SmallVector8>( "small_vector<uint32, 8>", 4, Internal::kRepeatCount ) > 0 );
    SW_EXPECT_TRUE( Internal::measureVectorCopy<SmallVector32>( "small_vector<uint32, 32>", 4, Internal::kRepeatCount ) > 0 );
    SW_EXPECT_TRUE( Internal::measureVectorCopy<SmallVector8>( "small_vector<uint32, 8>", 64, Internal::kRepeatCount ) > 0 );
}
