/**
 * @file AndroidGyroSensor.h
 * @brief 기기 본체의 자이로(NDK `ASensor`)를 여는 것입니다. 창이 포커스를 가진 동안만 켭니다.
 * @details 표본은 창 스레드의 ALooper 콜백이 모으고(`ALOOPER_POLL_CALLBACK`), 창이 메시지 처리마다 평균을 가져간다. 축은 기기의 기본 방향에 고정돼 있어
 *          화면 회전은 받는 입력 층이 맞춘다(`PlatformGamepadLayout::toScreenGyro`). 요청 간격은 60 Hz 라 API 31 의 200 Hz 권한 제한 아래다.
 *          출처: https://developer.android.com/ndk/reference/group/sensor ,
 *          https://developer.android.com/develop/sensors-and-location/sensors/sensors_overview#sensors-coords
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#if defined( SW_PLATFORM_ANDROID )

struct ASensor;
struct ASensorEventQueue;
struct ASensorManager;

namespace sw
{
    /** @class AndroidGyroSensor @brief 기본 자이로 하나와 그 이벤트 큐입니다. */
    class AndroidGyroSensor
    {
    public:
        AndroidGyroSensor();
        ~AndroidGyroSensor();
        AndroidGyroSensor( const AndroidGyroSensor& )            = delete;
        AndroidGyroSensor& operator=( const AndroidGyroSensor& ) = delete;

        /** @brief 켜거나 끕니다. 처음 켤 때 센서를 엽니다. 자이로가 없는 기기는 켜지지 않는다. */
        void setEnabled( bool bEnabled );
        /** @brief 지난번 이후 표본의 평균(rad/s, 센서 좌표)을 @p outRate 에 담습니다. 표본이 없으면 false 입니다. */
        [[nodiscard]] bool takeAverage( float3& outRate );

    private:
        void       open();
        void       takeEvents();
        static int onSensorEvent( int fileDescriptor, int events, void* pData );

    private:
        ASensorManager*    _pManager;
        const ASensor*     _pSensor;
        ASensorEventQueue* _pQueue;
        float3             _sum;
        uint32             _sampleCount;
        uint8              _bEnabled : 1;
        uint8              _bOpened  : 1; ///< 열기를 한 번 해 봤다(없는 센서를 다시 찾지 않는다)
        uint8              _reserved : 6;
    };
} // namespace sw

#endif
