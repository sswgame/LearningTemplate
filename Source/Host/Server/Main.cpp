#include "pch.h"

#include "Host/Server/ServerEntry.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Host/Server/Windows/WindowsServiceHost.h"
#endif

int32 main( int32 argc, utf8* pArgv[] )
{
#if defined( SW_PLATFORM_WINDOWS )
    // `Server --service` 는 SCM 이 띄운 것이다 — 서비스 제어 디스패처가 아래와 같은 본문을 서비스 스레드에서 돌린다.
    const sw::optional<int32> serviceExitCode = sw::WindowsServiceHost::runIfRequested( argc, pArgv );
    if ( serviceExitCode.has_value() )
        return *serviceExitCode;
#endif
    return sw::ServerEntry::run( argc, pArgv, nullptr );
}
