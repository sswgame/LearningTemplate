#include "pch.h"

#include "Engine/Platform/Input/Device/MicrophoneDevice.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/Base/EnginePlatformHeaders.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include <mmsystem.h>
#elif defined( SW_PLATFORM_ANDROID )
    #include "Engine/Platform/Window/Android/ScopedAndroidJNI.h"

    #include <aaudio/AAudio.h>
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_WEB )
// ALSA 는 런타임에 올리고 웹은 JS 라이브러리라 머리가 없다
#else
    #error "Unsupported platform"
#endif

// 녹음 동의는 플레이어가 직접 켠다(기본 꺼짐). 장치가 이 값을 보므로 부르는 쪽이 확인을 빠뜨려도 열리지 않는다.
SW_GLOBAL_VARIABLE( bool, gv_microphoneConsent, false, "마이크 사용 동의 — 입김 입력과 음성 대화(다른 플레이어에게 전송) (사용자 설정 privacy.microphone)" );

#if defined( SW_PLATFORM_WEB )
// 브라우저 쪽 본문은 Device/Web/WebMicrophone.js(Emscripten JS 라이브러리)다. 메인(브라우저) 스레드로 넘겨 부른다(`__proxy: 'sync'`).
extern "C"
{
    int  swMicrophoneStart( int sampleRate );
    int  swMicrophoneRead( int streamID, int16* pSample, int capacity );
    void swMicrophoneStop( int streamID );
}
#endif

namespace sw
{
    bool BreathDetector::update( const BreathRules& rules, GameSeconds frameTime, float32 level )
    {
        if ( level < rules._level )
        {
            _heldTime = Duration::zero();
            _bFired   = false;
            return false;
        }
        _heldTime += Duration::fromSeconds( frameTime.count() );
        const bool bFireNow = _bFired == false && _heldTime >= rules._holdTime;
        _bFired             = _bFired || bFireNow;
        return bFireNow;
    }

    namespace
    {
        struct MicrophoneDeviceInternal
        {
            static constexpr uint32  kSampleRate   = 16000;
            static constexpr uint32  kBlockSamples = kSampleRate / 20; ///< 50 ms
            static constexpr uint32  kBlockCount   = 4;
            static constexpr float32 kFullScale    = 32768.0f;
            static constexpr uint16  kChannelCount = 1;

#if defined( SW_PLATFORM_WINDOWS )
            static constexpr uint16 kBitsPerSample = 16;

            using PFN_Open      = decltype( &::waveInOpen );
            using PFN_Prepare   = decltype( &::waveInPrepareHeader );
            using PFN_Release   = decltype( &::waveInUnprepareHeader );
            using PFN_AddBuffer = decltype( &::waveInAddBuffer );
            using PFN_Start     = decltype( &::waveInStart );
            using PFN_Reset     = decltype( &::waveInReset );
            using PFN_Close     = decltype( &::waveInClose );
#elif defined( SW_PLATFORM_LINUX )
            static constexpr int32 kStreamCapture       = 1;   ///< SND_PCM_STREAM_CAPTURE
            static constexpr int32 kModeNonBlock        = 1;   ///< SND_PCM_NONBLOCK
            static constexpr int32 kFormatS16Le         = 2;   ///< SND_PCM_FORMAT_S16_LE
            static constexpr int32 kAccessRwInterleaved = 3;   ///< SND_PCM_ACCESS_RW_INTERLEAVED
            static constexpr int32 kAllowResample       = 1;   ///< set_params 의 soft_resample
            static constexpr int32 kRecoverSilent       = 1;   ///< recover 의 silent
            static constexpr int64 kWouldBlock          = -11; ///< -EAGAIN

            using PFN_Open      = int32 ( * )( void**, const utf8*, int32, int32 );
            using PFN_SetParams = int32 ( * )( void*, int32, int32, uint32, uint32, int32, uint32 );
            using PFN_Start     = int32 ( * )( void* );
            using PFN_Read      = int64 ( * )( void*, void*, uint64 );
            using PFN_Recover   = int32 ( * )( void*, int32, int32 );
            using PFN_Close     = int32 ( * )( void* );
#elif defined( SW_PLATFORM_ANDROID )
            static constexpr jint kPermissionRequestCode = 1;
            static constexpr jint kPermissionGranted     = 0; ///< PackageManager.PERMISSION_GRANTED

