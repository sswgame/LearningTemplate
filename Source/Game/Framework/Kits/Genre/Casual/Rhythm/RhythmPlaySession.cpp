#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/RhythmPlaySession.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    namespace
    {
        struct RhythmPlaySessionInternal
        {
            static constexpr float32 kFarPast = 1.0e30f; ///< 어떤 음표보다 앞선 시각

            /** @brief 다음에 처리할 지난 일의 종류입니다. */
            ENUM()
            enum class DueType : uint8
            {
                None = 0,
                Miss,
                AutoPress,
                TailComplete,
            };
        };
    } // namespace

    RhythmPlaySession::RhythmPlaySession()
        : _settings{}
        , _listLane{}
        , _eventBuffer{}
        , _judge{}
        , _pChart{ nullptr }
        , _bAutoPlay{ SW_FALSE }
    {
    }

    bool RhythmPlaySession::initialize( const RhythmChart& chart, const RhythmPlayRules& settings )
    {
        // 목록 필드가 있어 리플렉션 범위(`PROPERTY`)로 선언하지 못한 수치만 손으로 본다. 맞추지 않고 거절한다.
        const bool bLifeValid = settings._maxLife >= 1.0f && 0.0f <= settings._initialLife && settings._initialLife <= settings._maxLife && 0 <= settings._comboBonusCap;
        if ( bLifeValid == false )
        {
            SW_LOG_ERROR_ID( "RhythmPlaySession.RhythmPlaySessionRefusedSettingsMaxLife", "RhythmPlaySession: refused settings - maxLife %# (1 or more), initialLife %# (0..maxLife), comboBonusCap %# (0 or more)", settings._maxLife,
                             settings._initialLife, settings._comboBonusCap );
            return false;
        }
        // 등급 표는 데이터다 — 없으면 결과 화면이 늘 실패 등급을 낸다.
        if ( settings._listRank.empty() )
        {
            SW_LOG_ERROR_ID( "RhythmPlaySession.NoRankThresholds", "RhythmPlaySession: refused - no rank thresholds (the director's _playSettings._listRank)" );
            return false;
        }
        // 창이 없으면 어떤 누름도 노트에 닿지 않는다 — 오토플레이는 같은 노트를 끝없이 누르고 롱노트 끝은 줄 등급이 없다.
        if ( settings._listWindow.empty() )
        {
            SW_LOG_ERROR_ID( "RhythmPlaySession.NoTimingWindows", "RhythmPlaySession: refused - the settings have no timing windows" );
            return false;
        }
        vector<TimingWindow> listWindow;
        for ( const RhythmJudgeWindow& window : settings._listWindow )
        {
            listWindow.push_back( window._window );
        }
        _judge.setWindows( listWindow );
        _pChart            = &chart;
        _settings          = settings;
        _bAutoPlay         = SW_FALSE;
        _life              = _settings._initialLife;
        _score             = 0;
        _accuracyWeightSum = 0.0;
        _now               = -RhythmPlaySessionInternal::kFarPast;
        _combo             = 0;
        _maxCombo          = 0;
        _missCount         = 0;
        _judgedCount       = 0;
        _state             = MatchResult::Ongoing;
        _eventBuffer.clear();
        _listInputRecord.clear();
        _listGradeCount.clear();
        _listGradeCount.resize( settings._listWindow.size(), 0 );

        _listLane.clear();
        _listLane.resize( static_cast<size_t>( _pChart->getLaneCount() ) );
        const vector<RhythmNote>& listNote = _pChart->getNotes();
        for ( size_t noteIndex = 0; noteIndex < listNote.size(); ++noteIndex )
        {
            _listLane[static_cast<size_t>( listNote[noteIndex]._lane )]._listNoteIndex.push_back( static_cast<int32>( noteIndex ) );
        }
        finishIfDone();
        return true;
    }

    void RhythmPlaySession::update( float32 now )
    {
        if ( _pChart == nullptr || _state != MatchResult::Ongoing )
            return;
        _now                               = MathUtil::max( _now, now );
        const vector<RhythmNote>& listNote = _pChart->getNotes();
        while ( _state == MatchResult::Ongoing )
        {
            // 레인마다 다음 일 하나를 보고 가장 이른 것부터 처리해, 콤보 순서가 시각 순이 되게 한다.
            // 순서의 키는 그 일이 일어난 시각이다(놓침은 창이 닫힌 시각). 노트 시각으로 줄 세우면 갱신을 프레임마다 한 판과 입력 시각에만 한 판(`verifyReplay`)이 다른 순서로 처리한다.
            RhythmPlaySessionInternal::DueType dueType = RhythmPlaySessionInternal::DueType::None;
            int32                              dueLane = constant::invalid_index::kInt32;
            float32                            dueTime = 0.0f;
            float32                            dueKey  = 0.0f;
            for ( size_t laneIndex = 0; laneIndex < _listLane.size(); ++laneIndex )
            {
                const LaneQueue&                   lane     = _listLane[laneIndex];
                RhythmPlaySessionInternal::DueType type     = RhythmPlaySessionInternal::DueType::None;
                float32                            laneTime = 0.0f;
                float32                            laneKey  = 0.0f;
                if ( lane._holdingNote >= 0 )
                {
                    laneTime = computeTargetEndTime( listNote[static_cast<size_t>( lane._holdingNote )] );
                    laneKey  = laneTime;
                    if ( laneTime <= _now )
                        type = RhythmPlaySessionInternal::DueType::TailComplete;
                }
                else if ( lane._cursor < lane._listNoteIndex.size() )
                {
                    laneTime = computeTargetTime( listNote[static_cast<size_t>( lane._listNoteIndex[lane._cursor] )] );
                    laneKey  = laneTime;
                    if ( _bAutoPlay == SW_TRUE )
                    {
                        if ( laneTime <= _now )
                            type = RhythmPlaySessionInternal::DueType::AutoPress;
                    }
                    else if ( _judge.hasExpired( laneTime, _now ) )
                    {
                        type    = RhythmPlaySessionInternal::DueType::Miss;
                        laneKey = _judge.computeExpiryTime( laneTime );
                    }
                }
                const bool bEarlier = type != RhythmPlaySessionInternal::DueType::None && ( dueLane < 0 || laneKey < dueKey );
                if ( bEarlier )
                {
                    dueType = type;
                    dueLane = static_cast<int32>( laneIndex );
                    dueTime = laneTime;
                    dueKey  = laneKey;
                }
            }
            if ( dueLane < 0 )
                break;

            LaneQueue& lane = _listLane[static_cast<size_t>( dueLane )];
            switch ( dueType )
            {
                case RhythmPlaySessionInternal::DueType::None:
                {
                    break;
                }
                case RhythmPlaySessionInternal::DueType::Miss:
                {
                    const int32 noteIndex = lane._listNoteIndex[lane._cursor];
                    ++lane._cursor;
                    applyJudgment( noteIndex, nullptr, 0.0f, false );
                    if ( listNote[static_cast<size_t>( noteIndex )]._bLong == SW_TRUE && _state == MatchResult::Ongoing )
                        applyJudgment( noteIndex, nullptr, 0.0f, true ); // 머리를 놓친 롱노트는 끝도 놓친다
                    break;
                }
                case RhythmPlaySessionInternal::DueType::AutoPress:
                {
                    recordInput( dueLane, dueTime, true );
                    pressInternal( dueLane, dueTime );
                    break;
                }
                case RhythmPlaySessionInternal::DueType::TailComplete:
                {
                    const int32 noteIndex = lane._holdingNote;
                    lane._holdingNote     = constant::invalid_index::kInt32;
                    applyJudgment( noteIndex, &_judge.getWindows().front(), 0.0f, true );
                    break;
                }
            }
        }
        finishIfDone();
    }

    bool RhythmPlaySession::recordInputAndUpdate( int32 lane, float32 time, bool bPress )
    {
        const bool bInputIgnored = _state != MatchResult::Ongoing || VectorUtil::isValidIndex( _listLane, lane ) == false || _bAutoPlay == SW_TRUE;
        if ( bInputIgnored )
            return false;
        recordInput( lane, time, bPress );
        update( time );
        return _state == MatchResult::Ongoing;
    }

    void RhythmPlaySession::recordInput( int32 lane, float32 time, bool bPress )
    {
        RhythmInputRecord record;
        record._time   = time;
        record._lane   = lane;
        record._bPress = bPress ? SW_TRUE : SW_FALSE;
        _listInputRecord.push_back( record );
    }

    void RhythmPlaySession::press( int32 lane, float32 time )
    {
        if ( recordInputAndUpdate( lane, time, true ) == false )
            return;
        pressInternal( lane, time );
        finishIfDone();
    }

    void RhythmPlaySession::release( int32 lane, float32 time )
    {
        if ( recordInputAndUpdate( lane, time, false ) == false )
            return;
        LaneQueue& queue = _listLane[static_cast<size_t>( lane )];
        if ( queue._holdingNote < 0 )
            return;
        const int32 noteIndex = queue._holdingNote;
        queue._holdingNote    = constant::invalid_index::kInt32;
        // 끝보다 먼저 뗐다. 끝 시각에 판정하고, 창 밖으로 이르면 Miss 이다.
        const RhythmNote&  note   = _pChart->getNotes()[static_cast<size_t>( noteIndex )];
        const TimingResult result = _judge.judge( computeTargetEndTime( note ), time );
        applyJudgment( noteIndex, result._pWindow, result.isHit() ? result._offset : 0.0f, true );
        if ( result.isHit() == false )
        {
            RhythmEvent holdBroken;
            holdBroken._type  = RhythmEvent::Type::HoldBroken;
            holdBroken._lane  = lane;
            holdBroken._combo = _combo;
            _eventBuffer.push( holdBroken );
        }
        finishIfDone();
    }

    void RhythmPlaySession::pollEvents( vector<RhythmEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void RhythmPlaySession::serializeState( StateIO& io )
    {
        if ( io.validate( _pChart != nullptr ) == false )
            return;
        io.reflected( *this ); // 등급 수 · 입력 기록 · 점수 · 정확도 합 · 라이프 · 시각 · 콤보 · 놓침 · 판정 수 · 상태 — 바닥은 칸의 `PROPERTY( Min )`
        // 같은 채보(노트 수와 레인 수)로 `initialize` 한 판이어야 한다. 레인 대기열은 채보에서 다시 만든 것을 쓴다.
        io.expect( static_cast<uint32>( _pChart != nullptr ? _pChart->getNotes().size() : 0 ) );
        io.expect( static_cast<uint32>( _listLane.size() ) );
        if ( io.isOk() == false )
            return;
        int64 cursorSum = 0;
        for ( LaneQueue& lane : _listLane )
        {
            uint32 cursor = static_cast<uint32>( lane._cursor );
            io.value( cursor );
            io.value( lane._holdingNote );
            if ( io.isWriting() )
                continue;
            if ( io.validate( cursor <= lane._listNoteIndex.size() && constant::invalid_index::kInt32 <= lane._holdingNote ) == false )
                return;
            // 누르고 있는 노트는 이 레인에서 방금 머리를 판정한 롱노트이다(`pressInternal`). 보통 노트나 아직 안 온 노트를 들면 끝 판정만 공짜로 받는다.
            const bool bHoldsJudgedNote = lane._holdingNote >= 0 && cursor > 0 && lane._listNoteIndex[cursor - 1] == lane._holdingNote;
            const bool bHoldsLongNote   = bHoldsJudgedNote && _pChart->getNotes()[static_cast<size_t>( lane._holdingNote )]._bLong == SW_TRUE;
            if ( lane._holdingNote >= 0 && io.validate( bHoldsLongNote ) == false )
                return;
            lane._cursor = cursor;
            cursorSum += cursor;
        }
        if ( io.validate( _listGradeCount.size() == _judge.getWindows().size() ) == false )
            return; // 등급 수는 판정기의 창마다 하나다
        int64 gradeSum = 0;
        for ( const int32 gradeCount : _listGradeCount )
        {
            gradeSum += gradeCount;
        }
        if ( io.isWriting() || io.validate( _combo <= _maxCombo ) == false )
            return;
        for ( const RhythmInputRecord& record : _listInputRecord )
        {
            io.validate( static_cast<size_t>( record._lane ) < _listLane.size() ); // 레인 수는 채보가 정한다
        }
        // 판정 하나는 창 하나나 놓침 하나에 들어가고, 머리를 지난 노트마다 판정이 있었다. 합이 맞지 않으면 판정 없이 지나간 노트나 공짜 점수이다.
        io.validate( _judgedCount <= _pChart->getJudgmentCount() && gradeSum + _missCount == _judgedCount && cursorSum <= _judgedCount && _maxCombo <= _judgedCount );
        // 정확도 합은 판정마다 0..1 을 더한 값이고 라이프는 `applyJudgment` 가 0..최대로 자른다.
        io.validate( _accuracyWeightSum <= static_cast<float64>( _judgedCount ) && _life <= _settings._maxLife );
        // 끝난 판은 끝난 이유가 값에 남는다.
        io.validate( ( _state != MatchResult::Win || _judgedCount == _pChart->getJudgmentCount() ) && ( _state != MatchResult::Lose || _life == 0.0f ) );
        // 깎는 창이 없으면 점수는 음수가 되지 못한다.
        bool bHasPenaltyWindow = false;
        for ( const TimingWindow& window : _judge.getWindows() )
        {
            bHasPenaltyWindow = bHasPenaltyWindow || window._score < 0;
        }
        io.validate( 0 <= _score || bHasPenaltyWindow );
        _eventBuffer.clear();
    }

    float32 RhythmPlaySession::computeAccuracy() const
    {
        if ( _judgedCount == 0 )
            return constant::ratio::kPercent<float32>;
        return static_cast<float32>( _accuracyWeightSum / static_cast<float64>( _judgedCount ) * constant::ratio::kPercent<float64> );
    }

    hashed_string RhythmPlaySession::computeRank() const
    {
        if ( _state == MatchResult::Lose )
            return _settings._failedRank;
        const GradeThreshold* pRank = GradeThreshold::find( _settings._listRank, computeAccuracy() );
        return pRank != nullptr ? pRank->_grade : _settings._failedRank;
    }

    float32 RhythmPlaySession::computeNoteY( float32 noteBeat, float32 now, float32 hiSpeed ) const
    {
        if ( _pChart == nullptr )
            return 0.0f;
        return _pChart->computeNoteY( noteBeat, now - _settings._globalOffset.toSecondsFloat32(), hiSpeed, _settings._scrollMode );
    }

    int32 RhythmPlaySession::findGradeCount( const hashed_string& grade ) const
    {
        const vector<TimingWindow>& listWindow = _judge.getWindows();
        for ( size_t windowIndex = 0; windowIndex < listWindow.size() && windowIndex < _listGradeCount.size(); ++windowIndex )
        {
            if ( listWindow[windowIndex]._grade == grade )
                return _listGradeCount[windowIndex];
        }
        return 0;
    }

    bool RhythmPlaySession::isHolding( int32 lane ) const
    {
        return VectorUtil::isValidIndex( _listLane, lane ) && _listLane[static_cast<size_t>( lane )]._holdingNote >= 0;
    }

    void RhythmPlaySession::pressInternal( int32 lane, float32 time )
    {
        LaneQueue&  queue = _listLane[static_cast<size_t>( lane )];
        RhythmEvent emptyPress;
        emptyPress._type  = RhythmEvent::Type::EmptyPress;
        emptyPress._lane  = lane;
        emptyPress._combo = _combo;
        if ( queue._holdingNote >= 0 || queue._cursor >= queue._listNoteIndex.size() )
        {
            _eventBuffer.push( emptyPress );
            return;
        }
        const int32        noteIndex = queue._listNoteIndex[queue._cursor];
        const RhythmNote&  note      = _pChart->getNotes()[static_cast<size_t>( noteIndex )];
        const TimingResult result    = _judge.judge( computeTargetTime( note ), time );
        if ( result.isHit() == false )
        {
            // 가장 넓은 창의 이른 폭(`getEarliestWidth`)보다 이르다. 이 노트에 쓰지 않는다. 늦은 쪽은 update 가 이미 Miss 로 넘겼다.
            emptyPress._offset = result._offset;
            _eventBuffer.push( emptyPress );
            return;
        }
        ++queue._cursor;
        applyJudgment( noteIndex, result._pWindow, result._offset, false );
        if ( note._bLong == SW_TRUE )
            queue._holdingNote = noteIndex;
    }

    void RhythmPlaySession::applyJudgment( int32 noteIndex, const TimingWindow* pWindow, float32 offset, bool bTail )
    {
        const RhythmNote& note = _pChart->getNotes()[static_cast<size_t>( noteIndex )];
        ++_judgedCount;

        RhythmEvent event;
        event._type      = RhythmEvent::Type::Judged;
        event._noteIndex = noteIndex;
        event._lane      = note._lane;
        event._offset    = offset;
        event._bTail     = bTail ? SW_TRUE : SW_FALSE;
        if ( pWindow == nullptr )
        {
            ++_missCount;
            _combo = 0;
            _life += _settings._missLifeDelta;
        }
        else
        {
            const vector<TimingWindow>& listWindow  = _judge.getWindows();
            const size_t                windowIndex = static_cast<size_t>( pWindow - listWindow.data() );
            ++_listGradeCount[windowIndex];
            event._grade = pWindow->_grade;
            _score += pWindow->_score;
            if ( pWindow->_bBreaksCombo == SW_TRUE )
            {
                _combo = 0;
            }
            else
            {
                ++_combo;
                _maxCombo                 = MathUtil::max( _maxCombo, _combo );
                const float64 bonusFactor = static_cast<float64>( MathUtil::min( _combo, _settings._comboBonusCap ) ) * static_cast<float64>( _settings._comboBonusPerCombo );
                _score += MathUtil::roundToInt<int64>( static_cast<float64>( pWindow->_score ) * bonusFactor ); // 반올림한다. 0.01 같은 float32 는 조금 모자란다
            }

            // 판정기의 창은 설정의 창을 같은 순서로 옮긴 것이다(`initialize`).
            const RhythmJudgeWindow& rule = _settings._listWindow[windowIndex];
            _life += rule._lifeDelta;
            float32 weight = 1.0f;
            if ( rule._accuracyWeight.has_value() )
                weight = *rule._accuracyWeight;
            else if ( listWindow.front()._score > 0 )
                weight = static_cast<float32>( pWindow->_score ) / static_cast<float32>( listWindow.front()._score );
            _accuracyWeightSum += static_cast<float64>( MathUtil::clamp( weight, 0.0f, 1.0f ) );
        }
        event._combo = _combo;
        _life        = MathUtil::clamp( _life, 0.0f, _settings._maxLife );
        _eventBuffer.push( event );

        if ( _life <= 0.0f )
        {
            _state = MatchResult::Lose;
            RhythmEvent failed;
            failed._type  = RhythmEvent::Type::Failed;
            failed._combo = _combo;
            _eventBuffer.push( failed );
        }
    }

    void RhythmPlaySession::finishIfDone()
    {
        const bool bNotFinished = _pChart == nullptr || _state != MatchResult::Ongoing || _judgedCount < _pChart->getJudgmentCount();
        if ( bNotFinished )
            return;
        _state = MatchResult::Win;
        RhythmEvent cleared;
        cleared._type  = RhythmEvent::Type::Cleared;
        cleared._combo = _combo;
        _eventBuffer.push( cleared );
    }
} // namespace sw

#include "RhythmPlaySession.cpp.gen.inl"
