/**
 * @file AndroidPlatformThermal.cpp
 * @brief Android 열 상태입니다. JNI 로 액티비티의 `PowerManager.getCurrentThermalStatus()`(API 29)를 부른다.
 * @details https://developer.android.com/reference/android/os/PowerManager#getCurrentThermalStatus()
 *          NDK `AThermal_getCurrentThermalStatus` 는 API 30 부터라 최소 API 29(CMakePresets.json)에서 쓸 수 없다. 상태 콜백(`addThermalStatusListener`)은
 *          Java 리스너 클래스와 스레드 사이 상태가 필요해, 부르는 쪽이 1 초마다 묻는 폴링으로 같은 지연을 얻는다.
 *          `getThermalHeadroom`(API 30, 예측)은 쓰지 않는다. 1 초보다 자주 부르면 NaN 을 줄 수 있고 상태 단계와 1:1 로 맞지 않는다.
 */
#include "pch.h"

#include "Engine/Window/PlatformThermal.h"

#if defined( SW_PLATFORM_ANDROID )
    #include "Engine/Window/Android/AndroidJNIScope.h"

    #include <jni.h>

namespace sw
{
    ThermalStatus PlatformThermal::queryStatus()
    {
        // 호출마다 범위가 예외를 확인하고 빈 값을 낸다. 실패는 Unknown(제한 없음)이다.
        const AndroidJNIScope jni;
        if ( jni.isValid() == false )
            return ThermalStatus::Unknown;
        const jclass         contextC   = jni.findClass( "android/content/Context" );
        const jobject        serviceKey = jni.getStaticObjectField( contextC, jni.getStaticField( contextC, "POWER_SERVICE", "Ljava/lang/String;" ) );
        const jobject        manager    = jni.callObject( jni.getActivity(), jni.getMethod( contextC, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;" ), serviceKey );
        const optional<jint> status     = jni.callInt( manager, jni.getMethod( jni.getObjectClass( manager ), "getCurrentThermalStatus", "()I" ) );
        // THERMAL_STATUS_NONE(0) ~ THERMAL_STATUS_SHUTDOWN(6). 모르는 값(새 API 단계)은 Unknown 으로 둔다.
        if ( status.has_value() == false || *status < 0 || *status > 6 )
            return ThermalStatus::Unknown;
        return static_cast<ThermalStatus>( static_cast<uint8>( ThermalStatus::None ) + static_cast<uint8>( *status ) );
    }
} // namespace sw

#endif
