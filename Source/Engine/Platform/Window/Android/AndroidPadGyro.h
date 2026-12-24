/**
 * @file AndroidPadGyro.h
 * @brief Android 패드 하나의 자체 자이로입니다. Java `SWPadSensor` 의 짝입니다.
 * @details 기기 본체 센서(`AndroidGyroSensor`)와 달리 입력 장치의 센서는 `InputDevice.getSensorManager()`(API 31) 에만 있고 NDK 에는 없다.
 *          축은 커널 모션 노드 그대로다: AOSP 키 배치가 `sensor 0x03..0x05 GYROSCOPE X..Z`(ABS_RX..RZ)로 적고 `SensorInputMapper` 는 축을 바꾸지 않는다.
 *          https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/data/keyboards/Vendor_054c_Product_09cc.kl (Switch 는 Vendor_057e_Product_2009.kl)
 *          https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/services/inputflinger/reader/mapper/SensorInputMapper.cpp
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#if defined( SW_PLATFORM_ANDROID )

    #include <jni.h>

namespace sw
{
    /** @class AndroidPadGyro @brief 입력 장치 하나의 자이로 구독입니다. */
    class AndroidPadGyro
    {
    public:
        AndroidPadGyro();
        ~AndroidPadGyro();
        AndroidPadGyro( const AndroidPadGyro& )            = delete;
        AndroidPadGyro& operator=( const AndroidPadGyro& ) = delete;

        /** @brief 입력 장치 @p deviceId 의 자이로를 켭니다. 자이로가 없거나 API 31 아래면 닫힌 채입니다(오류가 아니다). */
        void open( int32 deviceId );
        /** @brief 구독을 풉니다. 열려 있었으면 true 입니다. */
        bool close();
        bool isOpen() const { return _sensor != nullptr; }
        /** @brief 패드의 USB vendor id 입니다(커널 축 순서를 정한다). */
        uint16 getVendorID() const { return _vendorID; }
        /** @brief 마지막 각속도(rad/s, 커널 드라이버의 축 순서)를 @p outRate 에 담습니다. 닫혔거나 못 읽으면 false 입니다. */
        [[nodiscard]] bool read( float3& outRate ) const;

    private:
        jobject   _sensor;     ///< `SWPadSensor` 전역 참조
        jmethodID _readMethod; ///< 프레임마다 부른다
        uint16    _vendorID;
    };
} // namespace sw

#endif
