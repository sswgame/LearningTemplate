/**
 * @file WebAudioBackend.cpp
 * @brief 웹(브라우저) 오디오 장치 백엔드입니다. 믹서 스레드(pthread)가 엔진을 렌더해 공유 메모리 링 버퍼(SPSC `RingBuffer`)에 넣고,
 *        AudioWorklet 처리기(`WebAudioBackend.js`)가 브라우저 오디오 스레드에서 꺼내 출력합니다(단일 생산자 · 단일 소비자).
 * @details Wasm 메모리가 SharedArrayBuffer(`-pthread`)라 워클릿이 링을 그대로 읽는다 —
 *          페이지가 교차 출처 격리(COOP · COEP)여야 한다(`build-package --platform Web --serve` 의 서버가 준다, `Scripts/packaging/build_package.py`).
 *          엔진을 워클릿 안(Emscripten Wasm Audio Worklet)에서 돌리지 않는다 — 그 스레드는 pthread 가 아니라 엔진의 잠금 · 할당이 닿지 않고, 렌더가 128 프레임 기한을 넘기면 바로 끊긴다.
 *          Godot 웹(AudioWorklet + 링 버퍼, 스레드 판)과 같은 모양이다. Unity WebGL 은 자체 믹서 대신 브라우저 Web Audio 노드로 소리를 낸다(기억).
 *          장치 배치를 알 수 없어 스테레오로 알린다. 브라우저는 사용자 몸짓 전까지 AudioContext 를 멈춰 두므로 첫 클릭 · 키 · 터치에서 `resume` 한다 — 그 사이 링이 차면 믹서는 기다린다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/IAudioOutputDevice.h"
#include "Engine/Base/EngineThreadAccess.h"

#include <emscripten/atomic.h>
#include <emscripten/em_macros.h>

namespace sw
{
    struct WebAudioBackendImpl;

    /**
     * @class WebAudioBackend
     * @brief 웹 오디오 백엔드입니다.
     */
    class WebAudioBackend final : public IAudioOutputDevice
    {
    private:
        /** @brief 믹서가 한 번에 렌더해 넣는 프레임 수입니다(10.7 ms — ALSA 백엔드와 같다). */
        static constexpr uint32 kMixFrameCount = 512;
        /** @brief 링이 담는 프레임 수입니다(42.7 ms). 워클릿의 128 프레임 묶음 사이에 믹서가 늦어도 끊기지 않을 만큼 · 지연이 눈에 띄지 않을 만큼. */
        static constexpr uint32 kRingFrameCount = 2048;
        /** @brief 자리를 기다리다 정지 · 유실을 다시 보는 간격(나노초)입니다. 워클릿이 꺼낼 때마다 깨우므로 평소에는 닿지 않는다. */
        static constexpr int64 kWaitNanoseconds = 20'000'000;

    public:
        /** @brief 장치를 잡지 않은 채로 만듭니다. */
        explicit WebAudioBackend( AudioSubsystem& service );
        /** @brief 남은 것을 놓습니다. 출력 · 장치는 서비스가 먼저 내린다(`AudioSubsystem::~AudioSubsystem`). */
        ~WebAudioBackend() override;

        /** @brief 브라우저에 Web Audio(AudioContext · AudioWorklet)가 있는지 봅니다. 스테레오를 알립니다. */
        [[nodiscard]] bool openDevice( AudioOutputDeviceInfo& outDevice ) override;
        /** @brief 링 버퍼를 만들고 48 kHz AudioContext · 워클릿 노드를 연 뒤 믹서 스레드를 시작합니다. */
        [[nodiscard]] bool startOutput( AudioChannelLayout layout ) override;
        /** @brief 믹서 스레드를 멈추고 AudioContext 를 닫습니다. 링은 닫기가 끝난 뒤 브라우저 쪽이 놓습니다. */
        void stopOutput() override;
        /** @brief 출력을 멈춥니다(장치를 따로 잡지 않는다). */
        void closeDevice() override;
        /** @brief 워클릿이 공유 상태에 올린 언더런 수입니다. 스트림이 닫혀 있으면 0 입니다. */
        uint64 getUnderrunCount() const override;

    private:
        /** @brief 믹서 스레드 본문입니다. 링에 블록 하나만큼 자리가 날 때까지 기다렸다가 렌더해 넣습니다. */
        void runMixer( StopToken stopToken );

    private:
        AudioSubsystem&                 _service; ///< 이 장치가 당기는 서비스(엔진 · 유실 알림) — 서비스가 장치를 들고 먼저 내린다
        unique_ptr<WebAudioBackendImpl> _impl;    /**< 웹 전용 상태입니다. */
    };

    /**
     * @brief 믹서 스레드와 AudioWorklet 이 함께 보는 상태입니다. Wasm 메모리(SharedArrayBuffer) 안에 있다.
     * @details 워클릿은 AudioContext 를 닫은 뒤에도 한동안 `process` 를 돌 수 있다 — 그래서 이 상태는 C++ 가 지우지 않고, 닫기가 끝난 뒤 브라우저 쪽이
     *          `swWebAudioReleaseStream` 으로 돌려준다(그 전에 지우면 워클릿이 놓인 힙에 읽기 위치를 쓴다).
     */
    struct WebAudioStreamState
    {
        RingBuffer<float32, kRingDynamicCapacity, RingThreading::SingleProducerSingleConsumer> _ring;          ///< 믹서 스레드 → 워클릿 샘플(인터리브)입니다.
        atomic<uint32>                                                                         _status;        ///< 0 이면 흐른다. 브라우저 쪽이 출력을 잃으면(워클릿 오류 · 모듈 읽기 실패) 1 을 쓴다.
        atomic<uint32>                                                                         _underrunCount; ///< 소리가 흐르기 시작한 뒤 워클릿이 한 묶음을 다 채우지 못한 수다(남은 칸은 무음). 워클릿만 올린다.

        explicit WebAudioStreamState( uint32 capacity )
            : _ring{ capacity }
            , _status{ 0 }
            , _underrunCount{ 0 }
        {
        }
    };

    // 브라우저 쪽 본문은 WebAudioBackend.js(Emscripten JS 라이브러리)다. 메인(브라우저) 스레드로 넘겨 부른다(`__proxy: 'sync'`).
    extern "C"
    {
        int  swWebAudioIsAvailable();
        int  swWebAudioStart( uint32* pReadIndex, uint32* pWriteIndex, float32* pSample, uint32 capacity, uint32 channelCount, uint32 sampleRate, uint32* pStatus, uint32* pUnderrunCount, void* pState );
        void swWebAudioStop( int contextID );

        /** @brief (브라우저 메인 스레드) AudioContext 를 다 닫은 뒤 JS 가 공유 상태를 돌려준다 — 그때서야 워클릿이 링을 만지지 않는다. */
        EMSCRIPTEN_KEEPALIVE void swWebAudioReleaseStream( void* pState )
        {
            const unique_ptr<WebAudioStreamState> state( static_cast<WebAudioStreamState*>( pState ) );
        }
    }

    /** @brief 웹 백엔드의 상태 전부입니다. */
    struct WebAudioBackendImpl
    {
        vector<float32>      _listRender;   /**< 엔진이 렌더한 블록(인터리브)입니다. */
        thread               _mixerThread;  /**< 믹서 스레드입니다. */
        WebAudioStreamState* _pState;       /**< 열린 스트림의 공유 상태입니다. 닫으면 브라우저 쪽에 넘기고 비운다. */
        int32                _contextID;    /**< JS 쪽 AudioContext 번호입니다(0 은 없음). */
        uint32               _channelCount; /**< 스트림의 채널 수입니다. */

        WebAudioBackendImpl()
            : _listRender{}
            , _mixerThread{}
            , _pState{ nullptr }
            , _contextID{ 0 }
            , _channelCount{ 0 }
        {
        }
    };

    WebAudioBackend::WebAudioBackend( AudioSubsystem& service )
        : _service{ service }
        , _impl{ make_unique<WebAudioBackendImpl>() }
    {
    }

    WebAudioBackend::~WebAudioBackend()
    {
        // 서비스가 소멸자에서 출력 · 장치를 먼저 내린다(`AudioSubsystem::~AudioSubsystem`) — 여기서는 남은 것을 놓기만 한다.
    }

    bool WebAudioBackend::openDevice( AudioOutputDeviceInfo& outDevice )
    {
        if ( swWebAudioIsAvailable() == 0 )
        {
            SW_LOG_WARNING_ID( "WebAudioBackend.WebAudioUnavailable", "This browser has no AudioContext with AudioWorklet (or the page is not cross-origin isolated). Rendering offline." );
            return false;
        }
        // 브라우저는 스피커 배치를 알려 주지 않는다 — 스테레오로 알린다(`Auto` 는 스테레오, 명시 5.1 · 7.1 은 오류).
        outDevice = AudioOutputDeviceInfo::makeStereo();
        return true;
    }

    bool WebAudioBackend::startOutput( AudioChannelLayout layout )
    {
        const uint32                                                                            channelCount = AudioChannelLayoutInfo::getChannelCount( layout );
        unique_ptr<WebAudioStreamState>                                                         state        = make_unique<WebAudioStreamState>( kRingFrameCount * channelCount );
        RingBuffer<float32, kRingDynamicCapacity, RingThreading::SingleProducerSingleConsumer>& ring         = state->_ring;
        const int32                                                                             contextID    = swWebAudioStart( ring.getReadIndexAddress(), ring.getWriteIndexAddress(), ring.data(), ring.capacity(), channelCount, AudioBlockView::kSampleRate,
                                                                                                                                reinterpret_cast<uint32*>( &state->_status ), reinterpret_cast<uint32*>( &state->_underrunCount ), state.get() );
        if ( contextID == 0 )
        {
            // 워클릿을 만들기 전에 졌다 — 링을 읽는 쪽이 없으니 여기서 놓는다.
            SW_LOG_WARNING_ID( "WebAudioBackend.StartFailed", "Could not open a %# Hz AudioContext with %# channels (see the browser console). Rendering offline.", AudioBlockView::kSampleRate, channelCount );
            return false;
        }
        _impl->_pState       = state.release(); // 이제 링은 워클릿도 본다 — 놓는 것은 브라우저 쪽이다(`swWebAudioReleaseStream`)
        _impl->_contextID    = contextID;
        _impl->_channelCount = channelCount;
        _impl->_listRender.assign( static_cast<size_t>( kMixFrameCount ) * channelCount, 0.0f );
        _impl->_mixerThread = thread( EngineThreadAccess::getKey(), "WebAudioMixer", &WebAudioBackend::runMixer, this );
        SW_LOG_INFO_ID( "WebAudioBackend.StreamReady", "Web Audio stream ready (%# Hz, %# channels, ring %# frames). Sound starts after the first user gesture.", AudioBlockView::kSampleRate,
                        channelCount, kRingFrameCount );
        return true;
    }

    void WebAudioBackend::runMixer( StopToken stopToken )
    {
        WebAudioStreamState&                                                                    state   = *_impl->_pState;
        RingBuffer<float32, kRingDynamicCapacity, RingThreading::SingleProducerSingleConsumer>& ring    = state._ring;
        const uint32                                                                            samples = static_cast<uint32>( _impl->_listRender.size() );
        while ( stopToken.isStopRequested() == false )
        {
            if ( state._status.load( std::memory_order_acquire ) != 0 )
            {
                _service.getOutput().notifyLost(); // 서비스가 스트림을 닫고 오프라인으로 넘긴 뒤 다시 연다
                return;
            }
            const uint32 readIndex = emscripten_atomic_load_u32( ring.getReadIndexAddress() );
            if ( ring.capacity() - ring.size() < samples )
            {
                // 워클릿이 꺼낼 때마다 읽기 위치를 깨운다(`Atomics.notify`). 그 사이 값이 바뀌었으면 바로 돌아온다. 결과는 위 조건을 다시 보면 된다.
                (void)emscripten_atomic_wait_u32( ring.getReadIndexAddress(), readIndex, kWaitNanoseconds );
                continue;
            }
            _service.getEngine().render( _impl->_listRender.data(), kMixFrameCount );
            [[maybe_unused]] const uint32 pushed = ring.push( _impl->_listRender );
            SW_ASSERT( pushed == samples ); // 소비자는 자리를 늘리기만 하므로 위에서 본 자리가 그대로 있다
        }
    }

    void WebAudioBackend::stopOutput()
    {
        if ( _impl->_pState == nullptr )
            return;
        _impl->_mixerThread.request_stop();
        (void)emscripten_atomic_notify( _impl->_pState->_ring.getReadIndexAddress(), EMSCRIPTEN_NOTIFY_ALL_WAITERS ); // 자리를 기다리는 믹서를 깨운다(깨운 수는 볼 일이 없다)
        if ( _impl->_mixerThread.joinable() )
            _impl->_mixerThread.join();
        swWebAudioStop( _impl->_contextID ); // 닫기가 끝나면 브라우저 쪽이 공유 상태를 놓는다
        _impl->_pState    = nullptr;
        _impl->_contextID = 0;
    }

    uint64 WebAudioBackend::getUnderrunCount() const
    {
        return _impl->_pState != nullptr ? _impl->_pState->_underrunCount.load( std::memory_order_relaxed ) : 0u;
    }

    void WebAudioBackend::closeDevice()
    {
        stopOutput();
    }

    const AudioBackendAutoRegister s_webAudioBackendAutoRegister{ "WebAudioBackend", &AudioBackendAutoRegister::createBackend<WebAudioBackend> }; // 웹 클라이언트의 장치 백엔드(`AudioSubsystem::create` 가 등록표에서 고른다)
} // namespace sw
