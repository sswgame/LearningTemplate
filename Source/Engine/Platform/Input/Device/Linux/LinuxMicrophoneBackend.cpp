/**
 * @file LinuxMicrophoneBackend.cpp
 * @brief ALSA 로 녹음하는 Linux 마이크 구현입니다. 라이브러리는 런타임에 올린다(머리가 없다).
 * @details 출처: https://www.alsa-project.org/alsa-doc/alsa-lib/group___p_c_m.html (snd_pcm_open NONBLOCK · set_params · readi · recover)
 */
#include "pch.h"

#include "Core/Module/DynamicLibrary.h"

#include "Engine/Platform/Input/Device/IMicrophoneBackend.h"

namespace sw
{
    namespace
    {
        class LinuxMicrophoneBackend final : public IMicrophoneBackend
        {
        public:
            LinuxMicrophoneBackend();

            [[nodiscard]] bool open() override;
            void               close() override;
            bool               isOpen() const override;
            void               poll( MicrophoneSampleSum& inoutSum ) override;

        private:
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

        private:
            DynamicLibrary _library;
            PFN_Open       _pfnOpen;
            PFN_SetParams  _pfnSetParams;
            PFN_Start      _pfnStart;
            PFN_Read       _pfnRead;
            PFN_Recover    _pfnRecover;
            PFN_Close      _pfnClose;
            void*          _pPCM;
            int16          _arrSample[kBlockSamples];
        };

        LinuxMicrophoneBackend::LinuxMicrophoneBackend()
            : _library{}
            , _pfnOpen{ nullptr }
            , _pfnSetParams{ nullptr }
            , _pfnStart{ nullptr }
            , _pfnRead{ nullptr }
            , _pfnRecover{ nullptr }
            , _pfnClose{ nullptr }
            , _pPCM{ nullptr }
            , _arrSample{}
        {
        }

        bool LinuxMicrophoneBackend::open()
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
            if ( _pfnOpen( &_pPCM, "default", kStreamCapture, kModeNonBlock ) < 0 )
            {
                _pPCM = nullptr;
                return false;
            }
            constexpr uint32 kLatencyMicroseconds = 100000;
            const bool       bStarted             = _pfnSetParams( _pPCM, kFormatS16Le, kAccessRwInterleaved, kChannelCount, kSampleRate, kAllowResample, kLatencyMicroseconds ) == 0 &&
                                                    _pfnStart( _pPCM ) == 0;
            if ( bStarted == false )
            {
                close();
                return false;
            }
            return true;
        }

        void LinuxMicrophoneBackend::close()
        {
            if ( _pPCM == nullptr )
                return;
            (void)_pfnClose( _pPCM ); // 닫는 길이라 결과는 보지 않는다
            _pPCM = nullptr;
            Memory::set( _arrSample, 0, sizeof( _arrSample ) ); // 녹음한 표본을 메모리에 남기지 않는다
        }

        bool LinuxMicrophoneBackend::isOpen() const
        {
            return _pPCM != nullptr;
        }

        void LinuxMicrophoneBackend::poll( MicrophoneSampleSum& inoutSum )
        {
            if ( _pPCM == nullptr )
                return;
            // 한 프레임에 쌓인 만큼만 읽는다(버퍼 수만큼이면 지연 100 ms 를 넘긴다)
            for ( uint32 block = 0; block < kBlockCount; ++block )
            {
                const int64 read = _pfnRead( _pPCM, _arrSample, kBlockSamples );
                if ( read == kWouldBlock || read == 0 )
                    break;
                if ( read < 0 )
                {
                    if ( _pfnRecover( _pPCM, static_cast<int32>( read ), kRecoverSilent ) == 0 )
                        (void)_pfnStart( _pPCM ); // 넘침 뒤 다시 잡는다. 실패하면 다음 읽기가 같은 길로 온다
                    break;
                }
                inoutSum.add( _arrSample, static_cast<uint32>( read ) );
            }
        }
    } // namespace

    unique_ptr<IMicrophoneBackend> IMicrophoneBackend::createPlatformBackend()
    {
        return make_unique<LinuxMicrophoneBackend>();
    }
} // namespace sw
