#include "pch.h"

#include "Engine/Platform/Window/Android/AndroidPadGyro.h"

#include "Engine/Platform/Window/Android/ScopedAndroidJNI.h"

namespace sw
{
    namespace
    {
        struct AndroidPadGyroInternal
        {
            static constexpr const utf8* kJavaClassName = "com.swengine.engine.SWPadSensor";
            static constexpr jsize       kAxisCount     = 3;
        };
    } // namespace

    AndroidPadGyro::AndroidPadGyro()
        : _sensor{ nullptr }
        , _readMethod{ nullptr }
        , _vendorID{ 0 }
    {
    }

    AndroidPadGyro::~AndroidPadGyro()
    {
        (void)close();
    }

    void AndroidPadGyro::open( int32 deviceId )
    {
        if ( isOpen() )
            return;
        const ScopedAndroidJNI jni;
        const jclass           sensorC = jni.loadAppClass( AndroidPadGyroInternal::kJavaClassName );
        const jobject          sensor  = jni.callStaticObject( sensorC, jni.getStaticMethod( sensorC, "open", "(I)Lcom/swengine/engine/SWPadSensor;" ), static_cast<jint>( deviceId ) );
        if ( sensor == nullptr )
            return; // 자이로 없는 패드 · API 31 아래. Java 예외와 클래스 누락은 범위가 logcat 에 남긴다
        _vendorID   = static_cast<uint16>( jni.callInt( sensor, jni.getMethod( sensorC, "getVendorId", "()I" ) ).value_or( 0 ) );
        _readMethod = jni.getMethod( sensorC, "read", "()[F" );
        _sensor     = jni.getEnv()->NewGlobalRef( sensor );
    }

    bool AndroidPadGyro::close()
    {
        if ( _sensor == nullptr )
            return false;
        const ScopedAndroidJNI jni;
        if ( jni.isValid() )
        {
            (void)jni.callVoid( _sensor, jni.getMethod( jni.getObjectClass( _sensor ), "close", "()V" ) );
            jni.getEnv()->DeleteGlobalRef( _sensor );
        }
        _sensor = nullptr;
        return true;
    }

    bool AndroidPadGyro::read( float3& outRate ) const
    {
        if ( _sensor == nullptr )
            return false;
        const ScopedAndroidJNI jni;
        const jfloatArray      arrValue = static_cast<jfloatArray>( jni.callObject( _sensor, _readMethod ) );
        if ( arrValue == nullptr )
            return false;
        jfloat arrRate[AndroidPadGyroInternal::kAxisCount]{};
        jni.getEnv()->GetFloatArrayRegion( arrValue, 0, AndroidPadGyroInternal::kAxisCount, arrRate );
        if ( jni.takeException() )
            return false;
        outRate = float3{ arrRate[0], arrRate[1], arrRate[2] };
        return true;
    }
} // namespace sw
