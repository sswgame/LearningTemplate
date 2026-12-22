#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"

namespace sw
{
    void ServiceStoreJob::execute( IServiceStoreConnection& connection, ServiceStoreCommitStats& inoutStats )
    {
        ServiceReadSetConnection readSet( connection, &inoutStats );
        run( readSet );
    }

    ServiceTransaction::ServiceTransaction()
        : _listWrite{}
    {
    }

    void ServiceTransaction::put( const ServiceIndexTable& table, string_view key, uint64 expectedVersion )
    {
        putBytes( table.getName(), key, SecretBytes{}, expectedVersion );
    }

    void ServiceTransaction::put( const ServiceLinkTable& table, string_view key, uint64 linkedID, uint64 expectedVersion )
    {
        SecretBytes bytes;
        if ( table.encode( key, linkedID, bytes ) == false )
            _bMalformed = SW_TRUE;
        putBytes( table.getName(), key, std::move( bytes ), expectedVersion );
    }

    void ServiceTransaction::put( const ServiceOpaqueTable& table, string_view key, SecretBytes bytes, uint64 expectedVersion )
    {
        putBytes( table.getName(), key, std::move( bytes ), expectedVersion );
    }

    void ServiceTransaction::putBytes( const hashed_string& table, string_view key, SecretBytes bytes, uint64 expectedVersion )
    {
        ServiceWrite& write    = _listWrite.emplace_back();
        write._bytes           = std::move( bytes );
        write._key             = string{ key };
        write._table           = table;
        write._expectedVersion = expectedVersion;
        write._kind            = ServiceWrite::Kind::Put;
    }

    void ServiceTransaction::erase( const hashed_string& table, string_view key, uint64 expectedVersion )
    {
        ServiceWrite& write    = _listWrite.emplace_back();
        write._key             = string{ key };
        write._table           = table;
        write._expectedVersion = expectedVersion;
        write._kind            = ServiceWrite::Kind::Erase;
    }

    void ServiceTransaction::requireVersion( const hashed_string& table, string_view key, uint64 expectedVersion )
    {
        ServiceWrite& write    = _listWrite.emplace_back();
        write._key             = string{ key };
        write._table           = table;
        write._expectedVersion = expectedVersion;
        write._kind            = ServiceWrite::Kind::Require;
    }

    void ServiceTransaction::requireRange( const hashed_string& table, const ServiceListQuery& query, uint64 digest )
    {
        ServiceWrite& write     = _listWrite.emplace_back();
        write._key              = string{ query._keyPrefix };
        write._table            = table;
        write._range._cursorKey = string{ query._cursorKey };
        write._range._digest    = digest;
        write._range._maxCount  = query._maxCount;
        write._range._order     = query._order;
        write._kind             = ServiceWrite::Kind::RequireRange;
    }

    bool ServiceTransaction::isWellFormed() const
    {
        const int32 conditionCount = ContainerUtil::countIf( _listWrite, []( const ServiceWrite& write )
        { return write._kind == ServiceWrite::Kind::Require || write._kind == ServiceWrite::Kind::RequireRange; } );
        const int32 writeCount     = static_cast<int32>( _listWrite.size() ) - conditionCount;
        const bool  bHasWrites     = _bMalformed != SW_TRUE && _listWrite.empty() == false;
        const bool  bCountsInLimit = writeCount <= kMaxWriteCount && conditionCount <= kMaxConditionCount;
        if ( bHasWrites == false || bCountsInLimit == false )
            return false;
        for ( size_t writeIndex = 0; writeIndex < _listWrite.size(); ++writeIndex )
        {
            const ServiceWrite& write = _listWrite[writeIndex];
            if ( write._kind == ServiceWrite::Kind::RequireRange )
            {
                // 읽기 입구(`listRecords`)와 같은 판정이다 — 읽을 수 없는 질의를 조건으로 걸 수 없다
                const ServiceListQuery query{ write._key, write._range._cursorKey, write._range._maxCount, write._range._order };
                if ( write._table.empty() || query.isWellFormed() == false )
                    return false;
                continue; // 같은 키 검사에 들지 않는다 — 접두어는 레코드 키가 아니다
            }
            if ( write._table.empty() || isValidKey( write._key ) == false )
                return false;
            if ( write._bytes.size() > static_cast<size_t>( OnlineLimit::kMaxRecordSize ) )
                return false;
            for ( size_t otherIndex = 0; otherIndex < writeIndex; ++otherIndex )
            {
                const ServiceWrite& other    = _listWrite[otherIndex];
                const bool          bSameKey = other._kind != ServiceWrite::Kind::RequireRange && other._table == write._table && other._key == write._key;
                if ( bSameKey )
                    return false;
            }
        }
        return true;
    }

    uint64 ServiceTransaction::computeRangeDigest( const vector<ServiceRecord>& listRecord, size_t first )
    {
        const uint64 count = first < listRecord.size() ? static_cast<uint64>( listRecord.size() - first ) : 0;
        Hasher       hasher;
        hasher.add( count );
        for ( size_t index = first; index < listRecord.size(); ++index )
        {
            const ServiceRecord& record = listRecord[index];
            // 키는 길이를 앞에 두어 경계가 섞이지 않는다. 길이 칸은 8 바이트 그대로라 지난 값과 같다.
            hasher.add( static_cast<uint64>( record._key.size() ) ).add( reinterpret_cast<const uint8*>( record._key.data() ), record._key.size() );
            hasher.add( reinterpret_cast<const uint8*>( &record._version ), sizeof( record._version ) );
        }
        return hasher.finish();
    }

    bool ServiceTransaction::isValidKey( string_view key )
    {
        return StringUtil::isTokenText( key, OnlineLimit::kMaxKeySize, "_./-" );
    }
} // namespace sw

namespace sw
{
    bool ServiceLinkTable::decode( string_view key, const ServiceRecord& record, uint64& outID ) const
    {
        BitReader    reader{ record._bytes.reveal().data(), static_cast<int32>( record._bytes.size() ) };
        const uint64 id = reader.readVarUint();
        if ( reader.hasFailed() || id == 0 )
        {
            SW_LOG_ERROR_ID( "ServiceLinkTable.LinkRecordUnreadable", "The link record '%#' of table %# holds no id (%# bytes) - requests that follow it fail until the record is fixed", key,
                             _name.c_str(), static_cast<uint64>( record._bytes.size() ) );
            return false;
        }
        outID = id;
        return true;
    }

    ServiceStoreResult ServiceLinkTable::read( IServiceStoreConnection& connection, string_view key, uint64& outID, uint64* pOutVersion ) const
    {
        ServiceRecord            record;
        const ServiceStoreResult result = connection.readRecord( _name, key, record );
        if ( pOutVersion != nullptr )
            *pOutVersion = record._version;
        if ( result != ServiceStoreResult::Ok )
            return result;
        return decode( key, record, outID ) ? ServiceStoreResult::Ok : ServiceStoreResult::Corrupt;
    }

    bool ServiceLinkTable::encode( string_view key, uint64 id, SecretBytes& outBytes ) const
    {
        outBytes.secureZero();
        if ( id == 0 )
        {
            SW_LOG_ERROR_ID( "ServiceLinkTable.LinkToNoID", "The link record '%#' of table %# was given id 0 - the transaction is refused", key, _name.c_str() );
            return false;
        }
        BitWriter writer; // id 는 비밀이 아니다 — 레코드 그릇이 하나라 같은 형식에 담을 뿐이다
        writer.writeVarUint( id );
        outBytes = SecretBytes( writer.getBytes().data(), writer.getBytes().size() );
        return true;
    }
} // namespace sw
