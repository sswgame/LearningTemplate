#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/Component/GolfGameModeComponent.h"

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
        constexpr StateFormatDesc kGolfGameModeStateFormat{ "GFGM" };
    } // namespace

    GolfGameModeComponent::GolfGameModeComponent( GameObject& owner )
        : SportsGameModeComponent{ owner }
        , _pCatalog{}
        , _match{}
        , _listEvent{}
    {
    }

    GolfGameModeComponent::~GolfGameModeComponent() = default;

    bool GolfGameModeComponent::initializeMatch( GolfMatch& outMatch ) const
    {
        const GolfBotDef* const pBot = _pCatalog->getBots().find( _difficulty );
        if ( pBot == nullptr )
        {
            SW_LOG_ERROR_ID( "Golf.UnknownDifficulty", "[Golf] 난이도 '%#' 이 <Bot> 줄에 없습니다 - 판을 열지 않습니다", _difficulty.c_str() );
            return false;
        }
        outMatch.initialize( *_pCatalog, *pBot, getTeam( SportsSide::kHome ), getTeam( SportsSide::kAway ), getSeed() );
        outMatch.setHuman( SportsSide::kHome, isAutoPlayOn() == false );
        return true;
    }

    bool GolfGameModeComponent::startGame()
    {
        const bool bDataBound = followBoundCatalog( _pCatalog ) && bindTeams( 1, GolfMatch::kArrStatName );
        if ( bDataBound == false )
            return false;
        GolfMatch match;
        if ( initializeMatch( match ) == false )
            return false;
        _match = std::move( match );
        _match.start();
        _arrHomeEventCount = EnumArray<GolfEventType, int32>{};
        return true;
    }

    void GolfGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Golf.Started", "[Golf] %# 대 %#, %# 홀 - 안방 팀은 입력으로 칩니다", getTeam( SportsSide::kHome )._name.c_str(), getTeam( SportsSide::kAway )._name.c_str(),
                        _pCatalog->getHoles().size() );
    }

    void GolfGameModeComponent::applyAutoPlay( bool bAutoPlay )
    {
        _match.setHuman( SportsSide::kHome, bAutoPlay == false );
    }

    bool GolfGameModeComponent::submitPlayerInput( int32 side, const GolfInput& input )
    {
        if ( isAcceptingInput() == false || _match.isHuman( side ) == false )
            return false;
        _match.setInput( side, input );
        return true;
    }

    SportsBoard GolfGameModeComponent::computeBoard() const
    {
        SportsBoard board;
        if ( isStarted() == false ) // 감시 값은 판이 열리기 전에도 읽는다
            return board;
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            board._arrScore[side] = _match.computeTotalStrokes( side );
        }
        board._remaining = _match.computeShotTimeLeft();
        board._period    = _match.getHole();
        return board;
    }

    void GolfGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        _match.pollEvents( _listEvent );
        const GameObjectManager* const pManager = findManager();
        for ( const GolfEvent& event : _listEvent )
        {
            if ( pManager != nullptr )
                getSoundQueue().queueEvent( _arrEventSound[event._type], pManager->getWorldOrigin().toLocal( AbsolutePosition{ _match.getBall()._position } ) );
            if ( event._side == SportsSide::kHome )
                ++_arrHomeEventCount[event._type];
            const bool bHoleDone = event._type == GolfEventType::HoleCompleted || event._type == GolfEventType::HoleAbandoned;
            if ( bHoleDone )
                SW_LOG_INFO_ID( "Golf.HoleDone", "[Golf] %# 번 쪽이 %# 타로 홀을 마쳤습니다 - %# 대 %#", event._side, event._value, getHomeScore(), getAwayScore() );
        }
    }

    void GolfGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        _match.setBotsHeld( isBotHeld() );
        _match.update( frameTime );
        reportEvents();
        if ( _match.isOver() == false )
            return;
        SW_LOG_INFO_ID( "Golf.Finished", "[Golf] 경기 끝 - %# 타 대 %# 타", getHomeScore(), getAwayScore() );
        finishMatch( computeTeamResult( _match.getMatch().getWinningTeam(), SportsSide::kHome ) );
    }

    void GolfGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kGolfGameModeStateFormat );
        // 열리지 않은 판은 팀도 카탈로그도 없어 읽을 곳이 없다.
        if ( io.validate( isStarted() ) == false )
            return;
        if ( io.valueInitialized( _match, [this]( GolfMatch& match )
        { return initializeMatch( match ); } ) == false )
            return;
        io.end();
    }
} // namespace sw
