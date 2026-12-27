#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/Component/AsymmetricHorrorGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    namespace
    {
        struct AsymmetricHorrorGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "AHGM" };
            static constexpr int32           kPlayer       = 0;  ///< 늘 사람이 잡는 생존자(카메라 · 감시 값의 주인)
            static constexpr int32           kCompanion    = 1;  ///< 감시 값이 동료로 읽는 생존자
            static constexpr int32           kKiller       = -1; ///< 개발 명령이 살인마를 가리키는 번호(판의 이벤트와 같다)
            static constexpr int32           kMaxSurvivors = 32; ///< 사람 비트(`_humanMask`)에 들어가는 수
        };
    } // namespace

    AsymmetricHorrorGameModeComponent::AsymmetricHorrorGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _match{}
        , _listEvent{}
    {
    }

    AsymmetricHorrorGameModeComponent::~AsymmetricHorrorGameModeComponent() = default;

    AsymmetricHorrorMatchRules AsymmetricHorrorGameModeComponent::makeSettings() const
    {
        AsymmetricHorrorMatchRules settings;
        settings._killerID  = _killer.key();
        settings._fixedStep = _fixedStep;
        settings._seed      = _seed;
        return settings;
    }

    bool AsymmetricHorrorGameModeComponent::initializeMatch()
    {
        _match.reset();
        optional<AsymmetricHorrorMatch> made = AsymmetricHorrorMatch::make( makeSettings(), *_pCatalog );
        if ( made.has_value() == false )
            return false;
        _match.emplace( std::move( *made ) );
        return true;
    }

    bool AsymmetricHorrorGameModeComponent::startGame()
    {
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        if ( _stage._listSurvivorStart.size() > static_cast<size_t>( AsymmetricHorrorGameModeComponentInternal::kMaxSurvivors ) )
        {
            SW_LOG_ERROR_ID( "AsymmetricHorror.TooManySurvivors", "Asymmetric horror game mode: %# survivors but a match holds at most %# - the match does not open", _stage._listSurvivorStart.size(),
                             AsymmetricHorrorGameModeComponentInternal::kMaxSurvivors );
            return false;
        }
        if ( initializeMatch() == false )
        {
            SW_LOG_ERROR_ID( "AsymmetricHorror.MatchRefused", "Asymmetric horror game mode: the match refused killer '%#' or the fixed step %# - the match does not open", _killer.c_str(), _fixedStep );
            return false;
        }
        if ( _stage.populate( *_match ) == false )
            return false;
        _match->start();
        _bot.initialize( _botSettings );
        _listCommand.assign( _stage._listSurvivorStart.size(), AsymmetricHorrorCommand{} );
        _killerRelease.start( _killerReleaseDuration );
        return true;
    }

    void AsymmetricHorrorGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "AsymmetricHorror.Started", "[AsymmetricHorror] %# survivors against '%#', %# generators to the gates", requireMatch().getSurvivorCount(), _killer.c_str(), countRemainingGenerators() );
    }

    bool AsymmetricHorrorGameModeComponent::submitSurvivorInput( int32 survivor, const AsymmetricHorrorCommand& command )
    {
        const bool bKnown = VectorUtil::isValidIndex( _listCommand, survivor );
        if ( isAcceptingInput() == false || bKnown == false )
            return false;
        if ( survivor != AsymmetricHorrorGameModeComponentInternal::kPlayer && command.isIdle() == false )
            _humanMask |= 1u << static_cast<uint32>( survivor );
        AsymmetricHorrorCommand& pending = _listCommand[static_cast<size_t>( survivor )];
        pending._move                    = command._move;
        pending._bUseHeld                = command._bUseHeld;
        if ( command._bUseTriggered == SW_TRUE )
            pending._bUseTriggered = SW_TRUE;
        return true;
    }

    void AsymmetricHorrorGameModeComponent::releaseSurvivor( int32 survivor )
    {
        if ( survivor == AsymmetricHorrorGameModeComponentInternal::kPlayer || VectorUtil::isValidIndex( _listCommand, survivor ) == false )
            return;
        _humanMask &= ~( 1u << static_cast<uint32>( survivor ) );
        _listCommand[static_cast<size_t>( survivor )] = AsymmetricHorrorCommand{};
    }

    bool AsymmetricHorrorGameModeComponent::isHuman( int32 survivor ) const
    {
        if ( isAutoPlayOn() )
            return false;
        return survivor == AsymmetricHorrorGameModeComponentInternal::kPlayer || ( _humanMask & ( 1u << static_cast<uint32>( survivor ) ) ) != 0;
    }

    void AsymmetricHorrorGameModeComponent::interact( int32 survivor )
    {
        AsymmetricHorrorMatch&          match     = requireMatch();
        const AsymmetricHorrorSurvivor& self      = *match.findSurvivor( survivor );
        const InteractionProgress*      pProgress = match.findActivityProgress( survivor );
        if ( pProgress != nullptr && match.respondSkillCheck( survivor, pProgress->getTime() ) )
            return;
        if ( self._activity == SurvivorActivity::InLocker )
        {
            match.exitLocker( survivor );
            return;
        }
        if ( match.escape( survivor ) )
            return;
        for ( int32 other = 0; other < match.getSurvivorCount(); ++other )
        {
            if ( match.rescue( survivor, other ) )
                return;
        }
        for ( int32 gate = 0; gate < match.getGateCount(); ++gate )
        {
            if ( match.startOpenGate( survivor, gate ) )
                return;
        }
        for ( int32 other = 0; other < match.getSurvivorCount(); ++other )
        {
            if ( match.startHeal( survivor, other ) )
                return;
        }
        for ( int32 generator = 0; generator < match.getGeneratorCount(); ++generator )
        {
            if ( match.startRepair( survivor, generator ) )
                return;
        }
        for ( size_t pallet = 0; pallet < _stage._listPallet.size(); ++pallet )
        {
            if ( match.dropPallet( survivor, static_cast<int32>( pallet ) ) )
                return;
        }
        for ( size_t window = 0; window < _stage._listWindow.size(); ++window )
        {
            if ( match.vault( survivor, static_cast<int32>( window ) ) )
                return;
        }
        for ( size_t locker = 0; locker < _stage._listLocker.size(); ++locker )
        {
            if ( match.enterLocker( survivor, static_cast<int32>( locker ) ) )
                return;
        }
    }

    void AsymmetricHorrorGameModeComponent::applyCommand( int32 survivor, const AsymmetricHorrorCommand& command, float32 deltaTime )
    {
        AsymmetricHorrorMatch&                match = requireMatch();
        const AsymmetricHorrorSurvivor* const pSelf = match.findSurvivor( survivor );
        if ( pSelf == nullptr || pSelf->isStanding() == false )
            return;
        match.setStruggling( survivor, command._bUseHeld == SW_TRUE );
        match.setWiggling( survivor, command._bUseHeld == SW_TRUE );
        match.moveSurvivor( survivor, _stage.limitMove( pSelf->_position, float3::fromHorizontal( command._move ) ), deltaTime );
        if ( command._bUseTriggered == SW_TRUE )
            interact( survivor );
    }

    void AsymmetricHorrorGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        AsymmetricHorrorMatch& match     = requireMatch();
        const float32          deltaTime = frameTime.count();
        for ( int32 survivor = 0; survivor < match.getSurvivorCount(); ++survivor )
        {
            AsymmetricHorrorCommand& pending = _listCommand[static_cast<size_t>( survivor )];
            if ( isHuman( survivor ) )
                applyCommand( survivor, pending, deltaTime );
            else if ( _bSurvivorBotsFrozen == SW_FALSE )
                applyCommand( survivor, _bot.decideSurvivor( match, _stage, survivor ), deltaTime );
            pending._bUseTriggered = SW_FALSE; // 쓴 누름이다(봇이 움직인 걸음의 누름은 버린다)
        }
        (void)_killerRelease.update( frameTime ); // 풀려난 뒤의 첫 걸음을 따로 알리지 않는다
        if ( _killerRelease.isActive() == false && _bKillerFrozen == SW_FALSE )
            _bot.stepKiller( match, _stage, deltaTime );
        match.update( frameTime );
        settle();
    }

    void AsymmetricHorrorGameModeComponent::settle()
    {
        AsymmetricHorrorMatch& match = requireMatch();
        _listEvent.clear();
        match.pollEvents( _listEvent );
        for ( const AsymmetricHorrorEvent& event : _listEvent )
        {
            using Internal               = AsymmetricHorrorGameModeComponentInternal;
            const bool           bResult = event._type == AsymmetricHorrorEvent::Type::SkillCheckResult;
            const bool           bCheck  = event._type == AsymmetricHorrorEvent::Type::SkillCheckStarted || bResult;
            const bool           bOthers = bCheck && event._subject != Internal::kPlayer; // 남의 스킬 체크는 알리지 않는다
            const hashed_string* pSound  = bOthers ? nullptr : &_arrEventSound[event._type];
            if ( bResult && bOthers == false )
                pSound = event._value > 0.0f ? &_checkPassedSound : &_checkFailedSound;
            if ( pSound != nullptr )
                getSoundQueue().queueEvent( *pSound );
            if ( bResult && bOthers == false )
                SW_LOG_INFO_ID( "AsymmetricHorror.SkillCheck", "[AsymmetricHorror] skill check %#", event._value > 0.0f ? "passed" : "failed" );
            else if ( event._type == AsymmetricHorrorEvent::Type::GeneratorCompleted )
                SW_LOG_INFO_ID( "AsymmetricHorror.GeneratorCompleted", "[AsymmetricHorror] a generator runs (%# done)", match.getCompletedGeneratorCount() );
            else if ( event._type == AsymmetricHorrorEvent::Type::Hooked )
                SW_LOG_INFO_ID( "AsymmetricHorror.Hooked", "[AsymmetricHorror] a survivor is on a hook (stage %#)", event._value );
            else if ( event._type == AsymmetricHorrorEvent::Type::KillerAbilityUsed )
                SW_LOG_INFO_ID( "AsymmetricHorror.KillerAbility", "[AsymmetricHorror] '%#' uses its ability for %# s", _killer.c_str(), event._value );
            else if ( event._type == AsymmetricHorrorEvent::Type::Escaped )
                SW_LOG_INFO_ID( "AsymmetricHorror.Escaped", "[AsymmetricHorror] a survivor escaped through the %#", event._value > 0.0f ? "hatch" : "gate" );
        }
        if ( match.isMatchEnded() == false )
            return;
        const optional<int32> winner = match.getMatch().getWinningTeam();
        MatchResult           result = winner.has_value() ? MatchResult::Lose : MatchResult::Draw;
        if ( winner == match.getSurvivorTeam() )
            result = MatchResult::Win;
        finishMatch( result );
        SW_LOG_INFO_ID( "AsymmetricHorror.Ended", "[AsymmetricHorror] %# - %# escaped, %# sacrificed", findResultName( result ), countEscaped(), countSacrificed() );
    }

    void AsymmetricHorrorGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        MinigameResultValue::addMoney( outListValue, static_cast<int64>( countEscaped() ) * _escapeReward );
    }

    bool AsymmetricHorrorGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        const AsymmetricHorrorSurvivor* pPlayer = _match.has_value() ? _match->findSurvivor( AsymmetricHorrorGameModeComponentInternal::kPlayer ) : nullptr; // 카메라는 판을 열기 전에도 묻는다
        return tryMakeCameraFocus( toAbsolute( pPlayer != nullptr ? pPlayer->_position : float3{} )._value, outFocusObject, outFocusPosition );
    }

    int32 AsymmetricHorrorGameModeComponent::countOpenGates() const
    {
        const AsymmetricHorrorMatch& match = requireMatch();
        int32                        count = 0;
        for ( int32 gate = 0; gate < match.getGateCount(); ++gate )
        {
            count += match.findGate( gate )->_progress.isCompleted() ? 1 : 0;
        }
        return count;
    }

    int32 AsymmetricHorrorGameModeComponent::countState( SurvivorState state ) const
    {
        const AsymmetricHorrorMatch& match = requireMatch();
        int32                        count = 0;
        for ( int32 survivor = 0; survivor < match.getSurvivorCount(); ++survivor )
        {
            count += match.findSurvivor( survivor )->_state == state ? 1 : 0;
        }
        return count;
    }

    optional<SurvivorState> AsymmetricHorrorGameModeComponent::findPlayerState() const
    {
        const AsymmetricHorrorSurvivor* const pPlayer = findSurvivor( AsymmetricHorrorGameModeComponentInternal::kPlayer );
        return pPlayer != nullptr ? optional<SurvivorState>{ pPlayer->_state } : nullopt;
    }

    optional<SurvivorState> AsymmetricHorrorGameModeComponent::findCompanionState() const
    {
        const AsymmetricHorrorSurvivor* const pCompanion = findSurvivor( AsymmetricHorrorGameModeComponentInternal::kCompanion );
        return pCompanion != nullptr ? optional<SurvivorState>{ pCompanion->_state } : nullopt;
    }

    optional<int32> AsymmetricHorrorGameModeComponent::findPlayerHookStage() const
    {
        const AsymmetricHorrorSurvivor* const pPlayer = findSurvivor( AsymmetricHorrorGameModeComponentInternal::kPlayer );
        return pPlayer != nullptr ? optional<int32>{ pPlayer->_hookStage } : nullopt;
    }

    optional<float32> AsymmetricHorrorGameModeComponent::findPlayerScore() const
    {
        const AsymmetricHorrorSurvivor* const pPlayer = findSurvivor( AsymmetricHorrorGameModeComponentInternal::kPlayer );
        if ( pPlayer == nullptr )
            return nullopt;
        float32 total = 0.0f;
        for ( const StatValue& value : pPlayer->_score.getValues() )
        {
            total += value._value;
        }
        return total;
    }

    optional<float32> AsymmetricHorrorGameModeComponent::findSkillCheckLeft() const
    {
        constexpr int32                  kPlayer   = AsymmetricHorrorGameModeComponentInternal::kPlayer;
        const InteractionProgress* const pProgress = _match.has_value() ? _match->findActivityProgress( kPlayer ) : nullptr;
        const bool                       bOpen     = pProgress != nullptr && pProgress->hasPendingSkillCheck() && pProgress->getSkillCheckParticipant() == static_cast<uint32>( kPlayer );
        return bOpen ? optional<float32>{ pProgress->getSkillCheckTargetTime() - pProgress->getTime() } : nullopt;
    }

    int32 AsymmetricHorrorGameModeComponent::getDroppedPalletCount() const
    {
        int32 count = 0;
        for ( size_t pallet = 0; pallet < _stage._listPallet.size(); ++pallet )
        {
            count += requireMatch().getPalletState( static_cast<int32>( pallet ) ) == PalletState::Dropped ? 1 : 0;
        }
        return count;
    }

    int32 AsymmetricHorrorGameModeComponent::countKickedGenerators() const
    {
        const AsymmetricHorrorMatch& match = requireMatch();
        int32                        count = 0;
        for ( int32 generator = 0; generator < match.getGeneratorCount(); ++generator )
        {
            count += match.findGenerator( generator )->_bKicked == SW_TRUE ? 1 : 0;
        }
        return count;
    }

    float32 AsymmetricHorrorGameModeComponent::sumRepairProgress() const
    {
        const AsymmetricHorrorMatch& match = requireMatch();
        float32                      sum   = 0.0f;
        for ( int32 generator = 0; generator < match.getGeneratorCount(); ++generator )
        {
            sum += match.findGenerator( generator )->_progress.getProgress();
        }
        return sum;
    }

    bool AsymmetricHorrorGameModeComponent::freezeKiller( float32 on )
    {
        _bKillerFrozen = on != 0.0f ? SW_TRUE : SW_FALSE;
        if ( _bKillerFrozen == SW_FALSE )
            _killerRelease.clear();
        return true;
    }

    bool AsymmetricHorrorGameModeComponent::freezeSurvivorBots( float32 on )
    {
        _bSurvivorBotsFrozen = on != 0.0f ? SW_TRUE : SW_FALSE;
        if ( _bSurvivorBotsFrozen == SW_FALSE || _match.has_value() == false )
            return true;
        // 하던 수리 · 치료에서도 손을 떼야 멈춘 것이다. 걸음만 멈추면 붙잡은 발전기가 계속 돈다.
        for ( int32 survivor = 0; survivor < _match->getSurvivorCount(); ++survivor )
        {
            if ( isHuman( survivor ) == false )
                _match->stopActivity( survivor );
        }
        return true;
    }

    bool AsymmetricHorrorGameModeComponent::hitSurvivor( int32 survivor )
    {
        return _match.has_value() && _match->hitSurvivor( survivor ) != KillerAttackResult::NotReady;
    }

    bool AsymmetricHorrorGameModeComponent::place( int32 subject, float32 x, float32 z )
    {
        using Internal = AsymmetricHorrorGameModeComponentInternal;
        if ( _match.has_value() == false )
            return false;
        const float3 position{ x, 0.0f, z };
        if ( subject != Internal::kKiller )
            return _match->placeSurvivor( subject, position );
        _match->placeKiller( position, _match->findSurvivor( Internal::kPlayer )->_position ); // 무대에는 생존자가 하나는 있다(`populate`)
        return true;
    }

    float32 AsymmetricHorrorGameModeComponent::getPlayerX() const
    {
        const AsymmetricHorrorSurvivor* pPlayer = requireMatch().findSurvivor( AsymmetricHorrorGameModeComponentInternal::kPlayer );
        return pPlayer != nullptr ? pPlayer->_position._x : 0.0f;
    }

    SurvivorActivity AsymmetricHorrorGameModeComponent::getPlayerActivity() const
    {
        const AsymmetricHorrorSurvivor* pPlayer = requireMatch().findSurvivor( AsymmetricHorrorGameModeComponentInternal::kPlayer );
        return pPlayer != nullptr ? pPlayer->_activity : SurvivorActivity::None;
    }

    void AsymmetricHorrorGameModeComponent::serializeGameState( StateIO& io )
    {
        using Internal = AsymmetricHorrorGameModeComponentInternal;
        io.header( Internal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 판은 같은 카탈로그 · 설정으로 새로 연 뒤에 읽는다(키트 계약). 무대와 생존자는 바이트가 정한다.
        // 사람 비트 · 봇의 기억 · 받아 둔 입력 · 살인마 풀림 · 결과는 상태 칸이다(`GameModeComponent::serializeState`).
        if ( io.validate( isStarted() ) == false ) // 카탈로그는 `startGame` 이 묶는다
            return;
        if ( io.isReading() && initializeMatch() == false )
        {
            SW_LOG_ERROR_ID( "AsymmetricHorror.StateNeedsCatalog", "Asymmetric horror game mode: the match refused to open for the state read" );
            io.fail();
            return;
        }
        if ( io.validateFilled( _match ) == false )
            return;
        io.value( *_match );
        if ( io.isOk() == false )
            return;
        io.validate( _match->getSurvivorCount() == static_cast<int32>( _listCommand.size() ) );
        io.end();
    }
} // namespace sw
