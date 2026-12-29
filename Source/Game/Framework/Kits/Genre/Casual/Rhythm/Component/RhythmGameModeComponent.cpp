#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Component/RhythmGameModeComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct RhythmGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "RHGM" };
        };
    } // namespace

    RhythmGameModeComponent::RhythmGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pChart{}
        , _session{}
        , _listEvent{}
    {
    }

    RhythmGameModeComponent::~RhythmGameModeComponent() = default;

    bool RhythmGameModeComponent::initializeSession( RhythmPlaySession& outSession ) const
    {
        return outSession.initialize( *_pChart, _playSettings ); // 거절하면 판이 까닭을 남긴다
    }

    bool RhythmGameModeComponent::startGame()
    {
        if ( loadRequired( _chart, _pChart ) == false )
            return false;
        RhythmPlaySession session;
        if ( initializeSession( session ) == false )
            return false;
        _session        = std::move( session );
        _lastGrade      = hashed_string{};
        _holdBreakCount = 0;
        return true;
    }

    void RhythmGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Rhythm.Started", "[Rhythm] '%#' by '%#', %# lanes, %# judgments - song time and lanes arrive as commands", _pChart->getTitle().c_str(), _pChart->getArtist().c_str(),
                        _pChart->getLaneCount(), _pChart->getJudgmentCount() );
    }

    bool RhythmGameModeComponent::isAcceptingInput() const
    {
        return isStarted() && _session.isFinished() == false && isAutoPlayOn() == false;
    }

    bool RhythmGameModeComponent::submitMusicTime( float32 seconds )
    {
        const bool bOnMusicClock = isStarted() && _clock == RhythmClock::Music;
        if ( bOnMusicClock == false || _session.isFinished() )
            return false;
        _musicTime = MathUtil::max( _musicTime, seconds );
        return true;
    }

    bool RhythmGameModeComponent::pressLane( int32 lane )
    {
        const bool bValidLane = isAcceptingInput() && 0 <= lane && lane < _pChart->getLaneCount();
        if ( bValidLane == false )
            return false;
        _session.press( lane, _musicTime );
        return true;
    }

    bool RhythmGameModeComponent::releaseLane( int32 lane )
    {
        const bool bValidLane = isAcceptingInput() && 0 <= lane && lane < _pChart->getLaneCount();
        if ( bValidLane == false )
            return false;
        _session.release( lane, _musicTime );
        return true;
    }

    void RhythmGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        _session.pollEvents( _listEvent );
        for ( const RhythmEvent& event : _listEvent )
        {
            if ( event._type == RhythmEvent::Type::Judged )
            {
                getSoundQueue().queueEvent( event._grade.empty() ? _missedSound : _judgedSound );
                _lastGrade = event._grade.empty() ? hashed_string( "Miss" ) : event._grade;
            }
            else if ( event._type == RhythmEvent::Type::HoldBroken )
            {
                ++_holdBreakCount;
            }
            else if ( event._type == RhythmEvent::Type::EmptyPress )
            {
                getSoundQueue().queueEvent( _emptyPressSound );
            }
            else if ( event._type == RhythmEvent::Type::Cleared )
            {
                SW_LOG_INFO_ID( "Rhythm.Cleared", "[Rhythm] cleared - score %#, max combo %#, accuracy %#%%, rank '%#'", _session.getScore(), _session.getMaxCombo(), _session.computeAccuracy(),
                                _session.computeRank().c_str() );
            }
            else if ( event._type == RhythmEvent::Type::Failed )
            {
                SW_LOG_INFO_ID( "Rhythm.Failed", "[Rhythm] failed after %# of %# judgments, rank '%#'", _session.getJudgedCount(), _pChart->getJudgmentCount(), _session.computeRank().c_str() );
            }
        }
    }

    void RhythmGameModeComponent::verifyReplay() const
    {
        RhythmPlaySession replay;
        if ( initializeSession( replay ) == false )
            return; // 까닭은 판이 남겼다
        for ( const RhythmInputRecord& record : _session.getInputRecords() )
        {
            if ( record._bPress == SW_TRUE )
                replay.press( record._lane, record._time );
            else
                replay.release( record._lane, record._time );
        }
        replay.update( _musicTime );
        const bool bSameResult = replay.getState() == _session.getState() && replay.getScore() == _session.getScore() && replay.getMaxCombo() == _session.getMaxCombo() && replay.getMissCount() == _session.getMissCount();
        if ( bSameResult )
            return;
        SW_LOG_ERROR_ID( "Rhythm.ReplayDiverged", "[Rhythm] the input records replay to score %# / max combo %# / %# misses, the played song had %# / %# / %# - the records cannot serve as a replay", replay.getScore(), replay.getMaxCombo(), replay.getMissCount(),
                         _session.getScore(), _session.getMaxCombo(), _session.getMissCount() );
    }

    void RhythmGameModeComponent::applyAutoPlay( bool bAutoPlay )
    {
        _session.setAutoPlay( bAutoPlay );
    }

    void RhythmGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( _clock == RhythmClock::Simulation )
            _musicTime += deltaTime;
        _session.update( _musicTime );
        reportEvents();
        if ( _session.isFinished() == false )
            return;
        verifyReplay();
        finishMatch( _session.getState() == MatchResult::Win ? MatchResult::Win : MatchResult::Lose );
    }

    void RhythmGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( RhythmGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 판은 같은 채보 · 같은 판정 창으로 연 뒤에 읽는다(키트 계약).
        if ( io.valueInitialized( _session, [this]( RhythmPlaySession& session )
        { return _pChart != nullptr && initializeSession( session ); } ) )
            io.end();
    }
} // namespace sw
