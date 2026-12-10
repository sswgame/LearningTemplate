#include "pch.h"

#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanction.h"

#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 제재(`service_sanction`) 키 `<계정 16진>` 입니다. */
        struct ServiceSanctionKeyShape
        {
            static constexpr const utf8* kLayout = "%x";
        };
        using ServiceSanctionKey = ServiceKey<ServiceSanctionKeyShape>;

        struct ServiceSanctionInternal
        {
            static constexpr int32 kKindCount = static_cast<int32>( ServiceSanctionKind::Count );

            static bool isEmpty( const ServiceSanctionState& state )
            {
                for ( const UnixMilliseconds until : state._arrUntil )
                {
                    if ( until != UnixMilliseconds{} )
                        return false;
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const ServiceRecordTable<ServiceSanctionState>& ServiceSanction::getTable()
    {
        static const ServiceRecordTable<ServiceSanctionState> s_table{ "service_sanction" };
        return s_table;
    }

    ServiceStoreResult ServiceSanction::readState( IServiceStoreConnection& connection, uint64 accountID, ServiceSanctionState& outState )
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

    bool ServiceSanction::isActive( const ServiceSanctionState& state, ServiceSanctionKind kind, UnixMilliseconds now )
    {
        const int32 kindIndex = static_cast<int32>( kind );
        if ( kindIndex < 0 || kindIndex >= ServiceSanctionInternal::kKindCount )
            return false;
        return state._arrUntil[kind] > now;
    }

    UnixMilliseconds ServiceSanction::getLoginBlockedUntil( const ServiceSanctionState& state, UnixMilliseconds now )
    {
        UnixMilliseconds until{};
        if ( isActive( state, ServiceSanctionKind::Suspend, now ) )
            until = state._arrUntil[ServiceSanctionKind::Suspend];
        if ( isActive( state, ServiceSanctionKind::Ban, now ) )
            until = ServiceSanctionState::kPermanent;
        return until;
    }

    void ServiceSanction::stageWrite( ServiceTransaction& inoutTransaction, uint64 accountID, const ServiceSanctionState& state )
    {
        const ServiceSanctionKey key{ accountID };
        if ( ServiceSanctionInternal::isEmpty( state ) )
        {
            if ( state._version != 0 )
                inoutTransaction.erase( getTable(), key.view(), state._version );
            return;
        }
        inoutTransaction.put( getTable(), key.view(), state, state._version );
    }
} // namespace sw
