#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartySeriesProgress.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include <utility>

namespace sw
{
    PartySeriesProgress::PartySeriesProgress()
        : _pCatalog{}
        , _series{}
        , _eventBuffer{}
    {
    }

    bool PartySeriesProgress::start( const PartyRoundSeries& catalog, int32 playerCount )
    {
        if ( playerCount < 2 || catalog.getRounds().empty() )
            return false;
        if ( _series.initialize( catalog.getSettings() ) == false || _series.start( playerCount ) == false )
            return false;
        _pCatalog = &catalog;
        _eventBuffer.clear();
        pushEvent( PartySeriesEvent::Kind::RoundStarted, nullopt, 0, 0 );
        return true;
    }

    bool PartySeriesProgress::reportRound( const vector<int32>& listRoundScore )
    {
        const int32 playerCount = getPlayerCount();
        if ( _series.getPhase() != RoundSeriesPhase::RoundActive || listRoundScore.size() != static_cast<size_t>( playerCount ) )
            return false;

        // 순위 이벤트는 라운드를 넘기기 전에 보낸다. 끝난 라운드의 id 를 실어야 하기 때문이다.
        for ( int32 player = 0; player < playerCount; ++player )
        {
            const int32 rank = RoundSeries::computeRank( listRoundScore, player );
            pushEvent( PartySeriesEvent::Kind::RoundRanked, player, rank, _series.getPlacementPoint( rank ) );
        }
        // 위에서 같은 조건을 확인했으므로 거절되지 않는다. 대기가 0 이라 끝나지 않으면 바로 다음 라운드이다.
        const RoundSeriesResult result = _series.reportRound( listRoundScore );
        if ( result == RoundSeriesResult::Finished )
            return true;
        pushEvent( PartySeriesEvent::Kind::RoundStarted, nullopt, getRoundNumber(), 0 );
        return true;
    }

    void PartySeriesProgress::serializeState( StateIO& io )
    {
        const int32 playerCount = getPlayerCount();
        io.reflected( _series ); // 우승자 범위는 `RoundSeries::validateState` 가 본다
        if ( io.check( getPlayerCount() == playerCount ) && io.isReading() )
            _eventBuffer.clear();
    }

    const PartyRoundDef* PartySeriesProgress::getCurrentRound() const
    {
        if ( _pCatalog == nullptr || _pCatalog->getRounds().empty() )
            return nullptr;
        const vector<PartyRoundDef>& listRound = _pCatalog->getRounds();
        return &listRound[static_cast<size_t>( getRoundNumber() ) % listRound.size()];
    }

    void PartySeriesProgress::pollEvents( vector<PartySeriesEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void PartySeriesProgress::pushEvent( PartySeriesEvent::Kind kind, optional<int32> player, int32 value, int32 points )
    {
        PartySeriesEvent event;
        event._kind                 = kind;
        event._player               = std::move( player );
        event._value                = value;
        event._points               = points;
        const PartyRoundDef* pRound = getCurrentRound();
        event._roundID              = pRound != nullptr ? pRound->_id : hashed_string{};
        _eventBuffer.push( event );
    }
} // namespace sw
