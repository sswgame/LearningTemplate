#include "pch.h"

#include "Core/Module/HostEntry.h"

#include "Host/App/AppEntry.h"

#if defined( SW_PLATFORM_WINDOWS )
// Windows 의 진입 함수다(`sw_add_host_executable`). 개발은 `Bin/Modules/AppMain.dll` 에 들어 부트스트랩이 찾아 부르고, 배포는 App.exe 에 함께 링크돼 생성된 `main` 이 부른다(cmake/Templates/WindowsHostBootstrap.cpp.in).
// 외장 GPU 를 고르는 드라이버 내보내기(NvOptimusEnablement)도 드라이버가 실행 파일만 보므로 부트스트랩에 있다.
extern "C" SW_DLL_EXPORT int32 swHostMain( int32 argc, utf8* pArgv[] )
{
    return sw::AppEntry::run( argc, pArgv );
}
static_assert( std::is_same_v<decltype( swHostMain ), sw::HostEntry::Function>, "부트스트랩이 부르는 형식과 같아야 한다" );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_WEB )
int32 main( int32 argc, utf8* pArgv[] )
{
    return sw::AppEntry::run( argc, pArgv );
}
#elif defined( SW_PLATFORM_ANDROID )
// Android 는 `main` 이 없다 — NativeActivity 가 `android_main` 을 부른다(Host/App/Android/AndroidMain.cpp).
#else
    #error "Unsupported platform"
#endif
