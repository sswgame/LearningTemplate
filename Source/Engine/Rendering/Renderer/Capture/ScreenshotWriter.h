/**
 * @file ScreenshotWriter.h
 * @brief 렌더 스레드가 그린 프레임을 사진으로 읽어 워커에 쓰기를 맡깁니다. 패킷이 실은 사진과 실행 중 요청(우편함)을 함께 맡습니다.
 * @details 그 프레임의 그림은 `endFrame` 직후에만 있어 GPU 읽기는 렌더 스레드가 하고, 풀기 · 인코딩 · 파일 쓰기는 워커가 한다(언리얼 `FScreenshotRequest` 도 읽은 픽셀을 파일로 쓰는 일은 비동기 작업이다).
 *          예전에는 장마다 렌더 스레드(인라인 제출이면 게임 스레드)에서 써 다음 프레임이 그만큼 늦었다. 쓰는 중인 파일은 엔진 종료가 모듈을 내리기 전에 태스크를 모두 기다려 끝낸다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"

namespace sw
{
    class IFrameCapture;

    /**
     * @class ScreenshotWriter
     * @brief 렌더 스레드의 사진 몫입니다. `RenderThread` 가 값으로 들고 프레임 본문이 `beginFrame` → (그리기) → `writePacketScreenshot` → `writeRequestedScreenshot` 차례로 부릅니다.
     * @details 시나리오 깃발만 게임 스레드가 쓰고 나머지는 패킷을 실행하는 스레드가 만진다. 캡처(@p pCapture)는 개발 도구가 없는 구성(배포 · 전용 서버)에서 nullptr 이고, 그때 사진은 "쓰지 못함" 으로 끝난다.
     */
    class ScreenshotWriter
    {
    public:
        /** @brief 받은 요청이 없는 상태로 만듭니다. */
        ScreenshotWriter();
        /** @brief 쓰는 중인 사진을 기다립니다(워커가 우편함을 가리킨다). */
        ~ScreenshotWriter();

        ScreenshotWriter( const ScreenshotWriter& )            = delete;
        ScreenshotWriter& operator=( const ScreenshotWriter& ) = delete;

        /**
         * @brief 우편함의 요청(`requestScreenshot`)을 이번 프레임의 작업으로 받고, Present 캡처를 켤지 정합니다. 프레임 본문 앞에서 부릅니다.
         * @details 사진을 찍을 때만(시나리오 실행 · Present 요청 · 패킷이 실은 사진) Present 결과를 텍스처로 받아 둔다. 전체 화면 복사가 한 번 더 들어가므로 프레임마다 맞춘다.
         *          캡처를 읽는 쪽이 셋이라 켜는 판정도 여기 하나에서 셋을 다 본다 — 패킷 사진을 빼면 시나리오 깃발 없이 맡긴 사진(사진 모드)이 빈 캡처를 읽었다.
         */
        void beginFrame( IFrameCapture* pCapture, bool bPacketScreenshot );
        /**
         * @brief 패킷이 실은 사진(`ScreenshotRequestQueueSubsystem::requestForNextPacket` — 자동화 `<Screenshot>` 등)을 읽어 워커에 넘깁니다. 실은 것이 없으면 아무것도 하지 않습니다. `endFrame` 뒤에 부릅니다.
         * @details 이 패킷(그 게임 프레임)이 그린 이미지를 찍는다. 대기 프레임 규칙은 적용하지 않는다(맡긴 쪽이 시점을 정했다). 기다리는 쪽(시나리오 `<Pass/>`)은 처리 수로 끝을 안다.
         * @param screenshot 워커에 넘기면 비고, 읽지 못하면 남아 부른 쪽을 나갈 때 "쓰지 못함" 으로 알린다.
         * @param bGraphDrew 그래프가 이 프레임을 그렸는지입니다. 그리지 않은 프레임의 캡처 텍스처에는 지난 프레임의 그림이 있어 쓰지 않는다(시나리오가 앞 씬의 그림을 통과로 봤을 자리).
         * @param bFromBackBuffer Present 캡처 대신 표시 앞에 뜬 스왑체인 이미지 사본(`IFrameCapture::recordBackBufferCopy`)을 읽습니다.
         */
        void writePacketScreenshot( const IFrameCapture* pCapture, PacketScreenshotClaim& screenshot, bool bGraphDrew, bool bFromBackBuffer );
        /** @brief 받은 실행 중 요청(`requestScreenshot`: 개발 명령 screenshot, 에디터 버튼)을 이번 프레임에 쓸 차례면 읽어 워커에 넘깁니다. `endFrame` 뒤에 부릅니다. */
        void writeRequestedScreenshot( const IFrameCapture* pCapture, bool bGraphDrew );

        /** @brief 자동화 시나리오 동안 Present 캡처를 켜 둡니다(스크린샷 패킷이 언제 올지 모른다). 게임 스레드에서 부릅니다. */
        void setScenarioCaptureEnabled( bool bEnabled ) { _bScenarioCaptureEnabled.store( bEnabled, std::memory_order_release ); }
        /** @brief 시나리오가 Present 캡처를 켜 두었으면 true 입니다. 어느 스레드에서 읽어도 됩니다. */
        bool isScenarioCaptureEnabled() const { return _bScenarioCaptureEnabled.load( std::memory_order_acquire ); }

    private:
        /** @brief 우편함의 요청 하나를 받습니다. 앞 요청이 남았거나 워커가 쓰는 중이면 꺼내지 않습니다. */
        void takeRequest();

    private:
        atomic<bool>               _bScenarioCaptureEnabled;
        uint32                     _requestWaitFrames;   ///< 쓰기 전에 더 그릴 프레임 수(캡처를 켠 프레임은 비어 있을 수 있다)
        ScreenshotRequest          _request;             ///< 받은 실행 중 요청. 표(`_ticket`)가 0 이면 요청이 없다. `_texture` 가 0 이면 Present 캡처다
        shared_ptr<atomic<uint32>> _pInFlightWriteCount; ///< 워커가 쓰는 중인 실행 중 요청 수(잡이 같이 든다). 0 이 아니면 다음 요청을 꺼내지 않는다
        TaskGroupHandle            _writeTaskGroup;      ///< 낸 쓰기. 소멸자가 기다린다
    };
} // namespace sw
