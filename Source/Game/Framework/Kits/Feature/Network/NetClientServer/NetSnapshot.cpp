#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"

#include "Foundation/Network/Message/NetSendBudget.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct NetSnapshotInternal
        {
            /** @brief id 오름차순 목록에서 @p netObjectID 를 찾는 `lower_bound` 비교자입니다. */
            static bool isNetObjectBefore( const NetObjectState& netObject, uint32 netObjectID ) { return netObject._netObjectID < netObjectID; }
            static bool isSentNetObjectBefore( const NetSentObject& netObject, uint32 netObjectID ) { return netObject._netObjectID < netObjectID; }

            /**
             * @brief 사라진 복제 객체 id 를 예산이 허락하는 만큼 앞에서부터 씁니다. 개수 필드는 가장 큰 값으로 잡습니다.
             * @return 실은 개수입니다. 나머지는 다음 델타가 다시 고릅니다.
             */
            static size_t writeRemovals( BitWriter& writer, NetSendBudget& budget, const vector<uint32>& listRemoved )
            {
                budget.reserveBits( BitMath::computeVarUintBits( listRemoved.size() ) );
                size_t removedCount = 0;
                while ( removedCount < listRemoved.size() && budget.tryReserveBits( BitMath::computeVarUintBits( listRemoved[removedCount] ) ) )
                {
                    ++removedCount;
                }
                writer.writeVarUint( removedCount );
                for ( size_t index = 0; index < removedCount; ++index )
                {
                    writer.writeVarUint( listRemoved[index] );
                }
                return removedCount;
            }

            /** @brief 조각 @p chunkIndex 의 바이트 수입니다. */
            static size_t getChunkSize( size_t byteCount, size_t chunkIndex )
            {
                return MathUtil::min( NetSnapshot::kDeltaChunkBytes, byteCount - chunkIndex * NetSnapshot::kDeltaChunkBytes );
            }

            /** @brief 받는 쪽 판이 @p baselineRevision 일 때 조각 델타의 비트 수입니다(마스크 + 바뀐 조각). 조각으로 이을 수 없으면(모양이 바뀌었다 · 조각 판이 없다) 비어 있습니다. */
            static optional<int32> computeChunkDeltaBits( const NetObjectState& netObject, uint64 baselineRevision )
            {
                const size_t chunkCount = NetSnapshot::computeChunkCount( netObject._buffer.size() );
                const bool   bSameShape = baselineRevision >= netObject._shapeRevision && netObject._listChunkRevision.size() == chunkCount;
                if ( bSameShape == false || chunkCount == 0 )
                    return nullopt;
                size_t bits = chunkCount;
                for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
                {
                    if ( netObject._listChunkRevision[chunkIndex] > baselineRevision )
                        bits += getChunkSize( netObject._buffer.size(), chunkIndex ) * kBitsPerByte;
                }
                return static_cast<int32>( bits );
            }

            static void writeChunkDelta( BitWriter& writer, const NetObjectState& netObject, uint64 baselineRevision )
            {
                const size_t chunkCount = netObject._listChunkRevision.size();
                for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
                {
                    writer.writeBool( netObject._listChunkRevision[chunkIndex] > baselineRevision );
                }
                for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
                {
                    if ( netObject._listChunkRevision[chunkIndex] > baselineRevision )
                        writer.writeBytes( netObject._buffer.data() + chunkIndex * NetSnapshot::kDeltaChunkBytes, static_cast<int32>( getChunkSize( netObject._buffer.size(), chunkIndex ) ) );
                }
            }

            /** @brief 기준 바이트 @p inoutBuffer 위에 바뀐 조각을 덮습니다. 조각 수는 기준의 바이트 수가 정한다(받은 수를 믿지 않는다). */
            [[nodiscard]] static bool readChunkDelta( BitReader& reader, vector<uint8>& inoutBuffer )
            {
                const size_t chunkCount = NetSnapshot::computeChunkCount( inoutBuffer.size() );
                if ( chunkCount == 0 )
                    return false; // 빈 상태는 조각으로 바뀔 것이 없다 — 깨진 데이터다
                uint64 arrMask[kMaskWordCount]{};
                for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
                {
                    if ( reader.readBool() )
                        arrMask[chunkIndex / kBitsPerMaskWord] |= uint64{ 1 } << ( chunkIndex % kBitsPerMaskWord );
                }
                for ( size_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
                {
                    if ( ( arrMask[chunkIndex / kBitsPerMaskWord] & ( uint64{ 1 } << ( chunkIndex % kBitsPerMaskWord ) ) ) == 0 )
                        continue;
                    if ( reader.readBytes( inoutBuffer.data() + chunkIndex * NetSnapshot::kDeltaChunkBytes, static_cast<int32>( getChunkSize( inoutBuffer.size(), chunkIndex ) ) ) == false )
                        return false;
                }
                return reader.hasFailed() == false;
            }

        private:
            static constexpr size_t kBitsPerByte     = 8;
            static constexpr size_t kBitsPerMaskWord = sizeof( uint64 ) * kBitsPerByte;
            /// 상태 바이트 상한(`kMaxNetObjectBytes`)의 조각을 모두 담는다 — 복원본에는 상한을 넘는 복제 객체가 없다(`readBlob` 이 막는다).
            static constexpr size_t kMaskWordCount = ( NetSnapshot::kMaxNetObjectBytes / NetSnapshot::kDeltaChunkBytes + kBitsPerMaskWord ) / kBitsPerMaskWord;
        };
    } // namespace
} // namespace sw

