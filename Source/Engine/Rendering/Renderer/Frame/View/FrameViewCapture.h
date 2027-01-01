/**
 * @file FrameViewCapture.h
 * @brief 추가 뷰 하나의 HDR 장면 색을 CPU 로 되읽어 게임 스레드에 건넵니다. 실시간 반사 프로브(`RealtimeReflectionCapture`)가 면을 찍는 길입니다.
 * @details 게임 스레드는 찍을 그림마다 번호(`RenderViewRequest::_captureSerial`, 1 부터 커진다)를 붙인다. 렌더러는 그 번호의 그림을 한 번 그리고, 다음 프레임 셋업에서 톤맵하는 패스의
 *          원본(후처리 앞의 선형 HDR)을 되읽어 우편함(`FrameViewCaptureMailbox`)에 번호와 함께 올린다. 찍는 뷰는 프레임을 멈추지 않는다 - 되읽기가 끝날 때까지 다음 그림을 그리지 않을 뿐이다.
 *          언리얼 SceneCaptureCube(실시간)와 유니티 `ReflectionProbe` Realtime 은 GPU 에서 큐브를 거른다. 여기서는 다섯 백엔드가 큐브 렌더 타깃 · 밉 쓰기를 고르게 지원하지 않아
 *          에디터 베이크와 같은 CPU 접기를 쓴다(값이 비트까지 같은 길 하나).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferTicket.h"

namespace sw
{
    struct FrameViewTarget;

    class IRHIDevice;
    class RenderPipelineAsset;

    /** @brief 되읽은 그림 하나입니다(RGBA16F, 행 0 이 위). */
    struct FrameViewCaptureResult
    {
        vector<uint8> _bytes{};
        uint64        _serial{ 0 }; ///< 찍은 번호(`RenderViewRequest::_captureSerial`)
        uint32        _rowBytes{ 0 };
        uint32        _width{ 0 };
        uint32        _height{ 0 };
    };

    /**
     * @class FrameViewCaptureMailbox
     * @brief 렌더 스레드가 올린 그림을 게임 스레드가 가져가는 우편함입니다. 락은 그림 하나를 옮기는 동안만 잡습니다.
     */
    class SW_API FrameViewCaptureMailbox
    {
    public:
        /** @brief 그림을 올립니다. 가져가지 않은 앞 그림은 버립니다(찍기는 한 번에 하나라 앞 그림은 게임이 버린 번호다). */
        void publish( FrameViewCaptureResult&& result );
        /** @brief 번호 @p serial 의 그림이 왔으면 옮겨 주고 true 입니다. 다른 번호의 그림은 버립니다. */
        [[nodiscard]] bool take( uint64 serial, FrameViewCaptureResult& outResult );
        /** @brief 그려서 되읽기를 기다리는(또는 올린) 마지막 번호입니다. 되읽기가 실패하면 0 으로 돌아가 게임이 다시 요청합니다. */
        uint64 getDrawnSerial() const { return _drawnSerial.load(); }
        void   setDrawnSerial( uint64 serial ) { _drawnSerial.store( serial ); }

    private:
        mutex                          _mutex;
        FrameViewCaptureResult _result SW_GUARDED_BY( _mutex );
        atomic<uint64>                 _drawnSerial{ 0 };
    };

    /** @class FrameViewCapture @brief 파일 머리말 참고. 렌더 스레드의 셋업 단계(기록 전)에서만 씁니다. 찍는 뷰는 렌더러마다 하나입니다. */
    class SW_API FrameViewCapture
    {
    public:
        FrameViewCapture( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline );
        FrameViewCapture( const FrameViewCapture& )            = delete;
        FrameViewCapture& operator=( const FrameViewCapture& ) = delete;

        /**
         * @brief 되읽기를 한 걸음 나아가게 하고, 이번 프레임에 번호 @p serial 의 그림을 그려야 하면 true 입니다.
         * @details 이 뷰의 풀을 이번 프레임에 다시 만들기 전에 부른다 - 지난번 그린 첨부를 읽는다.
         */
        [[nodiscard]] bool update( const FrameViewTarget& view, uint64 serial );
        /** @brief 이번 프레임에 번호 @p serial 의 그림을 그립니다. 다음 `update` 가 되읽는다. */
        void markDrawn( uint64 serial );
        /** @brief 이번 프레임의 그림을 되읽지 않고 버립니다(머티리얼 PSO 를 만드는 중이라 빠진 배치가 있을 때). 같은 번호를 다시 그린다. */
        void discardDrawn();
        /** @brief 되읽는 중인 것을 버립니다(뷰의 첨부를 놓을 때). 아직 올리지 못한 그림은 다시 그린다. */
        void release();

        const shared_ptr<FrameViewCaptureMailbox>& getMailbox() const { return _pMailbox; }

    private:
        /** @brief 되읽는 중인 티켓을 봅니다. 아직이면 false 입니다. 끝났으면 올리고, 실패했으면 다시 그리게 둡니다. 이어서 `kMaxFailedReadbackCount` 번 실패하면 찍기를 끕니다. */
        [[nodiscard]] bool finishReadback();
        /** @brief 지난번 그린 첨부의 되읽기를 냅니다. 읽을 수 없는 첨부면 오류를 남기고 찍기를 끕니다. */
        void submitReadback( const FrameViewTarget& view );

    private:
        /// 이만큼 이어서 실패하면 잠깐의 실패가 아니다. 계속 그리면 갱신 없는 뷰 하나의 비용만 남는다.
        static constexpr uint32 kMaxFailedReadbackCount = 4;

    private:
        IRHIDevice* const&                  _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조한다(`FrameViewResources` 와 같다)
        const RenderPipelineAsset&          _pipeline;
        shared_ptr<FrameViewCaptureMailbox> _pMailbox;
        FrameViewCaptureResult              _pending;             ///< 되읽는 중인 그림의 번호 · 배치(바이트는 끝난 뒤 채운다)
        RHIFormat                           _pendingFormat;       ///< 되읽는 첨부의 형식 — 올릴 때는 늘 RGBA16F 로 편다
        RHITransferTicket                   _ticket;              ///< 되읽는 중인 티켓. 무효면 읽는 중이 아니다
        uint64                              _drawnSerial;         ///< 그렸고 아직 되읽기를 내지 않은 번호(0 = 없음)
        uint64                              _publishedSerial;     ///< 마지막으로 올린 번호
        uint32                              _failedReadbackCount; ///< 이어서 실패한 되읽기 수(성공하면 0)
        uint8                               _bUnsupported : 1;    ///< 첨부를 읽을 수 없어 찍지 않는다. 풀을 놓으면(파이프라인 교체) 다시 본다
    };
} // namespace sw
