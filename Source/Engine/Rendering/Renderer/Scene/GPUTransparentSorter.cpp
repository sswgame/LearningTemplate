#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUTransparentSorter.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    namespace
    {
        struct GPUTransparentSorterInternal
        {
            /** @brief 배치가 꼬리 [tailBase, tailBase + tailCount) 안에 온전히 들면 꼬리 번호 구간 [outBegin, outEnd) 를 채우고 true 입니다. */
            static bool tryGetTailRange( const GPUMeshBatch& batch, uint32 tailBase, uint32 tailCount, uint32& outBegin, uint32& outEnd )
            {
                if ( tailBase > batch._instanceBase || batch._instanceBase + batch._instanceCount > tailBase + tailCount )
                    return false;
                outBegin = batch._instanceBase - tailBase;
                outEnd   = outBegin + batch._instanceCount;
                return true;
            }
        };
    } // namespace

    vector<GPUTransparentSortKey>& GPUTransparentSorter::resizeKeys( size_t count )
    {
        _keys.resize( count );
        return _keys;
    }

    void GPUTransparentSorter::sortKeys( vector<uint32>& outCandidateIndices )
    {
        const size_t transparentCount = _keys.size();
        // 레이어 키, 먼 것, 후보 인덱스 순서다. 정렬이 결정적이어야 "순서가 그대로" 판정이 흔들리지 않는다.
        const auto isFartherFirst = &GPUTransparentSorter::isDrawnBefore;

        // 지난 프레임 순서에서 출발한다. 나누기를 다시 하지 않은 프레임이면 키가 지난 정렬 결과 순서로 채워져,
        // 한 프레임에 조금씩 움직인 물체들은 거의 정렬되어 있다. 삽입 정렬은 (원소 수 + 뒤집힌 쌍 수)에 비례한다.
        // std::sort 는 입력이 거의 정렬되어 있어도 N log N 을 다 치른다. 이동 횟수가 예산을 넘으면(카메라가 크게 돌았거나
        // 나누기를 다시 해 후보 순서로 돌아갔을 때) std::sort 로 넘긴다. 순서는 전순서(거리, 후보 인덱스)라 **어느 쪽으로
        // 정렬해도 결과가 같다**. 반쯤 삽입 정렬된 배열을 넘겨받아도 std::sort 의 결과는 그대로다.
        const size_t moveBudget = transparentCount * kTransparentInsertionMovesPerElement;
        size_t       moveCount  = 0;
        for ( size_t sortIndex = 1; sortIndex < transparentCount && moveCount <= moveBudget; ++sortIndex )
        {
            if ( isFartherFirst( _keys[sortIndex], _keys[sortIndex - 1] ) == false )
                continue;
            const GPUTransparentSortKey key         = _keys[sortIndex];
            size_t                      insertIndex = sortIndex;
            do
            {
                _keys[insertIndex] = _keys[insertIndex - 1];
                --insertIndex;
            } while ( insertIndex > 0 && isFartherFirst( key, _keys[insertIndex - 1] ) );
            _keys[insertIndex] = key;
            moveCount += sortIndex - insertIndex;
        }
        if ( moveCount > moveBudget )
            VectorUtil::sort( _keys, isFartherFirst );
        for ( size_t sortIndex = 0; sortIndex < transparentCount; ++sortIndex )
        {
            outCandidateIndices[sortIndex] = _keys[sortIndex]._candidateIndex;
        }
    }

    vector<GPUTransparentSortKey>& GPUTransparentSorter::resizeViewKeys( size_t count )
    {
        _viewKeys.resize( count );
        return _viewKeys;
    }

    void GPUTransparentSorter::placeParticles( vector_reference<const GPUTransparentSortKey> batchHeadKeys,
                                               vector_reference<const GPUTransparentSortKey> particleKeys, vector<GPUTransparentParticleSlot>& outSlots )
    {
        // 두 목록이 같은 순서로 정렬돼 있으므로 한 번 같이 걷는다(병합). 배치는 첫 인스턴스의 키로만 본다 — 배치 안을 가르지 않는다.
        outSlots.clear();
        outSlots.reserve( particleKeys.size() );
        uint32       position   = 0;
        const uint32 batchCount = static_cast<uint32>( batchHeadKeys.size() );
        for ( const GPUTransparentSortKey& particleKey : particleKeys )
        {
            while ( position < batchCount && isBatchDrawnBeforeParticle( batchHeadKeys[position], particleKey ) )
            {
                ++position;
            }
            GPUTransparentParticleSlot& slot = outSlots.emplace_back();
            slot._particleBatchIndex         = particleKey._candidateIndex;
            slot._drawPosition               = position;
        }
    }

    GPUViewTransparentOrder GPUTransparentSorter::computeViewOrder( uint64 viewID, uint32 tailBase, vector_reference<const GPUMeshBatch> batches,
                                                                    vector_reference<const GPUTransparentSortKey> particleKeys )
    {
        const uint32 tailCount = static_cast<uint32>( _viewKeys.size() );
        // 1) 이 뷰의 시점으로 꼬리 전체를 정렬한다. 같은 깊이는 주 순서(꼬리 번호)로 가른다. 전순서라 결정적이다.
        VectorUtil::sort( _viewKeys, &GPUTransparentSorter::isDrawnBefore );

        GPUViewTransparentOrder order;
        order._viewID                    = viewID;
        order._tailBase                  = tailBase;
        shared_ptr<vector<uint32>> ranks = _rankPool.allocate(); // 렌더 스레드가 놓은 배열을 다시 쓴다(뷰마다 · 프레임마다 새로 잡지 않는다)
        ranks->resize( tailCount );
        for ( uint32 rank = 0; rank < tailCount; ++rank )
        {
            ( *ranks )[_viewKeys[rank]._candidateIndex] = rank;
        }

        // 2) 배치마다 가장 먼저 그릴 인스턴스의 rank. 배치 안의 순서는 GPU 정렬(컬링) 또는 RT 의 computeViewTailSlots(컬링 없음)가 정한다.
        vector<uint32>& batchFirstRanks = _viewBatchFirstRanks;
        batchFirstRanks.assign( batches.size(), MathUtil::kMaxUInt32 );
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( batches.size() ); ++batchIndex )
        {
            uint32 begin = 0;
            uint32 end   = 0;
            if ( GPUTransparentSorterInternal::tryGetTailRange( batches[batchIndex], tailBase, tailCount, begin, end ) == false )
                continue;
            for ( uint32 tailIndex = begin; tailIndex < end; ++tailIndex )
            {
                batchFirstRanks[batchIndex] = MathUtil::min( batchFirstRanks[batchIndex], ( *ranks )[tailIndex] );
            }
        }
        order._batchOrders.resize( batches.size() );
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( batches.size() ); ++batchIndex )
        {
            order._batchOrders[batchIndex] = batchIndex;
        }
        VectorUtil::sort<SortStability::Stable>( order._batchOrders, [&batchFirstRanks]( uint32 batchA, uint32 batchB )
        { return batchFirstRanks[batchA] < batchFirstRanks[batchB]; } );

        // 3) 입자 자리 — 배치 순서마다 가장 먼저 그리는 인스턴스의 키(정렬된 꼬리 키의 그 순번)와 비교한다. 꼬리 밖 배치는 키가 없어 모든 입자 뒤다.
        if ( particleKeys.empty() == false )
        {
            _viewBatchHeadKeys.resize( order._batchOrders.size() );
            for ( size_t position = 0; position < order._batchOrders.size(); ++position )
            {
                const uint32 firstRank = batchFirstRanks[order._batchOrders[position]];
                if ( firstRank < tailCount )
                {
                    _viewBatchHeadKeys[position] = _viewKeys[firstRank];
                    continue;
                }
                _viewBatchHeadKeys[position] = makeNoBatchHeadKey();
            }
            placeParticles( vector_reference<const GPUTransparentSortKey>( _viewBatchHeadKeys ), particleKeys, order._particleSlots );
        }
        order._pRanks = std::move( ranks );
        return order;
    }

    void GPUTransparentSorter::computeViewTailSlots( vector_reference<const uint32> ranks, uint32 tailBase, vector_reference<const GPUMeshBatch> batches, vector<uint32>& outTailSlots )
    {
        const uint32 tailCount = static_cast<uint32>( ranks.size() );
        outTailSlots.resize( tailCount );
        for ( uint32 tailIndex = 0; tailIndex < tailCount; ++tailIndex )
        {
            outTailSlots[tailIndex] = tailBase + tailIndex;
        }
        for ( const GPUMeshBatch& batch : batches )
        {
            uint32 begin = 0;
            uint32 end   = 0;
            if ( GPUTransparentSorterInternal::tryGetTailRange( batch, tailBase, tailCount, begin, end ) == false )
                continue;
            VectorUtil::sortRange( outTailSlots.begin() + begin, outTailSlots.begin() + end,
                                   [&ranks, tailBase]( uint32 slotA, uint32 slotB )
            { return ranks[slotA - tailBase] < ranks[slotB - tailBase]; } );
        }
    }
} // namespace sw
