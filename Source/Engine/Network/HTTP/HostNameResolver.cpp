#include "pch.h"

#include "Engine/Network/HTTP/HostNameResolver.h"

#include "Engine/Base/EngineThreadAccess.h"

#include "Foundation/Network/Transport/PlatformSocketUtil.h"

namespace sw
{
    HostNameResolver::HostNameResolver( const utf8* pThreadName, ResolvedDelegate onResolved )
        : _worker{}
        , _onResolved{ std::move( onResolved ) }
        , _pThreadName{ pThreadName }
    {
    }

    HostNameResolver::~HostNameResolver()
    {
        stop();
    }

    bool HostNameResolver::submit( uint64 ticket, string_view host, uint16 port )
    {
        if ( _worker.isRunning() == false )
            _worker.start( EngineThreadAccess::getKey(), _pThreadName, SW_DELEGATE_METHOD( DedicatedWorker<Job>::ProcessDelegate, &HostNameResolver::resolveJob, this ) );
        Job job;
        job._host   = string( host );
        job._ticket = ticket;
        job._port   = port;
        return _worker.submit( job );
    }

    void HostNameResolver::stop()
    {
        _worker.stop();
    }

    void HostNameResolver::resolveJob( Job& job, bool bStopping )
    {
        if ( bStopping )
            return; // 남은 이름은 주인의 shutdown 이 끝낸다
        NetAddress address   = NetAddress::makeAnyInterface( job._port );
        const bool bResolved = PlatformSocketUtil::tryResolveAddress( job._host, job._port, address );
        _onResolved( job._ticket, address, bResolved );
    }
} // namespace sw
