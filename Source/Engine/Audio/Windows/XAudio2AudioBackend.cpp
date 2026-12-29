/**
 * @file XAudio2AudioBackend.cpp
 * @brief Windows 오디오 출력입니다. XAudio2 소스 보이스 하나로, 엔진이 렌더한 float(레이아웃의 채널 수와 채널 마스크)를 스트리밍합니다.
 * @details 마스터링 보이스는 장치 채널 수 그대로 열고 채널 마스크를 서비스에 알린다(`openDevice`). 서비스가 정한 레이아웃으로 소스 보이스를 연다(`startOutput`).
 *
 * @note 믹스는 전부 엔진(`AudioEngine`)이 합니다. 이 백엔드는 장치를 열고, XAudio2 처리 스레드의 버퍼 끝 콜백에서 다음 버퍼를 렌더해 제출할 뿐입니다.
 *       공통 디코더가 다루지 않는 형식(MP3, ADPCM WAV)은 Media Foundation 대체 디코더로 디코드합니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/File/ByteRange.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/Audio/Asset/AudioPCM.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioRenderThread.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/IAudioOutputDevice.h"
#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Data/Content/AssetIO.h"

namespace sw
{
    struct XAudio2AudioBackendImpl;

    /**
     * @class XAudio2AudioBackend
     * @brief Windows 오디오 백엔드입니다.
     */
    class XAudio2AudioBackend final : public IAudioOutputDevice
    {
    public:
        /** @brief 장치를 잡지 않은 채로 만듭니다(대체 디코더만 겁니다). */
        explicit XAudio2AudioBackend( AudioSubsystem& service );
        /** @brief 남은 것을 놓습니다. 출력 · 장치는 서비스가 먼저 내린다(`AudioSubsystem::~AudioSubsystem`). */
        ~XAudio2AudioBackend() override;

        /** @brief COM, Media Foundation, XAudio2 를 초기화하고 장치 채널 수의 마스터링 보이스를 엽니다. 장치가 없으면 false 를 반환합니다. */
        [[nodiscard]] bool openDevice( AudioOutputDeviceInfo& outDevice ) override;
        /** @brief @p layout 형식(채널 마스크 포함)의 스트리밍 보이스를 열고 시작합니다. */
        [[nodiscard]] bool startOutput( AudioChannelLayout layout ) override;
        /** @brief 스트리밍 보이스를 멈추고 파괴합니다. */
        void stopOutput() override;
        /** @brief 스트리밍 보이스와 장치를 놓습니다. */
        void closeDevice() override;
        /** @brief XAudio2 의 글리치 수(`XAUDIO2_PERFORMANCE_DATA::GlitchesSinceEngineStarted`)입니다. 장치가 없으면 0 입니다. */
        uint64 getUnderrunCount() const override;

    private:
        AudioSubsystem&                     _service; ///< 이 장치가 당기는 서비스(엔진 · 유실 알림) — 서비스가 장치를 들고 먼저 내린다
        unique_ptr<XAudio2AudioBackendImpl> _impl;    /**< Windows 전용 상태입니다. */
    };

    namespace
    {
        struct XAudio2AudioBackendInternal
        {
            static constexpr int32 kDefaultSampleRate    = 44100;
            static constexpr int32 kDefaultBitsPerSample = 16;
            static constexpr int32 kFloatBitsPerSample   = 32;

            /** @brief 스트리밍 버퍼 하나의 길이(프레임)입니다. 10.7 ms 입니다. */
            static constexpr uint32 kStreamBufferFrameCount = 512;
            /** @brief 장치에 걸어 둘 버퍼 수입니다. 지연은 대략 (수 − 1) × 버퍼 길이입니다. */
            static constexpr uint32 kStreamBufferCount = 2;
            /** @brief 확장형 형식의 IEEE float 하위 형식(KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)입니다. ksmedia.h 를 끌어오지 않으려고 값을 적습니다. */
            static constexpr ::GUID kSubFormatIeeeFloat = {
                0x00000003,
                0x0000,
                0x0010,
                { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 }
            };

            /**
             * @brief Media Foundation · XAudio2 함수 표입니다. 처음 쓸 때 시스템 DLL 을 올려 한 번 채우고 프로세스 끝까지 둡니다.
             * @details 수명. 표는 DLL 마다 참조 하나(`LoadLibraryExW`)를 가지고(`_mfPlat` …) 프로세스 끝까지 놓지 않는다. 함수 포인터가 그 참조에 기대므로
             *          `GetModuleHandleW`(참조를 늘리지 않는다)로 빌린 모듈은 쓰지 않는다 — 다른 코드가 같은 DLL 을 내리면 포인터가 허공을 가리킨다.
             *          백엔드를 닫을 때 내리지 않는 이유: 대체 디코더(`decodeWithMediaFoundation`)는 클립 캐시의 워커 태스크가 백엔드와 무관하게 부르고,
             *          정적 소멸자 · `DllMain` 에서의 `FreeLibrary` 는 로더 잠금 아래라 금지다. 라이브러리 안의 전역 상태(Media Foundation 플랫폼 · COM)는
             *          `MFStartup`/`MFShutdown` · `CoInitializeEx`/`CoUninitialize` 쌍이 닫는다(장치 열기 · 닫기와 디코드 한 번마다 짝을 맞춘다).
             * @details import 라이브러리를 링크하지 않는다 — 없을 수 있는 DLL 이라(Media Foundation 이 빠진 Windows N) 일반 import 면 프로세스가
             *          뜨지 못하고, 지연 로드(/DELAYLOAD)는 lld 썽크가 첫 호출의 float 인자를 망가뜨려 쓰지 않는다.
             *          함수가 없으면 그 기능이 꺼진다(오프라인 렌더 · 대체 디코더 없음).
             */
            struct SystemAudioAPI
            {
                using PFN_MFStartup                          = HRESULT( WINAPI* )( ULONG, DWORD );
                using PFN_MFShutdown                         = HRESULT( WINAPI* )();
                using PFN_MFCreateMediaType                  = HRESULT( WINAPI* )( IMFMediaType** );
                using PFN_MFCreateSourceReaderFromByteStream = HRESULT( WINAPI* )( IMFByteStream*, IMFAttributes*, IMFSourceReader** );
                using PFN_MFCreateMFByteStreamOnStream       = HRESULT( WINAPI* )( IStream*, IMFByteStream** );
                using PFN_SHCreateMemStream                  = IStream*(WINAPI*)( const BYTE*, UINT );
                using PFN_XAudio2Create                      = HRESULT( WINAPI* )( IXAudio2**, UINT32, XAUDIO2_PROCESSOR );

                PFN_MFStartup                          _pfnMFStartup{ nullptr };
                PFN_MFShutdown                         _pfnMFShutdown{ nullptr };
                PFN_MFCreateMediaType                  _pfnMFCreateMediaType{ nullptr };
                PFN_MFCreateSourceReaderFromByteStream _pfnMFCreateSourceReaderFromByteStream{ nullptr };
                PFN_MFCreateMFByteStreamOnStream       _pfnMFCreateMFByteStreamOnStream{ nullptr };
                PFN_SHCreateMemStream                  _pfnSHCreateMemoryStream{ nullptr };
                PFN_XAudio2Create                      _pfnXAudio2Create{ nullptr };
                DynamicLibraryView                     _mfPlat{};      ///< mfplat.dll 참조(프로세스 끝까지)
                DynamicLibraryView                     _mfReadWrite{}; ///< mfreadwrite.dll 참조
                DynamicLibraryView                     _shlwapi{};     ///< shlwapi.dll 참조
                DynamicLibraryView                     _xAudio2{};     ///< xaudio2_9.dll 참조

                /** @brief Media Foundation 디코드에 필요한 함수가 모두 있으면 true 입니다. */
                bool hasMediaFoundation() const
                {
                    return _pfnMFStartup != nullptr && _pfnMFShutdown != nullptr && _pfnMFCreateMediaType != nullptr && _pfnMFCreateSourceReaderFromByteStream != nullptr &&
                           _pfnMFCreateMFByteStreamOnStream != nullptr && _pfnSHCreateMemoryStream != nullptr;
                }
            };

            /** @brief 참조를 가진 모듈 @p library 에서 @p pSymbol 을 찾습니다. 모듈이나 함수가 없으면 nullptr 입니다. */
            template <typename TFunction>
            static TFunction findSystemFunction( DynamicLibraryView library, const utf8* pSymbol )
            {
                return reinterpret_cast<TFunction>( library.findSymbol( pSymbol ) ); // 모듈이 없으면 nullptr
            }

            /** @brief System32 의 DLL 마다 참조를 하나씩 잡고 함수 표를 채웁니다. 없는 DLL · 함수는 nullptr 로 남깁니다. */
            static SystemAudioAPI loadSystemAudioAPI()
            {
                SystemAudioAPI api{};
                api._mfPlat               = DynamicLibrary::loadSystem( "mfplat.dll" ).leakForProcessLifetime(); // 함수 표가 프로세스 끝까지 쓴다
                api._mfReadWrite          = DynamicLibrary::loadSystem( "mfreadwrite.dll" ).leakForProcessLifetime();
                api._shlwapi              = DynamicLibrary::loadSystem( "shlwapi.dll" ).leakForProcessLifetime();
                api._xAudio2              = DynamicLibrary::loadSystem( "xaudio2_9.dll" ).leakForProcessLifetime();
                api._pfnMFStartup         = findSystemFunction<SystemAudioAPI::PFN_MFStartup>( api._mfPlat, "MFStartup" );
                api._pfnMFShutdown        = findSystemFunction<SystemAudioAPI::PFN_MFShutdown>( api._mfPlat, "MFShutdown" );
                api._pfnMFCreateMediaType = findSystemFunction<SystemAudioAPI::PFN_MFCreateMediaType>( api._mfPlat, "MFCreateMediaType" );
                api._pfnMFCreateSourceReaderFromByteStream =
                    findSystemFunction<SystemAudioAPI::PFN_MFCreateSourceReaderFromByteStream>( api._mfReadWrite, "MFCreateSourceReaderFromByteStream" );
                api._pfnMFCreateMFByteStreamOnStream = findSystemFunction<SystemAudioAPI::PFN_MFCreateMFByteStreamOnStream>( api._mfPlat, "MFCreateMFByteStreamOnStream" );
                api._pfnSHCreateMemoryStream         = findSystemFunction<SystemAudioAPI::PFN_SHCreateMemStream>( api._shlwapi, "SHCreateMemStream" );
                api._pfnXAudio2Create                = findSystemFunction<SystemAudioAPI::PFN_XAudio2Create>( api._xAudio2, "XAudio2Create" );
                return api;
            }

            /** @brief 함수 표입니다. 처음 부를 때 채운다(정적 지역 초기화라 여러 스레드가 함께 불러도 한 번). */
            static const SystemAudioAPI& getSystemAudioAPI()
            {
                static const SystemAudioAPI s_api = loadSystemAudioAPI();
                return s_api;
            }

            /**
             * @brief 부르는 스레드에서 COM 과 Media Foundation 이 초기화되어 있게 하는 RAII 도우미입니다. 디코드 한 번과 장치 열기 ~ 닫기(`XAudio2AudioBackendImpl::_comScope`)가 같이 쓴다.
             * @details 초기화 실패는 경고로 남긴다. 이미 다른 모드로 COM 을 연 스레드(`RPC_E_CHANGED_MODE`)는 그대로 쓰고 닫지 않는다.
             */
            struct ScopedThreadComAndMf
            {
                uint8                  _bCoInit  : 1;
                uint8                  _bMfInit  : 1;
                [[maybe_unused]] uint8 _reserved : 6;

                ScopedThreadComAndMf()
                    : _bCoInit{ SW_FALSE }
                    , _bMfInit{ SW_FALSE }
                    , _reserved{ 0 }
                {
                    const HRESULT hrCo = CoInitializeEx( nullptr, COINIT_MULTITHREADED );
                    if ( SUCCEEDED( hrCo ) )
                        _bCoInit = SW_TRUE;
                    else if ( hrCo != RPC_E_CHANGED_MODE )
                        SW_LOG_WARNING_ID( "XAudio2AudioBackend.CoInitializeExFailedX", "CoInitializeEx failed (0x%#).", Fmt( static_cast<uint32>( hrCo ), Format( 8, Format::Padding::Zero ).hex() ) );

                    const SystemAudioAPI& api = getSystemAudioAPI();
                    if ( api.hasMediaFoundation() == false )
                        return;
                    const HRESULT hrMf = api._pfnMFStartup( MF_VERSION, MFSTARTUP_FULL );
                    if ( SUCCEEDED( hrMf ) )
                        _bMfInit = SW_TRUE;
                    else
                        SW_LOG_WARNING_ID( "XAudio2AudioBackend.MFStartupFailedX", "MFStartup failed (0x%#).", Fmt( static_cast<uint32>( hrMf ), Format( 8, Format::Padding::Zero ).hex() ) );
                }

                ~ScopedThreadComAndMf()
                {
                    if ( _bMfInit == SW_TRUE )
                        getSystemAudioAPI()._pfnMFShutdown();
                    if ( _bCoInit == SW_TRUE )
                        CoUninitialize();
                }

                ScopedThreadComAndMf( const ScopedThreadComAndMf& )            = delete;
                ScopedThreadComAndMf& operator=( const ScopedThreadComAndMf& ) = delete;
            };

            /**
             * @brief 공통 디코더가 다루지 않는 형식(MP3, ADPCM WAV 등)을 Media Foundation 으로 16 비트 PCM 으로 디코드합니다. 클립 캐시의 대체 디코더입니다.
             * @details 바이트는 `AssetIO` 로 읽어 메모리 스트림으로 넘긴다 — 디스크 경로(URL)로 열면 팩으로 쿠킹한 빌드에서 열 파일이 없다.
             */
            static bool decodeWithMediaFoundation( const AssetID& assetID, AudioPCM& outPCM )
            {
                const string_view     path = assetID.view();
                const SystemAudioAPI& api  = getSystemAudioAPI();
                if ( api.hasMediaFoundation() == false )
                    return false; // Media Foundation 이 없는 Windows(N 에디션) — 공통 디코더가 못 푸는 형식은 재생하지 않는다
                vector<uint8> bytes;
                if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) == false || bytes.empty() )
                    return false;
                ScopedThreadComAndMf threadComScope;
                IStream*             pMemoryStream = api._pfnSHCreateMemoryStream( bytes.data(), static_cast<UINT>( bytes.size() ) );
                if ( pMemoryStream == nullptr )
                    return false;
                IMFByteStream* pByteStream{ nullptr };
                HRESULT        hr = api._pfnMFCreateMFByteStreamOnStream( pMemoryStream, &pByteStream );
                pMemoryStream->Release();
                if ( FAILED( hr ) || pByteStream == nullptr )
                    return false;
                // 원본 이름을 알려 주면 소스 리졸버가 확장자로 형식을 고른다(내용 추측만으로는 일부 형식을 못 고른다).
                IMFAttributes* pStreamAttributes{ nullptr };
                if ( SUCCEEDED( pByteStream->QueryInterface( IID_PPV_ARGS( &pStreamAttributes ) ) ) && pStreamAttributes != nullptr )
                {
                    const wstring originName = StringUtil::utf8ToUTF16( string( path ).c_str() );
                    pStreamAttributes->SetString( MF_BYTESTREAM_ORIGIN_NAME, originName.c_str() );
                    pStreamAttributes->Release();
                }
                IMFSourceReader* pReader{ nullptr };
                hr = api._pfnMFCreateSourceReaderFromByteStream( pByteStream, nullptr, &pReader );
                pByteStream->Release();
                if ( FAILED( hr ) || pReader == nullptr )
                    return false;

                IMFMediaType* pPartial{ nullptr };
                // 실패하면 pPartial 이 nullptr 인 채로 돌아온다. 결과를 보지 않으면 바로 널 역참조다.
                if ( FAILED( api._pfnMFCreateMediaType( &pPartial ) ) || pPartial == nullptr )
                {
                    pReader->Release();
                    return false;
                }
                pPartial->SetGUID( MF_MT_MAJOR_TYPE, MFMediaType_Audio );
                pPartial->SetGUID( MF_MT_SUBTYPE, MFAudioFormat_PCM );
                hr = pReader->SetCurrentMediaType( static_cast<DWORD>( MF_SOURCE_READER_FIRST_AUDIO_STREAM ), nullptr, pPartial );
                pPartial->Release();
                // PCM 으로 바꾸지 못하면 압축 바이트를 PCM 으로 읽게 된다
                if ( FAILED( hr ) )
                {
                    pReader->Release();
                    return false;
                }

                IMFMediaType* pNative{ nullptr };
                hr = pReader->GetCurrentMediaType( static_cast<DWORD>( MF_SOURCE_READER_FIRST_AUDIO_STREAM ), &pNative );
                if ( FAILED( hr ) || pNative == nullptr )
                {
                    pReader->Release();
                    return false;
                }
                AudioPCM pcm;
                pcm._channelCount  = static_cast<uint16>( MFGetAttributeUINT32( pNative, MF_MT_AUDIO_NUM_CHANNELS, 2 ) );
                pcm._sampleRate    = MFGetAttributeUINT32( pNative, MF_MT_AUDIO_SAMPLES_PER_SECOND, kDefaultSampleRate );
                pcm._bitsPerSample = static_cast<uint16>( MFGetAttributeUINT32( pNative, MF_MT_AUDIO_BITS_PER_SAMPLE, kDefaultBitsPerSample ) );
                pNative->Release();

                for ( ;; )
                {
                    DWORD           flags{ 0 };
                    IMFSample*      pSample{ nullptr };
                    IMFMediaBuffer* pBuffer{ nullptr };
                    hr = pReader->ReadSample( static_cast<DWORD>( MF_SOURCE_READER_FIRST_AUDIO_STREAM ), 0, nullptr, &flags, nullptr, &pSample );
                    // ERROR 깃발을 받으면 reader 를 더 부르지 않는다(성공 HRESULT 로도 온다). 중간에 진 읽기를 앞부분만의 성공으로 두지 않는다.
                    // https://learn.microsoft.com/en-us/windows/win32/api/mfreadwrite/ne-mfreadwrite-mf_source_reader_flag
                    if ( FAILED( hr ) || ( flags & MF_SOURCE_READERF_ERROR ) != 0 )
                    {
                        if ( pSample != nullptr )
                            pSample->Release();
                        pReader->Release();
                        return false;
                    }
                    if ( ( flags & MF_SOURCE_READERF_ENDOFSTREAM ) != 0 )
                        break;
                    if ( pSample == nullptr )
                        continue;
                    hr = pSample->ConvertToContiguousBuffer( &pBuffer );
                    pSample->Release();
                    // 버퍼가 없는 샘플(E_UNEXPECTED)에는 잃을 소리가 없다. 그 밖의 실패는 구간이 빠진 PCM 을 성공으로 두지 않는다.
                    // https://learn.microsoft.com/en-us/windows/win32/api/mfobjects/nf-mfobjects-imfsample-converttocontiguousbuffer
                    // https://learn.microsoft.com/en-us/windows/win32/api/mfobjects/nf-mfobjects-imfmediabuffer-lock
                    if ( hr == E_UNEXPECTED )
                        continue;
                    BYTE*      pData{ nullptr };
                    DWORD      currentLength = 0;
                    const bool bLocked       = SUCCEEDED( hr ) && pBuffer != nullptr && SUCCEEDED( pBuffer->Lock( &pData, nullptr, &currentLength ) );
                    if ( bLocked == false )
                    {
                        if ( pBuffer != nullptr )
                            pBuffer->Release();
                        pReader->Release();
                        return false;
                    }
                    const bool bFits = AudioPCM::kDecodeLimits.allowsAppendedBytes( pcm._listData.size(), currentLength );
                    if ( bFits && currentLength > 0 )
                        pcm._listData.insert( pcm._listData.end(), pData, pData + currentLength );
                    pBuffer->Unlock();
                    pBuffer->Release();
                    if ( bFits == false )
                    {
                        pReader->Release();
                        return false;
                    }
                }
                pReader->Release();
                if ( pcm._listData.empty() )
                    return false;
                outPCM = std::move( pcm );
                return true;
            }

            /**
             * @brief 스트리밍 보이스의 콜백입니다. 버퍼 하나가 끝날 때마다(XAudio2 처리 스레드) 렌더 스레드가 채운 링에서 다음 버퍼를 꺼내 제출합니다.
             */
            struct StreamCallback : public IXAudio2VoiceCallback
            {
                AudioRenderThread*   _pRenderThread{ nullptr }; ///< 앞서 렌더한 링 — 이 스레드는 믹스하지 않는다
                AudioSubsystem*      _pService{ nullptr };      ///< 보이스 오류를 알릴 곳(`notifyOutputLost`)
                IXAudio2SourceVoice* _pVoice{ nullptr };
                uint32               _channelCount{ 0 }; ///< 엔진 레이아웃의 채널 수다. 장치로 보내는 교차 버퍼의 프레임 크기다.
                vector<float32>      _listBuffer{};      ///< 버퍼 `kStreamBufferCount` 개를 이어 붙인 것이다.
                uint32               _nextBuffer{ 0 };
                StopSource           _stop;

                virtual ~StreamCallback() = default;

                /** @brief 다음 버퍼를 링에서 채워 제출합니다. */
                void submitNext()
                {
                    if ( _stop.isStopRequested() || _pVoice == nullptr )
                        return;
                    float32* pBuffer = _listBuffer.data() + static_cast<size_t>( _nextBuffer ) * kStreamBufferFrameCount * _channelCount;
                    _pRenderThread->read( pBuffer, kStreamBufferFrameCount );
                    XAUDIO2_BUFFER buffer{};
                    buffer.AudioBytes = static_cast<UINT32>( MathUtil::multiplySize( kStreamBufferFrameCount, _channelCount, sizeof( float32 ) ) );
                    buffer.pAudioData = reinterpret_cast<const BYTE*>( pBuffer );
                    (void)_pVoice->SubmitSourceBuffer( &buffer );
                    _nextBuffer = ( _nextBuffer + 1 ) % kStreamBufferCount;
                }

                void STDMETHODCALLTYPE OnVoiceProcessingPassStart( UINT32 ) noexcept override {}
                void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() noexcept override {}
                void STDMETHODCALLTYPE OnStreamEnd() noexcept override {}
                void STDMETHODCALLTYPE OnBufferStart( void* ) noexcept override {}
                void STDMETHODCALLTYPE OnBufferEnd( void* ) noexcept override { submitNext(); }
                void STDMETHODCALLTYPE OnLoopEnd( void* ) noexcept override {}
                void STDMETHODCALLTYPE OnVoiceError( void*, HRESULT ) noexcept override
                {
                    if ( _pService != nullptr )
                        _pService->notifyOutputLost();
                }
            };

            /**
             * @brief XAudio2 엔진 콜백입니다. 장치를 잃으면(헤드폰 뽑기 · 기본 장치 바뀜) XAudio2 가 `OnCriticalError` 를 부르고 보이스 처리를 멈춘다 — 서비스에 알려 오프라인으로 넘기고 다시 연다.
             * @details 등록하지 않으면 유실을 모른다. 콜백이 끊겨 렌더가 멈추고, 재생 끝남을 기다리는 게임 로직이 영영 기다린다.
             */
            struct EngineCallback : public IXAudio2EngineCallback
            {
                AudioSubsystem* _pService{ nullptr };

                virtual ~EngineCallback() = default;
                void STDMETHODCALLTYPE OnProcessingPassStart() noexcept override {}
                void STDMETHODCALLTYPE OnProcessingPassEnd() noexcept override {}
                void STDMETHODCALLTYPE OnCriticalError( HRESULT ) noexcept override
                {
                    if ( _pService != nullptr )
                        _pService->notifyOutputLost();
                }
            };
        };
    } // namespace

    /**
     * @brief XAudio2 백엔드의 상태 전부입니다. 헤더가 XAudio2 헤더를 끌어오지 않도록 여기 숨깁니다.
     */
    struct XAudio2AudioBackendImpl
    {
        AudioRenderThread                                           _renderThread;   /**< 엔진을 앞서 렌더하는 스레드입니다(콜백은 링만 읽는다). */
        XAudio2AudioBackendInternal::StreamCallback                 _callback;       /**< 스트리밍 콜백(버퍼 포함)입니다. */
        XAudio2AudioBackendInternal::EngineCallback                 _engineCallback; /**< 엔진 콜백(장치 유실)입니다. */
        IXAudio2*                                                   _pXAudio;        /**< XAudio2 엔진입니다. */
        IXAudio2MasteringVoice*                                     _pMasterVoice;   /**< 마스터링 보이스입니다(볼륨은 엔진의 master 버스가 맡는다). */
        IXAudio2SourceVoice*                                        _pStreamVoice;   /**< 엔진 출력을 흘리는 소스 보이스입니다. */
        optional<XAudio2AudioBackendInternal::ScopedThreadComAndMf> _comScope;       /**< 장치를 연 동안 게임 스레드의 COM · Media Foundation 초기화입니다(`openDevice` ~ `closeDevice`). */

        /** @brief 아직 아무 장치도 잡지 않은 상태로 둡니다. */
        explicit XAudio2AudioBackendImpl( AudioEngine& engine )
            : _renderThread{ engine }
            , _callback{}
            , _engineCallback{}
            , _pXAudio{ nullptr }
            , _pMasterVoice{ nullptr }
            , _pStreamVoice{ nullptr }
            , _comScope{}
        {
        }
    };

    XAudio2AudioBackend::XAudio2AudioBackend( AudioSubsystem& service )
        : _service{ service }
        , _impl{ make_unique<XAudio2AudioBackendImpl>( service.getEngine() ) }
    {
        _service.getEngine().getClipStore().setFallbackDecoder( &XAudio2AudioBackendInternal::decodeWithMediaFoundation );
    }

    // 서비스가 소멸자에서 출력 · 장치를 먼저 내린다(`AudioSubsystem::~AudioSubsystem`) — 여기서는 남은 것을 놓기만 한다.
    XAudio2AudioBackend::~XAudio2AudioBackend() = default;

    bool XAudio2AudioBackend::openDevice( AudioOutputDeviceInfo& outDevice )
    {
        _impl->_comScope.emplace();
        const XAudio2AudioBackendInternal::SystemAudioAPI& api = XAudio2AudioBackendInternal::getSystemAudioAPI();
        if ( api.hasMediaFoundation() == false )
            SW_LOG_WARNING_ID( "XAudio2AudioBackend.MediaFoundationNotAvailable", "Media Foundation is not available (mfplat.dll / mfreadwrite.dll) - clips the built-in decoders cannot read will not play." );

        if ( api._pfnXAudio2Create == nullptr )
        {
            SW_LOG_WARNING_ID( "XAudio2AudioBackend.XAudio2NotAvailableXaudio2", "XAudio2 is not available (xaudio2_9.dll). Rendering offline." );
            closeDevice();
            return false;
        }
        HRESULT hr = api._pfnXAudio2Create( &_impl->_pXAudio, 0, XAUDIO2_DEFAULT_PROCESSOR );
        if ( FAILED( hr ) || _impl->_pXAudio == nullptr )
        {
            SW_LOG_WARNING_ID( "XAudio2AudioBackend.XAudio2CreateFailedXRendering", "XAudio2Create failed (0x%#). Rendering offline.", Fmt( static_cast<uint32>( hr ), Format( 8, Format::Padding::Zero ).hex() ) );
            _impl->_pXAudio = nullptr;
            closeDevice();
            return false;
        }
        _impl->_engineCallback._pService = &_service;
        if ( FAILED( _impl->_pXAudio->RegisterForCallbacks( &_impl->_engineCallback ) ) )
            SW_LOG_WARNING_ID( "XAudio2AudioBackend.EngineCallbackFailed", "XAudio2 engine callbacks could not be registered - a lost device is not noticed" );
        // 마스터링 보이스는 장치의 채널 수 그대로 연다. 엔진 레이아웃은 그 채널 수와 마스크를 보고 서비스가 정한다(협상).
        hr = _impl->_pXAudio->CreateMasteringVoice( &_impl->_pMasterVoice, XAUDIO2_DEFAULT_CHANNELS, AudioBlockView::kSampleRate );
        if ( FAILED( hr ) || _impl->_pMasterVoice == nullptr )
        {
            // 출력 장치가 없는 기계(CI 러너, 서버, 원격 세션)는 고장이 아니다. 오프라인 렌더로 동작한다는 것만 알린다. 장치가 있는데 실패한 경우만 경고한다.
            if ( hr == HRESULT_FROM_WIN32( ERROR_NOT_FOUND ) )
                SW_LOG_INFO_ID( "XAudio2AudioBackend.NoAudioOutputDevice", "No audio output device (0x%#). Rendering offline.", Fmt( static_cast<uint32>( hr ), Format( 8, Format::Padding::Zero ).hex() ) );
            else
                SW_LOG_WARNING_ID( "XAudio2AudioBackend.CreateMasteringVoiceFailedXRendering", "CreateMasteringVoice failed (0x%#). Rendering offline.", Fmt( static_cast<uint32>( hr ), Format( 8, Format::Padding::Zero ).hex() ) );
            _impl->_pMasterVoice = nullptr;
            closeDevice();
            return false;
        }
        XAUDIO2_VOICE_DETAILS details{};
        _impl->_pMasterVoice->GetVoiceDetails( &details );
        DWORD channelMask = 0;
        if ( FAILED( _impl->_pMasterVoice->GetChannelMask( &channelMask ) ) )
            channelMask = 0; // 마스크를 모르는 장치는 Auto 에서 스테레오로, 명시 모드는 채널 수로만 판단한다
        outDevice._channelCount = details.InputChannels;
        outDevice._channelMask  = static_cast<uint32>( channelMask );
        SW_LOG_INFO_ID( "XAudio2AudioBackend.AudioDeviceChannelsMask", "Audio device: %# channels (mask 0x%#).", outDevice._channelCount, Fmt( outDevice._channelMask, Format().hex() ) );
        return true;
    }

    bool XAudio2AudioBackend::startOutput( AudioChannelLayout layout )
    {
        if ( _impl->_pXAudio == nullptr || _impl->_pMasterVoice == nullptr )
            return false;
        // 소스 형식에 레이아웃의 채널 마스크를 실어 XAudio2 가 스피커 자리대로 장치 채널에 잇게 한다(장치가 더 많은 채널을 가져도 같은 자리에 간다).
        const uint32         channelCount = AudioChannelLayoutInfo::getChannelCount( layout );
        WAVEFORMATEXTENSIBLE format{};
        format.Format.wFormatTag           = WAVE_FORMAT_EXTENSIBLE;
        format.Format.nChannels            = static_cast<WORD>( channelCount );
        format.Format.nSamplesPerSec       = AudioBlockView::kSampleRate;
        format.Format.wBitsPerSample       = XAudio2AudioBackendInternal::kFloatBitsPerSample;
        format.Format.nBlockAlign          = static_cast<WORD>( channelCount * sizeof( float32 ) );
        format.Format.nAvgBytesPerSec      = AudioBlockView::kSampleRate * format.Format.nBlockAlign;
        format.Format.cbSize               = sizeof( WAVEFORMATEXTENSIBLE ) - sizeof( WAVEFORMATEX );
        format.Samples.wValidBitsPerSample = XAudio2AudioBackendInternal::kFloatBitsPerSample;
        format.dwChannelMask               = AudioChannelLayoutInfo::getChannelMask( layout );
        format.SubFormat                   = XAudio2AudioBackendInternal::kSubFormatIeeeFloat;
        HRESULT hr                         = _impl->_pXAudio->CreateSourceVoice( &_impl->_pStreamVoice, &format.Format, 0, XAUDIO2_DEFAULT_FREQ_RATIO, &_impl->_callback );
        if ( FAILED( hr ) || _impl->_pStreamVoice == nullptr )
        {
            SW_LOG_WARNING_ID( "XAudio2AudioBackend.CreateSourceVoiceFailedXRendering", "CreateSourceVoice failed (0x%#). Rendering offline.", Fmt( static_cast<uint32>( hr ), Format( 8, Format::Padding::Zero ).hex() ) );
            _impl->_pStreamVoice = nullptr;
            return false;
        }

        XAudio2AudioBackendInternal::StreamCallback& callback = _impl->_callback;
        callback._pRenderThread                               = &_impl->_renderThread;
        callback._pService                                    = &_service;
        callback._pVoice                                      = _impl->_pStreamVoice;
        callback._channelCount                                = channelCount;
        callback._nextBuffer                                  = 0;
        callback._stop                                        = StopSource{};
        callback._listBuffer.assign( static_cast<size_t>( XAudio2AudioBackendInternal::kStreamBufferFrameCount ) * channelCount *
                                         XAudio2AudioBackendInternal::kStreamBufferCount,
                                     0.0f );
        // 렌더 스레드가 링을 채우고 이어 간다. 처음 버퍼들은 여기서 링에서 꺼내고, 이후는 버퍼가 끝날 때마다 콜백이 하나씩 꺼낸다.
        _impl->_renderThread.start( channelCount, XAudio2AudioBackendInternal::kStreamBufferFrameCount );
        for ( uint32 bufferIndex = 0; bufferIndex < XAudio2AudioBackendInternal::kStreamBufferCount; ++bufferIndex )
        {
            callback.submitNext();
        }
        hr = _impl->_pStreamVoice->Start( 0 );
        if ( FAILED( hr ) )
        {
            SW_LOG_WARNING_ID( "XAudio2AudioBackend.StartingXAudio2StreamFailed", "Starting the XAudio2 stream failed (0x%#).", Fmt( static_cast<uint32>( hr ), Format( 8, Format::Padding::Zero ).hex() ) );
            stopOutput();
            return false;
        }
        SW_LOG_INFO_ID( "XAudio2AudioBackend.XAudio2StreamReadyHz", "XAudio2 stream ready (%# Hz, %# channels, %# frames x %#).", AudioBlockView::kSampleRate, channelCount, XAudio2AudioBackendInternal::kStreamBufferFrameCount,
                        XAudio2AudioBackendInternal::kStreamBufferCount );
        return true;
    }

    void XAudio2AudioBackend::stopOutput()
    {
        // 콜백이 더 제출하지 않게 먼저 표시하고, 보이스를 파괴한다. DestroyVoice 는 처리 중인 콜백이 끝날 때까지 기다린다.
        _impl->_callback._stop.requestStop();
        if ( _impl->_pStreamVoice != nullptr )
        {
            (void)_impl->_pStreamVoice->Stop( 0 ); // 바로 아래에서 보이스를 파괴한다
            _impl->_pStreamVoice->DestroyVoice();
            _impl->_pStreamVoice = nullptr;
        }
        _impl->_callback._pVoice = nullptr;
        _impl->_renderThread.stop(); // 콜백이 더 오지 않는다 — 이 뒤로는 엔진을 렌더하는 스레드가 없다
    }

    void XAudio2AudioBackend::closeDevice()
    {
        stopOutput();
        if ( _impl->_pMasterVoice != nullptr )
        {
            _impl->_pMasterVoice->DestroyVoice();
            _impl->_pMasterVoice = nullptr;
        }
        if ( _impl->_pXAudio != nullptr )
        {
            _impl->_pXAudio->UnregisterForCallbacks( &_impl->_engineCallback );
            _impl->_pXAudio->Release();
            _impl->_pXAudio = nullptr;
        }
        _impl->_comScope.reset();
    }

    uint64 XAudio2AudioBackend::getUnderrunCount() const
    {
        if ( _impl->_pXAudio == nullptr )
            return 0;
        XAUDIO2_PERFORMANCE_DATA performance{};
        _impl->_pXAudio->GetPerformanceData( &performance );
        return performance.GlitchesSinceEngineStarted + _impl->_renderThread.getUnderrunCount();
    }

    SW_REGISTER_AUDIO_BACKEND( XAudio2AudioBackend ); // Windows 클라이언트의 장치 백엔드(`AudioSubsystem::create` 가 등록표에서 고른다)
} // namespace sw
