/**
 * @file VirtualInputScript.h
 * @brief 프레임 번호에 묶은 이벤트 목록을 가진 가상 입력 원천입니다. "60 프레임에 E 누름, 61 에 뗌" 같은 입력을 적어 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Platform/Input/RawInputEvent.h"

namespace sw
{
    struct InputKey;

    /**
     * @class VirtualInputScript
     * @brief 이벤트를 프레임 번호 순서로 보관했다가 그 프레임에 냅니다. 같은 프레임의 이벤트는 더한 순서를 지킵니다.
     */
    class SW_API VirtualInputScript final : public IVirtualInputSource
    {
    public:
        VirtualInputScript();

        /** @brief @p frameIndex 에 이벤트 하나를 더합니다. */
        void addEvent( uint32 frameIndex, const RawInputEvent& rawEvent );
        /**
         * @brief @p startFrameIndex 에 시작한 입력 구간(누름 · 축 · 터치)을 끝내는 이벤트를 @p frameIndex 에 더합니다.
         * @details 구간의 시작이 이미 나갔으면 시계를 멈춰도(`delayEventsFrom`) 이 끝은 제 프레임에 난다 — 누른 길이는 실제 프레임이다.
         *          같은 키 · 버튼 · 축의 구간이 겹치면 마지막 구간의 끝만 난다. 먼저 시작한 구간의 끝이 나중 구간을 끊지 않는다.
         *          겹친 채 시작하는 구간은 사람이 다시 누르듯 먼저 떼고 다음 프레임에 누른다. 쥔 채로 두면 새 누름이 게임에 닿지 않는다(메뉴 한 칸 옮기기).
         */
        void addSpanEnd( uint32 frameIndex, const RawInputEvent& rawEvent, uint32 startFrameIndex );
        /** @brief 패드 축을 @p startFrameIndex 부터 @p holdFrameCount 프레임 동안 @p value 로 두고 0 으로 돌립니다(끝은 `addSpanEnd`). */
        void addGamepadAxisHold( uint32 startFrameIndex, uint32 holdFrameCount, uint16 axisIndex, float32 value, uint8 padIndex = 0 );
        /**
         * @brief @p frameIndex 에 누르고 @p holdFrameCount 프레임 뒤에 뗍니다(0 이면 같은 프레임에 떼며, 그래도 한 번 눌린 것으로 인정합니다).
         * @return 슬롯의 장치 종류나 번호를 이벤트로 만들 수 없으면 false 이며, 아무것도 더하지 않습니다.
         */
        [[nodiscard]] bool addTap( uint32 frameIndex, const InputKey& slot, uint32 holdFrameCount = 1 );
        /**
         * @brief @p frameIndex 부터 @p intervalFrameCount 프레임마다 @p count 번 누릅니다. 첫 누름이 나갔으면 시계를 멈춰도(`delayEventsFrom`) 나머지는 제 프레임에 난다.
         * @details 따로 더한 탭이면 조건 대기가 둘째 누름부터 대기 뒤로 밀어, 누른 수를 기다리는 조건이 영영 서지 않는다.
         */
        [[nodiscard]] bool addRepeatedTap( uint32 frameIndex, const InputKey& slot, uint32 holdFrameCount, uint32 count, uint32 intervalFrameCount );
        /**
         * @brief 슬롯 하나를 누르거나 뗍니다(키, 마우스 버튼, 패드 버튼). 이벤트로 만들 수 없는 슬롯이면 false 입니다.
         * @details 마우스 버튼은 그 프레임까지(같은 프레임이면 먼저 더한 것까지) 마지막 `addMousePosition` 위치에서 누른다. 없으면 (0, 0) 이다.
         *          OS 의 버튼 이벤트가 커서 위치를 싣는 것과 같다(버튼 이벤트가 커서를 옮긴다).
         */
        [[nodiscard]] bool addSlot( uint32 frameIndex, const InputKey& slot, bool bDown );
        /** @brief 마우스 이동량(픽셀)을 냅니다. `MouseRawDelta` 이벤트이며 위치는 건드리지 않습니다. */
        void addMouseDelta( uint32 frameIndex, float32 deltaX, float32 deltaY );
        /** @brief 커서를 창 클라이언트 픽셀 (@p x, @p y) 로 옮깁니다. `MouseMove` 이벤트이며 OS 커서 이동과 같고, 이동량도 생깁니다. */
        void addMousePosition( uint32 frameIndex, int32 x, int32 y );
        /**
         * @brief 패드를 가상 연결합니다. 가상 입력 세션의 패드는 끊긴 채 시작하고, 끊긴 패드의 스틱은 입력 맵 · 가상 커서가 읽지 않는다.
         * @details 패드를 쓰는 입력 단계(단추 · 축)는 그 패드를 먼저 연결해야 한다. 같은 연결 이벤트를 여러 번 내도 상태만 다시 정할 뿐이다.
         */
        void addGamepadConnection( uint32 frameIndex, uint8 padIndex = 0 );
        /** @brief 패드 축(스틱, 트리거) 값을 냅니다. 패드는 `addGamepadConnection` 으로 따로 연결한다. */
        void addGamepadAxis( uint32 frameIndex, uint16 axisIndex, float32 value, uint8 padIndex = 0 );
        /**
         * @brief @p firstFrameIndex 이후(포함)의 이벤트를 @p frameCount 프레임 뒤로 밉니다. 이미 낸 이벤트는 그대로입니다.
         * @details 시나리오가 조건을 기다리며 시계를 멈춰 두는 동안(`WaitUntil`) 입력 단계가 시나리오 프레임과 같은 프레임에 나도록 쓴다. 이미 시작한 되풀이 탭의 남은 누름도 밀지 않는다.
         *          누르기가 이미 나간 탭의 떼기는 밀지 않는다 — 누름 길이는 실제 프레임이다. 밀면 `<Tap>` 바로 뒤의 조건 대기 내내 키가 눌린 채였다
         *          (타일 걸음 마을 미니게임 pixeltown 의 걸음이 대기 동안 멈추지 않았다).
         */
        void delayEventsFrom( uint32 firstFrameIndex, uint32 frameCount );
        /** @brief 이벤트를 모두 지웁니다. */
        void clear();

        void emitFrame( uint32 frameIndex, vector<RawInputEvent>& outListEvent ) override;
        bool isFinished( uint32 frameIndex ) const override;
        /**
         * @brief 적은 이벤트를 모두 낸 뒤에도 쥔 채 남는 컨트롤(뗌 없는 누름 · 0 이 아닌 축 · 떼지 않은 손가락)이 있으면 true 입니다.
         * @details 쥔 컨트롤의 길게 누르기 · 선입력 만료는 실제 시간으로 센다(`InputMap::update`). 한 프레임에 게임 걸음을 여러 번 돌리면 그 발동이 1 배속과 다른 걸음에 난다 —
         *          자동화 실행기는 이것이 true 인 시나리오에 배속을 걸지 않는다.
         */
        [[nodiscard]] bool hasHeldControlAtEnd() const;
        /**
         * @brief @p frameIndex 에 새로 시작하는 컨트롤(누름 · 기울인 축 · 닿은 손가락)이 있으면 true 입니다. 앞서 시작한 입력의 나머지(뗌 · 되풀이 누름 · 손가락 이동)는 세지 않습니다.
         * @details 게임 입력이 막힌 프레임에 시작한 누름은 막힘이 풀린 뒤 쥔 채여도 새 누름이 아니다. 자동화 실행기가 그 프레임을 붙잡을지 정한다.
         */
        [[nodiscard]] bool hasControlStartingAt( uint32 frameIndex ) const;

        uint32 getEntryCount() const { return static_cast<uint32>( _listEntry.size() ); }

    private:
        /** @struct Entry @brief 프레임 하나에 낼 이벤트 하나입니다. */
        struct Entry
        {
            /** @brief 탭의 떼기가 아니면 이 값입니다. */
            static constexpr uint32 kNoPress = UINT32_MAX;

            uint32        _frameIndex{ 0 };
            RawInputEvent _event{};
            uint32        _pressFrameIndex{ kNoPress }; ///< 입력 구간의 끝(`addSpanEnd`: 탭의 떼기 · 축 되돌림 · 터치 떼기)이면 그 시작 프레임
            uint32        _firstFrameIndex{ kNoPress }; ///< 한 입력(구간 · 되풀이 탭)이 시작한 프레임. 이미 시작했으면 시계를 멈춰도 나머지는 제 시간에 난다(`delayEventsFrom`)
        };

        /** @brief 슬롯 하나의 누르기 · 떼기 이벤트를 만듭니다. 이벤트로 만들 수 없는 슬롯이면 false 입니다. */
        [[nodiscard]] bool tryMakeSlotEvent( uint32 frameIndex, const InputKey& slot, bool bDown, RawInputEvent& outEvent ) const;
        /** @brief 이벤트를 프레임 순서 자리에 넣고 그 위치를 돌려줍니다. */
        size_t insertEvent( uint32 frameIndex, const RawInputEvent& rawEvent );
        /** @brief 구간의 끝 @p endIndex 를 낼 때, 같은 키 · 버튼 · 축을 쥔 다른 구간이 아직 끝나지 않았는지입니다. 그러면 이 끝을 내지 않습니다. */
        bool isHeldByLaterSpan( size_t endIndex ) const;
        /** @brief 구간의 시작 @p startIndex 의 끝입니다. 시작이 아니면 null 입니다. */
        const Entry* findSpanEnd( size_t startIndex ) const;
        /** @brief 항목 @p startIndex 를 낼 때, 같은 키 · 버튼 · 축을 먼저 쥔 구간의 끝입니다. 없으면 null 입니다. */
        const Entry* findEarlierHold( size_t startIndex ) const;
        /** @brief @p frameIndex 까지 더한 마지막 커서 위치(`addMousePosition`)입니다. 없으면 (0, 0) 입니다. */
        int2 getPointerPosition( uint32 frameIndex ) const;

    private:
        vector<Entry>         _listEntry;              ///< 프레임 번호 순(같은 프레임은 더한 순)으로 정렬한 목록입니다. `addEvent` 가 위치를 찾아 넣습니다.
        vector<RawInputEvent> _listDelayedPress;       ///< 앞 구간을 뗀 다음 프레임에 낼 누름이다. 시계를 멈춰도(`delayEventsFrom`) 밀리지 않는다
        uint32                _delayedPressFrameIndex; ///< `_listDelayedPress` 를 낼 프레임이다
        uint32                _cursor;                 ///< 다음에 낼 항목입니다(프레임 번호가 되돌아가면 처음부터 찾습니다).
    };
} // namespace sw