namespace sw
{
    const NetObjectState* NetSnapshot::findNetObject( uint32 netObjectID ) const
    {
        const auto netObjectIter = std::lower_bound( _listNetObject.begin(), _listNetObject.end(), netObjectID, &NetSnapshotInternal::isNetObjectBefore );
        return netObjectIter != _listNetObject.end() && netObjectIter->_netObjectID == netObjectID ? &*netObjectIter : nullptr;
    }

    void NetSnapshot::sortNetObjects()
    {
        VectorUtil::sort( _listNetObject, Ascending<&NetObjectState::_netObjectID>{} );
    }

    const NetSentObject* NetSentSnapshot::findNetObject( uint32 netObjectID ) const
    {
        const auto netObjectIter = std::lower_bound( _listNetObject.begin(), _listNetObject.end(), netObjectID, &NetSnapshotInternal::isSentNetObjectBefore );
        return netObjectIter != _listNetObject.end() && netObjectIter->_netObjectID == netObjectID ? &*netObjectIter : nullptr;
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

    void NetSnapshot::writeDelta( BitWriter& writer, const NetDeltaSource& source, const NetSentSnapshot* pBaseline, int32 maxBytes, NetSentSnapshot& outWritten,
                                  vector<uint8>& outListCurrent )
    {
        const vector<NetObjectState>& listWorld    = source._listWorld;
        const vector<uint32>&         listRelevant = source._listRelevant;
        const NetOwnerState&          ownerState   = source._ownerState;
        outListCurrent.assign( listRelevant.size(), kNetObjectNotSent );
        SW_ASSERT( pBaseline != &outWritten );
        SW_ASSERT( static_cast<int32>( ownerState._buffer.size() ) <= kMaxNetObjectBytes ); // `ReplicationServer::setOwnerState` 가 넘는 상태를 거절한다
        outWritten._tick = source._tick;
        writer.writeVarUint( source._tick );
        writer.writeVarUint( pBaseline != nullptr ? pBaseline->_tick + 1u : 0u ); // 0이면 기준이 없다
        // 소유자 상태는 복제 객체 예산 순서 밖에서 늘 통째로 싣는다. 아래 예산이 이미 쓴 비트로 함께 센다.
        writer.writeBool( ownerState._bPresent == SW_TRUE );
        if ( ownerState._bPresent == SW_TRUE )
        {
            writer.writeVarUint( ownerState._inputTick );
            writer.writeBlob( ownerState._buffer.data(), static_cast<int32>( ownerState._buffer.size() ) );
        }
        writer.writeVarUint( source._firstMissingInputTick );
        // 예산은 메시지 전체에 적용한다. 앞서 쓴 종류 바이트와 헤더, 끝 표시 1비트를 먼저 센다.
        NetSendBudget budget( maxBytes );
        budget.reserveBits( writer.getBitCount() + 1 );

        // 사라진 복제 객체는 기준에는 있고 받는 쪽이 가질 목록에는 없는 것이다 — 둘 다 id 오름차순이라 나란히 걷는다.
        // 개수 필드는 가장 큰 값으로 잡고 들어가는 만큼만 싣는다. 나머지는 다음 델타가 다시 고른다.
        vector<uint32> listRemoved; // 사라진 복제 객체가 있는 틱에만 할당한다
        if ( pBaseline != nullptr )
        {
            size_t relevantCursor = 0;
            for ( const NetSentObject& old : pBaseline->_listNetObject )
            {
                while ( relevantCursor < listRelevant.size() && listWorld[listRelevant[relevantCursor]]._netObjectID < old._netObjectID )
                {
                    ++relevantCursor;
                }
                const bool bStillRelevant = relevantCursor < listRelevant.size() && listWorld[listRelevant[relevantCursor]]._netObjectID == old._netObjectID;
                if ( bStillRelevant == false )
                    listRemoved.push_back( old._netObjectID );
            }
        }
        const size_t removedCount = NetSnapshotInternal::writeRemovals( writer, budget, listRemoved );

        // 기록의 시작은 기준에서 지금도 있는 복제 객체와, 사라졌지만 이번에 못 실은 복제 객체이다. 못 실은 복제 객체는 받는 쪽이 아직 가지고 있다.
        // 항목은 16 바이트 값이라 덮어써도 용량만 다시 쓴다(틱마다 할당하지 않는다).
        vector<NetSentObject>& listWritten = outWritten._listNetObject;
        listWritten.clear();
        if ( pBaseline != nullptr )
        {
            for ( const NetSentObject& old : pBaseline->_listNetObject )
            {
                const bool bRemovalSent = std::binary_search( listRemoved.begin(), listRemoved.begin() + static_cast<ptrdiff_t>( removedCount ), old._netObjectID );
                if ( bRemovalSent == false )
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
            NetSentObject* const pBegin      = listWritten.data();
            NetSentObject* const pEnd        = pBegin + baselineCount;
            NetSentObject* const pFound      = std::lower_bound( pBegin, pEnd, netObject._netObjectID, &NetSnapshotInternal::isSentNetObjectBefore );
            const bool           bInBaseline = pFound != pEnd && pFound->_netObjectID == netObject._netObjectID;
            if ( bInBaseline && pFound->_revision == netObject._revision )
            {
                outListCurrent[relevantIndex] = kNetObjectAlreadyCurrent;
                continue;
            }
            const int32 size = static_cast<int32>( netObject._buffer.size() );
            if ( size > kMaxNetObjectBytes )
                continue; // 받는 쪽이 읽지 않는 크기이므로 싣지도, 기록에 넣지도 않는다
            // 받는 쪽이 기준 판을 가졌으면 그 뒤에 바뀐 조각만, 아니면(새 복제 객체 · 모양이 바뀜) 통째로 싣는다. 조각이 더 크면 통째다.
            const uint32          wireTypeID    = netObject._typeID.getValue(); // 와이어에 쓰는 자리 — 받는 쪽은 `readDelta` 의 모음으로만 되돌린다
            const int32           fullBits      = BitMath::computeVarUintBits( wireTypeID ) + BitMath::computeBlobBits( size );
            const optional<int32> chunkBits     = bInBaseline ? NetSnapshotInternal::computeChunkDeltaBits( netObject, pFound->_revision ) : optional<int32>{};
            const bool            bChunks       = chunkBits.has_value() && *chunkBits < fullBits;
            const int32           netObjectBits = 1 + BitMath::computeVarUintBits( netObject._netObjectID ) + 1 + ( bChunks ? *chunkBits : fullBits );
            if ( budget.tryReserveBits( netObjectBits ) == false )
                continue; // 뒤에 오는 작은 복제 객체는 들어갈 수 있다
            writer.writeBool( true );
            writer.writeVarUint( netObject._netObjectID );
            writer.writeBool( bChunks );
            if ( bChunks )
            {
                NetSnapshotInternal::writeChunkDelta( writer, netObject, pFound->_revision );
            }
            else
            {
                writer.writeVarUint( wireTypeID );
                writer.writeBlob( netObject._buffer.data(), size );
            }
            outListCurrent[relevantIndex] = kNetObjectWritten;
            // 기준에 있던 복제 객체는 그 항목의 판을 바꾸고, 새 복제 객체는 뒤에 붙인 뒤 끝에서 한 번 정렬한다.
            if ( bInBaseline )
            {
                pFound->_revision = netObject._revision;
            }
            else
            {
                listWritten.push_back( NetSentObject{ netObject._revision, netObject._netObjectID } );
                bAppended = true;
            }
        }
        writer.writeBool( false );
        if ( bAppended )
            VectorUtil::sort( listWritten, Ascending<&NetSentObject::_netObjectID>{} );
    }

    NetSnapshot::ReadResult NetSnapshot::readDelta( BitReader& reader, const NetSnapshot* pBaseline, const NetObjectTypeSet& acceptedTypes, NetSnapshot& outSnapshot )
    {
        SW_ASSERT( pBaseline != &outSnapshot );
        // 넘침 없이 멈춘 자리는 이을 기준이 없는 경우뿐이다. 잘림 · 상한은 `BitReader` 가 넘침으로 표시한다.
        const auto fail = [&reader]()
        { return reader.hasFailed() ? ReadResult::Malformed : ReadResult::BaselineMissing; };
        outSnapshot._tick           = reader.readVarUint<uint32>();
        const uint32   baselineCode = reader.readVarUint<uint32>();
        NetOwnerState& ownerState   = outSnapshot._ownerState;
        ownerState._bPresent        = reader.readBool() ? SW_TRUE : SW_FALSE;
        if ( ownerState._bPresent == SW_TRUE )
        {
            ownerState._inputTick = reader.readVarUint<uint32>();
            if ( reader.readBlob( ownerState._buffer, kMaxNetObjectBytes ) == false )
                return ReadResult::Malformed;
        }
        else
        {
            ownerState._inputTick = 0;
            ownerState._buffer.clear();
        }
        outSnapshot._firstMissingInputTick = reader.readVarUint<uint32>();
        const bool bBaselineMissing        = pBaseline == nullptr || pBaseline->_tick != baselineCode - 1u;
        if ( baselineCode != 0 && bBaselineMissing )
            return fail(); // 기준이 없으므로 서버가 곧 다른 기준으로 다시 보낸다
        // 기준에서 시작한다. 벡터 복사 대입은 이미 있는 원소에 대입하므로 @p outSnapshot 의 복제 객체 버퍼 용량을 재사용한다.
        if ( baselineCode != 0 )
            outSnapshot._listNetObject = pBaseline->_listNetObject;
        else
            outSnapshot._listNetObject.clear();
        const uint64 removedCount = reader.readVarUint();
        if ( reader.hasFailed() || removedCount > 65535 )
            return ReadResult::Malformed;
        // 사라진 id 를 모아 한 번에 지운다. 찾을 때는 이분 탐색을 쓴다.
        if ( removedCount > 0 )
        {
            vector<uint32> listRemoved( static_cast<size_t>( removedCount ) );
            for ( uint32& netObjectID : listRemoved )
            {
                netObjectID = reader.readVarUint<uint32>();
            }
            if ( reader.hasFailed() )
                return ReadResult::Malformed;
            VectorUtil::sort( listRemoved );
            VectorUtil::removeIf( outSnapshot._listNetObject, [&listRemoved]( const NetObjectState& netObject )
            { return std::binary_search( listRemoved.begin(), listRemoved.end(), netObject._netObjectID ); } );
        }
        // 기준에 있던 복제 객체는 그 항목의 버퍼에 바로 읽고(id 순이므로 이분 탐색), 새 복제 객체는 뒤에 붙인 뒤 끝에서 한 번 정렬한다.
        const size_t baselineCount = outSnapshot._listNetObject.size(); // [0, baselineCount) 는 id 오름차순이다
        while ( reader.readBool() )
        {
            const uint32          netObjectID = reader.readVarUint<uint32>();
            const bool            bChunks     = reader.readBool();
            NetObjectState* const pBegin      = outSnapshot._listNetObject.data();
            NetObjectState* const pEnd        = pBegin + baselineCount;
            NetObjectState*       pNetObject  = std::lower_bound( pBegin, pEnd, netObjectID, &NetSnapshotInternal::isNetObjectBefore );
            const bool            bInBaseline = pNetObject != pEnd && pNetObject->_netObjectID == netObjectID;
            if ( bChunks )
            {
                if ( bInBaseline == false || NetSnapshotInternal::readChunkDelta( reader, pNetObject->_buffer ) == false )
                    return fail(); // 이을 기준이 없는 조각은 깨진 데이터다
                continue;
            }
            const uint32 wireTypeID = reader.readVarUint<uint32>();
            if ( reader.hasFailed() )
                return ReadResult::Malformed;
            const optional<NetObjectTypeID> typeID = acceptedTypes.tryFromWire( wireTypeID );
            if ( typeID.has_value() == false )
            {
                // 서버 · 클라이언트의 표가 어긋난 빌드거나 조작이다
                SW_LOG_ERROR_ID( "NetSnapshot.UnknownNetObjectType", "NetSnapshot: net object %# has type %# that this client does not accept - snapshot rejected", netObjectID, wireTypeID );
                return ReadResult::Malformed;
            }
            if ( bInBaseline )
                pNetObject->_typeID = *typeID;
            else
                pNetObject = &outSnapshot._listNetObject.emplace_back( NetObjectState{ {}, netObjectID, *typeID } );
            if ( reader.readBlob( pNetObject->_buffer, kMaxNetObjectBytes ) == false )
                return ReadResult::Malformed;
        }
        if ( reader.hasFailed() )
            return ReadResult::Malformed;
        outSnapshot.sortNetObjects();
        return ReadResult::Ok;
    }
} // namespace sw
