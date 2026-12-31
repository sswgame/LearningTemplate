#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Basketball/Component/BasketballGameModeComponent.h"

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
        constexpr StateFormatDesc kBasketballGameModeStateFormat{ "BKGM" };
    } // namespace

    BasketballGameModeComponent::BasketballGameModeComponent( GameObject& owner )
        : SportsGameModeComponent{ owner }
        , _pCatalog{}
        , _match{}
        , _listEvent{}
    {
    }

    BasketballGameModeComponent::~BasketballGameModeComponent() = default;

    bool BasketballGameModeComponent::initializeMatch( BasketballMatch& outMatch ) const
    {
        const BasketballBotDef* const pBot = _pCatalog->getBots().find( _difficulty );
        if ( pBot == nullptr )
        {
            SW_LOG_ERROR_ID( "Basketball.UnknownDifficulty", "[Basketball] 난이도 '%#' 이 <Bot> 줄에 없습니다 - 판을 열지 않습니다", _difficulty.c_str() );
            return false;
        }
        outMatch.initialize( *_pCatalog, *pBot, getTeam( SportsSide::kHome ), getTeam( SportsSide::kAway ), getSeed() );
        outMatch.setHuman( SportsSide::kHome, isAutoPlayOn() == false );
        return true;
    }

    bool BasketballGameModeComponent::startGame()
    {
        const bool bDataBound = followBoundCatalog( _pCatalog ) && bindTeams( BasketballMatch::kTeamSize, BasketballMatch::kArrStatName );
        if ( bDataBound == false )
            return false;
        BasketballMatch match;
        if ( initializeMatch( match ) == false )
            return false;
        _match = std::move( match );
        _match.start();
        _arrHomeEventCount = EnumArray<BasketballEventType, int32>{};
        return true;
    }

    void BasketballGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Basketball.Started", "[Basketball] %# 대 %#, %# 점 선취 - 안방 팀의 조작 선수는 입력으로 움직입니다", getTeam( SportsSide::kHome )._name.c_str(),
                        getTeam( SportsSide::kAway )._name.c_str(), _pCatalog->getRules()._scoreLimit );
    }

    void BasketballGameModeComponent::applyAutoPlay( bool bAutoPlay )
    {
        _match.setHuman( SportsSide::kHome, bAutoPlay == false );
    }

    bool BasketballGameModeComponent::submitPlayerInput( int32 side, const BasketballInput& input )
    {
        if ( isAcceptingInput() == false || _match.isHuman( side ) == false )
            return false;
        _match.setInput( side, input );
        return true;
    }

    SportsBoard BasketballGameModeComponent::computeBoard() const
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

    void BasketballGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        _match.pollEvents( _listEvent );
        const GameObjectManager* const pManager = findManager();
        for ( const BasketballEvent& event : _listEvent )
        {
            if ( pManager != nullptr )
                getSoundQueue().queueEvent( _arrEventSound[event._type], pManager->getWorldOrigin().toLocal( AbsolutePosition{ _match.getBall()._position } ) );
            const bool bHomeEvent = event._player.has_value() && BasketballMatch::getSide( *event._player ) == SportsSide::kHome;
            if ( bHomeEvent )
                ++_arrHomeEventCount[event._type];
            if ( event._type == BasketballEventType::Scored )
                SW_LOG_INFO_ID( "Basketball.Scored", "[Basketball] %# 번 선수 %# 점 - %# 대 %#", *event._player, event._value, getHomeScore(), getAwayScore() );
        }
    }

    void BasketballGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        _match.setBotsHeld( isBotHeld() );
        _match.update( frameTime );
        reportEvents();
        if ( _match.isOver() == false )
            return;
        SW_LOG_INFO_ID( "Basketball.Finished", "[Basketball] 경기 끝 - %# 대 %#", getHomeScore(), getAwayScore() );
        finishMatch( computeTeamResult( _match.getMatch().getWinningTeam(), SportsSide::kHome ) );
    }

    void BasketballGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kBasketballGameModeStateFormat );
        // 열리지 않은 판은 팀도 카탈로그도 없어 읽을 곳이 없다.
        if ( io.validate( isStarted() ) == false )
            return;
        if ( io.valueInitialized( _match, [this]( BasketballMatch& match )
        { return initializeMatch( match ); } ) == false )
            return;
        io.end();
    }
} // namespace sw
