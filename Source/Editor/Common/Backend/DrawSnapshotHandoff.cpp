#include "pch.h"

#include "Editor/Common/Backend/DrawSnapshotHandoff.h"

#include "Core/Base/Duration.h"
#include "Core/Concurrency/thread.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/Time/IClock.h"

namespace sw::editor
{
    namespace
    {
        struct DrawSnapshotHandoffInternal
        {
            /**
             * @brief 렌더 스레드를 기다리는 상한입니다. 한 프레임 안에 끝나는 기다림이라 이만큼 걸리면 렌더 스레드가 멈췄거나 `endRender` 를 빠뜨린 것이다.
             * @details 넘으면 슬롯 상태와 함께 멈춘다 — 그대로 돌면 UI 스레드가 CPU 를 다 쓰며 영원히 돈다(D4-10 B1). 언리얼의 렌더 스레드 응답 없음 검사(`FRenderCommandFence` 대기의 hang 보고)와 같은 자리다.
             */
            static constexpr int64 kRenderStallLimitSeconds = 60;

            /**
             * @brief @p tryOnce 가 참을 낼 때까지 양보하며 기다립니다. 상한을 넘으면 @p pWait(기다린 약속)과 함께 멈춥니다.
             * @details 디버거가 붙어 있으면 상한을 다시 건다 — 중단점에 멈춘 렌더 스레드를 응답 없음으로 보지 않는다(언리얼 hang detector 도 디버거가 붙으면 쉰다).
             *          디버거 판정은 Linux 에서 파일을 읽으므로 상한이 지났을 때만 묻는다.
             */
            template <typename TryOnce>
            static void waitForRenderThread( TryOnce&& tryOnce, const utf8* pWait )
            {
                const Duration limit    = Duration::fromSeconds( static_cast<float32>( kRenderStallLimitSeconds ) );
                Deadline       deadline = Deadline::after( SystemMonotonicClock::get(), limit );
                while ( tryOnce() == false )
                {
                    if ( deadline.isExpired() )
                    {
                        if ( Process::isDebuggerPresent() == false )
                            reportFatalError( "The render thread did not answer the editor draw snapshot handoff (%#) for %# s - it is hung or skipped endRender", pWait, kRenderStallLimitSeconds );
                        deadline = Deadline::after( SystemMonotonicClock::get(), limit );
                    }
                    ThreadUtil::yield();
                }
            }
        };
    } // namespace

    DrawSnapshotHandoff::DrawSnapshotHandoff()
        : _publishedSlot{ 0 }
        , _renderingSlot{ kInvalidSlot }
        , _bPublishedPending{ false }
        , _bDrawing{ false }
    {
    }

    uint32 DrawSnapshotHandoff::waitForWriteSlot() const
    {
        uint32 writeSlot = kInvalidSlot;
        DrawSnapshotHandoffInternal::waitForRenderThread( [this, &writeSlot]()
        {
            ScopedLock<mutex> lock{ _mutex };
            // 게시 슬롯은 UI 스레드만 바꾸므로 이 값은 기다리는 동안 그대로다. 렌더 스레드는 게시 슬롯만 집으므로 이 슬롯을 새로 집지 않는다.
            writeSlot = ( _publishedSlot + 1u ) % constant::render::kMaxFrameCountInFlight;
            return _renderingSlot != writeSlot;
        }, "waitForWriteSlot" );
        return writeSlot;
    }

    void DrawSnapshotHandoff::publish( uint32 slot )
    {
        DrawSnapshotHandoffInternal::waitForRenderThread( [this, slot]()
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _bPublishedPending )
                return false;
            _publishedSlot     = slot;
            _bPublishedPending = true;
            return true;
        }, "publish" );
    }

    void DrawSnapshotHandoff::waitForIdle() const
    {
        DrawSnapshotHandoffInternal::waitForRenderThread( [this]()
        { return isIdle(); }, "waitForIdle" );
    }

    uint32 DrawSnapshotHandoff::beginRender()
    {
        ScopedLock<mutex> lock{ _mutex };
        // 앞 프레임 끝이 미리 집어 둔 슬롯이 있으면 그것이 이 프레임의 몫이다 — 그 뒤에 낸 스냅샷은 게시 대기로 남아 이 프레임의 끝이 집는다(낸 차례대로 그린다).
        if ( _renderingSlot == kInvalidSlot )
        {
            _renderingSlot     = _publishedSlot;
            _bPublishedPending = false;
        }
        _bDrawing = true;
        return _renderingSlot;
    }

    void DrawSnapshotHandoff::endRender()
    {
        ScopedLock<mutex> lock{ _mutex };
        const bool        bDrew = _bDrawing;
        _bDrawing               = false;
        // 그린 프레임의 끝은 다음 렌더 프레임의 시작이다. 낸 스냅샷이 기다리고 있으면 여기서 집어 UI 스레드의 다음 게시를 푼다 — 다음 프레임의 `beginRender`(씬 기록 뒤)까지
        // 미루면 그동안 UI 스레드가 게시에 서 있고 게임 틱이 씬 기록과 겹치지 못한다.
        if ( bDrew && _bPublishedPending )
        {
            _renderingSlot     = _publishedSlot;
            _bPublishedPending = false;
            return;
        }
        // 이 프레임은 UI 를 그리지 않았다(프레임 본문이 present 훅 전에 멈췄다 — 렌더 스레드는 그래도 이것을 부른다). 낸 스냅샷(미리 집어 둔 것 포함)을 건너뛴 것으로 치고 푼다.
        // 풀지 않으면 UI 스레드가 게시에서 기다리느라 다음 패킷을 내지 못하고, 렌더 스레드는 그 패킷을 기다린다. 미리 집은 슬롯을 남기면 그리지 못하는 프레임이 이어질 때
        // `waitForIdle` 이 돌아오지 않는다.
        if ( bDrew == false )
            _bPublishedPending = false;
        _renderingSlot = kInvalidSlot;
    }

    void DrawSnapshotHandoff::abandon()
    {
        ScopedLock<mutex> lock{ _mutex };
        _renderingSlot     = kInvalidSlot;
        _bPublishedPending = false;
        _bDrawing          = false;
    }

    bool DrawSnapshotHandoff::isIdle() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _renderingSlot == kInvalidSlot && _bPublishedPending == false;
    }
} // namespace sw::editor
