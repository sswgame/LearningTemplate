#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct FightingGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FGHT" };
            static constexpr float32         kDraftThink = 1.0f; ///< 컴퓨터가 밴픽 차례에서 고르기까지(초)

            // 넘패드 방향 표기다(격투 게임 공용).
            static constexpr uint8 kNeutral = 5;
            static constexpr uint8 kLeft    = 4;
            static constexpr uint8 kRight   = 6;
            static constexpr uint8 kFirst   = 1;
            static constexpr uint8 kLast    = 9;

            /** @brief 화면 쪽 @p side(+1 이면 오른쪽을 본다)에서 상대 쪽(앞)과 반대쪽(뒤)입니다. */
            static uint8 getForwardDirection( int32 side ) { return side > 0 ? kRight : kLeft; }
            static uint8 getBackwardDirection( int32 side ) { return side > 0 ? kLeft : kRight; }

            /** @brief 알림 @p type 에 기술 @p move 가 내는 소리입니다(기술 표). 없으면 빈 이름입니다. */
            static hashed_string findMoveSound( FightingEvent::Type type, const MoveFrameData& move )
            {
                switch ( type )
                {
                    case FightingEvent::Type::MoveStarted:
                    {
                        return move._startSound;
                    }
                    case FightingEvent::Type::Hit:
                    case FightingEvent::Type::ThrowLanded:
                    {
                        return move._hitSound;
                    }
                    case FightingEvent::Type::Blocked:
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
        , _heldOpponentButtons{ 0 }
        , _commandDirection{ FightingGameModeComponentInternal::kNeutral }
        , _heldOpponentDirection{ 0 }
    {
        constexpr uint32 kKitDefaultSeed = 7; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    FightingGameModeComponent::~FightingGameModeComponent() = default;

    bool FightingGameModeComponent::startGame()
    {
        _match.reset();
        _setup.cancel();
        if ( followBoundCatalog( _pCatalog ) == false )
            return false;
        if ( _setup.start( *_pCatalog, _rules, _playerFighter.key(), _opponentFighter.key(), _stageTurns, _draftTurns, _draftTime, getSeed() ) == false )
            return false;
        FightingMatch opened;
        if ( _setup.initializeMatch( opened ) == false )
            return false;
        _match.emplace( std::move( opened ) );
        _timer.reset();
        _random = DeterministicRandom32( getSeed() );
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
        const bool bFighting       = isAcceptingInput() && _setup.isActive() == false;
        if ( bFighting == false || bDirectionValid == false )
            return false;
        _commandDirection = direction;
        _queuedButtons    = static_cast<uint16>( _queuedButtons | pressedButtons );
        return true;
    }

    bool FightingGameModeComponent::submitPlayerDraft( const hashed_string& choice )
    {
        return _setup.submit( getLocalPlayer(), choice ) == DraftResult::Ok;
    }

    bool FightingGameModeComponent::placeFighters( float32 distance, float32 opponentX )
    {
        const bool bFighting = isAcceptingInput() && _setup.isActive() == false;
        if ( bFighting == false )
            return false;
        FightingMatch& match = requireMatch();
        match.setFighterPosition( kOpponent, opponentX, 0.0f );
        match.setFighterPosition( kPlayer, match.getFighter( kOpponent )._x - distance, 0.0f );
        return true;
    }

    bool FightingGameModeComponent::setHealth( int32 player, int32 health )
    {
        return isAcceptingInput() && requireMatch().setFighterHealth( player, health );
    }

    bool FightingGameModeComponent::holdOpponent( int32 direction, int32 buttons )
    {
        const bool bValid = 0 <= direction && direction <= FightingGameModeComponentInternal::kLast && 0 <= buttons;
        if ( bValid == false )
            return false;
        _heldOpponentDirection = static_cast<uint8>( direction );
        _heldOpponentButtons   = static_cast<uint16>( buttons );
        return true;
    }

    bool FightingGameModeComponent::setTraining( bool bTraining )
    {
        const bool bLocalMatch = isAcceptingInput() && _setup.isActive() == false && isSetupExternal() == false;
        if ( bLocalMatch == false )
            return false;
        const bool bWasTraining = _setup.isTraining();
        _setup.setTraining( bTraining );
        FightingMatch opened;
        if ( _setup.initializeMatch( opened ) == false )
        {
            _setup.setTraining( bWasTraining ); // 열지 못했으면 지금 대전의 규칙 그대로다
            return false;
        }
        _match.emplace( std::move( opened ) );
        SW_LOG_INFO_ID( "Fighting.TrainingSwitched", "[Fighting] 훈련 %# - 대전을 새로 연다", _setup.isTraining() ? "켬" : "끔" );
        return true;
    }

    const utf8* FightingGameModeComponent::findChoiceName( const hashed_string& id ) const
    {
        if ( _setup.isStagePhase() )
        {
            const FighterStageDef* const pStage = _pCatalog->findStage( id );
            return pStage != nullptr ? pStage->_name.c_str() : id.c_str();
        }
        if ( _setup.isStylePhase() )
        {
            const FighterWeaponDef* const pStyle = _setup.findStyle( id );
            return pStyle != nullptr && pStyle->_name.empty() == false ? pStyle->_name.c_str() : id.c_str();
        }
        const FighterDef* const pFighter = _pCatalog->find( id );
        return pFighter != nullptr ? pFighter->_name.c_str() : id.c_str();
    }

    void FightingGameModeComponent::updateDraft( GameSeconds frameTime, bool bAutoPlay )
    {
        const DraftState* const pDraft   = _setup.findDraft();
        const optional<int32>   turnTeam = _setup.findTurnTeam();
        const int32             team     = turnTeam.value_or( getLocalPlayer() );
        const float32           elapsed  = _draftTime.toSecondsFloat32() - pDraft->getRemainingSeconds();
        const bool              bHand    = turnTeam.has_value() && ( bAutoPlay || team != getLocalPlayer() );
        if ( bHand && elapsed >= FightingGameModeComponentInternal::kDraftThink )
        {
            for ( const hashed_string& choice : _setup.getChoices() )
            {
                if ( _setup.submit( team, choice ) == DraftResult::Ok )
                    break;
            }
        }
        if ( _setup.update( frameTime.count() ) == false )
            return;
        FightingMatch opened;
        if ( _setup.initializeMatch( opened ) ) // 고른 것은 카탈로그의 것이라 실패하지 않는다. 실패하면 오류를 남기고 씬 캐릭터의 대전이 남는다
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
        return fighter._pDef != nullptr ? DepletionUtil::ratio( fighter._health, fighter._pDef->_health ) : 0.0f;
    }

    float32 FightingGameModeComponent::computeMeterRatio( int32 player ) const
    {
        return DepletionUtil::ratio( requireMatch().getFighter( player )._meter, requireMatch().getSettings()._meterMax );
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

    InputFrame FightingGameModeComponent::makeBotInput( int32 player )
    {
        using Internal                 = FightingGameModeComponentInternal;
        FightingAIState&       hand    = _arrAIState[player];
        const FighterInstance& fighter = requireMatch().getFighter( player );
        InputFrame             frame;
        // 쥔 손: 개발 명령 `fighting.dummy` 가 쥐었거나, 훈련 상대라 컴퓨터 대신 가만히 선다.
        const bool bHeld = player == kOpponent && ( _heldOpponentDirection != 0 || _setup.isTraining() );
        if ( bHeld )
        {
            frame._direction     = _heldOpponentDirection != 0 ? _heldOpponentDirection : Internal::kNeutral;
            frame._buttons       = _heldOpponentButtons;
            _heldOpponentButtons = 0;
            return frame;
        }
        frame._direction = hand._direction == 0 ? Internal::kNeutral : hand._direction;
        if ( hand._thinkFramesLeft > 0 )
        {
            --hand._thinkFramesLeft;
            return frame;
        }
        hand._thinkFramesLeft = _cpuThinkFrames - 1;
        if ( requireMatch().computeDistance() > _cpuAttackRange )
        {
            hand._direction = Internal::getForwardDirection( fighter._side );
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
            hand._direction = Internal::getBackwardDirection( fighter._side );
        }
        frame._direction = hand._direction;
        return frame;
    }

    void FightingGameModeComponent::queueEventSound( const FightingEvent& event )
    {
        using Internal = FightingGameModeComponentInternal;
        getSoundQueue().queueEvent( _arrEventSound[event._type] );
        // 기술 id 는 알림의 사람(공격한 쪽)이 쓴 것이라 그 캐릭터의 기술이다.
        const bool              bFromFighter = event._moveID.empty() == false && event._player.has_value() && 0 <= *event._player && *event._player < FightingMatch::kPlayerCount;
        const FighterDef* const pDef         = bFromFighter ? requireMatch().getFighter( *event._player )._pDef : nullptr;
        const optional<int32>   moveIndex    = pDef != nullptr ? pDef->findMoveIndex( event._moveID ) : nullopt;
        if ( moveIndex.has_value() == false )
            return;
        const hashed_string sound = Internal::findMoveSound( event._type, pDef->_listMove[static_cast<size_t>( *moveIndex )] );
        getSoundQueue().queueEvent( sound );
    }

    void FightingGameModeComponent::advanceStep( bool bAutoPlay )
    {
        const InputFrame playerInput = bAutoPlay ? makeBotInput( kPlayer ) : consumePlayerInput();
        requireMatch().advanceFrame( playerInput, makeBotInput( kOpponent ) );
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
            if ( event._type != FightingEvent::Type::MoveStarted )
                SW_LOG_INFO_ID( "Fighting.Event", "[Fighting] %# - fighter %#, move '%#', value %#", EnumNameCache::getEnumName( event._type ), event._player.value_or( constant::invalid_index::kInt32 ), event._moveID.c_str(), event._value );
            if ( event._type == FightingEvent::Type::RoundEnd )
                SW_LOG_INFO_ID( "Fighting.RoundEnd", "[Fighting] round %# ends - winner %# (2 = draw)", requireMatch().getRound(), event._value );
            if ( event._type != FightingEvent::Type::MatchEnd )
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
        if ( _setup.isActive() && isSetupExternal() == false )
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
            _setup.cancel();
        else if ( io.validate( _setup.isActive() == false ) == false )
            return;
        io.value( _setup._pickedStage );
        io.value( _setup._arrPickedID[kPlayer] );
        io.value( _setup._arrPickedID[kOpponent] );
        io.value( _setup._arrPickedStyle[kPlayer] );
        io.value( _setup._arrPickedStyle[kOpponent] );
        // 훈련 규칙은 판 도중에 켜고 끄므로 싣는다 — 아래 대전을 같은 규칙으로 열어야 라운드 시간이 맞는다.
        uint8 bTraining = _setup.isTraining() ? SW_TRUE : SW_FALSE;
        io.flag( bTraining );
        if ( io.isReading() && io.isOk() )
            _setup.setTraining( bTraining == SW_TRUE );
        // 대전은 같은 캐릭터로 연 뒤에 읽는다(키트 계약). 타이머 · 난수 · 컴퓨터의 손놀림은 상태 칸이다(범위는 `FightingAIState` 의 `PROPERTY( Min · Max )`). 입력 명령은 싣지 않는다.
        if ( io.optionalValue( _match, [this]() -> optional<FightingMatch>
        {
            FightingMatch match;
            if ( _setup.initializeMatch( match ) == false )
                return nullopt;
            return optional<FightingMatch>( std::move( match ) );
        } ) == false )
            return;
        io.end();
    }
} // namespace sw
