#include "pch.h"

#include "Engine/Platform/Input/Devices/MicrophoneDevice.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/Base/EnginePlatformHeaders.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include <mmsystem.h>
#endif

// 녹음 동의는 플레이어가 직접 켠다(기본 꺼짐). 장치가 이 값을 보므로 부르는 쪽이 확인을 빠뜨려도 열리지 않는다.
SW_GLOBAL_VARIABLE( bool, gv_microphoneConsent, false, "마이크 사용 동의 — 입김 입력과 음성 대화(다른 플레이어에게 전송) (사용자 설정 privacy.microphone)" );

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
} // namespace sw

namespace sw
{
    namespace
    {
        struct MicrophoneDeviceInternal
        {
            static constexpr uint32  kSampleRate    = 16000;
            static constexpr uint32  kBlockSamples  = kSampleRate / 20; ///< 50 ms
            static constexpr uint32  kBlockCount    = 4;
            static constexpr float32 kFullScale     = 32768.0f;
            static constexpr uint16  kChannelCount  = 1;
            static constexpr uint16  kBitsPerSample = 16;

#if defined( SW_PLATFORM_WINDOWS )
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
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
            // 녹음 구현이 없다
#else
    #error "Unsupported platform"
#endif

            static float32 computeSquareSum( const int16* pSample, uint32 count )
            {
                float32 sum = 0.0f;
                for ( uint32 index = 0; index < count; ++index )
                {
                    const float32 sample = static_cast<float32>( pSample[index] ) / kFullScale;
                    sum += sample * sample;
                }
                return sum;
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
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        // 녹음 구현이 없다
#else
    #error "Unsupported platform"
#endif
        float32 _level{ 0.0f };

        bool open();
        void close();
        bool isOpen() const;
        void poll( vector<int16>* pOutSamples );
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

    void MicrophoneDeviceImpl::poll( vector<int16>* pOutSamples )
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
            const int16* pSample     = reinterpret_cast<const int16*>( header.lpData );
            sum += MicrophoneDeviceInternal::computeSquareSum( pSample, sampleCount );
            count += sampleCount;
            if ( pOutSamples != nullptr )
                pOutSamples->insert( pOutSamples->end(), pSample, pSample + sampleCount );
            (void)_pfnAddBuffer( _handle, &header, sizeof( header ) ); // 실패하면 그 블록이 빠질 뿐이다
            _nextBlock = ( _nextBlock + 1 ) % MicrophoneDeviceInternal::kBlockCount;
        }
        if ( count > 0 )
            _level = MathUtil::sqrt( sum / static_cast<float32>( count ) );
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

    void MicrophoneDeviceImpl::poll( vector<int16>* pOutSamples )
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
            sum += MicrophoneDeviceInternal::computeSquareSum( _arrSample, static_cast<uint32>( read ) );
            count += static_cast<uint32>( read );
            if ( pOutSamples != nullptr )
                pOutSamples->insert( pOutSamples->end(), _arrSample, _arrSample + read );
        }
        if ( count > 0 )
            _level = MathUtil::sqrt( sum / static_cast<float32>( count ) );
    }
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    bool MicrophoneDeviceImpl::open()
    {
        return false; // shortcut: 녹음 권한 요청 창구가 없다, 모바일 · 웹에서 입김을 쓰는 콘텐츠가 생기면 AAudio 입력 · getUserMedia 를 단다
    }

    void MicrophoneDeviceImpl::close()
    {
    }

    bool MicrophoneDeviceImpl::isOpen() const
    {
        return false;
    }

    void MicrophoneDeviceImpl::poll( vector<int16>* /*pOutSamples*/ )
    {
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

    float32 MicrophoneDevice::pollLevel( vector<int16>* pOutSamples )
    {
        // 열린 뒤에 설정에서 동의를 거두면 그 자리에서 닫는다.
        if ( hasConsent() == false )
            _impl->close();
        _impl->poll( pOutSamples );
        return _impl->_level;
    }
} // namespace sw
