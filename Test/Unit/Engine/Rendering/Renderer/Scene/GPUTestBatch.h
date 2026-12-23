#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw::test
{
    /** @brief 테스트가 손으로 짓는 메시 배치입니다. */
    struct GPUTestBatch
    {
        /** @brief 차례 구간 [@p base, @p base + @p count) 의 배치입니다(가시 구간도 같다). */
        static GPUMeshBatch make( uint32 base, uint32 count, uint32 lodLevelCount = 0u )
        {
            GPUMeshBatch batch{};
            batch._instanceBase    = base;
            batch._instanceCount   = count;
            batch._visibleBase     = base;
            batch._visibleCapacity = count;
            batch._lodLevelCount   = lodLevelCount;
            return batch;
        }

        /**
         * @brief 지난 차례 목록 @p listPublished 에 구간 @p listRange 만 덮은 결과가 @p listSlot 과 같으면 true 입니다(렌더 스레드의 구간 업로드를 흉내 낸다).
         * @details 구간은 시작 순 · 겹침 없음 · 목록 안이어야 그대로 복사 구간이 된다.
         */
        static bool isSameAfterRanges( const vector<uint32>& listPublished, const vector<uint32>& listSlot, const vector<GPUInstanceDirtyRange>& listRange )
        {
            vector<uint32> listUpload = listPublished;
            listUpload.resize( listSlot.size(), constant::invalid_index::kUint32 );
            uint32 previousEnd = 0;
            for ( const GPUInstanceDirtyRange& range : listRange )
            {
                const bool bOrdered = range._count > 0u && range._start >= previousEnd;
                if ( bOrdered == false || range._start + range._count > listSlot.size() )
                    return false;
                previousEnd = range._start + range._count;
                for ( uint32 index = range._start; index < previousEnd; ++index )
                {
                    listUpload[index] = listSlot[index];
                }
            }
            return listUpload == listSlot;
        }
    };
} // namespace sw::test
