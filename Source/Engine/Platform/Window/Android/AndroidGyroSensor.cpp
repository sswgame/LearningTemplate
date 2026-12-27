#include "pch.h"

#include "Engine/Platform/Window/Android/AndroidGyroSensor.h"

#if defined( SW_PLATFORM_ANDROID )

    #include "Core/Container/string.h"

    #include "Engine/Platform/Window/Android/AndroidJNIString.h"
    #include "Engine/Platform/Window/Android/ScopedAndroidJNI.h"

    #include <android/looper.h>
    #include <android/sensor.h>

namespace sw
{
    namespace
    {
        struct AndroidGyroSensorInternal
        {
            static constexpr int32  kSamplingPeriodMicroseconds = 16667; ///< 60 Hz
            static constexpr size_t kEventBatch                 = 8;

            /** @brief 앱 패키지 이름(`Context.getPackageName`)입니다. 못 읽으면 빈 글입니다. */
            static string readPackageName()
            {
                const ScopedAndroidJNI jni;
                const jobject          name = jni.callObject( jni.getActivity(), ScopedAndroidJNI::getClassTable()._contextGetPackageName );
                return name != nullptr ? AndroidJNIString::toUTF8( jni.getEnv(), static_cast<jstring>( name ) ) : string{};
            }
        };
    } // namespace

    AndroidGyroSensor::AndroidGyroSensor()
        : _pManager{ nullptr }
        , _pSensor{ nullptr }
        , _pQueue{ nullptr }
        , _sum{}
        , _sampleCount{ 0 }
        , _bEnabled{ SW_FALSE }
        , _bOpened{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    AndroidGyroSensor::~AndroidGyroSensor()
    {
        setEnabled( false );
        if ( _pQueue != nullptr )
            (void)ASensorManager_destroyEventQueue( _pManager, _pQueue );
    }

    void AndroidGyroSensor::open()
    {
        _bOpened                 = SW_TRUE;
        const string packageName = AndroidGyroSensorInternal::readPackageName();
        if ( packageName.empty() )
        {
            SW_LOG_ERROR_ID( "AndroidGyroSensor.NoPackageName", "Android: the package name could not be read - the device gyro is not opened" );
            return;
        }
        _pManager = ASensorManager_getInstanceForPackage( packageName.c_str() );
        _pSensor  = _pManager != nullptr ? ASensorManager_getDefaultSensor( _pManager, ASENSOR_TYPE_GYROSCOPE ) : nullptr;
        if ( _pSensor == nullptr )
        {
            SW_LOG_WARNING_ID( "AndroidGyroSensor.NoGyroscope", "Android: this device has no gyroscope - gyro aim uses the gamepad only" );
            return;
        }
        // 콜백을 건 큐는 ident 를 내지 않고 ALooper 가 콜백을 부른다(창의 `pollLooper` 가 `ALOOPER_POLL_CALLBACK` 을 넘긴다).
        _pQueue = ASensorManager_createEventQueue( _pManager, ALooper_forThread(), ALOOPER_POLL_CALLBACK, &AndroidGyroSensor::onSensorEvent, this );
        if ( _pQueue == nullptr )
            SW_LOG_ERROR_ID( "AndroidGyroSensor.NoEventQueue", "Android: the sensor event queue could not be created - the device gyro stays off" );
    }

    void AndroidGyroSensor::setEnabled( bool bEnabled )
    {
        if ( bEnabled == ( _bEnabled != SW_FALSE ) )
            return;
        if ( bEnabled && _bOpened == SW_FALSE )
            open();
        if ( _pQueue == nullptr )
            return;
        if ( bEnabled )
        {
            if ( ASensorEventQueue_enableSensor( _pQueue, _pSensor ) < 0 )
            {
                SW_LOG_ERROR_ID( "AndroidGyroSensor.EnableFailed", "Android: the gyroscope could not be enabled" );
                return;
            }
            (void)ASensorEventQueue_setEventRate( _pQueue, _pSensor, AndroidGyroSensorInternal::kSamplingPeriodMicroseconds );
        }
        else
        {
            (void)ASensorEventQueue_disableSensor( _pQueue, _pSensor );
            _sum         = float3{};
            _sampleCount = 0;
        }
        _bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
    }

    bool AndroidGyroSensor::takeAverage( float3& outRate )
    {
        if ( _sampleCount == 0 )
            return false;
        const float32 scale = 1.0f / static_cast<float32>( _sampleCount );
        outRate             = float3{ _sum._x * scale, _sum._y * scale, _sum._z * scale };
        _sum                = float3{};
        _sampleCount        = 0;
        return true;
    }

    void AndroidGyroSensor::takeEvents()
    {
        ASensorEvent arrEvent[AndroidGyroSensorInternal::kEventBatch];
        for ( ;; )
        {
            const ssize_t count = ASensorEventQueue_getEvents( _pQueue, arrEvent, AndroidGyroSensorInternal::kEventBatch );
            if ( count <= 0 )
                break;
            if ( _bEnabled == SW_FALSE )
                continue; // 끈 뒤에 남은 표본은 버린다(포커스를 잃어 비운 각속도가 되살아나지 않게)
            for ( ssize_t index = 0; index < count; ++index )
            {
                _sum = float3{ _sum._x + arrEvent[index].data[0], _sum._y + arrEvent[index].data[1], _sum._z + arrEvent[index].data[2] };
                ++_sampleCount;
            }
        }
    }

    int AndroidGyroSensor::onSensorEvent( int /*fileDescriptor*/, int /*events*/, void* pData )
    {
        static_cast<AndroidGyroSensor*>( pData )->takeEvents();
        return 1; // 콜백을 계속 받는다
    }
} // namespace sw

#endif
