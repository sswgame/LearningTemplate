/**
 * @file WindowsMicrophoneBackend.cpp
 * @brief waveIn 으로 녹음하는 Windows 마이크 구현입니다.
 * @details 출처: https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-waveinopen (CALLBACK_NULL 로 열고 WHDR_DONE 을 폴링한다)
 */
#include "pch.h"

#include "Core/Module/DynamicLibrary.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Platform/Input/Device/IMicrophoneBackend.h"

#include <mmsystem.h>

namespace sw
{
    namespace
    {
        class WindowsMicrophoneBackend final : public IMicrophoneBackend
        {
        public:
            WindowsMicrophoneBackend();

            [[nodiscard]] bool open() override;
            void               close() override;
            bool               isOpen() const override;
            void               poll( MicrophoneSampleSum& inoutSum ) override;

        private:
            static constexpr uint16 kBitsPerSample = 16;

            using PFN_Open      = decltype( &::waveInOpen );
            using PFN_Prepare   = decltype( &::waveInPrepareHeader );
            using PFN_Release   = decltype( &::waveInUnprepareHeader );
            using PFN_AddBuffer = decltype( &::waveInAddBuffer );
            using PFN_Start     = decltype( &::waveInStart );
            using PFN_Reset     = decltype( &::waveInReset );
            using PFN_Close     = decltype( &::waveInClose );

        private:
            DynamicLibrary _library;
            PFN_Open       _pfnOpen;
            PFN_Prepare    _pfnPrepare;
            PFN_Release    _pfnRelease;
            PFN_AddBuffer  _pfnAddBuffer;
            PFN_Start      _pfnStart;
            PFN_Reset      _pfnReset;
            PFN_Close      _pfnClose;
            HWAVEIN        _handle;
            uint32         _nextBlock; ///< 다음에 채워져 나올 버퍼(넣은 순서)
            WAVEHDR        _arrHeader[kBlockCount];
            int16          _arrSample[kBlockCount][kBlockSamples];
        };

        WindowsMicrophoneBackend::WindowsMicrophoneBackend()
            : _library{}
            , _pfnOpen{ nullptr }
            , _pfnPrepare{ nullptr }
            , _pfnRelease{ nullptr }
            , _pfnAddBuffer{ nullptr }
            , _pfnStart{ nullptr }
            , _pfnReset{ nullptr }
            , _pfnClose{ nullptr }
            , _handle{ nullptr }
            , _nextBlock{ 0 }
            , _arrHeader{}
            , _arrSample{}
        {
        }

        bool WindowsMicrophoneBackend::open()
        {
            _library = DynamicLibrary::loadSystem( "winmm.dll" );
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
            format.nChannels       = kChannelCount;
            format.nSamplesPerSec  = kSampleRate;
            format.wBitsPerSample  = kBitsPerSample;
            format.nBlockAlign     = sizeof( int16 );
            format.nAvgBytesPerSec = kSampleRate * sizeof( int16 );
            if ( _pfnOpen( &_handle, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL ) != MMSYSERR_NOERROR )
            {
                _handle = nullptr;
                return false;
            }
            for ( uint32 index = 0; index < kBlockCount; ++index )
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

        void WindowsMicrophoneBackend::close()
        {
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

        bool WindowsMicrophoneBackend::isOpen() const
        {
            return _handle != nullptr;
        }

        void WindowsMicrophoneBackend::poll( MicrophoneSampleSum& inoutSum )
        {
            if ( _handle == nullptr )
                return;
            // 버퍼는 넣은 순서대로 채워진다고 보고 그 순서로 비운다(배열 차례로 돌면 한 바퀴를 넘긴 뒤 소리가 뒤바뀐다).
            // 미확인: waveInAddBuffer 문서(https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-waveinaddbuffer)는 채우는 순서를 적지 않는다.
            for ( uint32 step = 0; step < kBlockCount; ++step )
            {
                WAVEHDR& header = _arrHeader[_nextBlock];
                if ( ( header.dwFlags & WHDR_DONE ) == 0 )
                    break;
                const uint32 sampleCount = header.dwBytesRecorded / sizeof( int16 );
                inoutSum.add( reinterpret_cast<const int16*>( header.lpData ), sampleCount );
                (void)_pfnAddBuffer( _handle, &header, sizeof( header ) ); // 실패하면 그 블록이 빠질 뿐이다
                _nextBlock = ( _nextBlock + 1 ) % kBlockCount;
            }
        }
    } // namespace

    unique_ptr<IMicrophoneBackend> IMicrophoneBackend::createPlatformBackend()
    {
        return make_unique<WindowsMicrophoneBackend>();
    }
} // namespace sw
