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
            applyCommand( survivor, isHuman( survivor ) ? pending : _bot.decideSurvivor( match, _stage, survivor ), deltaTime );
            pending._bUseTriggered = SW_FALSE; // 쓴 누름이다(봇이 움직인 걸음의 누름은 버린다)
        }
        (void)_killerRelease.update( frameTime ); // 풀려난 뒤의 첫 걸음을 따로 알리지 않는다
        if ( _killerRelease.isActive() == false )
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
            const bool           bResult = event._kind == AsymmetricHorrorEvent::Kind::SkillCheckResult;
            const bool           bCheck  = event._kind == AsymmetricHorrorEvent::Kind::SkillCheckStarted || bResult;
            const bool           bOthers = bCheck && event._subject != Internal::kPlayer; // 남의 스킬 체크는 알리지 않는다
            const hashed_string* pSound  = bOthers ? nullptr : &_arrEventSound[event._kind];
            if ( bResult && bOthers == false )
                pSound = event._value > 0.0f ? &_checkPassedSound : &_checkFailedSound;
            if ( pSound != nullptr )
                getSoundQueue().queueEvent( *pSound );
            if ( event._kind == AsymmetricHorrorEvent::Kind::GeneratorCompleted )
                SW_LOG_INFO_ID( "AsymmetricHorror.GeneratorCompleted", "[AsymmetricHorror] a generator runs (%# done)", match.getCompletedGeneratorCount() );
            else if ( event._kind == AsymmetricHorrorEvent::Kind::Hooked )
                SW_LOG_INFO_ID( "AsymmetricHorror.Hooked", "[AsymmetricHorror] a survivor is on a hook (stage %#)", event._value );
            else if ( event._kind == AsymmetricHorrorEvent::Kind::KillerAbilityUsed )
                SW_LOG_INFO_ID( "AsymmetricHorror.KillerAbility", "[AsymmetricHorror] '%#' uses its ability for %# s", _killer.c_str(), event._value );
            else if ( event._kind == AsymmetricHorrorEvent::Kind::Escaped )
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
