#include "pch.h"

#include "Engine/Renderer/Scene/GPUInstanceRing.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    vector<GPUInstance>& GPUInstanceRing::acquireWrite()
    {
        if ( _pWrite != nullptr )
            return *_pWrite;

        // 아무도 안 읽는 슬롯, 곧 링만 보관하고 있는 것을 고른다. 발행본과 패킷이 가진 슬롯은 use_count 가 2 이상이라 걸러진다.
        for ( uint32 slotIndex = 0; slotIndex < _listSlot.size(); ++slotIndex )
        {
            if ( _listSlot[slotIndex] != nullptr && _listSlot[slotIndex].use_count() == 1 )
            {
                _pWrite         = _listSlot[slotIndex];
                _writeSlotIndex = slotIndex;
                return *_pWrite;
            }
        }
        // 모자라면 하나 더 만든다(패킷이 슬롯을 놓으면 그 슬롯이 다시 골라진다). 상한은 부르는 쪽이 `canAcquireWrite` 로 먼저 본다.
        SW_ASSERT( _listSlot.size() < kMaxSlotCount );
        _listSlot.push_back( make_shared<vector<GPUInstance>>() );
        _listSlotBuild.push_back( 0 );
        _writeSlotIndex = static_cast<uint32>( _listSlot.size() - 1 );
        _pWrite         = _listSlot.back();
        return *_pWrite;
    }

    bool GPUInstanceRing::canAcquireWrite() const
    {
        if ( _pWrite != nullptr || _listSlot.size() < kMaxSlotCount )
            return true;
        for ( const shared_ptr<vector<GPUInstance>>& slot : _listSlot )
        {
            if ( slot != nullptr && slot.use_count() == 1 )
                return true;
        }
        return false;
    }

    shared_ptr<const vector<GPUInstance>> GPUInstanceRing::publish( bool bAllDirty, const vector<GPUInstanceDirtyRange>& listDirtyRun )
    {
        if ( _pWrite == nullptr )
            return _pPublished;
        ++_publishCounter;
        if ( _writeSlotIndex < _listSlotBuild.size() )
            _listSlotBuild[_writeSlotIndex] = _publishCounter;

        PublishRecord record{};
        record._build = _publishCounter;
        record._size  = _pWrite->size();
        record._bAll  = bAllDirty ? SW_TRUE : SW_FALSE;
        if ( bAllDirty == false )
            record._listRun = listDirtyRun;
        if ( _listHistory.size() >= kPublishHistoryCount )
            _listHistory.erase( _listHistory.begin() );
        _listHistory.push_back( std::move( record ) );

        _pPublished = _pWrite;
        _pWrite.reset();
        return _pPublished;
    }

    void GPUInstanceRing::syncWriteFromPublished()
    {
        if ( _pPublished == nullptr )
            return;
        const vector<GPUInstance>& previous = *_pPublished;
        vector<GPUInstance>&       job      = acquireWrite();

        // 슬롯이 발행된 뒤 무엇이 바뀌었나. 이력에서 (슬롯의 발행 번호, 마지막 발행 번호] 를 모은다.
        // 길이가 바뀌었어도 이력은 쓸 수 있다 — 사이 발행 내내 있던 앞부분(가장 짧은 길이까지)은 구간만, 그 뒤는 통째로 맞춘다.
        const uint64 slotBuild = ( _writeSlotIndex < _listSlotBuild.size() ) ? _listSlotBuild[_writeSlotIndex] : 0;
        bool         bWhole    = slotBuild == 0;
        uint64       expected  = slotBuild + 1;
        size_t       keptSize  = MathUtil::min( job.size(), previous.size() );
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

        job.resize( previous.size() );
        if ( bWhole )
        {
            if ( previous.empty() == false )
                Memory::copy( job.data(), previous.data(), previous.size() * sizeof( GPUInstance ) );
            return;
        }
        for ( const PublishRecord& record : _listHistory )
        {
            if ( record._build <= slotBuild )
                continue;
            for ( const GPUInstanceDirtyRange& run : record._listRun )
            {
                const size_t start = MathUtil::min<size_t>( run._start, previous.size() );
                const size_t end   = MathUtil::min<size_t>( static_cast<size_t>( run._start ) + run._count, previous.size() );
                if ( end > start )
                    Memory::copy( job.data() + start, previous.data() + start, ( end - start ) * sizeof( GPUInstance ) );
            }
        }
        if ( previous.size() > keptSize )
            Memory::copy( job.data() + keptSize, previous.data() + keptSize, ( previous.size() - keptSize ) * sizeof( GPUInstance ) );
    }

    void GPUInstanceRing::clear()
    {
        _listSlot.clear();
        _listSlotBuild.clear();
        _pWrite.reset();
        _writeSlotIndex = 0;
        _pPublished.reset();
        _listHistory.clear();
        _publishCounter = 0;
    }
} // namespace sw
