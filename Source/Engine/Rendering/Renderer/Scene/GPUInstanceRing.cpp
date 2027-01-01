#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUInstanceRing.h"

#include "Core/Base/atomic.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"

namespace sw
{
    namespace
    {
        /// @brief 따라잡기 복사를 나누는 블록 크기(인스턴스 수)입니다. 블록 하나 이하는 나누지 않습니다.
        constexpr size_t kCopyBlockInstanceCount = 1024;

        struct CopyJob
        {
            GPUInstance*       _pTarget{ nullptr };
            const GPUInstance* _pSource{ nullptr };
            size_t             _count{ 0 };

            void copyBlocks( uint32 start, uint32 end ) const
            {
                const size_t first = start * kCopyBlockInstanceCount;
                const size_t last  = MathUtil::min( end * kCopyBlockInstanceCount, _count );
                Memory::copy( _pTarget + first, _pSource + first, ( last - first ) * sizeof( GPUInstance ) );
            }
        };

        /** @brief 인스턴스 `count` 칸을 작업 풀에 블록으로 나눠 복사하고 끝날 때까지 기다립니다. 통째 복사는 수천 칸이라 게임 스레드 혼자 하면 프레임 구간에 보입니다. */
        void copyInstances( GPUInstance* pTarget, const GPUInstance* pSource, size_t count )
        {
            // 부분 갱신의 구간은 대부분 몇 칸이라 작업 풀을 거치지 않는다. 0 칸(빈 발행본)도 여기서 끝난다.
            if ( count <= kCopyBlockInstanceCount )
            {
                if ( count > 0 )
                    Memory::copy( pTarget, pSource, count * sizeof( GPUInstance ) );
                return;
            }
            CopyJob      job{ pTarget, pSource, count };
            const uint32 blockCount = static_cast<uint32>( ( count + kCopyBlockInstanceCount - 1 ) / kCopyBlockInstanceCount );
            EngineThreadAccess::parallelFor( blockCount, ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &CopyJob::copyBlocks, &job ) );
        }
    } // namespace

    uint32 GPUInstanceRing::findFreeSlot() const
    {
        // 발행본과 패킷이 가진 슬롯은 use_count 가 2 이상이라 걸러진다.
        for ( uint32 slotIndex = 0; slotIndex < _listSlot.size(); ++slotIndex )
        {
            if ( _listSlot[slotIndex]._pList.use_count() == 1 )
                return slotIndex;
        }
        return static_cast<uint32>( _listSlot.size() );
    }

    vector<GPUInstance>& GPUInstanceRing::allocateWriteSlot()
    {
        if ( _pWrite != nullptr )
            return *_pWrite;

        _writeSlotIndex = findFreeSlot();
        if ( _writeSlotIndex == _listSlot.size() )
        {
            // 모자라면 하나 더 만든다(패킷이 슬롯을 놓으면 그 슬롯이 다시 골라진다). 상한은 부르는 쪽이 `canAllocateWriteSlot` 로 먼저 본다.
            SW_ASSERT( _listSlot.size() < kMaxSlotCount );
            _listSlot.push_back( Slot{ make_shared<vector<GPUInstance>>(), 0 } );
        }
        // 링만 쥔 슬롯에 쓰기 전에, 다른 스레드가 놓기 전에 읽은 것과 순서를 맞춘다(`SharedReusePool::allocate` 와 같다).
        std::atomic_thread_fence( std::memory_order_acquire );
        _pWrite = _listSlot[_writeSlotIndex]._pList;
        return *_pWrite;
    }

    bool GPUInstanceRing::canAllocateWriteSlot() const
    {
        return _pWrite != nullptr || _listSlot.size() < kMaxSlotCount || findFreeSlot() < _listSlot.size();
    }

    shared_ptr<const vector<GPUInstance>> GPUInstanceRing::publish( bool bAllDirty, const vector<GPUInstanceDirtyRange>& listDirtyRun )
    {
        if ( _pWrite == nullptr )
            return _pPublished;
        ++_publishCounter;
        _listSlot[_writeSlotIndex]._build = _publishCounter;

        // 이력이 찼으면 가장 오래된 기록을 끝으로 돌려 다시 채운다 — 기록의 구간 목록이 용량을 유지해 프레임마다 힙을 잡지 않는다.
        if ( _listHistory.size() < kPublishHistoryCount )
            _listHistory.emplace_back();
        else
            std::rotate( _listHistory.begin(), _listHistory.begin() + 1, _listHistory.end() );
        PublishRecord& record = _listHistory.back();
        record._build         = _publishCounter;
        record._size          = _pWrite->size();
        record._bAll          = bAllDirty ? SW_TRUE : SW_FALSE;
        record._listRun.clear();
        if ( bAllDirty == false )
            record._listRun = listDirtyRun;

        _pPublished = _pWrite;
        _pWrite.reset();
        return _pPublished;
    }

    void GPUInstanceRing::syncWriteFromPublished()
    {
        if ( _pPublished == nullptr )
            return;
        const vector<GPUInstance>& listPrevious = *_pPublished;
        vector<GPUInstance>&       listJob      = allocateWriteSlot();

        // 슬롯이 발행된 뒤 무엇이 바뀌었나. 이력에서 (슬롯의 발행 번호, 마지막 발행 번호] 를 모은다.
        // 길이가 바뀌었어도 이력은 쓸 수 있다 — 사이 발행 내내 있던 앞부분(가장 짧은 길이까지)은 구간만, 그 뒤는 통째로 맞춘다.
        const uint64 slotBuild = _listSlot[_writeSlotIndex]._build;
        bool         bWhole    = slotBuild == 0;
        uint64       expected  = slotBuild + 1;
        size_t       keptSize  = MathUtil::min( listJob.size(), listPrevious.size() );
        if ( bWhole == false )
        {
            for ( const PublishRecord& record : _listHistory )
            {
                if ( record._build <= slotBuild )
                    continue;
                // 이력이 끊겼으면(중간 발행이 밀려났으면) 통째로 복사한다.
                if ( record._build != expected || record._bAll != SW_FALSE )
                {
                    bWhole = true;
                    break;
                }
                keptSize = MathUtil::min( keptSize, record._size );
                ++expected;
            }
            if ( expected != _publishCounter + 1 )
                bWhole = true;
        }

        listJob.resize( listPrevious.size() );
        if ( bWhole )
        {
            copyInstances( listJob.data(), listPrevious.data(), listPrevious.size() );
            return;
        }
        for ( const PublishRecord& record : _listHistory )
        {
            if ( record._build <= slotBuild )
                continue;
            for ( const GPUInstanceDirtyRange& run : record._listRun )
            {
                const size_t start = MathUtil::min<size_t>( run._start, listPrevious.size() );
                const size_t end   = MathUtil::min<size_t>( static_cast<size_t>( run._start ) + run._count, listPrevious.size() );
                if ( end > start )
                    copyInstances( listJob.data() + start, listPrevious.data() + start, end - start );
            }
        }
        if ( listPrevious.size() > keptSize )
            copyInstances( listJob.data() + keptSize, listPrevious.data() + keptSize, listPrevious.size() - keptSize );
    }

    void GPUInstanceRing::clear()
    {
        _listSlot.clear();
        _pWrite.reset();
        _writeSlotIndex = 0;
        _pPublished.reset();
        _listHistory.clear();
        _publishCounter = 0;
    }
} // namespace sw
