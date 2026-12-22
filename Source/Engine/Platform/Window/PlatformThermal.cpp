#include "pch.h"

#include "Engine/Platform/Window/PlatformThermal.h"

// Windows · Linux · 웹은 열 상태를 알려 주는 공개 API 가 없다. Android 판은 `Android/AndroidPlatformThermal.cpp` 다.
#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_WEB )
namespace sw
{
    ThermalStatus PlatformThermal::queryStatus()
    {
        return ThermalStatus::Unknown;
    }
} // namespace sw
#elif defined( SW_PLATFORM_ANDROID )
#else
    #error "Unsupported platform"
#endif
