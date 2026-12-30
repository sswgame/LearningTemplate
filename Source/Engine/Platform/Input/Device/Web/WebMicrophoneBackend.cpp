/**
 * @file WebMicrophoneBackend.cpp
 * @brief getUserMedia 로 녹음하는 웹 마이크 구현입니다. 브라우저 쪽 본문은 `WebMicrophone.js` 다.
 * @details 권한 대화가 비동기라 `open` 은 요청을 시작하면 true 이고, 허락 전 · 거절 뒤에는 표본이 없다(거절을 프레임마다 되묻지 않는다).
 */
#include "pch.h"

#include "Engine/Platform/Input/Device/IMicrophoneBackend.h"

// 브라우저 쪽 본문(Emscripten JS 라이브러리)은 메인(브라우저) 스레드로 넘겨 부른다(`__proxy: 'sync'`).
extern "C"
{
    int  swMicrophoneStart( int sampleRate );
    int  swMicrophoneRead( int streamID, int16* pSample, int capacity );
    void swMicrophoneStop( int streamID );
}

namespace sw
{
    namespace
    {
        class WebMicrophoneBackend final : public IMicrophoneBackend
        {
        public:
            WebMicrophoneBackend();

            [[nodiscard]] bool open() override;
            void               close() override;
            bool               isOpen() const override;
            void               poll( MicrophoneSampleSum& inoutSum ) override;

        private:
            int   _streamID; ///< JS 쪽 입력 번호(0 은 없음)
            int16 _arrSample[kBlockSamples];
        };

        WebMicrophoneBackend::WebMicrophoneBackend()
            : _streamID{ 0 }
            , _arrSample{}
        {
        }

        bool WebMicrophoneBackend::open()
        {
            _streamID = swMicrophoneStart( static_cast<int>( kSampleRate ) );
            return _streamID != 0;
        }

        void WebMicrophoneBackend::close()
        {
            if ( _streamID == 0 )
                return;
            swMicrophoneStop( _streamID );
            _streamID = 0;
            Memory::set( _arrSample, 0, sizeof( _arrSample ) ); // 녹음한 표본을 메모리에 남기지 않는다
        }

        bool WebMicrophoneBackend::isOpen() const
        {
            return _streamID != 0;
        }

        void WebMicrophoneBackend::poll( MicrophoneSampleSum& inoutSum )
        {
            if ( _streamID == 0 )
                return;
            for ( uint32 block = 0; block < kBlockCount; ++block )
            {
                const int read = swMicrophoneRead( _streamID, _arrSample, static_cast<int>( kBlockSamples ) );
                if ( read <= 0 )
                    break;
                inoutSum.add( _arrSample, static_cast<uint32>( read ) );
            }
        }
    } // namespace

    unique_ptr<IMicrophoneBackend> IMicrophoneBackend::createPlatformBackend()
    {
        return make_unique<WebMicrophoneBackend>();
    }
} // namespace sw
