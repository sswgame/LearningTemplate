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
        _renderingSlot     = _publishedSlot;
        _bPublishedPending = false;
        return _renderingSlot;
    }

    void DrawSnapshotHandoff::endRender()
    {
        ScopedLock<mutex> lock{ _mutex };
        // 이 프레임은 UI 를 그리지 않았다(프레임 본문이 present 훅 전에 멈췄다 — 렌더 스레드는 그래도 이것을 부른다). 낸 스냅샷을 건너뛴 것으로 치고 게시 대기를 푼다.
        // 풀지 않으면 UI 스레드가 게시에서 기다리느라 다음 패킷을 내지 못하고, 렌더 스레드는 그 패킷을 기다린다.
        if ( _renderingSlot == kInvalidSlot )
            _bPublishedPending = false;
        _renderingSlot = kInvalidSlot;
    }

    void DrawSnapshotHandoff::abandon()
    {
        ScopedLock<mutex> lock{ _mutex };
        _renderingSlot     = kInvalidSlot;
        _bPublishedPending = false;
    }

    bool DrawSnapshotHandoff::isIdle() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _renderingSlot == kInvalidSlot && _bPublishedPending == false;
    }
} // namespace sw::editor