            /**
             * @brief 녹음 권한이 있으면 true 입니다. 없으면 @p bRequested 가 false 일 때 한 번만 시스템 대화를 띄운다(거절을 되묻지 않는다).
             * @details 결과 콜백은 NativeActivity 에 없어 부르는 쪽의 다음 `open` 이 다시 확인한다.
             *          출처: https://developer.android.com/training/permissions/requesting
             *          미확인: requestPermissions 를 UI 스레드가 아닌 게임 스레드에서 부른 실기 동작.
             */
            static bool requestRecordPermission( bool& bRequested )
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
                if ( bRequested || name == nullptr )
                    return false;
                bRequested               = true;
                const jobjectArray names = jni.getEnv()->NewObjectArray( 1, jni.findClass( "java/lang/String" ), name );
                if ( jni.takeException() )
                    return false;
                (void)jni.callVoid( activity, jni.getMethod( activityClass, "requestPermissions", "([Ljava/lang/String;I)V" ), names, kPermissionRequestCode );
                return false;
            }
#elif defined( SW_PLATFORM_WEB )
            // 브라우저 쪽 선언은 파일 위(extern "C")
#else
    #error "Unsupported platform"
#endif

            /** @brief 읽은 표본을 세기 합(@p sum · @p count)에 더하고, @p pOutListSample 를 주면 끝에 붙입니다. */
            static void accumulate( const int16* pSample, uint32 sampleCount, float32& sum, uint32& count, vector<int16>* pOutListSample )
            {
                for ( uint32 index = 0; index < sampleCount; ++index )
                {
                    const float32 sample = static_cast<float32>( pSample[index] ) / kFullScale;
                    sum += sample * sample;
                }
                count += sampleCount;
                if ( pOutListSample != nullptr )
                    pOutListSample->insert( pOutListSample->end(), pSample, pSample + sampleCount );
            }

            /** @brief `accumulate` 가 모은 합으로 세기(RMS)를 갱신합니다. 읽은 표본이 없으면 앞 값을 둡니다. */
            static void applyLevel( float32 sum, uint32 count, float32& inoutLevel )
            {
                if ( count > 0 )
                    inoutLevel = MathUtil::sqrt( sum / static_cast<float32>( count ) );
            }
        };
    } // namespace

    // 출처: https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-waveinopen (CALLBACK_NULL 로 열고 WHDR_DONE 을 폴링한다)
    //       https://www.alsa-project.org/alsa-doc/alsa-lib/group___p_c_m.html (snd_pcm_open NONBLOCK · set_params · readi · recover)
    struct MicrophoneDeviceImpl
    {
#if defined( SW_PLATFORM_WINDOWS )
        DynamicLibrary                          _library;
        MicrophoneDeviceInternal::PFN_Open      _pfnOpen{ nullptr };
        MicrophoneDeviceInternal::PFN_Prepare   _pfnPrepare{ nullptr };
        MicrophoneDeviceInternal::PFN_Release   _pfnRelease{ nullptr };
        MicrophoneDeviceInternal::PFN_AddBuffer _pfnAddBuffer{ nullptr };
        MicrophoneDeviceInternal::PFN_Start     _pfnStart{ nullptr };
        MicrophoneDeviceInternal::PFN_Reset     _pfnReset{ nullptr };
        MicrophoneDeviceInternal::PFN_Close     _pfnClose{ nullptr };
        HWAVEIN                                 _handle{ nullptr };
        uint32                                  _nextBlock{ 0 }; ///< 다음에 채워져 나올 버퍼(넣은 순서)
        WAVEHDR                                 _arrHeader[MicrophoneDeviceInternal::kBlockCount]{};
        int16                                   _arrSample[MicrophoneDeviceInternal::kBlockCount][MicrophoneDeviceInternal::kBlockSamples]{};
#elif defined( SW_PLATFORM_LINUX )
        DynamicLibrary                          _library;
        MicrophoneDeviceInternal::PFN_Open      _pfnOpen{ nullptr };
        MicrophoneDeviceInternal::PFN_SetParams _pfnSetParams{ nullptr };
        MicrophoneDeviceInternal::PFN_Start     _pfnStart{ nullptr };
        MicrophoneDeviceInternal::PFN_Read      _pfnRead{ nullptr };
        MicrophoneDeviceInternal::PFN_Recover   _pfnRecover{ nullptr };
        MicrophoneDeviceInternal::PFN_Close     _pfnClose{ nullptr };
        void*                                   _pPCM{ nullptr };
        int16                                   _arrSample[MicrophoneDeviceInternal::kBlockSamples]{};
#elif defined( SW_PLATFORM_ANDROID )
        AAudioStream* _pStream{ nullptr };
        int16         _arrSample[MicrophoneDeviceInternal::kBlockSamples]{};
        bool          _bPermissionRequested{ false }; ///< NOLINT(sw-bool-flag): 선언 기본값이 필요한 한 칸이다
#elif defined( SW_PLATFORM_WEB )
        int   _streamID{ 0 }; ///< JS 쪽 입력 번호(0 은 없음)
        int16 _arrSample[MicrophoneDeviceInternal::kBlockSamples]{};
#else
    #error "Unsupported platform"
#endif
        float32 _level{ 0.0f };

        bool open();
        void close();
        bool isOpen() const;
        void poll( vector<int16>* pOutListSample );
    };

