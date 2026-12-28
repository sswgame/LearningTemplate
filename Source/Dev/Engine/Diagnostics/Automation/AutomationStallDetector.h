/**
 * @file AutomationStallDetector.h
 * @brief 진행 중인 조건(`AutomationReadiness`)의 진척 없음을 세는 시계 둘 — 프레임 횟수(`AutomationStallDetector`)와 벽시계(`AutomationStallWatchdog`) — 입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /** @brief 정지 시계 둘이 견주는 (조건 이름, 진척 수) 짝입니다. 이름은 등록의 정적 글이라 포인터로 견준다(프레임마다 글을 복사하지 않는다). */
    struct AutomationStallKey
    {
        const utf8* _pName{ nullptr };
        uint64      _value{ 0 };

        /** @brief 새 짝을 담고, 앞의 짝과 달랐으면 true 입니다. */
        bool update( const utf8* pName, uint64 value )
        {
            const bool bChanged = pName != _pName || value != _value;
            _pName              = pName;
            _value              = value;
            return bChanged;
        }
    };

    /**
     * @class AutomationStallDetector
     * @brief 진행 중인 조건의 진척 수가 그대로인 이어진 횟수를 셉니다(정지 시한 `Config/Dev/DevConfig.json:_scenarioRun` 의 `_stallFrames` 와 견준다). 기다리는 조건이 바뀌거나 진척이 바뀌면 0 부터다.
     */
    class AutomationStallDetector
    {
    public:
        /**
         * @brief 이번에 본 조건(@p pName — 기다리는 것이 없으면 nullptr)과 진척 @p progress 를 넣고, 진척 없이 이어진 횟수를 돌려줍니다.
         * @details 기다리는 것이 없으면 0 으로 되돌린다.
         */
        uint32 advance( const utf8* pName, uint64 progress )
        {
            if ( pName == nullptr )
            {
                reset();
                return 0;
            }
            _unchangedCount = _key.update( pName, progress ) ? 0 : _unchangedCount + 1;
            return _unchangedCount;
        }

        void reset()
        {
            _key            = AutomationStallKey{};
            _unchangedCount = 0;
        }

        [[nodiscard]] uint32 getUnchangedCount() const { return _unchangedCount; }

    private:
        AutomationStallKey _key{};
        uint32             _unchangedCount{ 0 };
    };

    /**
     * @class AutomationStallWatchdog
     * @brief `AutomationStallDetector` 의 벽시계판입니다 — 벽시계 감시 값(`SW_AUTOMATION_WALL_WATCH`)의 활동 수가 그대로인 초를 셉니다(정지 시한 `Config/Dev/DevConfig.json:_scenarioRun` 의 `_stallWall` 와 견준다).
     * @details 바깥 일은 프레임이 실시간보다 빨리 돌아 횟수로 셀 수 없다(1400 프레임이 1 초였다). 감시 값 이름은 등록의 정적 글이라 포인터로 견준다.
     */
    class AutomationStallWatchdog
    {
    public:
        /**
         * @brief 이번에 본 감시 값(@p pName, 기다리는 것이 없으면 nullptr) · 활동 수 @p activity · 지금 시각 @p now 를 넣고, 활동 수가 그대로인 시간을 돌려줍니다.
         * @details 감시 값이나 활동 수가 바뀌면 지금부터 다시 센다. 기다리는 것이 없으면 0 으로 되돌린다.
         */
        Duration advance( const utf8* pName, uint64 activity, MonotonicNanoseconds now )
        {
            if ( pName == nullptr )
            {
                reset();
                return Duration::zero();
            }
            if ( _key.update( pName, activity ) )
                _changed = now;
            return now - _changed;
        }

        void reset()
        {
            _key     = AutomationStallKey{};
            _changed = MonotonicNanoseconds{};
        }

    private:
        AutomationStallKey   _key{};
        MonotonicNanoseconds _changed{};
    };
} // namespace sw
