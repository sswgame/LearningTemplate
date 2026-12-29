/**
 * @file AutomationTimeline.h
 * @brief 시나리오 한 판의 벽시계가 어디에 쓰였는지 프레임 종류별로 모읍니다 — 고정 프레임 대기가 실제로 얼마나 드는지 보고(`timeline`)로 남깁니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @enum AutomationFrameType
     * @brief 실행기가 본 프레임 하나가 무엇을 하느라 지났는지입니다. 프레임마다 정확히 하나로 센다. 글(`Text`)은 보고 JSON 의 키다.
     */
    ENUM()
    enum class AutomationFrameType : uint8
    {
        Start          ENUMERATOR( Text = "start" ),          ///< 시나리오가 시작하기 전(시작 조건 · 로딩 화면 · 감시 울타리를 기다리는 프레임과 기동 시간)
        BackgroundHold ENUMERATOR( Text = "backgroundHold" ), ///< 앞 실행이 남긴 백그라운드 작업(저장 검증 · 색인 …)이 시계를 붙잡은 프레임
        ConditionHold  ENUMERATOR( Text = "held" ),           ///< `<WaitUntil>` · `<Screenshot>` 같은 조건 대기가 시계를 붙잡은 프레임(조건이 참이 될 때까지)
        StepRan        ENUMERATOR( Text = "step" ),           ///< 단계가 하나 이상 돈 프레임
        ScheduledWait  ENUMERATOR( Text = "scheduledWait" ),  ///< 돌 단계 없이 그리며 흘린 프레임 — `<AdvanceSimulation render="true">` 와 그리지 않는 진행의 그리는 끝 프레임이다
        SimulationOnly ENUMERATOR( Text = "simulationOnly" ), ///< 그리지 않고 진행한 프레임(`FrameSkipSubsystem` — `<AdvanceSimulation>`). 대기와 같이 단계 앞 대기에 쌓인다
        Count,                                                ///< 끝 표식(종류의 수)이라 종류가 아니다
    };

    /** @brief 프레임 종류 하나의 합계입니다. */
    struct AutomationTimelineSlice
    {
        uint32   _frameCount{ 0 };
        Duration _time{};
    };

    /** @brief 단계 앞에서 기다린(고정 대기 + 조건 대기) 한 덩어리입니다 — 가장 긴 몇 개만 남긴다. */
    struct AutomationSlowWait
    {
        string   _stepType;        ///< 대기가 끝나고 처음 돈 단계의 이름
        uint32   _stepNumber{ 0 }; ///< 그 단계의 파일 순번
        uint32   _frameIndex{ 0 }; ///< 그 단계의 시나리오 프레임
        uint32   _waitedFrameCount{ 0 };
        Duration _waited{};
    };

    /** @brief 프레임 하나에서 로그 줄이 가장 오래 끊긴 구간입니다. 긴 프레임이 무엇을 하느라 멈췄는지를 앞뒤 줄의 종류 id 로 좁힌다. */
    struct AutomationLogGap
    {
        Duration _time{};
        string   _afterLogID;  ///< 구간 앞의 줄(앞 프레임의 줄일 수 있다). 아직 없었으면 빈 글
        string   _beforeLogID; ///< 구간 뒤의 줄. 프레임이 그대로 끝났으면 빈 글
    };

    /** @brief 로그 줄이 온 시각만으로 프레임마다 가장 긴 `AutomationLogGap` 을 찾습니다. 시각은 부르는 쪽이 준다. */
    class SW_DEV_TOOLS_API AutomationLogGapTracker
    {
    public:
        /** @brief @p now 부터 잽니다. */
        void start( MonotonicNanoseconds now ) { _gapStart = now; }
        /** @brief 종류 id 가 @p logID 인 줄이 @p now 에 왔습니다. */
        void recordLine( const string& logID, MonotonicNanoseconds now );
        /**
         * @brief 프레임이 @p now 에 끝났습니다. 다음 프레임을 새로 재고, @p bKeep 이면 그 프레임의 가장 긴 구간을 돌려줍니다(아니면 빈 구간).
         * @details 글 복사(할당)는 @p bKeep 일 때만 한다 — 남길 프레임(`AutomationTimeline::isAmongSlowestFrames`)이 아니면 부르는 쪽이 false 를 준다.
         */
        [[nodiscard]] AutomationLogGap finishFrame( MonotonicNanoseconds now, bool bKeep );

    private:
        /** @brief 지금 구간을 @p beforeLogID 로 닫고 가장 길면 남깁니다. */
        void closeGap( string_view beforeLogID, MonotonicNanoseconds now );

    private:
        AutomationLogGap     _longestGap{};
        MonotonicNanoseconds _gapStart{};  ///< 마지막 줄이 오거나 프레임이 시작한 시각
        string               _lastLogID{}; ///< 마지막으로 온 줄의 종류 id
    };

    /** @brief 실행에서 가장 오래 걸린 프레임 하나입니다. 대기 덩어리(`AutomationSlowWait`)와 달리 종류를 가리지 않는다. */
    struct AutomationSlowFrame
    {
        AutomationFrameType _type{ AutomationFrameType::Start };
        string              _stepType;        ///< 그 프레임에 돌았거나 기다리던 단계의 이름. 시작 전이면 빈 글
        uint32              _stepNumber{ 0 }; ///< 그 단계의 파일 순번
        uint32              _frameIndex{ 0 }; ///< 시나리오 프레임
        Duration            _time{};
        AutomationLogGap    _logGap{};
    };

    /** @brief 단계를 돈 프레임(`StepRan`)의 벽시계를 그 프레임에 마지막으로 돈 단계 종류별로 더한 것입니다 - 무거운 단계 종류를 찾는다. */
    struct AutomationStepTypeCost
    {
        string   _stepType;
        uint32   _frameCount{ 0 };
        Duration _time{};
    };

    /**
     * @class AutomationTimeline
     * @brief 프레임마다 걸린 벽시계를 종류별로 더하고, 단계 앞 대기 가운데 가장 긴 것을 남깁니다(`AutomationRunner` 의 값 멤버).
     * @details 같은 단계 목록을 가진 두 시나리오라도 프레임 비용은 백엔드 · 에디터 여부로 다르다 — 그래서 파일의 `<At>` 간격(정적 어림)이 아니라 잰 값을 남긴다.
     *          `ScheduledWait` 와 `ConditionHold` 가 "단계 없이 기다린" 시간이고, 둘을 더한 것이 단계 앞 대기(`closeWait` 가 가장 긴 것을 남긴다).
     */
    class SW_DEV_TOOLS_API AutomationTimeline
    {
    public:
        static constexpr uint32 kFrameTypeCount   = static_cast<uint32>( kEnumCount<AutomationFrameType> ); // 종류를 더하면 칸 수가 따라온다
        static constexpr uint32 kSlowestWaitKeep  = 5;
        static constexpr uint32 kSlowestFrameKeep = 5;

        AutomationTimeline();

        /** @brief 프레임 하나가 @p type 로 @p frameTime 걸렸음을 더합니다. 대기 프레임(`ScheduledWait` · `ConditionHold` · `SimulationOnly`)은 아직 닫지 않은 대기에도 쌓인다. */
        void recordFrame( AutomationFrameType type, Duration frameTime );
        /**
         * @brief 단계 하나가 돌기 시작했음을 알려 지금까지 쌓인 대기를 닫습니다. 쌓인 것이 없으면 아무것도 하지 않고, 있으면 가장 긴 몇 개 안에 들 때만 남깁니다.
         * @param stepType 단계 이름
         * @param stepNumber 단계의 파일 순번
         * @param frameIndex 단계가 도는 시나리오 프레임
         */
        void closeWait( const string& stepType, uint32 stepNumber, uint32 frameIndex );
        /** @brief 단계를 돈 프레임 하나(@p frameTime)를 그 프레임에 마지막으로 돈 단계 종류 @p stepType 에 더합니다(`recordFrame` 의 `StepRan` 과 함께 부른다). */
        void recordStepFrame( const string& stepType, Duration frameTime );
        /** @brief @p frameTime 걸린 프레임이 지금 남길 만큼(가장 긴 `kSlowestFrameKeep` 개 안) 길면 true 입니다. 부르는 쪽이 글을 복사하기 전에 묻는다. */
        [[nodiscard]] bool isAmongSlowestFrames( Duration frameTime ) const;
        /** @brief 긴 프레임 하나를 긴 순서 자리에 남깁니다. 짧아 들지 못하면 버립니다. */
        void recordSlowFrame( AutomationSlowFrame frame );
        /**
         * @brief 한 줄 요약입니다 - 프레임 종류별 ms · 프레임 수, 무거운 단계 종류 몇 개, 가장 긴 단계 앞 대기, 가장 긴 프레임. 실행이 끝날 때 로그에 남겨
         *        보고 파일(`-scenario-report`)을 받지 않는 실행(CTest 체인)도 어디에 시간이 쓰였는지 남긴다.
         */
        [[nodiscard]] string describe() const;

        [[nodiscard]] const AutomationTimelineSlice& getSlice( AutomationFrameType type ) const { return _arrSlice[static_cast<uint32>( type )]; }
        /** @brief 단계 앞 대기, 긴 순입니다(최대 `kSlowestWaitKeep` 개). */
        [[nodiscard]] const vector<AutomationSlowWait>& getSlowestWaits() const { return _listSlowestWait; }
        /** @brief 가장 오래 걸린 프레임, 긴 순입니다(최대 `kSlowestFrameKeep` 개). */
        [[nodiscard]] const vector<AutomationSlowFrame>& getSlowestFrames() const { return _listSlowestFrame; }

        /** @brief 보고 JSON 칸 이름의 앞머리입니다(`held` → `heldFrames` · `heldMilliseconds`). */
        [[nodiscard]] static const utf8* getTypeKey( AutomationFrameType type );

    private:
        AutomationTimelineSlice        _arrSlice[kFrameTypeCount];
        vector<AutomationSlowWait>     _listSlowestWait;
        vector<AutomationSlowFrame>    _listSlowestFrame;
        vector<AutomationStepTypeCost> _listStepTypeCost;
        uint32                         _pendingWaitFrameCount;
        Duration                       _pendingWait;
    };
} // namespace sw