#if defined( SW_PLATFORM_WINDOWS )
    bool MicrophoneDeviceImpl::open()
    {
        using Internal = MicrophoneDeviceInternal;
        _library       = DynamicLibrary::loadSystem( "winmm.dll" );
        if ( _library.isValid() == false )
            return false;
        _pfnOpen                    = reinterpret_cast<decltype( _pfnOpen )>( _library.findSymbol( "waveInOpen" ) );
        _pfnPrepare                 = reinterpret_cast<decltype( _pfnPrepare )>( _library.findSymbol( "waveInPrepareHeader" ) );
        _pfnRelease                 = reinterpret_cast<decltype( _pfnRelease )>( _library.findSymbol( "waveInUnprepareHeader" ) );
        _pfnAddBuffer               = reinterpret_cast<decltype( _pfnAddBuffer )>( _library.findSymbol( "waveInAddBuffer" ) );
        _pfnStart                   = reinterpret_cast<decltype( _pfnStart )>( _library.findSymbol( "waveInStart" ) );
        _pfnReset                   = reinterpret_cast<decltype( _pfnReset )>( _library.findSymbol( "waveInReset" ) );
        _pfnClose                   = reinterpret_cast<decltype( _pfnClose )>( _library.findSymbol( "waveInClose" ) );
        const bool bRecordFunctions = _pfnOpen != nullptr && _pfnPrepare != nullptr && _pfnRelease != nullptr && _pfnAddBuffer != nullptr;
        const bool bStreamFunctions = _pfnStart != nullptr && _pfnReset != nullptr && _pfnClose != nullptr;
        if ( bRecordFunctions == false || bStreamFunctions == false )
            return false;

        WAVEFORMATEX format{};
        format.wFormatTag      = WAVE_FORMAT_PCM;
        format.nChannels       = Internal::kChannelCount;
        format.nSamplesPerSec  = Internal::kSampleRate;
        format.wBitsPerSample  = Internal::kBitsPerSample;
        format.nBlockAlign     = sizeof( int16 );
        format.nAvgBytesPerSec = Internal::kSampleRate * sizeof( int16 );
        if ( _pfnOpen( &_handle, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL ) != MMSYSERR_NOERROR )
        {
            _handle = nullptr;
            return false;
        }
        for ( uint32 index = 0; index < Internal::kBlockCount; ++index )
        {
            WAVEHDR& header       = _arrHeader[index];
            header                = WAVEHDR{};
            header.lpData         = reinterpret_cast<LPSTR>( _arrSample[index] );
            header.dwBufferLength = sizeof( _arrSample[index] );
            const bool bQueued    = _pfnPrepare( _handle, &header, sizeof( header ) ) == MMSYSERR_NOERROR &&
                                    _pfnAddBuffer( _handle, &header, sizeof( header ) ) == MMSYSERR_NOERROR;
            if ( bQueued == false )
            {
                close();
                return false;
            }
        }
        _nextBlock = 0;
        if ( _pfnStart( _handle ) != MMSYSERR_NOERROR )
        {
            close();
            return false;
        }
        return true;
    }

    void MicrophoneDeviceImpl::close()
    {
        _level = 0.0f;
        if ( _handle == nullptr )
            return;
        (void)_pfnReset( _handle ); // 닫는 길이라 결과는 보지 않는다 — 버퍼를 모두 돌려받는다
        for ( WAVEHDR& header : _arrHeader )
        {
            (void)_pfnRelease( _handle, &header, sizeof( header ) );
        }
        (void)_pfnClose( _handle );
        _handle = nullptr;
        // 녹음한 표본을 메모리에 남기지 않는다. `waveInReset` 이 세운 WHDR_DONE 도 함께 지운다.
        for ( WAVEHDR& header : _arrHeader )
        {
            header = WAVEHDR{};
        }
        Memory::set( _arrSample, 0, sizeof( _arrSample ) );
    }

    bool MicrophoneDeviceImpl::isOpen() const
    {
        return _handle != nullptr;
    }

    void MicrophoneDeviceImpl::poll( vector<int16>* pOutListSample )
    {
        if ( _handle == nullptr )
            return;
        float32 sum   = 0.0f;
        uint32  count = 0;
        // 버퍼는 넣은 순서대로 채워진다고 보고 그 순서로 비운다(배열 차례로 돌면 한 바퀴를 넘긴 뒤 소리가 뒤바뀐다).
        // 미확인: waveInAddBuffer 문서(https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-waveinaddbuffer)는 채우는 순서를 적지 않는다.
        for ( uint32 step = 0; step < MicrophoneDeviceInternal::kBlockCount; ++step )
        {
            WAVEHDR& header = _arrHeader[_nextBlock];
            if ( ( header.dwFlags & WHDR_DONE ) == 0 )
                break;
            const uint32 sampleCount = header.dwBytesRecorded / sizeof( int16 );
            MicrophoneDeviceInternal::accumulate( reinterpret_cast<const int16*>( header.lpData ), sampleCount, sum, count, pOutListSample );
            (void)_pfnAddBuffer( _handle, &header, sizeof( header ) ); // 실패하면 그 블록이 빠질 뿐이다
            _nextBlock = ( _nextBlock + 1 ) % MicrophoneDeviceInternal::kBlockCount;
        }
        MicrophoneDeviceInternal::applyLevel( sum, count, _level );
    }
