#include "pch.h"

#include "Engine/Rendering/Renderer/VFX/VFXParticleOrder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/BitUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Renderer/Scene/GPUTransparentSorter.h"

namespace sw
{
    namespace
    {
        struct VFXParticleOrderInternal
        {
            /// 이보다 많으면 기수 정렬이다(언리얼 `Niagara.RadixSortThreshold` 기본값 400 — https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-engine-console-variables-reference).
            static constexpr uint32 kBucketSortThreshold = 400;
            static constexpr uint32 kBucketBits          = 11; ///< 32 비트를 세 번에(11 · 11 · 10)
            static constexpr uint32 kBucketCount         = 1u << kBucketBits;
            static constexpr uint32 kPassCount           = 3;

            /** @brief 실수를 크기 순서가 보존되는 uint32 로 바꿉니다(음수는 모두 뒤집고 양수는 부호 비트를 켠다). -0 은 +0 으로 본다. */
            static uint32 makeOrderedBits( float32 value )
            {
                constexpr uint32 kSignBit     = 0x80000000u;
                const float32    positiveZero = value + 0.0f;
                const uint32     bits         = BitUtil::floatToBits( positiveZero );
                return ( bits & kSignBit ) != 0 ? ~bits : ( bits | kSignBit );
            }

            /** @brief 입자 번호 0..count-1 을 목록 끝에 붙이고 그 구간을 돌려줍니다. */
            static VFXParticleOrder appendIdentity( size_t count, vector<uint32>& outOrders )
            {
                VFXParticleOrder range;
                range._first = static_cast<uint32>( outOrders.size() );
                range._count = static_cast<uint32>( count );
                outOrders.resize( static_cast<size_t>( range._first ) + count ); // 입자마다 용량 검사를 하는 push_back 대신 한 번에 늘려 덮어쓴다(입자 수천 × 계 × 뷰)
                for ( uint32 particleIndex = 0; particleIndex < range._count; ++particleIndex )
                {
                    outOrders[range._first + particleIndex] = particleIndex;
                }
                return range;
            }

            /** @brief 번호 구간 @p pOrder 를 `scratch._keys` 오름차순으로 안정 정렬합니다(같은 키는 번호 순). 많으면 입자 수에 비례하는 기수 정렬이다. */
            static void sortByKey( uint32* pOrder, uint32 count, VFXParticleSortScratch& scratch )
            {
                const vector<uint32>& keys = scratch._keys;
                if ( count <= kBucketSortThreshold )
                {
                    vector_reference<uint32> ranges( pOrder, count );
                    VectorUtil::sort<SortStability::Stable>( ranges, [&keys]( uint32 left, uint32 right )
                    { return keys[left] < keys[right]; } );
                    return;
                }
                // 아래 자리부터 세 번 흩는다. 키와 번호를 함께 옮긴다(번호로 키를 다시 찾으면 캐시를 놓친다). 홀수 번이라 끝은 건너편이라 마지막에 되옮긴다.
                scratch._keySwaps.resize( count );
                scratch._orderSwaps.resize( count );
                uint32* pKeyFrom   = scratch._keys.data();
                uint32* pKeyTo     = scratch._keySwaps.data();
                uint32* pOrderFrom = pOrder;
                uint32* pOrderTo   = scratch._orderSwaps.data();
                for ( uint32 pass = 0; pass < kPassCount; ++pass )
                {
                    const uint32 shift = pass * kBucketBits;
                    uint32       offsets[kBucketCount]{};
                    for ( uint32 index = 0; index < count; ++index )
                    {
                        ++offsets[( pKeyFrom[index] >> shift ) & ( kBucketCount - 1u )];
                    }
                    uint32 running{ 0 };
                    for ( uint32& offset : offsets )
                    {
                        const uint32 bucketCount = offset;
                        offset                   = running;
                        running += bucketCount;
                    }
                    for ( uint32 index = 0; index < count; ++index )
                    {
                        const uint32 target = offsets[( pKeyFrom[index] >> shift ) & ( kBucketCount - 1u )]++;
                        pKeyTo[target]      = pKeyFrom[index];
                        pOrderTo[target]    = pOrderFrom[index];
                    }
                    std::swap( pKeyFrom, pKeyTo );
                    std::swap( pOrderFrom, pOrderTo );
                }
                static_assert( kPassCount % 2 == 1, "짝수 번이면 끝이 원래 자리라 되옮기지 않는다" );
                Memory::copy( pOrder, pOrderFrom, static_cast<size_t>( count ) * sizeof( uint32 ) );
            }
        };
    } // namespace

    VFXParticleOrder VFXParticleOrder::appendViewDepth( vector_reference<const GPUParticle> particles, const float4x4& world, const float3& eye, const float3& axis,
                                                        VFXParticleSortScratch& scratch, vector<uint32>& outOrders )
    {
        using Internal = VFXParticleOrderInternal;
        // 먼 것부터 — 키를 뒤집어 오름차순으로 정렬한다. 같은 깊이는 번호 순(안정 정렬)이라 프레임마다 깜빡이지 않는다.
        scratch._keys.resize( particles.size() ); // 모든 칸을 아래에서 덮어쓴다
        for ( size_t particleIndex = 0; particleIndex < particles.size(); ++particleIndex )
        {
            const float4& positionSize   = particles[particleIndex]._positionSize;
            const float3  position       = float3::transform( float3{ positionSize._x, positionSize._y, positionSize._z }, world );
            const float32 depth          = GPUTransparentSorter::computeDepth( position, eye, axis );
            scratch._keys[particleIndex] = ~Internal::makeOrderedBits( depth );
        }
        const VFXParticleOrder range = Internal::appendIdentity( particles.size(), outOrders );
        Internal::sortByKey( outOrders.data() + range._first, range._count, scratch );
        return range;
    }

    VFXParticleOrder VFXParticleOrder::appendByAge( vector_reference<const GPUParticle> particles, bool bOldestFirst, VFXParticleSortScratch& scratch, vector<uint32>& outOrders )
    {
        using Internal = VFXParticleOrderInternal;
        // 나이는 수명 비율(0 = 갓 태어남, 1 = 사라짐)이다. 눈 · 뷰를 보지 않는다.
        scratch._keys.resize( particles.size() );
        for ( size_t particleIndex = 0; particleIndex < particles.size(); ++particleIndex )
        {
            const uint32 bits            = Internal::makeOrderedBits( particles[particleIndex]._rotationLife._y );
            scratch._keys[particleIndex] = bOldestFirst ? ~bits : bits;
        }
        const VFXParticleOrder range = Internal::appendIdentity( particles.size(), outOrders );
        Internal::sortByKey( outOrders.data() + range._first, range._count, scratch );
        return range;
    }
} // namespace sw
