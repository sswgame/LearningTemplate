#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Soccer/Component/SoccerGameModeComponent.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kSoccerGameModeStateFormat{ "SOGM" };
    } // namespace

    SoccerGameModeComponent::SoccerGameModeComponent( GameObject& owner )
        : SportsGameModeComponent{ owner }
        , _pCatalog{}
        , _match{}
        , _listEvent{}
    {
    }

    SoccerGameModeComponent::~SoccerGameModeComponent() = default;

    bool SoccerGameModeComponent::initializeMatch( SoccerMatch& outMatch ) const
    {
        const SoccerBotDef* const pBot = _pCatalog->getBots().find( _difficulty );
        if ( pBot == nullptr )
        {
            SW_LOG_ERROR_ID( "Soccer.UnknownDifficulty", "[Soccer] 난이도 '%#' 이 <Bot> 줄에 없습니다 - 판을 열지 않습니다", _difficulty.c_str() );
            return false;
        }
        outMatch.initialize( *_pCatalog, *pBot, getTeam( SportsSide::kHome ), getTeam( SportsSide::kAway ), getSeed() );
        outMatch.setHuman( SportsSide::kHome, isAutoPlayOn() == false );
        return true;
    }

    bool SoccerGameModeComponent::startGame()
    {
        const bool bDataBound = followBoundCatalog( _pCatalog ) && bindTeams( SoccerMatch::kTeamSize, SoccerMatch::kArrStatName );
        if ( bDataBound == false )
            return false;
        SoccerMatch match;
        if ( initializeMatch( match ) == false )
            return false;
        _match = std::move( match );
        _match.start();
        _arrHomeEventCount = EnumArray<SoccerEventType, int32>{};
        return true;
    }

    void SoccerGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Soccer.Started", "[Soccer] %# 대 %#, %# 구간 - 안방 팀의 조작 선수는 입력으로 움직입니다", getTeam( SportsSide::kHome )._name.c_str(),
                        getTeam( SportsSide::kAway )._name.c_str(), _pCatalog->getPeriod()._periodCount );
    }

    void SoccerGameModeComponent::applyAutoPlay( bool bAutoPlay )
    {
        _match.setHuman( SportsSide::kHome, bAutoPlay == false );
    }

    bool SoccerGameModeComponent::submitPlayerInput( int32 side, const SoccerInput& input )
    {
        if ( isAcceptingInput() == false || _match.isHuman( side ) == false )
            return false;
        _match.setInput( side, input );
        return true;
    }

    SportsBoard SoccerGameModeComponent::computeBoard() const
    {
        SportsBoard board;
        if ( isStarted() == false ) // 감시 값은 판이 열리기 전에도 읽는다
            return board;
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            board._arrScore[side] = _match.getMatch().findTeam( side )->_score;
        }
        board._remaining = _match.getClock().getRemaining();
        board._period    = _match.getClock().getPeriod();
        board._bOvertime = _match.getClock().isOvertime() ? SW_TRUE : SW_FALSE;
        return board;
    }

    void SoccerGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        _match.pollEvents( _listEvent );
        const GameObjectManager* const pManager = findManager();
        for ( const SoccerEvent& event : _listEvent )
        {
            if ( pManager != nullptr )
                getSoundQueue().queueEvent( _arrEventSound[event._type], pManager->getWorldOrigin().toLocal( AbsolutePosition{ _match.getBall()._position } ) );
            if ( event._side == SportsSide::kHome )
                ++_arrHomeEventCount[event._type];
            if ( event._type == SoccerEventType::Scored )
                SW_LOG_INFO_ID( "Soccer.Scored", "[Soccer] %# 의 골%# - %# 대 %#", getTeam( *event._side )._name.c_str(), event._player.has_value() ? "" : "(자책골)", getHomeScore(), getAwayScore() );
        }
    }

    void SoccerGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        _match.setBotsHeld( isBotHeld() );
        _match.update( frameTime );
        reportEvents();
        if ( _match.isOver() == false )
            return;
        SW_LOG_INFO_ID( "Soccer.Finished", "[Soccer] 경기 끝 - %# 대 %#", getHomeScore(), getAwayScore() );
        finishMatch( computeTeamResult( _match.getMatch().getWinningTeam(), SportsSide::kHome ) );
    }

    void SoccerGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kSoccerGameModeStateFormat );
        // 열리지 않은 판은 팀도 카탈로그도 없어 읽을 곳이 없다.
        if ( io.validate( isStarted() ) == false )
            return;
        if ( io.valueInitialized( _match, [this]( SoccerMatch& match )
        { return initializeMatch( match ); } ) == false )
            return;
        io.end();
    }
} // namespace sw