#elif defined( SW_PLATFORM_LINUX )
    bool MicrophoneDeviceImpl::open()
    {
        _library = DynamicLibrary::loadSystem( "libasound.so.2" );
        if ( _library.isValid() == false )
            return false;
        _pfnOpen                  = reinterpret_cast<decltype( _pfnOpen )>( _library.findSymbol( "snd_pcm_open" ) );
        _pfnSetParams             = reinterpret_cast<decltype( _pfnSetParams )>( _library.findSymbol( "snd_pcm_set_params" ) );
        _pfnStart                 = reinterpret_cast<decltype( _pfnStart )>( _library.findSymbol( "snd_pcm_start" ) );
        _pfnRead                  = reinterpret_cast<decltype( _pfnRead )>( _library.findSymbol( "snd_pcm_readi" ) );
        _pfnRecover               = reinterpret_cast<decltype( _pfnRecover )>( _library.findSymbol( "snd_pcm_recover" ) );
        _pfnClose                 = reinterpret_cast<decltype( _pfnClose )>( _library.findSymbol( "snd_pcm_close" ) );
        const bool bOpenFunctions = _pfnOpen != nullptr && _pfnSetParams != nullptr && _pfnClose != nullptr;
        const bool bReadFunctions = _pfnStart != nullptr && _pfnRead != nullptr && _pfnRecover != nullptr;
        if ( bOpenFunctions == false || bReadFunctions == false )
            return false;
        using Internal = MicrophoneDeviceInternal;
        if ( _pfnOpen( &_pPCM, "default", Internal::kStreamCapture, Internal::kModeNonBlock ) < 0 )
        {
            _pPCM = nullptr;
            return false;
        }
        constexpr uint32 kLatencyMicroseconds = 100000;
        const bool       bStarted             = _pfnSetParams( _pPCM, Internal::kFormatS16Le, Internal::kAccessRwInterleaved, Internal::kChannelCount, Internal::kSampleRate, Internal::kAllowResample, kLatencyMicroseconds ) == 0 &&
                                                _pfnStart( _pPCM ) == 0;
        if ( bStarted == false )
        {
            close();
            return false;
        }
        return true;
    }

    void MicrophoneDeviceImpl::close()
    {
        _level = 0.0f;
        if ( _pPCM == nullptr )
            return;
        (void)_pfnClose( _pPCM ); // 닫는 길이라 결과는 보지 않는다
        _pPCM = nullptr;
        Memory::set( _arrSample, 0, sizeof( _arrSample ) ); // 녹음한 표본을 메모리에 남기지 않는다
    }

    bool MicrophoneDeviceImpl::isOpen() const
    {
        return _pPCM != nullptr;
    }

    void MicrophoneDeviceImpl::poll( vector<int16>* pOutListSample )
    {
        if ( _pPCM == nullptr )
            return;
        float32 sum   = 0.0f;
        uint32  count = 0;
        // 한 프레임에 쌓인 만큼만 읽는다(버퍼 수만큼이면 지연 100 ms 를 넘긴다)
        for ( uint32 block = 0; block < MicrophoneDeviceInternal::kBlockCount; ++block )
        {
            const int64 read = _pfnRead( _pPCM, _arrSample, MicrophoneDeviceInternal::kBlockSamples );
            if ( read == MicrophoneDeviceInternal::kWouldBlock || read == 0 )
                break;
            if ( read < 0 )
            {
                if ( _pfnRecover( _pPCM, static_cast<int32>( read ), MicrophoneDeviceInternal::kRecoverSilent ) == 0 )
                    (void)_pfnStart( _pPCM ); // 넘침 뒤 다시 잡는다. 실패하면 다음 읽기가 같은 길로 온다
                break;
            }
            MicrophoneDeviceInternal::accumulate( _arrSample, static_cast<uint32>( read ), sum, count, pOutListSample );
        }
        MicrophoneDeviceInternal::applyLevel( sum, count, _level );
    }
