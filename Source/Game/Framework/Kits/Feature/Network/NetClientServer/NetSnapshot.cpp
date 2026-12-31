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
             * @brief 받는 쪽 판이 @p baselineRevision 일 때 바뀐 조각만 @p outBody 에 담습니다.
             * @return 조각으로 이을 수 없거나(모양이 바뀌었다 · 조각 판이 없다) 통째보다 작아지지 않으면 false 입니다.
             */
            [[nodiscard]] static bool fillChunkDelta( const NetObjectState& netObject, uint64 baselineRevision, NetSnapshotChunkBody& outBody )
            {
                const bool bSameShape = baselineRevision >= netObject._shapeRevision && netObject._listChunkRevision.size() == NetSnapshot::computeChunkCount( netObject._buffer.size() );
                if ( bSameShape == false )
                    return false;
                outBody._netObjectID = netObject._netObjectID;
                const auto isChanged = [&netObject, baselineRevision]( size_t chunkIndex )
                { return netObject._listChunkRevision[chunkIndex] > baselineRevision; };
                return collectChangedChunks( netObject._buffer, isChanged, outBody._changedChunk, outBody._bytes );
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
                    if ( collectChangedChunks( buffer, isChanged, outBody._ownerChangedChunk, outBody._ownerState._buffer ) )
                        return;
                }
                outBody._ownerChangedChunk.resize( 0 );
                outBody._ownerState._buffer = buffer;
            }

            /** @brief 기준 바이트 @p inoutBuffer 위에 바뀐 조각을 덮습니다. 조각 수와 바이트 수가 기준의 크기와 맞지 않으면 false 입니다(받은 수를 믿지 않는다). */
            [[nodiscard]] static bool applyChunkDelta( const DynamicBitset& changedChunk, const vector<uint8>& bytes, vector<uint8>& inoutBuffer )
            {
                const size_t chunkCount = NetSnapshot::computeChunkCount( inoutBuffer.size() );
                if ( chunkCount == 0 || changedChunk.size() != chunkCount )
                    return false;
                size_t cursor = 0;
                for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
                {
                    if ( changedChunk.test( static_cast<uint32>( chunkIndex ) ) == false )
                        continue;
                    const size_t chunkSize = getChunkSize( inoutBuffer.size(), chunkIndex );
                    if ( chunkSize > bytes.size() - cursor )
                        return false;
                    std::copy_n( bytes.data() + cursor, chunkSize, inoutBuffer.data() + chunkIndex * NetSnapshot::kDeltaChunkBytes );
                    cursor += chunkSize;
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
            /** @brief @p buffer 의 조각 가운데 @p isChanged( 조각 번호 ) 가 true 인 것을 @p outBytes 에 잇고 @p outChangedChunk 에 표시합니다. 통째보다 작아지지 않으면 false 입니다. */
            template <typename TIsChanged>
            [[nodiscard]] static bool collectChangedChunks( const vector<uint8>& buffer, const TIsChanged& isChanged, DynamicBitset& outChangedChunk, vector<uint8>& outBytes )
            {
                const size_t chunkCount = NetSnapshot::computeChunkCount( buffer.size() );
                outChangedChunk         = DynamicBitset{ static_cast<uint32>( chunkCount ) };
                outBytes.clear();
                for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
                {
                    if ( isChanged( chunkIndex ) == false )
                        continue;
                    outChangedChunk.set( static_cast<uint32>( chunkIndex ) );
                    const uint8* const pChunk = buffer.data() + chunkIndex * NetSnapshot::kDeltaChunkBytes;
                    outBytes.insert( outBytes.end(), pChunk, pChunk + getChunkSize( buffer.size(), chunkIndex ) );
                }
                return chunkCount + outBytes.size() * kBitsPerByte < buffer.size() * kBitsPerByte;
            }

        private:
            static constexpr size_t kBitsPerByte = 8;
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
        const size_t byteCount  = inoutNetObject._buffer.size();
        const size_t chunkCount = computeChunkCount( byteCount );
        const bool   bSameShape = pPrevious != nullptr && pPrevious->_typeID == inoutNetObject._typeID && pPrevious->_buffer.size() == byteCount &&
                                  pPrevious->_listChunkRevision.size() == chunkCount;
        if ( bSameShape == false )
        {
            inoutNetObject._shapeRevision = inoutNetObject._revision;
            inoutNetObject._listChunkRevision.assign( chunkCount, inoutNetObject._revision );
            return;
        }
        inoutNetObject._shapeRevision = pPrevious->_shapeRevision;
        inoutNetObject._listChunkRevision.swap( pPrevious->_listChunkRevision );
        if ( inoutNetObject._revision == pPrevious->_revision )
            return;
        for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const size_t offset = chunkIndex * kDeltaChunkBytes;
            if ( Memory::compare( inoutNetObject._buffer.data() + offset, pPrevious->_buffer.data() + offset, NetSnapshotInternal::getChunkSize( byteCount, chunkIndex ) ) != 0 )
                inoutNetObject._listChunkRevision[chunkIndex] = inoutNetObject._revision;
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
        SW_ASSERT( static_cast<int32>( source._ownerState._buffer.size() ) <= kMaxNetObjectBytes ); // `ReplicationServer::setOwnerState` 가 넘는 상태를 거절한다
        outWritten._tick               = source._tick;
        outBody._tick                  = source._tick;
        outBody._bHasBaseline          = pBaseline != nullptr;
        outBody._baselineTick          = pBaseline != nullptr ? pBaseline->_tick : 0u;
        outBody._firstMissingInputTick = source._firstMissingInputTick;
        NetSnapshotInternal::fillOwnerState( source._ownerState, pBaseline, outBody ); // 복제 객체 예산 순서 밖에서 늘 싣는다
        outWritten._ownerBuffer = source._ownerState._buffer;
        outBody._listRemoved.clear();
        outBody._listFull.clear();
        outBody._listChunk.clear();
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
            // 받는 쪽이 기준 판을 가졌으면 그 뒤에 바뀐 조각만, 아니면(새 복제 객체 · 모양이 바뀜) 통째로 싣는다. 조각이 더 크면 통째다.
            // 예산에 안 들어가면 건너뛴다 — 뒤에 오는 작은 복제 객체는 들어갈 수 있다.
            NetSnapshotChunkBody chunk;
            if ( bInBaseline && NetSnapshotInternal::fillChunkDelta( netObject, pFound->_revision, chunk ) )
            {
                if ( outBody._listChunk.size() == kMaxListed || budget.tryReserve( chunk ) == false )
                    continue;
                outBody._listChunk.push_back( std::move( chunk ) );
            }
            else
            {
                NetSnapshotObjectBody full{ netObject._netObjectID, netObject._typeID.getValue(), netObject._buffer };
                if ( outBody._listFull.size() == kMaxListed || budget.tryReserve( full ) == false )
                    continue;
                outBody._listFull.push_back( std::move( full ) );
            }
            outListCurrent[relevantIndex] = kNetObjectWritten;
            // 기준에 있던 복제 객체는 그 항목의 판을 바꾸고, 새 복제 객체는 뒤에 붙인 뒤 끝에서 한 번 정렬한다.
            if ( bInBaseline )
            {
                pFound->_revision = netObject._revision;
            }
            else
            {
                listWritten.push_back( NetSentSnapshot::ObjectRecord{ netObject._revision, netObject._netObjectID } );
                bAppended = true;
            }
        }
        if ( bAppended )
            VectorUtil::sort( listWritten, Ascending<&NetSentSnapshot::ObjectRecord::_netObjectID>{} );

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

    NetSnapshot::ReadResult NetSnapshot::readDelta( const NetSnapshotBody& body, const NetSnapshot* pBaseline, const NetObjectTypeSet& acceptedTypes, NetSnapshot& outSnapshot )
    {
        SW_ASSERT( pBaseline != &outSnapshot );
        const bool bBaselineMissing = pBaseline == nullptr || pBaseline->_tick != body._baselineTick;
        if ( body._bHasBaseline && bBaselineMissing )
            return ReadResult::BaselineMissing; // 서버가 곧 다른 기준으로 다시 보낸다
        outSnapshot._tick                  = body._tick;
        outSnapshot._ownerState            = body._ownerState;
        outSnapshot._firstMissingInputTick = body._firstMissingInputTick;
        if ( body._ownerChangedChunk.empty() == false )
        {
            if ( body._bHasBaseline == false )
                return ReadResult::Malformed; // 이을 기준이 없다고 말한 본문이 조각을 실었다 — 이어 두려고 넘긴 가장 새 스냅샷에 덮지 않는다
            outSnapshot._ownerState._buffer = pBaseline->_ownerState._buffer;
            if ( NetSnapshotInternal::applyChunkDelta( body._ownerChangedChunk, body._ownerState._buffer, outSnapshot._ownerState._buffer ) == false )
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
            if ( NetSnapshotInternal::applyChunkDelta( chunk._changedChunk, chunk._bytes, pNetObject->_buffer ) == false )
                return ReadResult::Malformed;
        }
        for ( const NetSnapshotObjectBody& full : body._listFull )
        {
            const optional<NetObjectTypeID> typeID = acceptedTypes.tryFromWire( full._typeID );
            if ( typeID.has_value() == false )
            {
                // 서버 · 클라이언트의 표가 어긋난 빌드거나 조작이다
                SW_LOG_ERROR_ID( "NetSnapshot.UnknownNetObjectType", "NetSnapshot: net object %# has type %# that this client does not accept - snapshot rejected", full._netObjectID, full._typeID );
                return ReadResult::Malformed;
            }
            NetObjectState* pNetObject = NetSnapshotInternal::findSorted( listNetObject, baselineCount, full._netObjectID );
            if ( pNetObject == nullptr )
                pNetObject = &listNetObject.emplace_back( NetObjectState{ {}, full._netObjectID, *typeID } );
            pNetObject->_typeID   = *typeID;
            pNetObject->_buffer   = full._state;
            pNetObject->_bCarried = false; // 서버가 다시 실었다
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
