#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/KlondikeGameModeComponent.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct KlondikeGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "KLGM" };
        };
    } // namespace

    KlondikeGameModeComponent::KlondikeGameModeComponent()
        : _game{}
    {
    }

    KlondikeGameModeComponent::~KlondikeGameModeComponent() = default;

    optional<KlondikeGame> KlondikeGameModeComponent::makeGame() const
    {
        KlondikeGame game;
        if ( game.initialize( _rules, _seed ) == false )
            return nullopt; // 범위 밖 설정은 `initialize` 가 오류를 남겼다
        return optional<KlondikeGame>( std::move( game ) );
    }

    bool KlondikeGameModeComponent::startGame()
    {
        _game.reset(); // 다시 여는 판이 앞 판을 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        _idleDrawCount              = 0;
        optional<KlondikeGame> game = makeGame();
        if ( game.has_value() == false )
            return false;
        _game.emplace( std::move( *game ) );
        _autoPlayTimer.start( _autoPlayInterval );
        return true;
    }

    void KlondikeGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Klondike.Started", "[Klondike] 새 판을 열었다(스톡 %# 장, 한 번에 %# 장 뒤집기) - 명령(뽑기, 옮기기, 되돌리기)을 기다린다", requireGame().getState()._stock.getCount(), _rules._drawCount );
    }

    bool KlondikeGameModeComponent::isAwaitingCommand() const
    {
        return isMatchInProgress() && isAutoPlayOn() == false;
    }

    bool KlondikeGameModeComponent::applyDrawStock()
    {
        if ( requireGame().drawStock() == false )
            return false;
        getSoundQueue().queueEvent( _drawSound );
        return true;
    }

    bool KlondikeGameModeComponent::drawStock()
    {
        if ( isAwaitingCommand() == false )
            return false;
        if ( applyDrawStock() == false )
        {
            getSoundQueue().queueEvent( _refusedSound );
            return false;
        }
        return true;
    }

    bool KlondikeGameModeComponent::undo()
    {
        if ( isAwaitingCommand() == false )
            return false;
        if ( requireGame().undo() == false )
        {
            getSoundQueue().queueEvent( _refusedSound );
            return false;
        }
        getSoundQueue().queueEvent( _moveSound );
        return true;
    }

    bool KlondikeGameModeComponent::moveToFoundationFrom( int32 source )
    {
        KlondikeGame& game   = requireGame();
        const bool    bMoved = source == kWasteSource ? game.moveWasteToFoundation() : game.moveTableauToFoundation( source - 1 );
        if ( bMoved )
            getSoundQueue().queueEvent( _moveSound );
        return bMoved;
    }

    bool KlondikeGameModeComponent::moveToTableauFrom( int32 source, bool bRevealOnly )
    {
        KlondikeGame&        game   = requireGame();
        const KlondikeState& state  = game.getState();
        bool                 bMoved = false;
        if ( source == kWasteSource )
        {
            for ( int32 target = 0; target < KlondikeState::kColumnCount && bMoved == false; ++target )
            {
                bMoved = game.moveWasteToTableau( target );
            }
        }
        else
        {
            const int32 column       = source - 1;
            const int32 columnSize   = state._arrTableau[column].getCount();
            const int32 faceDownSize = state._arrFaceDownCount[column];
            if ( bRevealOnly && faceDownSize == 0 )
                return false;
            const int32 faceUpSize = columnSize - faceDownSize;
            const int32 lowest     = bRevealOnly ? faceUpSize : 1;
            for ( int32 count = faceUpSize; count >= lowest && bMoved == false; --count )
            {
                for ( int32 target = 0; target < KlondikeState::kColumnCount && bMoved == false; ++target )
                {
                    // 열 전체를 빈 열로 옮기는 것은 제자리다(킹이 맨 아래에 있다).
                    const bool bWholeToEmpty = state._arrTableau[target].isEmpty() && count == columnSize;
                    if ( target != column && bWholeToEmpty == false )
                        bMoved = game.moveTableauToTableau( column, count, target );
                }
            }
        }
        if ( bMoved )
            getSoundQueue().queueEvent( _moveSound );
        return bMoved;
    }

    bool KlondikeGameModeComponent::moveFrom( int32 source )
    {
        if ( isAwaitingCommand() == false )
            return false;
        const bool bValidSource = kWasteSource <= source && source < kSourceCount;
        bool       bMoved       = bValidSource && moveToFoundationFrom( source );
        if ( bMoved == false && bValidSource )
            bMoved = moveToTableauFrom( source, false );
        if ( bMoved == false )
        {
            getSoundQueue().queueEvent( _refusedSound );
            return false;
        }
        settle();
        return true;
    }

    bool KlondikeGameModeComponent::stepAutoPlay()
    {
        bool bPlaced = false;
        for ( int32 source = kWasteSource; source < kSourceCount && bPlaced == false; ++source )
        {
            bPlaced = moveToFoundationFrom( source );
        }
        for ( int32 source = 1; source < kSourceCount && bPlaced == false; ++source )
        {
            bPlaced = moveToTableauFrom( source, true );
        }
        if ( bPlaced == false )
            bPlaced = moveToTableauFrom( kWasteSource, false );
        if ( bPlaced )
        {
            _idleDrawCount = 0;
            return true;
        }
        // 뽑기만으로는 판이 나아지지 않는다 — 스톡과 웨이스트의 모든 카드가 한 번씩 맨 위에 올랐는데도 놓을 데가 없으면 막힌 판이다.
        const KlondikeState& state       = requireGame().getState();
        const bool           bNoProgress = _idleDrawCount > state._stock.getCount() + state._waste.getCount();
        if ( bNoProgress || applyDrawStock() == false )
            return false;
        ++_idleDrawCount;
        return true;
    }

    void KlondikeGameModeComponent::settle()
    {
        KlondikeGame& game = requireGame();
        if ( game.canAutoComplete() )
            (void)game.autoComplete(); // 남은 것은 올리기뿐이다
        if ( game.isWon() == false )
            return;
        finishMatch( MatchResult::Win );
        SW_LOG_INFO_ID( "Klondike.Finished", "[Klondike] 승리 - %# 수로 52 장을 모두 올렸다", game.getState()._moveCount );
    }

    void KlondikeGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isAutoPlayOn() == false || _autoPlayTimer.update( frameTime ) == false )
            return;
        const bool bStuck = stepAutoPlay() == false;
        _autoPlayTimer.start( _autoPlayInterval );
        settle();
        if ( bStuck && isMatchEnded() == false )
        {
            finishMatch( MatchResult::Lose );
            SW_LOG_INFO_ID( "Klondike.Stuck", "[Klondike] 패배 - 자동 플레이가 막혔다(파운데이션 %# 장)", requireGame().getFoundationCardCount() );
        }
    }

    void KlondikeGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( KlondikeGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`_game`)만 쓰고 읽는다. 열리지 않은 판은 어느 쪽이든 거절이다.
        if ( io.check( _game.has_value() ) == false )
            return;
        if ( io.isWriting() )
        {
            io.value( *_game );
        }
        else
        {
            // 판은 같은 설정으로 새로 만들어 읽고 끝까지 맞을 때만 갈아 끼운다(키트 계약). 설정은 판 상태에 싣지 않는다.
            optional<KlondikeGame> made = makeGame();
            if ( io.check( made.has_value() ) == false )
                return;
            io.value( *made );
            if ( io.isOk() == false )
                return;
            _game.emplace( std::move( *made ) );
        }
        io.end();
    }
} // namespace sw
