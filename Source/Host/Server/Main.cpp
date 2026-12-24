#include "pch.h"

#include "Core/Module/HostEntry.h"

#include "Host/Server/ServerEntry.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Host/Server/Windows/WindowsServiceHost.h"

// Windows 의 진입 함수다(`sw_add_host_executable`). 개발은 `Bin/Modules/ServerMain.dll` 에 들어 부트스트랩이 찾아 부르고, 배포는 Server.exe 에 함께 링크돼 생성된 `main` 이 부른다(cmake/Templates/WindowsHostBootstrap.cpp.in).
extern "C" SW_DLL_EXPORT int32 swHostMain( int32 argc, utf8* pArgv[] )
{
    // `Server --service` 는 SCM 이 띄운 것이다 — 서비스 제어 디스패처가 아래와 같은 본문을 서비스 스레드에서 돌린다.
    const sw::optional<int32> serviceExitCode = sw::WindowsServiceHost::runIfRequested( argc, pArgv );
    if ( serviceExitCode.has_value() )
        return *serviceExitCode;
    return sw::ServerEntry::run( argc, pArgv, nullptr );
}
static_assert( std::is_same_v<decltype( swHostMain ), sw::HostEntry::Function>, "부트스트랩이 부르는 형식과 같아야 한다" );
#elif defined( SW_PLATFORM_POSIX )
int32 main( int32 argc, utf8* pArgv[] )
{
    return sw::ServerEntry::run( argc, pArgv, nullptr );
}
#else
    #error "Unsupported platform"
#endif
