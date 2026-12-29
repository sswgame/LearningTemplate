/**
 * @file RhythmPlaySession.h
 * @brief 건반 리듬 한 판을 진행합니다. 레인 대기열, 누르기와 떼기 판정(`TimingJudge`), 롱노트, 놓침, 콤보, 점수, 라이프, 정확도, 등급, 오토플레이, 입력 기록을 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/RhythmChart.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"
#include "Game/Framework/Runtime/Gameplay/Match/GradeThreshold.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /** @brief 판정 창 하나입니다(좁은 것부터 적는다). 판정기(`TimingJudge`)의 창에 판의 라이프 · 정확도를 더한 한 줄이다. */
    REFLECT()
    struct RhythmJudgeWindow
    {
        REFLECT_BODY();

        PROPERTY( Required )
        TimingWindow _window{}; ///< 판정기가 그대로 받는 창(등급 · 이른 폭 · 늦은 폭 · 점수 · 콤보 끊김)
        PROPERTY( Tooltip = "Life added by a judgment in this window" )
        float32 _lifeDelta{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Accuracy weight of a judgment; empty uses the score divided by the score of the narrowest window" )
        optional<float32> _accuracyWeight{};
    };

    /** @brief 한 판의 규칙 수치입니다. 값은 데이터(디렉터의 `_playSettings`)에 있고 코드에는 기본값이 없다 — 디렉터가 그대로 넘긴다. */
    REFLECT()
    struct SW_KIT_API RhythmPlayRules
    {
        REFLECT_BODY();

        PROPERTY( Required, DisplayName = "Windows", Tooltip = "Judgment windows, narrowest first" )
        vector<RhythmJudgeWindow> _listWindow{};
        PROPERTY( Required, DisplayName = "Ranks", Tooltip = "Result ranks by accuracy (%) - the highest threshold the accuracy reaches wins" )
        vector<GradeThreshold> _listRank{}; ///< 비어 있으면 `initialize` 가 거절한다(등급 표는 데이터가 정한다)
        PROPERTY( Required, Tooltip = "Rank of a failed song" )
        hashed_string _failedRank{};
        PROPERTY( Required, DisplayName = "Miss Life", Tooltip = "Life added by a miss (negative takes life)" )
        float32 _missLifeDelta{ 0.0f };
        PROPERTY( Required, Min = 1.0 )
        float32 _maxLife{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _initialLife{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _comboBonusPerCombo{ 0.0f }; ///< 맞힌 판정의 점수에 창 점수 x min( 콤보, 상한 ) x 이 값을 더한다
        PROPERTY( Required, Min = 0 )
        int32 _comboBonusCap{ 0 };
        PROPERTY( Required, Units = s )
        Duration _globalOffset{}; ///< 전역 오프셋(초)이다. 기기와 음향 지연을 보정하며, 노트의 판정 시각은 채보 시각에 이 값을 더한 것이다
        PROPERTY( Required )
        RhythmScrollMode _scrollMode{ RhythmScrollMode::ConstantSpeed };
    };

    /** @brief 게임에 알리는 이벤트입니다(판정 표시, 효과음, 결과 화면에 씁니다). */
    struct RhythmEvent
    {
        ENUM()
        enum class Type : uint8
        {
            Judged = 0, ///< 판정 하나이다(`_grade` 가 비어 있으면 Miss)
            HoldBroken, ///< 롱노트를 끝 창보다 먼저 뗐다(끝 놓침의 `Judged` 에 이어 온다)
            EmptyPress, ///< 칠 노트가 없거나 너무 이른 누름이며 소리만 낸다
            Cleared,
            Failed,
        };
        hashed_string   _grade{};
        float32         _offset{ 0.0f }; ///< 누른 시각에서 판정 시각을 뺀 값이다(Miss 는 0)
        optional<int32> _noteIndex{};    ///< 판정한 노트(Judged 에만 있다)
        optional<int32> _lane{};         ///< 누른 줄(Judged · HoldBroken · EmptyPress 에만 있다)
        int32           _combo{ 0 };
        Type            _type{ Type::Judged };
        uint8           _bTail{ SW_FALSE }; ///< 롱노트 끝 판정이다
    };

    /** @brief 입력 하나입니다. 기록해 두었다가 같은 순서로 다시 넣으면 같은 판이 됩니다(리플레이). */
    REFLECT()
    struct RhythmInputRecord
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _time{ 0.0f };
        PROPERTY( Min = 0 )
        int32 _lane{ 0 }; ///< 상한(레인 수)은 채보가 정한다 — `RhythmPlaySession::serializeState` 가 본다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bPress{ SW_TRUE };
    };

    /**
     * @class RhythmPlaySession
     * @brief 오투잼과 비트매니아의 판정 규칙을 구현합니다. 시각은 음악 시각(초)이며 항상 늘어나는 방향으로만 넣어야 합니다.
     * @details - 누르기: 그 레인의 다음 노트(지나간 것은 이미 Miss)를 `TimingJudge::judge` 로 판정한다. 창 밖으로 너무 이르면(가장 넓은 창의 이른 폭
     *            `getEarliestWidth` 보다 앞) 누름을 노트에 쓰지 않는다.
     *          - 롱노트: 머리를 맞히면 누르고 있는 상태가 되고, 끝 시각까지 누르고 있으면 끝 판정은 가장 좁은 창이다. 끝보다 먼저 떼면 떼는 시각을 끝 시각에
     *            판정하고, 창 밖으로 이르면 끝은 Miss 이다. 머리를 놓치면 끝도 Miss 이다.
     *          - 놓침: `TimingJudge::hasExpired` 가 참이 된 노트는 Miss 이다.
     *          - 콤보는 Miss 와 `_bBreaksCombo` 창에서 끊긴다. 라이프가 0 이 되면 실패하고 더 판정하지 않는다.
     *          판정기는 설정의 창(`RhythmPlayRules::_listWindow`)으로 판이 세운다. 채보는 빌려 쓰므로 판보다 오래 살아야 하고 바뀌지 않아야 한다. 같은 입력이면 같은 결과가 나온다(난수 없음).
     */
    REFLECT()
    class SW_KIT_API RhythmPlaySession
    {
    public:
        REFLECT_BODY();

        RhythmPlaySession();

        /**
         * @brief 판을 처음부터 시작합니다. 채보의 레인 수만큼 대기열을 만듭니다.
         * @return 판정 창이 없거나, 최대 라이프가 1 보다 작거나, 처음 라이프가 0..최대 밖이거나, 콤보 보너스 상한이 음수이면 오류를 남기고 false 입니다(맞춰 받지 않는다). 그러면 판은 그대로입니다.
         */
        [[nodiscard]] bool initialize( const RhythmChart& chart, const RhythmPlayRules& settings );

        /** @brief 자동 플레이를 켜거나 끕니다(곡 중에도). 켜면 다음 `update` 부터 노트를 판정 시각에 누르고 그 누름도 입력 기록에 남으며, 손의 `press` · `release` 는 무시합니다. */
        void setAutoPlay( bool bAutoPlay ) { _bAutoPlay = bAutoPlay ? SW_TRUE : SW_FALSE; }
        /** @brief @p now 까지 지난 일(놓침, 롱노트를 끝까지 누름, 오토플레이 누름)을 시각 순으로 처리합니다. */
        void update( float32 now );
        /** @brief 레인을 누릅니다. 먼저 `update( time )` 을 호출한 뒤 처리합니다. 오토플레이에서는 무시합니다. */
        void press( int32 lane, float32 time );
        /** @brief 레인을 뗍니다(롱노트 끝 판정). */
        void release( int32 lane, float32 time );

        /** @brief 쌓인 이벤트를 넘기고 비웁니다. */
        void pollEvents( vector<RhythmEvent>& outListEvent );

        /**
         * @brief 레인마다 판정 위치와 누르고 있는 롱노트, 등급별 판정 수, 입력 기록, 점수, 정확도 합, 라이프, 지금 시각, 콤보, 놓침, 판정 수, 상태를 씁니다.
         *        채보는 빌린 것이고 판정기는 설정에서 다시 세우므로 저장하지 않는다(채보 정의가 카탈로그 id 를 가지고 있지 않다). 같은 채보인지는 노트 수와 레인 수로 확인한다. 설정은 `initialize` 에서 받고, 이벤트는 읽을 때 비운다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 채보나 판정 창의 수가 다르거나, 판정 수가 맞지 않거나, 범위 밖 값이 있거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 정확도(%)를 반환합니다. 판정마다 가중치(Miss 는 0)의 평균이며, 판정이 없으면 100 입니다. */
        float32 computeAccuracy() const;
        /** @brief 지금 정확도의 등급을 반환합니다. 실패했으면 `_failedRank` 입니다. */
        hashed_string computeRank() const;
        /** @brief 노트가 판정선 위로 떨어진 거리를 반환합니다(전역 오프셋과 설정의 스크롤 방식을 반영합니다). */
        float32 computeNoteY( float32 noteBeat, float32 now, float32 hiSpeed ) const;
        /** @brief 등급의 판정 수를 반환합니다. */
        int32 findGradeCount( const hashed_string& grade ) const;

        /** @brief 판의 결과입니다. `Win` 은 모든 판정이 끝났고 라이프가 남았다, `Lose` 는 라이프가 0 이 되어 더 판정하지 않는다. */
        MatchResult                      getState() const { return _state; }
        bool                             isFinished() const { return _state != MatchResult::Ongoing; }
        int64                            getScore() const { return _score; }
        int32                            getCombo() const { return _combo; }
        int32                            getMaxCombo() const { return _maxCombo; }
        int32                            getMissCount() const { return _missCount; }
        int32                            getJudgedCount() const { return _judgedCount; }
        float32                          getLife() const { return _life; }
        const vector<RhythmInputRecord>& getInputRecords() const { return _listInputRecord; }
        /** @brief 레인이 롱노트를 누르고 있는지 반환합니다. */
        bool isHolding( int32 lane ) const;

    private:
        /** @brief 레인 하나의 대기열입니다. */
        struct LaneQueue
        {
            vector<int32> _listNoteIndex{}; ///< 그 레인의 노트(시각 순)
            size_t        _cursor{ 0 };     ///< 아직 머리를 판정하지 않은 첫 노트이다
            int32         _holdingNote{ constant::invalid_index::kInt32 };
        };

        float32 computeTargetTime( const RhythmNote& note ) const { return note._time + _settings._globalOffset.toSecondsFloat32(); }
        float32 computeTargetEndTime( const RhythmNote& note ) const { return note._endTime + _settings._globalOffset.toSecondsFloat32(); }
        /** @brief 누름 · 뗌의 공통 머리입니다. 받을 입력이면 기록하고 @p time 까지 진행한 뒤, 판이 아직 이어지면 true 입니다. */
        bool recordInputAndUpdate( int32 lane, float32 time, bool bPress );
        /** @brief 입력 기록에 누름 · 뗌 한 줄을 남깁니다(손과 자동 플레이 공통 — 다시 돌리면 같은 판이 된다). */
        void recordInput( int32 lane, float32 time, bool bPress );
        void pressInternal( int32 lane, float32 time );
        void applyJudgment( int32 noteIndex, const TimingWindow* pWindow, float32 offset, bool bTail );
        void finishIfDone();

    private:
        PROPERTY( Transient )
        RhythmPlayRules _settings; ///< `initialize` 가 넣는 설정이라 싣지 않는다
        PROPERTY( CustomState )
        vector<LaneQueue> _listLane; ///< 노트 목록은 채보에서 다시 만들고, 판정 위치 · 누르는 노트만 채보와 맞춰 보며 손으로 싣는다
        PROPERTY( RuntimeState, Min = 0 )
        vector<int32> _listGradeCount{}; ///< 설정의 창 순서(좁은 것부터)를 따른다
        PROPERTY( Transient )
        NotificationBuffer<RhythmEvent> _eventBuffer;
        PROPERTY( RuntimeState )
        vector<RhythmInputRecord> _listInputRecord{};
        PROPERTY( Transient )
        TimingJudge        _judge; ///< 설정의 창으로 `initialize` 가 세운다. 창 순서가 `_settings._listWindow` 와 같다
        const RhythmChart* _pChart;
        PROPERTY( RuntimeState )
        int64 _score{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        float64 _accuracyWeightSum{ 0.0 };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _life{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _now{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _combo{ 0 };
        PROPERTY( RuntimeState )
        int32 _maxCombo{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _missCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _judgedCount{ 0 };
        PROPERTY( RuntimeState )
        MatchResult _state{ MatchResult::Ongoing };
        PROPERTY( Transient )
        uint8 _bAutoPlay; ///< 판정 시각에 정확히 누르고 롱노트는 끝까지 누른다(자동 플레이)
    };
} // namespace sw
