#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/SquadGuildJudge.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    void SquadGuildJudge::reset()
    {
        _listContender.clear();
        _listScore.clear();
    }

    SquadGuildJudge::Contender& SquadGuildJudge::getOrCreateContender( const SquadContenderKey& key )
    {
        Contender* const pFound = VectorUtil::findBy<&Contender::_key>( _listContender, key );
        if ( pFound != nullptr )
            return *pFound;
        Contender& created = _listContender.emplace_back();
        created._key       = key;
        return created;
    }

    bool SquadGuildJudge::start( const SquadGuildRules& rules, const SquadContenderKey& key, int64 day, MonotonicNanoseconds closeTime )
    {
        Contender& contender = getOrCreateContender( key );
        if ( contender._trial.isRunning() )
            return false;
        contender._progress.advanceDay( *rules._pProgressRules, day );
        if ( contender._progress.getRemaining( *rules._pProgressRules, rules._allowanceID ) <= 0 )
            return false;
        if ( contender._trial.start( *rules._pSetup, *rules._pWeapons, *rules._pProjectiles, rules._modifiers, rules._seed, rules._timeLimit ) == false )
            return false;                                                                    // 데이터가 맞지 않는다 — 횟수를 쓰지 않는다
        (void)contender._progress.trySpend( *rules._pProgressRules, rules._allowanceID, 1 ); // 위에서 남은 것을 봤다
        contender._closeTime = closeTime;
        ++contender._runNumber;
        return true;
    }

    void SquadGuildJudge::applyInput( const SquadGuildRules& rules, const SquadContenderKey& key, const SquadInputRun& run )
    {
        Contender* const pContender = VectorUtil::findBy<&Contender::_key>( _listContender, key );
        if ( pContender == nullptr || pContender->_trial.isRunning() == false )
            return;
        for ( int32 step = 0; step < run._stepCount && pContender->_trial.isRunning(); ++step )
        {
            pContender->_trial.step( *rules._pSetup, rules._pElements, run._buttonMask );
        }
        if ( pContender->_trial.isRunning() == false )
            finishTrial( *pContender );
    }

    void SquadGuildJudge::closeExpired( MonotonicNanoseconds now )
    {
        for ( Contender& contender : _listContender )
        {
            if ( contender._trial.isRunning() == false || now < contender._closeTime )
                continue;
            contender._trial.stop();
            finishTrial( contender );
        }
    }

    void SquadGuildJudge::finishTrial( Contender& contender )
    {
        const int32 damage    = contender._trial.getBattle().getTotalDamage();
        contender._bestDamage = MathUtil::max( contender._bestDamage, damage );
        _listScore.push_back( SquadGuildScore{ contender._key._accountID, damage } );
    }

    void SquadGuildJudge::recordDamage( const SquadContenderKey& key, int32 damage )
    {
        Contender& contender  = getOrCreateContender( key );
        contender._bestDamage = MathUtil::max( contender._bestDamage, damage );
    }

    void SquadGuildJudge::removeDeparted( const vector<optional<SquadContenderKey>>& listSeated )
    {
        (void)VectorUtil::removeIf( _listContender, [&listSeated]( const Contender& contender )
        {
            const bool bByConnection = contender._key._accountID == 0 && contender._key._connectionID != SquadContenderKey::kHostConnection;
            return bByConnection && VectorUtil::contains( listSeated, optional<SquadContenderKey>( contender._key ) ) == false;
        } );
    }

    SquadGuildNetState SquadGuildJudge::makeState( const SquadGuildRules& rules, const SquadContenderKey& key, int64 day ) const
    {
        const Contender* const pContender = VectorUtil::findBy<&Contender::_key>( _listContender, key );
        PeriodicProgress       progress   = pContender != nullptr ? pContender->_progress : PeriodicProgress{};
        progress.advanceDay( *rules._pProgressRules, day );
        SquadGuildNetState state;
        state._runNumber  = pContender != nullptr ? pContender->_runNumber : 0;
        state._tryCount   = progress.getRemaining( *rules._pProgressRules, rules._allowanceID );
        state._bestDamage = getBestDamage( key );
        state._rank       = getRank( key );
        return state;
    }

    int32 SquadGuildJudge::getBestDamage( const SquadContenderKey& key ) const
    {
        const Contender* const pContender = VectorUtil::findBy<&Contender::_key>( _listContender, key );
        return pContender != nullptr ? pContender->_bestDamage : 0;
    }

    int32 SquadGuildJudge::getRank( const SquadContenderKey& key ) const
    {
        const int32 best = getBestDamage( key );
        if ( best <= 0 )
            return 0;
        int32 rank = 1;
        for ( const Contender& contender : _listContender )
        {
            if ( contender._bestDamage > best )
                ++rank;
        }
        return rank;
    }

    vector<SquadGuildScore> SquadGuildJudge::takeScores()
    {
        vector<SquadGuildScore> listScore = std::move( _listScore );
        _listScore.clear();
        return listScore;
    }
} // namespace sw
