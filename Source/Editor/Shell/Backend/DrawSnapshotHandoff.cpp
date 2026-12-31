#include "pch.h"

#include "Editor/Shell/Backend/DrawSnapshotHandoff.h"

#include "Core/Concurrency/thread.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/Duration.h"
#include "Core/Time/IClock.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 렌더 스레드를 기다리는 상한입니다. 한 프레임 안에 끝나는 기다림이라 이만큼 걸리면 렌더 스레드가 멈췄거나 `endRender` 를 빠뜨린 것이다.
         * @details 넘으면 슬롯 상태와 함께 멈춘다 — 그대로 돌면 UI 스레드가 CPU 를 다 쓰며 영원히 돈다. 언리얼의 렌더 스레드 응답 없음 검사(`FRenderCommandFence` 대기의 hang 보고)와 같은 자리다.
         */
        constexpr int64 kRenderStallLimitSeconds = 60;

        /**
         * @brief @p tryOnce 가 참을 낼 때까지 양보하며 기다립니다. 상한을 넘으면 @p pWait(기다린 약속)과 함께 멈춥니다.
         * @details 디버거가 붙어 있으면 상한을 다시 건다 — 중단점에 멈춘 렌더 스레드를 응답 없음으로 보지 않는다(언리얼 hang detector 도 디버거가 붙으면 쉰다).
         *          디버거 판정은 Linux 에서 파일을 읽으므로 상한이 지났을 때만 묻는다.
         */
        template <typename TryOnce>
        void waitForRenderThread( TryOnce&& tryOnce, const utf8* pWait )
        {
            const Duration limit    = Duration::fromSeconds( static_cast<float32>( kRenderStallLimitSeconds ) );
            Deadline       deadline = Deadline::after( ClockReference::realTime(), limit );
            while ( tryOnce() == false )
            {
                if ( deadline.isExpired() )
                {
                    if ( Process::isDebuggerPresent() == false )
                        FatalFormat::reportFatalError( "The render thread did not answer the editor draw snapshot handoff (%#) for %# s - it is hung or skipped endRender", pWait, kRenderStallLimitSeconds );
                    deadline = Deadline::after( ClockReference::realTime(), limit );
                }
                ThreadUtil::dispatchSentWindowMessages(); // 렌더 스레드의 표시가 창에 보낸 메시지를 이 스레드가 처리해야 끝날 수 있다
                ThreadUtil::yield();
            }
        }
    } // namespace

    DrawSnapshotHandoff::DrawSnapshotHandoff()
        : _publishedSlot{ 0 }
        , _renderingSlot{ kInvalidSlot }
        , _pendingCount{ 0 }
    {
    }

    uint32 DrawSnapshotHandoff::waitForWriteSlot() const
    {
        uint32 writeSlot = kInvalidSlot;
        waitForRenderThread( [this, &writeSlot]
        {
            scoped_lock<mutex> lock{ _mutex };
            // 게시 슬롯은 UI 스레드만 바꾸므로 이 값은 기다리는 동안 그대로다. 대기가 모든 슬롯을 채웠으면 이 슬롯이 가장 먼저 그릴 것이다.
            writeSlot = ( _publishedSlot + 1u ) % constant::render::kMaxFrameCountInFlight;
            return _renderingSlot != writeSlot && _pendingCount < constant::render::kMaxFrameCountInFlight;
        }, "waitForWriteSlot" );
        return writeSlot;
    }

    void DrawSnapshotHandoff::publish( uint32 slot )
    {
        scoped_lock<mutex> lock{ _mutex };
        _publishedSlot = slot;
        ++_pendingCount;
    }

    void DrawSnapshotHandoff::waitForIdle() const
    {
        waitForRenderThread( [this]
        { return isIdle(); }, "waitForIdle" );
    }

    uint32 DrawSnapshotHandoff::beginRender()
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _renderingSlot != kInvalidSlot )
            return _renderingSlot;
        if ( _pendingCount > 0 )
            --_pendingCount;
        // 뺀 뒤에 남은 수가 곧 이 슬롯과 게시 슬롯의 거리다. 기다리던 것이 없었으면 게시 슬롯이다.
        _renderingSlot = ( _publishedSlot + constant::render::kMaxFrameCountInFlight - _pendingCount ) % constant::render::kMaxFrameCountInFlight;
        return _renderingSlot;
    }

    void DrawSnapshotHandoff::endRender()
    {
        scoped_lock<mutex> lock{ _mutex };
        // 프레임 하나는 스냅샷 하나만 끝낸다. 이 프레임의 몫은 집은 슬롯이고, 없으면(`beginRender` 를 부르지 않았다) 가장 먼저 낸 게시다. 프레임 본문이 present 훅 전에
        // 멈춰 그리지 못했어도 끝낸다 — 남기면 UI 스레드가 쓸 슬롯을 기다리느라 다음 패킷을 내지 못하고, 렌더 스레드는 그 패킷을 기다린다.
        if ( _renderingSlot == kInvalidSlot && _pendingCount > 0 )
            --_pendingCount;
        _renderingSlot = kInvalidSlot;
    }

    void DrawSnapshotHandoff::abandon()
    {
        scoped_lock<mutex> lock{ _mutex };
        _renderingSlot = kInvalidSlot;
        _pendingCount  = 0;
    }

    bool DrawSnapshotHandoff::isIdle() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _renderingSlot == kInvalidSlot && _pendingCount == 0;
    }
} // namespace sw::editor