#elif defined( SW_PLATFORM_ANDROID )
    // AAudio 입력(콜백 없이 시한 0 읽기). 끊긴 스트림은 닫고 다음 open 이 다시 연다.
    // 출처: https://developer.android.com/ndk/guides/audio/aaudio/aaudio
    bool MicrophoneDeviceImpl::open()
    {
        using Internal = MicrophoneDeviceInternal;
        if ( Internal::requestRecordPermission( _bPermissionRequested ) == false )
            return false;
        AAudioStreamBuilder* pBuilder = nullptr;
        if ( AAudio_createStreamBuilder( &pBuilder ) != AAUDIO_OK )
            return false;
        AAudioStreamBuilder_setDirection( pBuilder, AAUDIO_DIRECTION_INPUT );
        AAudioStreamBuilder_setSharingMode( pBuilder, AAUDIO_SHARING_MODE_SHARED );
        AAudioStreamBuilder_setSampleRate( pBuilder, static_cast<int32_t>( Internal::kSampleRate ) );
        AAudioStreamBuilder_setChannelCount( pBuilder, Internal::kChannelCount );
        AAudioStreamBuilder_setFormat( pBuilder, AAUDIO_FORMAT_PCM_I16 );
        const aaudio_result_t result = AAudioStreamBuilder_openStream( pBuilder, &_pStream );
        (void)AAudioStreamBuilder_delete( pBuilder ); // 스트림을 연 뒤의 빌더 삭제 실패는 할 일이 없다
        if ( result != AAUDIO_OK )
        {
            _pStream = nullptr;
            return false;
        }
        const bool bFormat = AAudioStream_getSampleRate( _pStream ) == static_cast<int32_t>( Internal::kSampleRate ) &&
                             AAudioStream_getChannelCount( _pStream ) == Internal::kChannelCount && AAudioStream_getFormat( _pStream ) == AAUDIO_FORMAT_PCM_I16;
        if ( bFormat == false || AAudioStream_requestStart( _pStream ) != AAUDIO_OK )
        {
            close();
            return false;
        }
        return true;
    }

    void MicrophoneDeviceImpl::close()
    {
        _level = 0.0f;
        if ( _pStream == nullptr )
            return;
        (void)AAudioStream_requestStop( _pStream ); // 닫는 길이라 결과는 보지 않는다
        (void)AAudioStream_close( _pStream );
        _pStream = nullptr;
        Memory::set( _arrSample, 0, sizeof( _arrSample ) ); // 녹음한 표본을 메모리에 남기지 않는다
    }

    bool MicrophoneDeviceImpl::isOpen() const
    {
        return _pStream != nullptr;
    }

    void MicrophoneDeviceImpl::poll( vector<int16>* pOutListSample )
    {
        if ( _pStream == nullptr )
            return;
        float32 sum   = 0.0f;
        uint32  count = 0;
        for ( uint32 block = 0; block < MicrophoneDeviceInternal::kBlockCount; ++block )
        {
            const aaudio_result_t read = AAudioStream_read( _pStream, _arrSample, static_cast<int32_t>( MicrophoneDeviceInternal::kBlockSamples ), 0 );
            if ( read < 0 )
            {
                close(); // 장치가 바뀌었거나 빠졌다
                return;
            }
            if ( read == 0 )
                break;
            MicrophoneDeviceInternal::accumulate( _arrSample, static_cast<uint32>( read ), sum, count, pOutListSample );
        }
        MicrophoneDeviceInternal::applyLevel( sum, count, _level );
    }
