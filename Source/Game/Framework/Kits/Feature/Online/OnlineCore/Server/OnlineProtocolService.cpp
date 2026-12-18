#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"

#include "Core/Time/IClock.h"

namespace sw
{
    OnlineServerCallTable::OnlineServerCallTable()
        : _metrics{}
        , _serviceName{}
        , _callIDAllocator{}
        , _mapCall{}
    {
    }

    void OnlineServerCallTable::warnUnknownCall( uint64 callID ) const
    {
        SW_LOG_WARNING_ID( "ServiceServerCallTable.UnknownCall", "Service '%#' completed an unknown call %#", _serviceName.c_str(), callID );
    }

    void OnlineServerCallTable::reportAbandoned( size_t callCount ) const
    {
        SW_LOG_ERROR_ID( "ServiceServerCallTable.AbandonedCalls", "Service '%#' shut down with %# calls still pending", _serviceName.c_str(), callCount );
    }

    MonotonicNanoseconds OnlineServerCallTable::now()
    {
        return SystemMonotonicClock::get().now(); // 지연 지표는 실제 처리 시간을 잰다(가짜 시각으로 재면 뜻이 없다, 프로파일러와 같은 자리)
    }
} // namespace sw
