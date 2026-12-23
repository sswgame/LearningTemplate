/**
 * @file TestAnimationBoneArenaBench.cpp
 * @brief 흩어진 힙 벡터와 `AnimationBoneArena` 의 배치 차이를 재는 벤치입니다. 문턱 없이 값만 남깁니다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Animation/Skeletal/AnimationBoneArena.h"
#include "Engine/Animation/Skeletal/Pose.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationBoneArenaBench )

using namespace sw;

struct AnimationBoneArenaBenchInternal
{
    static constexpr uint32 kUnitCount    = 8000;
    static constexpr uint32 kBoneCount    = 80;
    static constexpr uint32 kRoundCount   = 5;
    static constexpr size_t kRowBytes     = 3 * sizeof( float4 );
    static constexpr size_t kEvictBytes   = 64 * constant::memory::kBytesPerMegabyte;
    static constexpr size_t kCacheLine    = 64;
    static constexpr size_t kMaxJunkBytes = 4000;

    /** @brief 유닛 하나가 프레임마다 읽고 쓰는 배열의 주소입니다. 배치만 다르고 커널은 같습니다. */
    struct Unit
    {
        float3*     _pTranslation;
        quaternion* _pRotation;
        float3*     _pScale;
        float4x4*   _pModel;
        float4x4*   _pPalette;
    };

    /** @brief 옛 배치: 배열마다 따로 있는 힙 벡터입니다. 사이사이 다른 할당이 끼어 있습니다. */
    struct ScatteredUnit
    {
        vector<float3>     _listTranslation;
        vector<quaternion> _listRotation;
        vector<float3>     _listScale;
        vector<float4x4>   _listModel;
        vector<float4x4>   _listPalette;
        vector<uint8>      _listJunk;
    };

    struct ArenaUnit
    {
        Pose                 _pose;
        AnimationMatrixArray _model;
        AnimationMatrixArray _palette;
    };

    static void fillPose( const Unit& unit )
    {
        for ( uint32 bone = 0; bone < kBoneCount; ++bone )
        {
            unit._pTranslation[bone] = float3{ 0.0f, 0.1f, 0.0f };
            unit._pRotation[bone]    = quaternion::Identity;
            unit._pScale[bone]       = float3{ 1.0f, 1.0f, 1.0f };
        }
    }

    static void evict( const vector<uint8>& listEvict, uint64& inOutSum )
    {
        for ( size_t offset = 0; offset < listEvict.size(); offset += kCacheLine )
        {
            inOutSum += listEvict[offset];
        }
    }

    static void measure( const utf8* pLayout, const vector<Unit>& listUnit, const vector<float4x4>& listInverseBind )
    {
        const vector<uint8> listEvict( kEvictBytes, uint8{ 1 } );
        vector<uint8>       listStaging( static_cast<size_t>( kUnitCount ) * kBoneCount * kRowBytes );
        uint64              sum = 0;
        for ( uint32 round = 0; round < kRoundCount; ++round )
        {
            evict( listEvict, sum );
            const Stopwatch poseWatch;
            for ( const Unit& unit : listUnit )
            {
                for ( uint32 bone = 0; bone < kBoneCount; ++bone )
                {
                    const float4x4 local = float4x4::makeTrs( unit._pTranslation[bone], unit._pRotation[bone], unit._pScale[bone] );
                    unit._pModel[bone]   = bone > 0 ? local * unit._pModel[bone - 1] : local;
                }
                for ( uint32 bone = 0; bone < kBoneCount; ++bone )
                {
                    unit._pPalette[bone] = listInverseBind[bone] * unit._pModel[bone];
                }
            }
            const int64 poseNanos = poseWatch.getElapsed().toNanoseconds();

            evict( listEvict, sum );
            uint8*          pDestination = listStaging.data();
            const Stopwatch copyWatch;
            for ( const Unit& unit : listUnit )
            {
                for ( uint32 bone = 0; bone < kBoneCount; ++bone, pDestination += kRowBytes )
                {
                    Memory::copy( pDestination, &unit._pPalette[bone], kRowBytes );
                }
            }
            const int64 copyNanos = copyWatch.getElapsed().toNanoseconds();

            sum += listStaging[listStaging.size() / 2];
            SW_LOG_INFO_ID( "AnimationBoneArenaBench.Layout", "%#, round %#: %# units x %# bones, local->model->palette %# ns per unit, palette->rows %# ns per unit (sum %#)",
                            pLayout, round, kUnitCount, kBoneCount, poseNanos / kUnitCount, copyNanos / kUnitCount, sum );
        }
    }
};

SW_TEST_CASE( AnimationBoneArenaBenchTest, ScatteredHeapVersusArena, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = AnimationBoneArenaBenchInternal;
    const vector<float4x4> listInverseBind( Internal::kBoneCount, float4x4{} );
    {
        vector<Internal::ScatteredUnit> listStorage( Internal::kUnitCount );
        vector<Internal::Unit>          listUnit;
        listUnit.reserve( Internal::kUnitCount );
        for ( uint32 index = 0; index < Internal::kUnitCount; ++index )
        {
            Internal::ScatteredUnit& storage = listStorage[index];
            storage._listTranslation.resize( Internal::kBoneCount );
            storage._listRotation.resize( Internal::kBoneCount );
            storage._listScale.resize( Internal::kBoneCount );
            storage._listJunk.resize( Internal::kCacheLine + ( index * 7919u ) % Internal::kMaxJunkBytes );
            storage._listModel.resize( Internal::kBoneCount );
            storage._listPalette.resize( Internal::kBoneCount );
            listUnit.push_back( Internal::Unit{ storage._listTranslation.data(), storage._listRotation.data(), storage._listScale.data(), storage._listModel.data(), storage._listPalette.data() } );
            Internal::fillPose( listUnit.back() );
        }
        Internal::measure( "scattered heap", listUnit, listInverseBind );
    }
    {
        const shared_ptr<AnimationBoneArena> pArena = sw::make_shared<AnimationBoneArena>();
        vector<Internal::ArenaUnit>          listStorage( Internal::kUnitCount );
        vector<Internal::Unit>               listUnit;
        listUnit.reserve( Internal::kUnitCount );
        for ( Internal::ArenaUnit& storage : listStorage )
        {
            storage._pose.setArena( pArena );
            storage._model.setArena( pArena );
            storage._palette.setArena( pArena );
            storage._pose.resize( Internal::kBoneCount );
            storage._model.resize( Internal::kBoneCount );
            storage._palette.resize( Internal::kBoneCount );
            listUnit.push_back( Internal::Unit{ storage._pose.getTranslationData(), storage._pose.getRotationData(), storage._pose.getScaleData(), storage._model.data(), storage._palette.data() } );
            Internal::fillPose( listUnit.back() );
        }
        Internal::measure( "arena", listUnit, listInverseBind );
    }
}

SW_TEST_FILE_END()