#elif defined( SW_PLATFORM_WEB )
    // 권한 대화가 비동기라 open 은 요청을 시작하면 true 이고, 허락 전 · 거절 뒤에는 표본이 없다(거절을 프레임마다 되묻지 않는다).
    bool MicrophoneDeviceImpl::open()
    {
        _streamID = swMicrophoneStart( static_cast<int>( MicrophoneDeviceInternal::kSampleRate ) );
        return _streamID != 0;
    }

    void MicrophoneDeviceImpl::close()
    {
        _level = 0.0f;
        if ( _streamID == 0 )
            return;
        swMicrophoneStop( _streamID );
        _streamID = 0;
        Memory::set( _arrSample, 0, sizeof( _arrSample ) ); // 녹음한 표본을 메모리에 남기지 않는다
    }

    bool MicrophoneDeviceImpl::isOpen() const
    {
        return _streamID != 0;
    }

    void MicrophoneDeviceImpl::poll( vector<int16>* pOutListSample )
    {
        if ( _streamID == 0 )
            return;
        float32 sum   = 0.0f;
        uint32  count = 0;
        for ( uint32 block = 0; block < MicrophoneDeviceInternal::kBlockCount; ++block )
        {
            const int read = swMicrophoneRead( _streamID, _arrSample, static_cast<int>( MicrophoneDeviceInternal::kBlockSamples ) );
            if ( read <= 0 )
                break;
            MicrophoneDeviceInternal::accumulate( _arrSample, static_cast<uint32>( read ), sum, count, pOutListSample );
        }
        MicrophoneDeviceInternal::applyLevel( sum, count, _level );
    }
#else
    #error "Unsupported platform"
#endif

    MicrophoneDevice::MicrophoneDevice()
        : _impl{ make_unique<MicrophoneDeviceImpl>() }
    {
    }

    MicrophoneDevice::~MicrophoneDevice()
    {
        _impl->close();
    }

    bool MicrophoneDevice::hasConsent()
    {
        return gv_microphoneConsent;
    }

    bool MicrophoneDevice::open()
    {
        if ( hasConsent() == false )
        {
            _impl->close();
            return false;
        }
        return _impl->isOpen() || _impl->open();
    }

    void MicrophoneDevice::close()
    {
        _impl->close();
    }

    bool MicrophoneDevice::isOpen() const
    {
        return _impl->isOpen();
    }

    float32 MicrophoneDevice::pollLevel( vector<int16>* pOutListSample )
    {
        // 열린 뒤에 설정에서 동의를 거두면 그 자리에서 닫는다.
        if ( hasConsent() == false )
            _impl->close();
        _impl->poll( pOutListSample );
        return _impl->_level;
    }
} // namespace sw
