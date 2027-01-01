#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct NetSnapshotInternal
        {
            /** @brief 조각 @p chunkIndex 의 바이트 수입니다. */
            static size_t getChunkSize( size_t byteCount, size_t chunkIndex )
            {
                return MathUtil::min( NetSnapshot::kDeltaChunkBytes, byteCount - chunkIndex * NetSnapshot::kDeltaChunkBytes );
            }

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
             * @brief 받는 쪽 판이 @p baselineRevision 일 때 그 뒤의 길이 변화와 바뀐 조각만 @p outBody 에 담습니다.
             * @return 조각으로 이을 수 없거나(종류가 바뀌었다 · 길이 변화의 기록이 밀려났다 · 조각 판이 없다) 통째보다 작아지지 않거나 메시지에 바로 싣는 크기를 넘으면 false 입니다.
             */
            [[nodiscard]] static bool fillChunkDelta( const NetObjectState& netObject, uint64 baselineRevision, NetSnapshotChunkBody& outBody )
            {
                const bool bContinues = baselineRevision >= netObject._shapeRevision && netObject._listChunkRevision.size() == NetSnapshot::computeChunkCount( netObject._buffer.size() );
                if ( bContinues == false )
                    return false;
                outBody._netObjectID = netObject._netObjectID;
                for ( const NetObjectState::SpliceRecord& record : netObject._listSplice )
                {
                    if ( record._revision > baselineRevision )
                        outBody._listSplice.push_back( record._splice );
                }
                const auto isChanged = [&netObject, baselineRevision]( size_t chunkIndex )
                { return netObject._listChunkRevision[chunkIndex] > baselineRevision; };
                const bool bSmaller = collectChangedChunks( netObject._buffer, isChanged, outBody._changedGroup, outBody._bytes );
                return bSmaller && outBody._bytes.size() <= static_cast<size_t>( NetSnapshot::kMaxInlineStateBytes );
            }

            /**
             * @brief 소유자 상태를 @p outBody 에 담습니다. 기준(@p pBaseline)의 상태와 크기가 같고 조각이 더 작으면 바뀐 조각만, 아니면 통째입니다.
             * @details 연결마다 상태가 하나라 복제 객체처럼 조각 판을 두지 않고 보낸 바이트와 바로 비교한다.
             */
            static void fillOwnerState( const NetOwnerState& ownerState, const NetSentSnapshot* pBaseline, NetSnapshotBody& outBody )
            {
                outBody._ownerState._inputTick = ownerState._inputTick;
                outBody._ownerState._bPresent  = ownerState._bPresent;
                const vector<uint8>& buffer    = ownerState._buffer;
                if ( pBaseline != nullptr && pBaseline->_ownerBuffer.size() == buffer.size() )
                {
                    const vector<uint8>& baselineBuffer = pBaseline->_ownerBuffer;
                    const auto           isChanged      = [&buffer, &baselineBuffer]( size_t chunkIndex )
                    {
                        const size_t offset = chunkIndex * NetSnapshot::kDeltaChunkBytes;
                        return Memory::compare( buffer.data() + offset, baselineBuffer.data() + offset, getChunkSize( buffer.size(), chunkIndex ) ) != 0;
                    };
                    if ( collectChangedChunks( buffer, isChanged, outBody._ownerChangedGroup, outBody._ownerState._buffer ) )
                        return;
                }
                outBody._ownerChangedGroup.resize( 0 );
                outBody._ownerState._buffer = buffer;
            }

            /**
             * @brief 기준 바이트 @p inoutBuffer 에 길이 변화를 차례로 입힙니다. 자리 · 수가 크기를 벗어나면 false 입니다(받은 수를 믿지 않는다).
             * @param receivedByteCount 함께 받은 조각 바이트 수입니다. 끼운 자리의 값은 모두 조각으로 오므로 이보다 더 자란 상태는 깨진 것이다 — 몇 바이트짜리 메시지로 받는 쪽 메모리를 불리지 못한다.
             */
            [[nodiscard]] static bool applySplices( const vector<NetStateSplice>& listSplice, size_t receivedByteCount, vector<uint8>& inoutBuffer )
            {
                constexpr size_t kMaxSize = static_cast<size_t>( NetSnapshot::kMaxNetObjectBytes );
                const size_t     maxGrown = inoutBuffer.size() + receivedByteCount;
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
                        if ( insertCount > kMaxSize || byteCount > kMaxSize - insertCount )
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

            /** @brief 기준 바이트 @p inoutBuffer 위에 바뀐 조각을 덮습니다. 묶음 수 · 조각 마스크 · 바이트 수가 기준의 크기와 맞지 않으면 false 입니다(받은 수를 믿지 않는다). */
            [[nodiscard]] static bool applyChunkDelta( const DynamicBitset& changedGroup, const vector<uint8>& bytes, vector<uint8>& inoutBuffer )
            {
                const size_t chunkCount = NetSnapshot::computeChunkCount( inoutBuffer.size() );
                const size_t groupCount = computeGroupCount( chunkCount );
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
                    const size_t firstChunk      = groupIndex * kChunksPerGroup;
                    const size_t groupChunkCount = MathUtil::min( kChunksPerGroup, chunkCount - firstChunk );
                    if ( chunkMask == 0 || ( chunkMask >> groupChunkCount ) != 0 )
                        return false; // 바뀐 것이 없다는 묶음 · 상태 밖의 조각은 서버가 만들지 않는다
                    for ( size_t bitIndex = 0; bitIndex < groupChunkCount; ++bitIndex )
                    {
                        if ( ( ( chunkMask >> bitIndex ) & 1u ) == 0 )
                            continue;
                        const size_t chunkIndex = firstChunk + bitIndex;
                        const size_t chunkSize  = getChunkSize( inoutBuffer.size(), chunkIndex );
                        if ( chunkSize > bytes.size() - cursor )
                            return false;
                        std::copy_n( bytes.data() + cursor, chunkSize, inoutBuffer.data() + chunkIndex * NetSnapshot::kDeltaChunkBytes );
                        cursor += chunkSize;
                    }
                }
                return cursor == bytes.size();
            }

            /** @brief 받은 스냅샷의 [0, @p sortedCount) 에서 복제 객체를 찾습니다. 없으면 nullptr 입니다. */
            static NetObjectState* findSorted( vector<NetObjectState>& listNetObject, size_t sortedCount, uint32 netObjectID )
            {
                NetObjectState* const pBegin = listNetObject.data();
                NetObjectState* const pEnd   = pBegin + sortedCount;
                NetObjectState* const pFound = std::lower_bound( pBegin, pEnd, netObjectID, Ascending<&NetObjectState::_netObjectID>{} );
                return pFound != pEnd && pFound->_netObjectID == netObjectID ? pFound : nullptr;
            }

        private:
            static size_t computeGroupCount( size_t chunkCount ) { return ( chunkCount + kChunksPerGroup - 1 ) / kChunksPerGroup; }

            /**
             * @brief @p buffer 의 조각 가운데 @p isChanged( 조각 번호 ) 가 true 인 것을 @p outBytes 에 묶음마다 마스크와 함께 잇고(`NetSnapshotChunkBody::_bytes`) 그 묶음을 @p outChangedGroup 에 표시합니다.
             * @return 통째보다 작아지지 않으면 false 입니다.
             */
            template <typename TIsChanged>
            [[nodiscard]] static bool collectChangedChunks( const vector<uint8>& buffer, const TIsChanged& isChanged, DynamicBitset& outChangedGroup, vector<uint8>& outBytes )
            {
                const size_t chunkCount = NetSnapshot::computeChunkCount( buffer.size() );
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
                        const uint8* const pChunk = buffer.data() + chunkIndex * NetSnapshot::kDeltaChunkBytes;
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

        private:
            static constexpr size_t kBitsPerByte    = 8;
            static constexpr size_t kChunksPerGroup = static_cast<size_t>( NetSnapshotChunkBody::kChunksPerGroup );
        };
    } // namespace

    NetInputBody NetInputBody::make( const NetInputSendWindow& window )
    {
        NetInputBody body;
        body._firstTick = window.getFirstPendingTick();
        NetBodyBudget budget{ NetConnection::kMaxSingleMessageSize };
        budget.reserve( body );
        // 오래된 것부터 — 새 것부터 실으면 못 실은 옛 것이 영구 빈틈이 된다. 하나가 안 들어가면 그 뒤도 싣지 않는다(틱은 이어져야 한다).
        const int32 count = MathUtil::min( window.getPendingCount(), NetInputBody::kMaxInputCount );
        for ( int32 index = 0; index < count; ++index )
        {
            NetInputItemBody item{ window.getEntry( body._firstTick + static_cast<uint32>( index ) )._bytes };
            if ( budget.tryReserve( item ) == false )
                break;
            body._listInput.push_back( std::move( item ) );
        }
        return body;
    }

    void NetInputBody::validateRead( ValidationContext& context ) const
    {
        if ( _listInput.size() > static_cast<size_t>( NetInputReceiveBuffer::kNoWindowEnd - _firstTick ) )
            context.addError( "input bundle runs past the last tick" );
    }

    const NetObjectState* NetSnapshot::findNetObject( uint32 netObjectID ) const
    {
        return VectorUtil::findSortedBy<&NetObjectState::_netObjectID>( _listNetObject, netObjectID );
    }

    void NetSnapshot::sortNetObjects()
    {
        VectorUtil::sort( _listNetObject, Ascending<&NetObjectState::_netObjectID>{} );
    }

    const NetSentSnapshot::ObjectRecord* NetSentSnapshot::findNetObject( uint32 netObjectID ) const
    {
        return VectorUtil::findSortedBy<&ObjectRecord::_netObjectID>( _listNetObject, netObjectID );
    }

    void NetSnapshot::updateChunkRevision( NetObjectState& inoutNetObject, NetObjectState* pPrevious )
    {
        const uint64         revision   = inoutNetObject._revision;
        const vector<uint8>& newBytes   = inoutNetObject._buffer;
        const size_t         chunkCount = computeChunkCount( newBytes.size() );
        if ( pPrevious == nullptr || pPrevious->_typeID != inoutNetObject._typeID )
        {
            inoutNetObject._shapeRevision = revision;
            inoutNetObject._listSplice.clear();
            inoutNetObject._listChunkRevision.assign( chunkCount, revision );
            return;
        }
        inoutNetObject._shapeRevision = pPrevious->_shapeRevision;
        inoutNetObject._listSplice.swap( pPrevious->_listSplice );
        if ( revision == pPrevious->_revision )
        {
            inoutNetObject._listChunkRevision.swap( pPrevious->_listChunkRevision );
            return;
        }
        const vector<uint8>& oldBytes = pPrevious->_buffer;
        const NetStateSplice splice   = NetSnapshotInternal::findSplice( oldBytes, newBytes );
        if ( splice._sizeChange != 0 )
        {
            vector<NetObjectState::SpliceRecord>& listSplice = inoutNetObject._listSplice;
            if ( listSplice.size() == static_cast<size_t>( NetSnapshotChunkBody::kMaxSpliceCount ) )
            {
                inoutNetObject._shapeRevision = listSplice.front()._revision; // 밀려나는 변화보다 옛 기준은 이제 통째로 받는다
                listSplice.erase( listSplice.begin() );
            }
            listSplice.push_back( NetObjectState::SpliceRecord{ revision, splice } );
        }
        // 새 조각의 바이트를 지난 틱의 자리로 되짚는다. 모두 그대로면 그 바이트들이 마지막으로 바뀐 판을 이어받고, 끼웠거나 값이 다른 바이트가 하나라도 있으면 이번 판이다.
        const vector<uint64>& listOldRevision = pPrevious->_listChunkRevision;
        const ptrdiff_t       sizeChange      = static_cast<ptrdiff_t>( splice._sizeChange );
        const ptrdiff_t       spliceBegin     = static_cast<ptrdiff_t>( splice._offset );
        const ptrdiff_t       insertEnd       = spliceBegin + MathUtil::max( sizeChange, ptrdiff_t{ 0 } );
        inoutNetObject._listChunkRevision.resize( chunkCount );
        for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const ptrdiff_t chunkBegin    = static_cast<ptrdiff_t>( chunkIndex * kDeltaChunkBytes );
            const ptrdiff_t chunkEnd      = chunkBegin + static_cast<ptrdiff_t>( NetSnapshotInternal::getChunkSize( newBytes.size(), chunkIndex ) );
            uint64          chunkRevision = 0;
            for ( ptrdiff_t byteIndex = chunkBegin; byteIndex < chunkEnd; ++byteIndex )
            {
                const bool   bInserted = spliceBegin <= byteIndex && byteIndex < insertEnd;
                const size_t oldIndex  = bInserted ? 0 : static_cast<size_t>( byteIndex < spliceBegin ? byteIndex : byteIndex - sizeChange );
                const bool   bSame     = bInserted == false && oldBytes[oldIndex] == newBytes[static_cast<size_t>( byteIndex )];
                chunkRevision          = MathUtil::max( chunkRevision, bSame ? listOldRevision[oldIndex / kDeltaChunkBytes] : revision );
            }
            inoutNetObject._listChunkRevision[chunkIndex] = chunkRevision;
        }
    }

    void NetSnapshot::writeDelta( const DeltaSource& source, const NetSentSnapshot* pBaseline, int32 maxBytes, NetSnapshotBody& outBody, NetSentSnapshot& outWritten,
                                  vector<uint8>& outListCurrent )
    {
        constexpr size_t              kMaxListed   = static_cast<size_t>( NetSnapshotBody::kMaxListedObjects );
        const vector<NetObjectState>& listWorld    = source._listWorld;
        const vector<uint32>&         listRelevant = source._listRelevant;
        outListCurrent.assign( listRelevant.size(), kNetObjectNotSent );
        SW_ASSERT( pBaseline != &outWritten );
        SW_ASSERT( static_cast<int32>( source._ownerState._buffer.size() ) <= kMaxInlineStateBytes ); // `ReplicationServer::setOwnerState` 가 넘는 상태를 거절한다
        outWritten._tick               = source._tick;
        outBody._tick                  = source._tick;
        outBody._bHasBaseline          = pBaseline != nullptr;
        outBody._baselineTick          = pBaseline != nullptr ? pBaseline->_tick : 0u;
        outBody._firstMissingInputTick = source._firstMissingInputTick;
        outBody._largeStateSequence    = source._pLargeState != nullptr ? source._pLargeState->_sequence : 0u; // 예산은 적는 것으로 세고, 옮길 것이 없으면 끝에서 0 으로 내린다
        NetSnapshotInternal::fillOwnerState( source._ownerState, pBaseline, outBody );                         // 복제 객체 예산 순서 밖에서 늘 싣는다
        outWritten._ownerBuffer = source._ownerState._buffer;
        outBody._listRemoved.clear();
        outBody._listFull.clear();
        outBody._listChunk.clear();
        outBody._listFromLargeState.clear();
        NetBodyBudget budget{ maxBytes };
        budget.reserve( outBody );

        // 사라진 복제 객체는 기준에는 있고 받는 쪽이 가질 목록에는 없는 것이다 — 둘 다 id 오름차순이라 나란히 걷는다. 못 실은 나머지는 다음 델타가 다시 고른다.
        // 기록의 시작은 기준에서 지금도 있는 복제 객체와, 사라졌지만 이번에 못 실은 복제 객체이다. 못 실은 복제 객체는 받는 쪽이 아직 가지고 있다.
        // 항목은 16 바이트 값이라 덮어써도 용량만 다시 쓴다(틱마다 할당하지 않는다).
        vector<NetSentSnapshot::ObjectRecord>& listWritten = outWritten._listNetObject;
        listWritten.clear();
        if ( pBaseline != nullptr )
        {
            size_t relevantCursor = 0;
            for ( const NetSentSnapshot::ObjectRecord& old : pBaseline->_listNetObject )
            {
                while ( relevantCursor < listRelevant.size() && listWorld[listRelevant[relevantCursor]]._netObjectID < old._netObjectID )
                {
                    ++relevantCursor;
                }
                const bool bStillRelevant = relevantCursor < listRelevant.size() && listWorld[listRelevant[relevantCursor]]._netObjectID == old._netObjectID;
                const bool bRemovalSent   = bStillRelevant == false && outBody._listRemoved.size() < kMaxListed && budget.tryReserveUint( old._netObjectID );
                if ( bRemovalSent )
                    outBody._listRemoved.push_back( old._netObjectID );
                else
                    listWritten.push_back( old );
            }
        }
        const size_t baselineCount = listWritten.size(); // [0, baselineCount) 는 기준의 순서(id 오름차순)이고 판도 기준의 것이다
        bool         bAppended     = false;
        bool         bUsesLarge    = false; // 큰 상태 묶음에서 옮길 복제 객체가 있다

        // 판이 바뀐 복제 객체는 예산이 넘치면 건너뛰고, 실은 것만 기록에 반영한다. 나머지는 기준 값으로 남는다.
        for ( const int32 orderIndex : source._listOrder )
        {
            const size_t          relevantIndex = static_cast<size_t>( orderIndex );
            const NetObjectState& netObject     = listWorld[listRelevant[relevantIndex]];
            // 붙이면 저장 공간이 옮겨질 수 있으므로 시작 위치는 매번 다시 읽는다. 복제 객체는 순서에 한 번만 나오므로 찾은 항목의 판은 아직 기준의 판이다.
            NetSentSnapshot::ObjectRecord* const pBegin      = listWritten.data();
            NetSentSnapshot::ObjectRecord* const pEnd        = pBegin + baselineCount;
            NetSentSnapshot::ObjectRecord* const pFound      = std::lower_bound( pBegin, pEnd, netObject._netObjectID, Ascending<&NetSentSnapshot::ObjectRecord::_netObjectID>{} );
            const bool                           bInBaseline = pFound != pEnd && pFound->_netObjectID == netObject._netObjectID;
            if ( bInBaseline && pFound->_revision == netObject._revision )
            {
                outListCurrent[relevantIndex] = kNetObjectAlreadyCurrent;
                continue;
            }
            if ( static_cast<int32>( netObject._buffer.size() ) > kMaxNetObjectBytes )
                continue; // 받는 쪽이 읽지 않는 크기이므로 싣지도, 기록에 넣지도 않는다
            // 받는 쪽이 기준 판을 가졌으면 그 뒤에 바뀐 조각만, 아니면(새 복제 객체 · 종류가 바뀜) 통째로 싣는다. 조각이 더 크면 통째다.
            // 둘 다 메시지에 바로 싣는 크기를 넘으면 받는 쪽이 확인한 큰 상태 묶음의 판으로 옮긴다. 그 뒤에 바뀐 것은 이 판을 기준으로 다음 델타가 조각으로 싣는다 —
            // 바뀐 것이 그래도 크면 새 묶음이 이어받으므로, 상태가 틱마다 다 바뀌어도 받는 쪽은 멈추지 않고 왕복 시간만큼 늦은 상태를 본다.
            // 예산에 안 들어가면 건너뛴다 — 뒤에 오는 작은 복제 객체는 들어갈 수 있다.
            uint64               writtenRevision = netObject._revision;
            NetSnapshotChunkBody chunk;
            if ( bInBaseline && NetSnapshotInternal::fillChunkDelta( netObject, pFound->_revision, chunk ) )
            {
                if ( outBody._listChunk.size() == kMaxListed || budget.tryReserve( chunk ) == false )
                    continue;
                outBody._listChunk.push_back( std::move( chunk ) );
            }
            else if ( static_cast<int32>( netObject._buffer.size() ) <= kMaxInlineStateBytes )
            {
                NetSnapshotObjectBody full{ netObject._netObjectID, netObject._typeID.getValue(), netObject._buffer };
                if ( outBody._listFull.size() == kMaxListed || budget.tryReserve( full ) == false )
                    continue;
                outBody._listFull.push_back( std::move( full ) );
            }
            else
            {
                const NetSentSnapshot::ObjectRecord* const pLarge = source._pLargeState != nullptr
                                                                      ? VectorUtil::findSortedBy<&NetSentSnapshot::ObjectRecord::_netObjectID>( source._pLargeState->_listNetObject, netObject._netObjectID )
                                                                      : nullptr;
                if ( pLarge == nullptr )
                {
                    outListCurrent[relevantIndex] = kNetObjectNeedsLargeState;
                    continue;
                }
                bUsesLarge = true;
                if ( outBody._listFromLargeState.size() == kMaxListed || budget.tryReserveUint( netObject._netObjectID ) == false )
                    continue;
                outBody._listFromLargeState.push_back( netObject._netObjectID );
                writtenRevision = pLarge->_revision;
            }
            outListCurrent[relevantIndex] = kNetObjectWritten;
            // 기준에 있던 복제 객체는 그 항목의 판을 바꾸고, 새 복제 객체는 뒤에 붙인 뒤 끝에서 한 번 정렬한다.
            if ( bInBaseline )
            {
                pFound->_revision = writtenRevision;
            }
            else
            {
                listWritten.push_back( NetSentSnapshot::ObjectRecord{ writtenRevision, netObject._netObjectID } );
                bAppended = true;
            }
        }
        if ( bAppended )
            VectorUtil::sort( listWritten, Ascending<&NetSentSnapshot::ObjectRecord::_netObjectID>{} );
        if ( bUsesLarge == false )
            outBody._largeStateSequence = 0;

        // 기록(받는 쪽이 가질 목록)이 관련 복제 객체를 모두 담았는지 알린다 — 둘 다 id 오름차순이라 나란히 걷는다. 받는 쪽은 이 값으로 기준 없는 본문에서 못 실린 것을 지우지 않고 이어 둔다.
        // 받는 쪽이 읽지 않는 크기의 복제 객체는 영영 실리지 않으니 세지 않는다(세면 그것이 관련 있는 동안 이어 둔 것을 거두지 못한다).
        size_t writtenCursor = 0;
        bool   bComplete     = true;
        for ( const uint32 worldIndex : listRelevant )
        {
            const NetObjectState& netObject = listWorld[worldIndex];
            while ( writtenCursor < listWritten.size() && listWritten[writtenCursor]._netObjectID < netObject._netObjectID )
            {
                ++writtenCursor;
            }
            const bool bRecorded   = writtenCursor < listWritten.size() && listWritten[writtenCursor]._netObjectID == netObject._netObjectID;
            const bool bNeverSends = static_cast<int32>( netObject._buffer.size() ) > kMaxNetObjectBytes;
            bComplete              = bComplete && ( bRecorded || bNeverSends );
        }
        outBody._bComplete = bComplete;
    }

    NetSnapshot::ReadResult NetSnapshot::readDelta( const NetSnapshotBody& body, const NetSnapshot* pBaseline, const NetObjectTypeSet& acceptedTypes, NetSnapshot& outSnapshot,
                                                    const NetLargeStateBody* pLargeState )
    {
        SW_ASSERT( pBaseline != &outSnapshot );
        const bool bBaselineMissing = pBaseline == nullptr || pBaseline->_tick != body._baselineTick;
        if ( body._bHasBaseline && bBaselineMissing )
            return ReadResult::BaselineMissing; // 서버가 곧 다른 기준으로 다시 보낸다
        outSnapshot._tick                  = body._tick;
        outSnapshot._ownerState            = body._ownerState;
        outSnapshot._firstMissingInputTick = body._firstMissingInputTick;
        if ( body._ownerChangedGroup.empty() == false )
        {
            if ( body._bHasBaseline == false )
                return ReadResult::Malformed; // 이을 기준이 없다고 말한 본문이 조각을 실었다 — 이어 두려고 넘긴 가장 새 스냅샷에 덮지 않는다
            outSnapshot._ownerState._buffer = pBaseline->_ownerState._buffer;
            if ( NetSnapshotInternal::applyChunkDelta( body._ownerChangedGroup, body._ownerState._buffer, outSnapshot._ownerState._buffer ) == false )
                return ReadResult::Malformed;
        }
        // 기준에서 시작한다. 벡터 복사 대입은 이미 있는 원소에 대입하므로 @p outSnapshot 의 복제 객체 버퍼 용량을 재사용한다.
        // 기준 없는 본문이 다 싣지 못했으면 지난 스냅샷의 복제 객체를 이어 두고 표시한다 — 지우면 못 실린 것이 사라졌다가 뒤 델타에 다시 서고, 그 사이 받는 쪽의 몸이 거둬진다.
        vector<NetObjectState>& listNetObject = outSnapshot._listNetObject;
        const bool              bCarry        = body._bHasBaseline == false && body._bComplete == false && pBaseline != nullptr;
        if ( body._bHasBaseline || bCarry )
            listNetObject = pBaseline->_listNetObject;
        else
            listNetObject.clear();
        if ( bCarry )
        {
            for ( NetObjectState& netObject : listNetObject )
            {
                netObject._bCarried = true;
            }
        }
        if ( body._listRemoved.empty() == false )
        {
            vector<uint32> listRemoved = body._listRemoved;
            VectorUtil::sort( listRemoved );
            VectorUtil::removeIf( listNetObject, [&listRemoved]( const NetObjectState& netObject )
            { return std::binary_search( listRemoved.begin(), listRemoved.end(), netObject._netObjectID ); } );
        }
        // 기준에 있던 복제 객체는 그 항목을 고치고(id 순이므로 이분 탐색), 새 복제 객체는 뒤에 붙인 뒤 끝에서 한 번 정렬한다.
        const size_t baselineCount = listNetObject.size(); // [0, baselineCount) 는 id 오름차순이다
        for ( const NetSnapshotChunkBody& chunk : body._listChunk )
        {
            NetObjectState* const pNetObject = NetSnapshotInternal::findSorted( listNetObject, baselineCount, chunk._netObjectID );
            if ( pNetObject == nullptr )
                return ReadResult::BaselineMissing; // 이을 기준이 없는 조각이다
            const bool bApplied = NetSnapshotInternal::applySplices( chunk._listSplice, chunk._bytes.size(), pNetObject->_buffer ) &&
                                  NetSnapshotInternal::applyChunkDelta( chunk._changedGroup, chunk._bytes, pNetObject->_buffer );
            if ( bApplied == false )
                return ReadResult::Malformed;
        }
        // 통째로 온 상태(스냅샷 본문 · 큰 상태 묶음)를 목록에 놓는다. 타입 번호를 모르면 false 다.
        const auto placeObject = [&listNetObject, &acceptedTypes, baselineCount]( const NetSnapshotObjectBody& full )
        {
            const optional<NetObjectTypeID> typeID = acceptedTypes.tryFromWire( full._typeID );
            if ( typeID.has_value() == false )
            {
                // 서버 · 클라이언트의 표가 어긋난 빌드거나 조작이다
                SW_LOG_ERROR_ID( "NetSnapshot.UnknownNetObjectType", "NetSnapshot: net object %# has type %# that this client does not accept - snapshot rejected", full._netObjectID, full._typeID );
                return false;
            }
            NetObjectState* pNetObject = NetSnapshotInternal::findSorted( listNetObject, baselineCount, full._netObjectID );
            if ( pNetObject == nullptr )
                pNetObject = &listNetObject.emplace_back( NetObjectState{ {}, full._netObjectID, *typeID } );
            pNetObject->_typeID   = *typeID;
            pNetObject->_buffer   = full._state;
            pNetObject->_bCarried = false; // 서버가 다시 실었다
            return true;
        };
        for ( const NetSnapshotObjectBody& full : body._listFull )
        {
            if ( placeObject( full ) == false )
                return ReadResult::Malformed;
        }
        const bool bHoldsLargeState = pLargeState != nullptr && pLargeState->_sequence == body._largeStateSequence;
        for ( const uint32 netObjectID : body._listFromLargeState )
        {
            const NetSnapshotObjectBody* const pFull = bHoldsLargeState ? VectorUtil::findSortedBy<&NetSnapshotObjectBody::_netObjectID>( pLargeState->_listNetObject, netObjectID ) : nullptr;
            if ( pFull == nullptr )
                return ReadResult::BaselineMissing; // 새 묶음이 먼저 닿은 뒤 늦게 온 스냅샷이다
            if ( placeObject( *pFull ) == false )
                return ReadResult::Malformed;
        }
        // 서버가 가져야 할 것을 다 실었다 — 아직 이어 둔 채인 것은 서버가 더는 보내지 않는 복제 객체다(기록에 없어 사라짐으로도 오지 않는다).
        const auto isCarried = []( const NetObjectState& netObject )
        { return netObject._bCarried; };
        if ( body._bComplete )
            VectorUtil::removeIf( listNetObject, isCarried );
        outSnapshot.sortNetObjects();
        // 한 메시지가 새 복제 객체 하나를 두 번 실으면 같은 id 가 둘 남아 이분 탐색이 어느 쪽인지 모른 채 고른다. 서버는 그런 메시지를 만들지 않는다.
        const bool bDuplicated = std::adjacent_find( listNetObject.begin(), listNetObject.end(), []( const NetObjectState& lhs, const NetObjectState& rhs )
        { return lhs._netObjectID == rhs._netObjectID; } ) != listNetObject.end();
        return bDuplicated ? ReadResult::Malformed : ReadResult::Ok;
    }
} // namespace sw
