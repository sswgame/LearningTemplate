#include "pch.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"

#include "Core/Time/IClock.h"

namespace sw
{
    OnlineServerCallTableBase::OnlineServerCallTableBase()
        : _metrics{}
        , _serviceName{}
        , _callIDAllocator{}
    {
    }

    void OnlineServerCallTableBase::warnUnknownCall( uint64 callID ) const
    {
        SW_LOG_WARNING_ID( "ServiceServerCallTable.UnknownCall", "Service '%#' completed an unknown call %#", _serviceName.c_str(), callID );
    }

    void OnlineServerCallTableBase::reportAbandoned( size_t callCount ) const
    {
        SW_LOG_ERROR_ID( "ServiceServerCallTable.AbandonedCalls", "Service '%#' shut down with %# calls still pending", _serviceName.c_str(), callCount );
    }

    int64 OnlineServerCallTableBase::nowNanoseconds()
    {
        return SystemMonotonicClock::get().nowNanoseconds(); // 지연 지표는 실제 처리 시간을 잰다(가짜 시각으로 재면 뜻이 없다, 프로파일러와 같은 자리)
    }
} // namespace sw
