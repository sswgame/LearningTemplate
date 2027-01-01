#include "pch.h"

#include "Engine/Network/Session/NetStateDelta.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct NetStateDeltaInternal
        {
            static constexpr size_t kBitsPerByte    = 8;
            static constexpr size_t kChunkBytes     = static_cast<size_t>( NetStateDelta::kChunkBytes );
            static constexpr size_t kChunksPerGroup = static_cast<size_t>( NetStateDelta::kChunksPerGroup );

            /** @brief 바이트 @p byteCount 의 조각 수입니다(마지막 조각은 짧을 수 있다). */
            static size_t computeChunkCount( size_t byteCount ) { return ( byteCount + kChunkBytes - 1 ) / kChunkBytes; }
            static size_t computeGroupCount( size_t chunkCount ) { return ( chunkCount + kChunksPerGroup - 1 ) / kChunksPerGroup; }
            /** @brief 조각 @p chunkIndex 의 바이트 수입니다. */
            static size_t getChunkSize( size_t byteCount, size_t chunkIndex ) { return MathUtil::min( kChunkBytes, byteCount - chunkIndex * kChunkBytes ); }

            /**
             * @brief @p oldBytes 가 @p newBytes 로 바뀔 때 길이가 바뀐 자리를 고릅니다. 앞쪽은 그대로, 뒤쪽은 밀어서 견줬을 때 다른 바이트가 가장 적은 자리다. 길이가 같으면 변화량은 0 입니다.
             * @details 바이트의 뜻을 모르므로 짐작이지만, 어느 자리를 골라도 값이 다른 조각은 따로 실려 결과는 같다 — 틀리면 더 실릴 뿐이다.
             */
            static NetStateSplice findSplice( const vector<uint8>& oldBytes, const vector<uint8>& newBytes )
            {
                const size_t commonSize = MathUtil::min( oldBytes.size(), newBytes.size() );
                const size_t oldShift   = oldBytes.size() - commonSize; // 지운 바이트 수
                const size_t newShift   = newBytes.size() - commonSize; // 끼운 바이트 수
                // 자리를 한 칸 뒤로 미루면 그 바이트의 짝이 민 뒤쪽에서 앞쪽으로 바뀐다 — 다른 바이트 수의 차이만 더해 가며 한 번에 훑는다.
                size_t bestOffset = 0;
                int32  bestCost   = 0;
                int32  cost       = 0;
                for ( size_t index = 0; index < commonSize; ++index )
                {
                    cost += oldBytes[index] != newBytes[index] ? 1 : 0;
                    cost -= oldBytes[index + oldShift] != newBytes[index + newShift] ? 1 : 0;
                    if ( cost < bestCost )
                    {
                        bestCost   = cost;
                        bestOffset = index + 1;
                    }
                }
                return NetStateSplice{ static_cast<uint32>( bestOffset ), static_cast<int32>( newShift ) - static_cast<int32>( oldShift ) };
            }

            /**
             * @brief @p buffer 의 조각 가운데 @p isChanged( 조각 번호 ) 가 true 인 것을 @p outBytes 에 묶음마다 마스크와 함께 잇고(`NetStateDelta::_bytes`) 그 묶음을 @p outChangedGroup 에 표시합니다.
             * @return 통째보다 작아지지 않으면 false 입니다.
             */
            template <typename TIsChanged>
            [[nodiscard]] static bool collectChangedChunks( const vector<uint8>& buffer, const TIsChanged& isChanged, DynamicBitset& outChangedGroup, vector<uint8>& outBytes )
            {
                const size_t chunkCount = computeChunkCount( buffer.size() );
                const size_t groupCount = computeGroupCount( chunkCount );
                outChangedGroup         = DynamicBitset{ static_cast<uint32>( groupCount ) };
                outBytes.clear();
                for ( size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex )
                {
                    const size_t maskOffset = outBytes.size();
                    const size_t firstChunk = groupIndex * kChunksPerGroup;
                    const size_t chunkEnd   = MathUtil::min( firstChunk + kChunksPerGroup, chunkCount );
                    uint8        chunkMask  = 0;
                    outBytes.push_back( 0 ); // 마스크의 자리
                    for ( size_t chunkIndex = firstChunk; chunkIndex < chunkEnd; ++chunkIndex )
                    {
                        if ( isChanged( chunkIndex ) == false )
                            continue;
                        chunkMask                 = static_cast<uint8>( chunkMask | ( 1u << ( chunkIndex - firstChunk ) ) );
                        const uint8* const pChunk = buffer.data() + chunkIndex * kChunkBytes;
                        outBytes.insert( outBytes.end(), pChunk, pChunk + getChunkSize( buffer.size(), chunkIndex ) );
                    }
                    if ( chunkMask == 0 )
                    {
                        outBytes.pop_back();
                        continue;
                    }
                    outBytes[maskOffset] = chunkMask;
                    outChangedGroup.set( static_cast<uint32>( groupIndex ) );
                }
                return groupCount + outBytes.size() * kBitsPerByte < buffer.size() * kBitsPerByte;
            }

            /**
             * @brief 기준 바이트 @p inoutBuffer 에 길이 변화를 차례로 입힙니다. 자리 · 수가 크기를 벗어나면 false 입니다.
             * @param receivedByteCount 함께 받은 조각 바이트 수입니다. 끼운 자리의 값은 모두 조각으로 오므로 이보다 더 자란 상태는 깨진 것이다.
             */
            [[nodiscard]] static bool applySplices( const vector<NetStateSplice>& listSplice, size_t receivedByteCount, vector<uint8>& inoutBuffer )
            {
                const size_t maxSize  = static_cast<size_t>( NetStateDelta::getMaxStateBytes() );
                const size_t maxGrown = inoutBuffer.size() + receivedByteCount;
                for ( const NetStateSplice& splice : listSplice )
                {
                    const size_t byteCount = inoutBuffer.size();
                    const size_t offset    = static_cast<size_t>( splice._offset );
                    if ( offset > byteCount || splice._sizeChange == 0 )
                        return false;
                    const auto position = inoutBuffer.begin() + static_cast<ptrdiff_t>( offset );
                    if ( splice._sizeChange > 0 )
                    {
                        const size_t insertCount = static_cast<size_t>( splice._sizeChange );
                        if ( insertCount > maxSize || byteCount > maxSize - insertCount )
                            return false;
                        inoutBuffer.insert( position, insertCount, uint8{ 0 } );
                    }
                    else
                    {
                        const size_t removeCount = static_cast<size_t>( -static_cast<int64>( splice._sizeChange ) );
                        if ( removeCount > byteCount - offset )
                            return false;
                        inoutBuffer.erase( position, position + static_cast<ptrdiff_t>( removeCount ) );
                    }
                }
                return inoutBuffer.size() <= maxGrown;
            }
        };
    } // namespace

    int32 NetStateDelta::getMaxStateBytes()
    {
        return engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().getLimits()._maxObjectStateBytes;
    }

    int32 NetStateDelta::getMaxSplitStateBytes()
    {
        return engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().getLimits()._maxSplitStateBytes;
    }

    bool NetStateDelta::tryApply( vector<uint8>& inoutState ) const
    {
        return NetStateDeltaInternal::applySplices( _listSplice, _bytes.size(), inoutState ) && tryApplyChunks( _changedGroup, _bytes, inoutState );
    }

    bool NetStateDelta::tryCompareChunks( const vector<uint8>& baseline, const vector<uint8>& state, DynamicBitset& outChangedGroup, vector<uint8>& outBytes )
    {
        if ( baseline.size() != state.size() )
            return false;
        const auto isChanged = [&baseline, &state]( size_t chunkIndex )
        {
            const size_t offset = chunkIndex * NetStateDeltaInternal::kChunkBytes;
            return Memory::compare( state.data() + offset, baseline.data() + offset, NetStateDeltaInternal::getChunkSize( state.size(), chunkIndex ) ) != 0;
        };
        return NetStateDeltaInternal::collectChangedChunks( state, isChanged, outChangedGroup, outBytes );
    }

    bool NetStateDelta::tryApplyChunks( const DynamicBitset& changedGroup, const vector<uint8>& bytes, vector<uint8>& inoutState )
    {
        using Internal          = NetStateDeltaInternal;
        const size_t chunkCount = Internal::computeChunkCount( inoutState.size() );
        const size_t groupCount = Internal::computeGroupCount( chunkCount );
        if ( groupCount == 0 || changedGroup.size() != groupCount )
            return false;
        size_t cursor = 0;
        for ( size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            if ( changedGroup.test( static_cast<uint32>( groupIndex ) ) == false )
                continue;
            if ( cursor == bytes.size() )
                return false;
            const uint32 chunkMask       = bytes[cursor++];
            const size_t firstChunk      = groupIndex * Internal::kChunksPerGroup;
            const size_t groupChunkCount = MathUtil::min( Internal::kChunksPerGroup, chunkCount - firstChunk );
            if ( chunkMask == 0 || ( chunkMask >> groupChunkCount ) != 0 )
                return false; // 바뀐 것이 없다는 묶음 · 상태 밖의 조각은 서버가 만들지 않는다
            for ( size_t bitIndex = 0; bitIndex < groupChunkCount; ++bitIndex )
            {
                if ( ( ( chunkMask >> bitIndex ) & 1u ) == 0 )
                    continue;
                const size_t chunkIndex = firstChunk + bitIndex;
                const size_t chunkSize  = Internal::getChunkSize( inoutState.size(), chunkIndex );
                if ( chunkSize > bytes.size() - cursor )
                    return false;
                std::copy_n( bytes.data() + cursor, chunkSize, inoutState.data() + chunkIndex * Internal::kChunkBytes );
                cursor += chunkSize;
            }
        }
        return cursor == bytes.size();
    }

    void NetStateHistory::reset( size_t byteCount, uint64 revision )
    {
        _listChunkRevision.assign( NetStateDeltaInternal::computeChunkCount( byteCount ), revision );
        _listSplice.clear();
        _shapeRevision = revision;
    }

    void NetStateHistory::advance( NetStateHistory& inoutPrevious, const vector<uint8>& oldState, const vector<uint8>& newState, uint64 revision )
    {
        using Internal = NetStateDeltaInternal;
        SW_ASSERT( &inoutPrevious != this );
        SW_ASSERT( inoutPrevious._listChunkRevision.size() == Internal::computeChunkCount( oldState.size() ) );
        _shapeRevision = inoutPrevious._shapeRevision;
        _listSplice.swap( inoutPrevious._listSplice );
        const NetStateSplice splice = Internal::findSplice( oldState, newState );
        if ( splice._sizeChange != 0 )
        {
            if ( _listSplice.size() == static_cast<size_t>( NetStateDelta::kMaxSpliceCount ) )
            {
                _shapeRevision = _listSplice.front()._revision; // 밀려나는 변화보다 옛 기준은 이제 통째로 받는다
                _listSplice.erase( _listSplice.begin() );
            }
            _listSplice.push_back( SpliceRecord{ revision, splice } );
        }
        // 새 조각의 바이트를 지난 판의 자리로 되짚는다. 모두 그대로면 그 바이트들이 마지막으로 바뀐 판을 이어받고, 끼웠거나 값이 다른 바이트가 하나라도 있으면 이번 판이다.
        const vector<uint64>& listOldRevision = inoutPrevious._listChunkRevision;
        const size_t          chunkCount      = Internal::computeChunkCount( newState.size() );
        const ptrdiff_t       sizeChange      = static_cast<ptrdiff_t>( splice._sizeChange );
        const ptrdiff_t       spliceBegin     = static_cast<ptrdiff_t>( splice._offset );
        const ptrdiff_t       insertEnd       = spliceBegin + MathUtil::max( sizeChange, ptrdiff_t{ 0 } );
        _listChunkRevision.resize( chunkCount );
        for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const ptrdiff_t chunkBegin    = static_cast<ptrdiff_t>( chunkIndex * Internal::kChunkBytes );
            const ptrdiff_t chunkEnd      = chunkBegin + static_cast<ptrdiff_t>( Internal::getChunkSize( newState.size(), chunkIndex ) );
            uint64          chunkRevision = 0;
            for ( ptrdiff_t byteIndex = chunkBegin; byteIndex < chunkEnd; ++byteIndex )
            {
                const bool   bInserted = spliceBegin <= byteIndex && byteIndex < insertEnd;
                const size_t oldIndex  = bInserted ? 0 : static_cast<size_t>( byteIndex < spliceBegin ? byteIndex : byteIndex - sizeChange );
                const bool   bSame     = bInserted == false && oldState[oldIndex] == newState[static_cast<size_t>( byteIndex )];
                chunkRevision          = MathUtil::max( chunkRevision, bSame ? listOldRevision[oldIndex / Internal::kChunkBytes] : revision );
            }
            _listChunkRevision[chunkIndex] = chunkRevision;
        }
    }

    bool NetStateHistory::tryFillDelta( const vector<uint8>& state, uint64 baselineRevision, NetStateDelta& outDelta ) const
    {
        const bool bContinues = baselineRevision >= _shapeRevision && _listChunkRevision.size() == NetStateDeltaInternal::computeChunkCount( state.size() );
        if ( bContinues == false )
            return false;
        outDelta._listSplice.clear();
        for ( const SpliceRecord& record : _listSplice )
        {
            if ( record._revision > baselineRevision )
                outDelta._listSplice.push_back( record._splice );
        }
        const auto isChanged = [this, baselineRevision]( size_t chunkIndex )
        { return _listChunkRevision[chunkIndex] > baselineRevision; };
        const bool bSmaller = NetStateDeltaInternal::collectChangedChunks( state, isChanged, outDelta._changedGroup, outDelta._bytes );
        // 묶음 마스크도 메시지를 쓴다 — 상한까지 큰 상태는 마스크만 240 바이트라, 빼고 세면 메시지 하나에 들지 못해 영영 밀린다.
        const size_t maskBytes = ( outDelta._changedGroup.size() + NetStateDeltaInternal::kBitsPerByte - 1 ) / NetStateDeltaInternal::kBitsPerByte;
        return bSmaller && maskBytes + outDelta._bytes.size() <= static_cast<size_t>( NetStateDelta::kMaxInlineBytes );
    }
} // namespace sw
