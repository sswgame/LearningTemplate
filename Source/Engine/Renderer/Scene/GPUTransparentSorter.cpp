#include "pch.h"

#include "Engine/Renderer/Scene/GPUTransparentSorter.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    namespace
    {
        struct GPUTransparentSorterInternal
        {
            /** @brief 배치가 꼬리 [tailBase, tailBase + tailCount) 안에 온전히 들면 꼬리 번호 구간 [outBegin, outEnd) 를 채우고 true 입니다. */
            static bool tryFindTailRange( const GPUMeshBatch& batch, uint32 tailBase, uint32 tailCount, uint32& outBegin, uint32& outEnd )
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
        _listKey.resize( count );
        return _listKey;
    }

    void GPUTransparentSorter::sortKeys( vector<uint32>& outListCandidateIndex )
    {
        const size_t transparentCount = _listKey.size();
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
            if ( isFartherFirst( _listKey[sortIndex], _listKey[sortIndex - 1] ) == false )
                continue;
            const GPUTransparentSortKey key         = _listKey[sortIndex];
            size_t                      insertIndex = sortIndex;
            do
            {
                _listKey[insertIndex] = _listKey[insertIndex - 1];
                --insertIndex;
            } while ( insertIndex > 0 && isFartherFirst( key, _listKey[insertIndex - 1] ) );
            _listKey[insertIndex] = key;
            moveCount += sortIndex - insertIndex;
        }
        if ( moveCount > moveBudget )
            VectorUtil::sort( _listKey, isFartherFirst );
        for ( size_t sortIndex = 0; sortIndex < transparentCount; ++sortIndex )
        {
            outListCandidateIndex[sortIndex] = _listKey[sortIndex]._candidateIndex;
        }
    }

    vector<GPUTransparentSortKey>& GPUTransparentSorter::resizeViewKeys( size_t count )
    {
        _listViewKey.resize( count );
        return _listViewKey;
    }

    void GPUTransparentSorter::placeParticles( vector_reference<const GPUTransparentSortKey> listBatchHeadKey,
                                               vector_reference<const GPUTransparentSortKey> listParticleKey, vector<GPUTransparentParticleSlot>& outListSlot )
    {
        // 두 목록이 같은 순서로 정렬돼 있으므로 한 번 같이 걷는다(병합). 배치는 첫 인스턴스의 키로만 본다 — 배치 안을 가르지 않는다.
        outListSlot.clear();
        outListSlot.reserve( listParticleKey.size() );
        uint32       position   = 0;
        const uint32 batchCount = static_cast<uint32>( listBatchHeadKey.size() );
        for ( const GPUTransparentSortKey& particleKey : listParticleKey )
        {
            while ( position < batchCount && isBatchDrawnBeforeParticle( listBatchHeadKey[position], particleKey ) )
            {
                ++position;
            }
            GPUTransparentParticleSlot& slot = outListSlot.emplace_back();
            slot._particleBatchIndex         = particleKey._candidateIndex;
            slot._drawPosition               = position;
        }
    }

    GPUViewTransparentOrder GPUTransparentSorter::computeViewOrder( uint64 viewID, uint32 tailBase, vector_reference<const GPUMeshBatch> listBatch,
                                                                    vector_reference<const GPUTransparentSortKey> listParticleKey )
    {
        const uint32 tailCount = static_cast<uint32>( _listViewKey.size() );
        // 1) 이 뷰의 시점으로 꼬리 전체를 정렬한다. 같은 깊이는 주 순서(꼬리 번호)로 가른다. 전순서라 결정적이다.
        VectorUtil::sort( _listViewKey, &GPUTransparentSorter::isDrawnBefore );

        GPUViewTransparentOrder order;
        order._viewID                       = viewID;
        order._tailBase                     = tailBase;
        shared_ptr<vector<uint32>> listRank = make_shared<vector<uint32>>( tailCount );
        for ( uint32 rank = 0; rank < tailCount; ++rank )
        {
            ( *listRank )[_listViewKey[rank]._candidateIndex] = rank;
        }

        // 2) 배치마다 가장 먼저 그릴 인스턴스의 rank. 배치 안의 순서는 GPU 정렬(컬링) 또는 RT 의 computeViewTailSlots(컬링 없음)가 정한다.
        vector<uint32>& listBatchFirstRank = _listViewBatchFirstRank;
        listBatchFirstRank.assign( listBatch.size(), MathUtil::kMaxUInt32 );
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( listBatch.size() ); ++batchIndex )
        {
            uint32 begin = 0;
            uint32 end   = 0;
            if ( GPUTransparentSorterInternal::tryFindTailRange( listBatch[batchIndex], tailBase, tailCount, begin, end ) == false )
                continue;
            for ( uint32 tailIndex = begin; tailIndex < end; ++tailIndex )
            {
                listBatchFirstRank[batchIndex] = MathUtil::min( listBatchFirstRank[batchIndex], ( *listRank )[tailIndex] );
            }
        }
        order._listBatchOrder.resize( listBatch.size() );
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( listBatch.size() ); ++batchIndex )
        {
            order._listBatchOrder[batchIndex] = batchIndex;
        }
        VectorUtil::sort<SortStability::Stable>( order._listBatchOrder, [&listBatchFirstRank]( uint32 batchA, uint32 batchB )
        { return listBatchFirstRank[batchA] < listBatchFirstRank[batchB]; } );

        // 3) 입자 자리 — 배치 순서마다 가장 먼저 그리는 인스턴스의 키(정렬된 꼬리 키의 그 순번)와 비교한다. 꼬리 밖 배치는 키가 없어 모든 입자 뒤다.
        if ( listParticleKey.empty() == false )
        {
            _listViewBatchHeadKey.resize( order._listBatchOrder.size() );
            for ( size_t position = 0; position < order._listBatchOrder.size(); ++position )
            {
                const uint32 firstRank = listBatchFirstRank[order._listBatchOrder[position]];
                if ( firstRank < tailCount )
                {
                    _listViewBatchHeadKey[position] = _listViewKey[firstRank];
                    continue;
                }
                GPUTransparentSortKey& noKey = _listViewBatchHeadKey[position];
                noKey                        = GPUTransparentSortKey{};
                noKey._sortKey               = kNoBatchHeadLayer;
            }
            placeParticles( vector_reference<const GPUTransparentSortKey>( _listViewBatchHeadKey ), listParticleKey, order._listParticleSlot );
        }
        order._pListRank = std::move( listRank );
        return order;
    }

    void GPUTransparentSorter::computeViewTailSlots( vector_reference<const uint32> listRank, uint32 tailBase, vector_reference<const GPUMeshBatch> listBatch, vector<uint32>& outListTailSlot )
    {
        const uint32 tailCount = static_cast<uint32>( listRank.size() );
        outListTailSlot.resize( tailCount );
        for ( uint32 tailIndex = 0; tailIndex < tailCount; ++tailIndex )
        {
            outListTailSlot[tailIndex] = tailBase + tailIndex;
        }
        for ( const GPUMeshBatch& batch : listBatch )
        {
            uint32 begin = 0;
            uint32 end   = 0;
            if ( GPUTransparentSorterInternal::tryFindTailRange( batch, tailBase, tailCount, begin, end ) == false )
                continue;
            VectorUtil::sortRange( outListTailSlot.begin() + begin, outListTailSlot.begin() + end,
                                   [&listRank, tailBase]( uint32 slotA, uint32 slotB )
            { return listRank[slotA - tailBase] < listRank[slotB - tailBase]; } );
        }
    }
} // namespace sw
