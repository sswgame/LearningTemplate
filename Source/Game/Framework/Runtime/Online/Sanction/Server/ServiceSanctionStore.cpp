#include "pch.h"

#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"

#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 제재(`service_sanction`) 키 `<계정 16진>` 입니다. */
        constexpr utf8 kServiceSanctionKeyLayout[] = "%x";
        using ServiceSanctionKey                   = ServiceKey<kServiceSanctionKeyLayout>;

        constexpr int32 kSanctionTypeCount = static_cast<int32>( ServiceSanctionType::Count );

        bool isEmptySanctionState( const ServiceSanctionState& state )
        {
            for ( const UnixMilliseconds until : state._arrUntilByType )
            {
                if ( until != UnixMilliseconds{} )
                    return false;
            }
            return state._listScoped.empty();
        }
    } // namespace

    const ServiceRecordTable<ServiceSanctionState>& ServiceSanctionStore::getTable()
    {
        static const ServiceRecordTable<ServiceSanctionState> s_table{ "service_sanction" };
        return s_table;
    }

    ServiceStoreResult ServiceSanctionStore::readState( IServiceStoreConnection& connection, uint64 accountID, ServiceSanctionState& outState )
    {
        outState = ServiceSanctionState{};
        if ( accountID == 0 )
            return ServiceStoreResult::Invalid;
        uint64                   version = ServiceRecord::kAbsentVersion;
        const ServiceStoreResult read    = getTable().read( connection, ServiceSanctionKey{ accountID }.view(), outState, &version );
        if ( read == ServiceStoreResult::NotFound )
            return ServiceStoreResult::Ok;
        if ( read != ServiceStoreResult::Ok )
            return read == ServiceStoreResult::Corrupt ? ServiceStoreResult::Unavailable : read; // 깨진 제재를 없음으로 읽지 않는다 — 로그인 · 채팅이 막힌다
        outState._version = version;
        return ServiceStoreResult::Ok;
    }

    bool ServiceSanctionStore::isActive( const ServiceSanctionState& state, ServiceSanctionType type, UnixMilliseconds now )
    {
        const int32 typeIndex = static_cast<int32>( type );
        if ( typeIndex < 0 || typeIndex >= kSanctionTypeCount )
            return false;
        return state._arrUntilByType[type] > now;
    }

    uint16 ServiceSanctionStore::validateAllowed( IServiceStoreConnection& connection, uint64 accountID, ServiceSanctionType type, UnixMilliseconds now )
    {
        ServiceSanctionState state;
        if ( readState( connection, accountID, state ) != ServiceStoreResult::Ok )
            return OnlineError::kUnavailable;
        return isActive( state, type, now ) ? OnlineError::kForbidden : OnlineError::kOk;
    }

    UnixMilliseconds ServiceSanctionStore::getLoginBlockedUntil( const ServiceSanctionState& state, UnixMilliseconds now, string_view serverScope )
    {
        UnixMilliseconds until = getScopedUntil( state, ServiceScopedSanctionType::EntryBan, serverScope, {}, now );
        if ( isActive( state, ServiceSanctionType::Suspend, now ) && until < state._arrUntilByType[ServiceSanctionType::Suspend] )
            until = state._arrUntilByType[ServiceSanctionType::Suspend];
        if ( isActive( state, ServiceSanctionType::Ban, now ) )
            until = ServiceSanctionState::kPermanent;
        return until;
    }

    UnixMilliseconds ServiceSanctionStore::getScopedUntil( const ServiceSanctionState& state, ServiceScopedSanctionType type, string_view scope, string_view serverScope, UnixMilliseconds now )
    {
        UnixMilliseconds until{};
        for ( const ServiceScopedSanction& sanction : state._listScoped )
        {
            const bool bScope  = ( scope.empty() == false && sanction._scope == scope ) || ( serverScope.empty() == false && sanction._scope == serverScope );
            const bool bMatch  = sanction._type == type && bScope;
            const bool bLonger = sanction._until > now && sanction._until > until;
            if ( bMatch && bLonger )
                until = sanction._until;
        }
        return until;
    }

    bool ServiceSanctionStore::setScoped( ServiceSanctionState& inoutState, ServiceScopedSanctionType type, string_view scope, UnixMilliseconds until, UnixMilliseconds now )
    {
        vector<ServiceScopedSanction> listKept;
        for ( const ServiceScopedSanction& sanction : inoutState._listScoped )
        {
            const bool bReplaced = sanction._type == type && sanction._scope == scope;
            if ( bReplaced == false && sanction._until > now )
                listKept.push_back( sanction );
        }
        if ( until > now )
        {
            if ( static_cast<int32>( listKept.size() ) >= ServiceSanctionState::kMaxScopedCount )
                return false;
            ServiceScopedSanction added;
            added._scope = string( scope );
            added._until = until;
            added._type  = type;
            listKept.push_back( std::move( added ) );
        }
        inoutState._listScoped = std::move( listKept );
        return true;
    }

    const ServiceRecordTable<ServiceChannelOperatorRecord>& ServiceSanctionStore::getOperatorTable()
    {
        static const ServiceRecordTable<ServiceChannelOperatorRecord> s_table{ "channel_operator" };
        return s_table;
    }

    ServiceStoreResult ServiceSanctionStore::readOperator( IServiceStoreConnection& connection, uint64 accountID, ServiceChannelOperatorRecord& outRecord, uint64& outVersion )
    {
        outRecord                     = ServiceChannelOperatorRecord{};
        outVersion                    = ServiceRecord::kAbsentVersion;
        const ServiceStoreResult read = getOperatorTable().read( connection, ServiceSanctionKey{ accountID }.view(), outRecord, &outVersion );
        return read == ServiceStoreResult::NotFound ? ServiceStoreResult::Ok : read;
    }

    void ServiceSanctionStore::stageOperator( ServiceTransaction& inoutTransaction, uint64 accountID, const ServiceChannelOperatorRecord& record, uint64 version )
    {
        const ServiceSanctionKey key{ accountID };
        if ( record._listChannel.empty() )
        {
            if ( version != ServiceRecord::kAbsentVersion )
                inoutTransaction.erase( getOperatorTable(), key.view(), version );
            return;
        }
        inoutTransaction.put( getOperatorTable(), key.view(), record, version );
    }

    bool ServiceSanctionStore::isValidScope( string_view scope )
    {
        return StringUtil::isTokenText( scope, ServiceScopedSanction::kMaxScopeSize, "_." ) && scope.find( '.' ) != string_view::npos;
    }

    void ServiceSanctionStore::stageWrite( ServiceTransaction& inoutTransaction, uint64 accountID, const ServiceSanctionState& state )
    {
        const ServiceSanctionKey key{ accountID };
        if ( isEmptySanctionState( state ) )
        {
            if ( state._version != 0 )
                inoutTransaction.erase( getTable(), key.view(), state._version );
            return;
        }
        inoutTransaction.put( getTable(), key.view(), state, state._version );
    }
} // namespace sw
