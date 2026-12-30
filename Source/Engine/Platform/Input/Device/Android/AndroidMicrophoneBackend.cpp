/**
 * @file AndroidMicrophoneBackend.cpp
 * @brief AAudio 로 녹음하는 Android 마이크 구현입니다(콜백 없이 시한 0 읽기). 끊긴 스트림은 닫고 다음 `open` 이 다시 연다.
 * @details 출처: https://developer.android.com/ndk/guides/audio/aaudio/aaudio
 */
#include "pch.h"

#include "Engine/Platform/Input/Device/IMicrophoneBackend.h"
#include "Engine/Platform/Window/Android/ScopedAndroidJNI.h"

#include <aaudio/AAudio.h>

namespace sw
{
    namespace
    {
        class AndroidMicrophoneBackend final : public IMicrophoneBackend
        {
        public:
            AndroidMicrophoneBackend();

            [[nodiscard]] bool open() override;
            void               close() override;
            bool               isOpen() const override;
            void               poll( MicrophoneSampleSum& inoutSum ) override;

        private:
            static constexpr jint kPermissionRequestCode = 1;
            static constexpr jint kPermissionGranted     = 0; ///< PackageManager.PERMISSION_GRANTED

            /**
             * @brief 녹음 권한이 있으면 true 입니다. 없으면 처음 한 번만 시스템 대화를 띄운다(거절을 되묻지 않는다).
             * @details 결과 콜백은 NativeActivity 에 없어 부르는 쪽의 다음 `open` 이 다시 확인한다.
             *          출처: https://developer.android.com/training/permissions/requesting
             *          미확인: requestPermissions 를 UI 스레드가 아닌 게임 스레드에서 부른 실기 동작.
             */
            [[nodiscard]] bool requestRecordPermission();

        private:
            AAudioStream*          _pStream;
            int16                  _arrSample[kBlockSamples];
            uint8                  _bPermissionRequested : 1;
            [[maybe_unused]] uint8 _reserved             : 7;
        };

        AndroidMicrophoneBackend::AndroidMicrophoneBackend()
            : _pStream{ nullptr }
            , _arrSample{}
            , _bPermissionRequested{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        bool AndroidMicrophoneBackend::open()
        {
            if ( requestRecordPermission() == false )
                return false;
            AAudioStreamBuilder* pBuilder = nullptr;
            if ( AAudio_createStreamBuilder( &pBuilder ) != AAUDIO_OK )
                return false;
            AAudioStreamBuilder_setDirection( pBuilder, AAUDIO_DIRECTION_INPUT );
            AAudioStreamBuilder_setSharingMode( pBuilder, AAUDIO_SHARING_MODE_SHARED );
            AAudioStreamBuilder_setSampleRate( pBuilder, static_cast<int32_t>( kSampleRate ) );
            AAudioStreamBuilder_setChannelCount( pBuilder, kChannelCount );
            AAudioStreamBuilder_setFormat( pBuilder, AAUDIO_FORMAT_PCM_I16 );
            const aaudio_result_t result = AAudioStreamBuilder_openStream( pBuilder, &_pStream );
            (void)AAudioStreamBuilder_delete( pBuilder ); // 스트림을 연 뒤의 빌더 삭제 실패는 할 일이 없다
            if ( result != AAUDIO_OK )
            {
                _pStream = nullptr;
                return false;
            }
            const bool bFormat = AAudioStream_getSampleRate( _pStream ) == static_cast<int32_t>( kSampleRate ) &&
                                 AAudioStream_getChannelCount( _pStream ) == kChannelCount && AAudioStream_getFormat( _pStream ) == AAUDIO_FORMAT_PCM_I16;
            if ( bFormat == false || AAudioStream_requestStart( _pStream ) != AAUDIO_OK )
            {
                close();
                return false;
            }
            return true;
        }

        void AndroidMicrophoneBackend::close()
        {
            if ( _pStream == nullptr )
                return;
            (void)AAudioStream_requestStop( _pStream ); // 닫는 길이라 결과는 보지 않는다
            (void)AAudioStream_close( _pStream );
            _pStream = nullptr;
            Memory::set( _arrSample, 0, sizeof( _arrSample ) ); // 녹음한 표본을 메모리에 남기지 않는다
        }

        bool AndroidMicrophoneBackend::isOpen() const
        {
            return _pStream != nullptr;
        }

        void AndroidMicrophoneBackend::poll( MicrophoneSampleSum& inoutSum )
        {
            if ( _pStream == nullptr )
                return;
            for ( uint32 block = 0; block < kBlockCount; ++block )
            {
                const aaudio_result_t read = AAudioStream_read( _pStream, _arrSample, static_cast<int32_t>( kBlockSamples ), 0 );
                if ( read < 0 )
                {
                    close(); // 장치가 바뀌었거나 빠졌다
                    return;
                }
                if ( read == 0 )
                    break;
                inoutSum.add( _arrSample, static_cast<uint32>( read ) );
            }
        }

        bool AndroidMicrophoneBackend::requestRecordPermission()
        {
            const ScopedAndroidJNI jni;
            if ( jni.isValid() == false )
                return false;
            const jobject        activity      = jni.getActivity();
            const jclass         activityClass = jni.getObjectClass( activity );
            const jstring        name          = jni.newString( "android.permission.RECORD_AUDIO" );
            const optional<jint> state         = jni.callInt( activity, jni.getMethod( activityClass, "checkSelfPermission", "(Ljava/lang/String;)I" ), name );
            if ( state.has_value() && *state == kPermissionGranted )
                return true;
            if ( _bPermissionRequested == SW_TRUE || name == nullptr )
                return false;
            _bPermissionRequested    = SW_TRUE;
            const jobjectArray names = jni.getEnv()->NewObjectArray( 1, jni.findClass( "java/lang/String" ), name );
            if ( jni.takeException() )
                return false;
            (void)jni.callVoid( activity, jni.getMethod( activityClass, "requestPermissions", "([Ljava/lang/String;I)V" ), names, kPermissionRequestCode );
            return false;
        }
    } // namespace

    unique_ptr<IMicrophoneBackend> IMicrophoneBackend::createPlatformBackend()
    {
        return make_unique<AndroidMicrophoneBackend>();
    }
} // namespace sw
