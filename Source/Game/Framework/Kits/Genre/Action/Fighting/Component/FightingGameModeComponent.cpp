#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    namespace
    {
        struct FightingGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "FGHT", 2 }; ///< 2: 밴픽으로 고른 캐릭터 둘을 대전 앞에 싣는다. 옛 판은 읽지 않는다
            static constexpr float32    kDraftThink = 1.0f;        ///< 컴퓨터가 밴픽 차례에서 고르기까지(초)

            // 넘패드 방향 표기다(격투 게임 공용).
            static constexpr uint8 kNeutral = 5;
            static constexpr uint8 kLeft    = 4;
            static constexpr uint8 kRight   = 6;
            static constexpr uint8 kFirst   = 1;
            static constexpr uint8 kLast    = 9;

            /** @brief 화면 쪽 @p side(+1 이면 오른쪽을 본다)에서 상대 쪽(앞)과 반대쪽(뒤)입니다. */
            static uint8 findForward( int32 side ) { return side > 0 ? kRight : kLeft; }
            static uint8 findBackward( int32 side ) { return side > 0 ? kLeft : kRight; }

            /** @brief 알림 @p kind 에 기술 @p move 가 내는 소리입니다(기술 표). 없으면 빈 이름입니다. */
            static hashed_string findMoveSound( FightingEvent::Kind kind, const MoveFrameData& move )
            {
                switch ( kind )
                {
                    case FightingEvent::Kind::MoveStarted:
                    {
                        return move._startSound;
                    }
                    case FightingEvent::Kind::Hit:
                    case FightingEvent::Kind::ThrowLanded:
                    {
                        return move._hitSound;
                    }
                    case FightingEvent::Kind::Blocked:
                    {
                        return move._blockSound;
                    }
                    default:
                    {
                        return hashed_string{};
                    }
                }
            }
        };
    } // namespace

    FightingGameModeComponent::FightingGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _match{}
        , _listEvent{}
        , _queuedButtons{ 0 }
        , _commandDirection{ FightingGameModeComponentInternal::kNeutral }
    {
    }

    FightingGameModeComponent::~FightingGameModeComponent() = default;

    bool FightingGameModeComponent::initializeMatch( FightingMatch& outMatch ) const
    {
        const FighterDef* const pPlayer   = _pickedPlayer.empty() ? _pCatalog->find( _playerFighter ) : _pCatalog->find( _pickedPlayer );
        const FighterDef* const pOpponent = _pickedOpponent.empty() ? _pCatalog->find( _opponentFighter ) : _pCatalog->find( _pickedOpponent );
        if ( pPlayer == nullptr || pOpponent == nullptr )
        {
            SW_LOG_ERROR_ID( "Fighting.UnknownFighter", "Fighting game mode: fighter '%#' or '%#' is not in the catalog - the match does not open", _playerFighter.c_str(), _opponentFighter.c_str() );
            return false;
        }
        return outMatch.initialize( *pPlayer, *pOpponent, _rules ); // 규칙이 범위 밖이면 대전이 오류를 남긴다
    }

    bool FightingGameModeComponent::startGame()
    {
        _match.reset();
        _draft.reset();
        _pickedPlayer   = hashed_string{};
        _pickedOpponent = hashed_string{};
        FightingMatch opened;
        if ( acquireBoundCatalog( _pCatalog ) == false || initializeMatch( opened ) == false )
            return false;
        _match.emplace( std::move( opened ) );
        _timer.reset();
        _random = DeterministicRandom32( _seed );
        if ( _draftTurns.empty() == false && startDraft() == false )
            return false;
        for ( FightingAIState& hand : _arrAIState )
        {
            hand = FightingAIState{};
        }
        _queuedButtons    = 0;
        _commandDirection = FightingGameModeComponentInternal::kNeutral;
        return true;
    }

    void FightingGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Fighting.Started", "[Fighting] '%#' against '%#', first to %# rounds - the player input arrives as commands (direction, buttons)", _playerFighter.c_str(),
                        _opponentFighter.c_str(), _rules._roundsToWin );
    }

    const FightingMatch& FightingGameModeComponent::requireMatch() const
    {
        return _match.value( SW_FUNCTION_SIGNATURE );
    }

    FightingMatch& FightingGameModeComponent::requireMatch()
    {
        return _match.value( SW_FUNCTION_SIGNATURE );
    }

    bool FightingGameModeComponent::isAcceptingInput() const
    {
        return isStarted() && requireMatch().getSeries().isRunning();
    }

    bool FightingGameModeComponent::submitPlayerInput( uint8 direction, uint16 pressedButtons )
    {
        const bool bDirectionValid = FightingGameModeComponentInternal::kFirst <= direction && direction <= FightingGameModeComponentInternal::kLast;
        const bool bFighting       = isAcceptingInput() && _draft.has_value() == false;
        if ( bFighting == false || bDirectionValid == false )
            return false;
        _commandDirection = direction;
        _queuedButtons    = static_cast<uint16>( _queuedButtons | pressedButtons );
        return true;
    }

    bool FightingGameModeComponent::startDraft()
    {
        DraftRules rules;
        rules._turnDuration = _draftTime;
        vector<hashed_string> listPool;
        for ( const FighterDef& fighter : _pCatalog->getAll() )
        {
            listPool.push_back( fighter._id );
        }
        _draft.emplace();
        if ( rules.parseTurns( _draftTurns ) && _draft->start( rules, listPool, _seed ) )
            return true;
        SW_LOG_ERROR_ID( "Fighting.BadDraft", "Fighting game mode: the draft turns '%#' cannot open with %# fighters", _draftTurns.c_str(), static_cast<int32>( listPool.size() ) );
        _draft.reset();
        return false;
    }

    bool FightingGameModeComponent::submitPlayerDraft( const hashed_string& fighter )
    {
        return _draft.has_value() && _draft->submit( getLocalPlayer(), fighter ) == DraftResult::Ok;
    }

    void FightingGameModeComponent::updateDraft( GameSeconds frameTime, bool bAutoPlay )
    {
        const DraftTurn* const pTurn   = _draft->findTurn();
        const int32            team    = pTurn != nullptr ? pTurn->_team : getLocalPlayer();
        const float32          elapsed = _draftTime.toSecondsFloat32() - _draft->getRemainingSeconds();
        const bool             bHand   = pTurn != nullptr && ( bAutoPlay || team != getLocalPlayer() );
        if ( bHand && elapsed >= FightingGameModeComponentInternal::kDraftThink )
        {
            for ( const FighterDef& fighter : _pCatalog->getAll() )
            {
                if ( _draft->submit( team, fighter._id ) == DraftResult::Ok )
                    break;
            }
        }
        _draft->update( frameTime.count() );
        if ( _draft->isFinished() == false )
            return;
        _pickedPlayer   = _draft->findPick( kPlayer, kPlayer, 0 );
        _pickedOpponent = _draft->findPick( kOpponent, kOpponent, 0 );
        _draft.reset();
        FightingMatch opened;
        if ( initializeMatch( opened ) ) // 고른 것은 카탈로그의 것이라 실패하지 않는다. 실패하면 오류를 남기고 씬 캐릭터의 대전이 남는다
            _match.emplace( std::move( opened ) );
    }

    AbsolutePosition FightingGameModeComponent::getFighterPosition( int32 player ) const
    {
        const FighterInstance& fighter = requireMatch().getFighter( player );
        return AbsolutePosition{ float3( fighter._x, fighter._y, fighter._z ) };
    }

    float32 FightingGameModeComponent::computeHealthRatio( int32 player ) const
    {
        const FighterInstance& fighter = requireMatch().getFighter( player );
        return fighter._pDef != nullptr ? DepletingValue::ratio( fighter._health, fighter._pDef->_health ) : 0.0f;
    }

    float32 FightingGameModeComponent::computeSecondsRemaining() const
    {
        return static_cast<float32>( requireMatch().getRoundFramesRemaining() ) * _timer.getStep().count();
    }

    InputFrame FightingGameModeComponent::consumePlayerInput()
    {
        InputFrame frame;
        frame._direction = _commandDirection;
        frame._buttons   = _queuedButtons;
        _queuedButtons   = 0;
        return frame;
    }

    InputFrame FightingGameModeComponent::makeCPUInput( int32 player )
    {
        using Internal                 = FightingGameModeComponentInternal;
        FightingAIState&       hand    = _arrAIState[player];
        const FighterInstance& fighter = requireMatch().getFighter( player );
        InputFrame             frame;
        frame._direction = hand._direction == 0 ? Internal::kNeutral : hand._direction;
        if ( hand._thinkFramesLeft > 0 )
        {
            --hand._thinkFramesLeft;
            return frame;
        }
        hand._thinkFramesLeft = _cpuThinkFrames - 1;
        if ( requireMatch().computeDistance() > _cpuAttackRange )
        {
            hand._direction = Internal::findForward( fighter._side );
        }
        else if ( _random.nextChance( _cpuAttackChance ) && fighter._pDef->_listMove.empty() == false )
        {
            // 첫 단계의 버튼만 누른다 — 방향이 드는 커맨드는 컴퓨터가 쓰지 않는다.
            const int32         moveIndex = _random.nextInt( 0, static_cast<int32>( fighter._pDef->_listMove.size() ) - 1 );
            const InputCommand& command   = fighter._pDef->_listMove[static_cast<size_t>( moveIndex )]._command;
            frame._buttons                = command._listStep.empty() ? uint16{ 0 } : command._listStep.front()._buttons;
            hand._direction               = Internal::kNeutral;
        }
        else
        {
            hand._direction = Internal::findBackward( fighter._side );
        }
        frame._direction = hand._direction;
        return frame;
    }

    void FightingGameModeComponent::queueEventSound( const FightingEvent& event )
    {
        using Internal = FightingGameModeComponentInternal;
        getSoundQueue().queueEvent( _arrEventSound[event._kind] );
        // 기술 id 는 알림의 사람(공격한 쪽)이 쓴 것이라 그 캐릭터의 기술이다.
        const bool              bFromFighter = event._moveID.empty() == false && event._player.has_value() && 0 <= *event._player && *event._player < FightingMatch::kPlayerCount;
        const FighterDef* const pDef         = bFromFighter ? requireMatch().getFighter( *event._player )._pDef : nullptr;
        const optional<int32>   moveIndex    = pDef != nullptr ? pDef->findMoveIndex( event._moveID ) : nullopt;
        if ( moveIndex.has_value() == false )
            return;
        const hashed_string sound = Internal::findMoveSound( event._kind, pDef->_listMove[static_cast<size_t>( *moveIndex )]._frame );
        getSoundQueue().queueEvent( sound );
    }

    void FightingGameModeComponent::advanceStep( bool bAutoPlay )
    {
        const InputFrame playerInput = bAutoPlay ? makeCPUInput( kPlayer ) : consumePlayerInput();
        requireMatch().advanceFrame( playerInput, makeCPUInput( kOpponent ) );
    }

    void FightingGameModeComponent::pollMatchEvents( vector<FightingEvent>& outListEvent )
    {
        requireMatch().pollEvents( outListEvent );
    }

    void FightingGameModeComponent::settle()
    {
        _listEvent.clear();
        pollMatchEvents( _listEvent );
        const int32 localPlayer = getLocalPlayer();
        for ( const FightingEvent& event : _listEvent )
        {
            queueEventSound( event );
            if ( event._kind == FightingEvent::Kind::RoundEnd )
                SW_LOG_INFO_ID( "Fighting.RoundEnd", "[Fighting] round %# ends - winner %# (2 = draw)", requireMatch().getRound(), event._value );
            if ( event._kind != FightingEvent::Kind::MatchEnd )
                continue;
            MatchResult result = MatchResult::Draw;
            if ( event._value == localPlayer )
                result = MatchResult::Win;
            else if ( event._value == kPlayer || event._value == kOpponent )
                result = MatchResult::Lose;
            finishMatch( result );
            SW_LOG_INFO_ID( "Fighting.MatchEnd", "[Fighting] the match ends - winner %# (2 = draw), rounds %# to %#", event._value, getPlayerRounds(), getOpponentRounds() );
        }
    }

    void FightingGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const bool bAutoPlay = isAutoPlayOn();
        if ( _draft.has_value() )
        {
            updateDraft( frameTime, bAutoPlay );
            return;
        }
        const int32 stepCount = _timer.consume( frameTime ).getCount();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            advanceStep( bAutoPlay );
        }
        settle();
    }

    void FightingGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( FightingGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판만 쓰고 읽는다. 열리지 않은 판은 카탈로그도 대전도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _match ) == false )
            return;
        if ( io.isReading() )
            _draft.reset();
        else if ( io.check( _draft.has_value() == false ) == false )
            return;
        io.value( _pickedPlayer );
        io.value( _pickedOpponent );
        // 대전은 같은 캐릭터로 연 뒤에 읽는다(키트 계약). 타이머 · 난수 · 컴퓨터의 손놀림은 상태 칸이다(범위는 `FightingAIState` 의 `PROPERTY( Min · Max )`). 입력 명령은 싣지 않는다.
        if ( io.valueMade( _match, [this]() -> optional<FightingMatch>
        {
            FightingMatch match;
            if ( initializeMatch( match ) == false )
                return nullopt;
            return optional<FightingMatch>( std::move( match ) );
        } ) == false )
            return;
        io.end();
    }
} // namespace sw
