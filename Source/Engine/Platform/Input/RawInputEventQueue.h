/**
 * @file RawInputEventQueue.h
 * @brief 여러 스레드가 넣은 원시 입력 이벤트를 입력 프레임으로 갈라 꺼내는 `RawInputEventQueue` 를 선언합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Container/vector.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 원시 이벤트를 낸 쪽입니다. 배타 가상 입력은 `Platform`(OS · 창)의 것만 버린다. */
    ENUM()
    enum class RawInputEventOrigin : uint8
    {
        Platform, ///< OS · 창이 낸 이벤트다(`InputSubsystem::postRawEvent`)
        EditorUI, ///< 에디터 UI 가 넘긴 이벤트다(`InputSubsystem::postEditorRawEvent` — OS 입력이 아니라 배타 가상 입력이 버리지 않는다)
    };

    /**
     * @class RawInputEventQueue
     * @brief OS 창 스레드 · 폴러가 잠금 없이 넣고 `InputSubsystem::beginFrame` 이 프레임마다 비우는 원시 이벤트 큐입니다.
     * @details 이벤트마다 적용할 입력 프레임 번호와 출처를 함께 든다. 둘은 리플레이 파일에 쓰는 `RawInputEvent` 배치를 바꾸지 않게 큐의 칸에만 둔다.
     */
    class SW_API RawInputEventQueue
    {
    public:
        static constexpr uint32 kCapacity = 2048;

        RawInputEventQueue();

        /** @brief 이벤트에 지금 시각을 적어 입력 프레임 @p inputFrame 의 칸으로 넣습니다. 큐가 차면 버린 수를 세고 false 입니다. */
        bool enqueue( const RawInputEvent& rawEvent, uint32 inputFrame, RawInputEventOrigin origin );
        /**
         * @brief 지금 모으던 입력 프레임까지의 이벤트를 넣은 순서대로 @p outListEvent 에 담고 다음 프레임을 모으기 시작합니다. 뒤 프레임 번호가 붙은 칸은 그 프레임까지 남습니다.
         * @param bDropPlatformEvents true 면 OS 가 낸 이벤트(장치 · 포커스 · 글자)를 버린다(배타 가상 입력). 에디터 UI 가 넘긴 이벤트는 남긴다 — 시나리오가 ImGui 에 넣은 키가 같은 길로 닿는다.
         */
        void takeFrame( bool bDropPlatformEvents, vector<RawInputEvent>& outListEvent );
        /** @brief 큐가 차서 버린 이벤트 수를 돌려주고 0 으로 되돌립니다. */
        uint32 takeDroppedCount() { return _droppedCount.exchange( 0, std::memory_order_relaxed ); }
        /** @brief 넣은 이벤트를 뒤 프레임의 것까지 모두 버립니다. */
        void clear();

        /** @brief 지금 이벤트를 모으는 입력 프레임 번호입니다(1 부터). */
        uint32 getCollectingFrame() const { return _collectingFrame.load( std::memory_order_acquire ); }
        /** @brief 아직 꺼내지 않은 이벤트 수입니다. */
        uint32 getCount() const { return _queue.size(); }
        /** @brief 지금 시각을 이벤트 시각(`RawInputEvent::_timeMicroseconds`)으로 잽니다. 녹화 파일에 저장되는 칸이라 정수 마이크로초다. */
        static int64 measureNowMicroseconds();

    private:
        struct Entry
        {
            RawInputEvent       _event{};
            uint32              _inputFrame{ 0 };
            RawInputEventOrigin _origin{ RawInputEventOrigin::Platform };
        };

    private:
        ConcurrentQueue<Entry, kCapacity> _queue;
        atomic<uint32>                    _droppedCount;
        atomic<uint32>                    _collectingFrame;
        vector<Entry>                     _listTaken; ///< 큐에서 꺼낸 칸. 뒤 입력 프레임의 칸은 그 프레임까지 넣은 순서대로 남는다
    };
} // namespace sw
