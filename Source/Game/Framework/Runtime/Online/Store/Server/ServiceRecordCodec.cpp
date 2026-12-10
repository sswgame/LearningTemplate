#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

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
