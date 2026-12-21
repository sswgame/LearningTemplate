#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/Component/MechArenaGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"

namespace sw
{
    namespace
    {
        struct MechArenaGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "MAGM" };

            static constexpr uint32  kBotSalt      = 1; ///< 판 씨앗에서 컴퓨터 손놀림의 수열을 뽑는 소금
            static constexpr float32 kEvenChance   = 0.5f;
            static constexpr float32 kMinDirection = 1.0e-3f;

            /** @brief 두 입력의 누름을 합칩니다(@p latest 의 이동 · 사격 · 부유는 그대로 이긴다). */
            static MechInput mergePresses( const MechInput& queued, const MechInput& latest )
            {
                MechInput merged   = latest;
                merged._bDash      = static_cast<uint8>( latest._bDash | queued._bDash );
                merged._bJump      = static_cast<uint8>( latest._bJump | queued._bJump );
                merged._bMelee     = static_cast<uint8>( latest._bMelee | queued._bMelee );
                merged._bSpecial   = static_cast<uint8>( latest._bSpecial | queued._bSpecial );
                merged._bTransform = static_cast<uint8>( latest._bTransform | queued._bTransform );
                merged._bLockOn    = static_cast<uint8>( latest._bLockOn | queued._bLockOn );
                if ( latest._skillSlot < 0 )
                    merged._skillSlot = queued._skillSlot;
                return merged;
            }
        };
    } // namespace

    MechArenaGameModeComponent::MechArenaGameModeComponent()
        : _pMechs{}
        , _pWeapons{}
        , _pProjectiles{}
        , _pMoves{}
        , _world{}
        , _listEvent{}
        , _cameraFocusPort{}
    {
    }

    MechArenaGameModeComponent::~MechArenaGameModeComponent() = default;

    bool MechArenaGameModeComponent::addPilot( MechArenaSimulation& inoutWorld, const MechPilotDesc& config )
    {
        const expected<int32> added = inoutWorld.addPilot( config );
        if ( added.has_value() )
            return true;
        SW_LOG_ERROR_ID( "MechArena.PilotRefused", "Mech arena game mode: a pilot of team %# with mech '%#' was refused (%#) - the match does not open", config._team,
                         config._listMechID.empty() ? "" : config._listMechID.front().c_str(), added.error() );
        return false;
    }

    optional<MechArenaSimulation> MechArenaGameModeComponent::makeWorld() const
    {
        if ( _listEnemyPlacement.empty() || _listPlayerMech.empty() )
        {
            SW_LOG_ERROR_ID( "MechArena.TeamEmpty", "Mech arena game mode: the player deck (%#) and the enemies (%#) must not be empty - the match does not open", _listPlayerMech.size(),
                             _listEnemyPlacement.size() );
            return nullopt;
        }
        MechArenaRules rules               = _rules;
        rules._seed                        = WorldSeed::makeForWorld( *this, _rules._seed ).getValue(); // 서버 월드의 판 씨앗은 클라이언트가 알지 못한다
        optional<MechArenaSimulation> made = MechArenaSimulation::make( rules, *_pMechs, *_pWeapons, *_pProjectiles, *_pMoves );
        if ( made.has_value() == false )
            return nullopt; // 규칙이 범위 밖이면 판이 오류를 남긴다
        MechArenaSimulation& outWorld = *made;
        (void)outWorld.addTeam( hashed_string( "Player" ) ); // 팀 번호는 더한 순서다(kPlayerTeam · kEnemyTeam)
        (void)outWorld.addTeam( hashed_string( "Enemy" ) );
        MechPilotDesc player;
        for ( const CatalogKey<MechDef>& mech : _listPlayerMech )
        {
            player._listMechID.push_back( mech.key() );
        }
        for ( const CatalogKey<MechSkillDef>& skill : _listPlayerSkill )
        {
            player._listSkillID.push_back( skill.key() );
        }
        player._spawnPosition = _playerSpawn;
        player._team          = kPlayerTeam;
        if ( addPilot( outWorld, player ) == false )
            return nullopt;
        for ( const int32 team : { kPlayerTeam, kEnemyTeam } )
        {
            for ( const MechArenaPilotPlacement& placement : team == kPlayerTeam ? _listAllyPlacement : _listEnemyPlacement )
            {
                MechPilotDesc config;
                config._listMechID    = { placement._mechID.key() };
                config._spawnPosition = placement._position;
                config._team          = team;
                if ( addPilot( outWorld, config ) == false )
                    return nullopt;
            }
        }
        return made;
    }

    bool MechArenaGameModeComponent::startGame()
    {
        const bool bCatalogsBound = acquireBoundCatalog( _pMechs ) && acquireBoundCatalog( _pWeapons ) && acquireBoundCatalog( _pProjectiles );
        if ( bCatalogsBound == false || acquireRequired( _moveDataPath, _pMoves ) == false )
            return false;
        _world.reset(); // 못 연 판은 앞 판을 남기지 않는다
        optional<MechArenaSimulation> opened = makeWorld();
        if ( opened.has_value() == false )
            return false;
        _world.emplace( std::move( *opened ) );
        requireWorld().start();
        _timer  = FixedStepTimer{ _rules._fixedStep, constant::time::kDefaultMaxFrameSeconds };
        _random = DeterministicRandom32( DeterministicRandom32::deriveSeed( _rules._seed, MechArenaGameModeComponentInternal::kBotSalt ) );
        _listBotHand.assign( static_cast<size_t>( requireWorld().getPilotCount() ), MechArenaBotHand{} );
        _command = MechInput{};
        return true;
    }

    void MechArenaGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "MechArena.Started", "[MechArena] %# pilots, gauge %# against %# - the player input arrives as commands", requireWorld().getPilotCount(), getPlayerGauge(), requireWorld().getTeamGauge( kEnemyTeam ) );
    }

    bool MechArenaGameModeComponent::submitPlayerInput( const MechInput& input )
    {
        if ( isAcceptingInput() == false )
            return false;
        _command = MechArenaGameModeComponentInternal::mergePresses( _command, input );
        return true;
    }

    bool MechArenaGameModeComponent::requestNextMech()
    {
        const MechPilot* const pPilot = isAcceptingInput() ? requireWorld().findPilot( kPlayer ) : nullptr;
        if ( pPilot == nullptr || pPilot->_listDeckMech.size() <= 1 )
            return false;
        const int32 next = ( pPilot->_nextDeckIndex + 1 ) % static_cast<int32>( pPilot->_listDeckMech.size() );
        return requireWorld().requestMechSwap( kPlayer, next ) == MechSwapResult::Ok;
    }

    AbsolutePosition MechArenaGameModeComponent::getPilotPosition( int32 pilot ) const
    {
        if ( _world.has_value() == false )
            return AbsolutePosition{}; // 카메라는 판이 열리기 전에도 초점을 묻는다
        const MechPilot* const pPilot = _world->findPilot( pilot );
        return pPilot != nullptr ? AbsolutePosition{ pPilot->_position } : AbsolutePosition{};
    }

    float32 MechArenaGameModeComponent::computeHealthRatio( int32 pilot ) const
    {
        const MechPilot* const pPilot        = requireWorld().findPilot( pilot );
        const bool             bPilotOnField = pPilot != nullptr && ( pPilot->_state == MechPilotState::Active || pPilot->_state == MechPilotState::Down );
        if ( bPilotOnField == false )
            return 0.0f;
        return pPilot->_healthMachine.getHealthRatio();
    }

    optional<int32> MechArenaGameModeComponent::findPlayerAmmo() const
    {
        if ( _world.has_value() == false )
            return nullopt;
        const MechPilot* const pPilot = _world->findPilot( kPlayer );
        const optional<int32>  shot   = pPilot != nullptr ? _world->findSlot( *pPilot, MechWeaponKind::Shot ) : nullopt;
        return shot.has_value() ? pPilot->_listWeaponState[static_cast<size_t>( *shot )].getMagazineAmmo() : 0;
    }

    optional<MechPilotState> MechArenaGameModeComponent::findPlayerState() const
    {
        if ( _world.has_value() == false )
            return nullopt;
        const MechPilot* const pPilot = _world->findPilot( kPlayer );
        return pPilot != nullptr ? pPilot->_state : MechPilotState::Waiting;
    }

    bool MechArenaGameModeComponent::CameraFocusPort::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return getPortOwner<const MechArenaGameModeComponent>( *this, offsetof( MechArenaGameModeComponent, _cameraFocusPort ) ).readCameraFocus( outFocusObject, outFocusPosition );
    }

    bool MechArenaGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return answerCameraFocus( getPilotPosition( kPlayer )._value, outFocusObject, outFocusPosition );
    }

    MechInput MechArenaGameModeComponent::consumePlayerInput()
    {
        const MechInput input = _command;
        MechInput       held;
        held._moveX  = _command._moveX;
        held._moveZ  = _command._moveZ;
        held._bFire  = _command._bFire;
        held._bHover = _command._bHover;
        _command     = held;
        return input;
    }

    optional<int32> MechArenaGameModeComponent::findNearestEnemy( int32 pilot ) const
    {
        const MechPilot& self        = *requireWorld().findPilot( pilot );
        float32          bestSquared = 0.0f;
        optional<int32>  best{};
        for ( int32 other = 0; other < requireWorld().getPilotCount(); ++other )
        {
            if ( requireWorld().isEnemyTarget( self._team, other ) == false )
                continue;
            const MechPilot& candidate       = *requireWorld().findPilot( other );
            const float32    distanceSquared = float3::getDistanceSquared( self._position, candidate._position );
            if ( best.has_value() && distanceSquared >= bestSquared )
                continue;
            bestSquared = distanceSquared;
            best        = other;
        }
        return best;
    }

    MechInput MechArenaGameModeComponent::makeBotInput( int32 pilot, StepSeconds step )
    {
        using Internal              = MechArenaGameModeComponentInternal;
        MechArenaBotHand& hand      = _listBotHand[static_cast<size_t>( pilot )];
        const bool        bDecision = hand._think.updateRepeat( step, _botThink, true );
        const MechPilot&  self      = *requireWorld().findPilot( pilot );
        MechInput         input;
        if ( self._state != MechPilotState::Active ) // 못 뛰는 조종사는 가까운 적을 찾지 않는다
            return input;
        const optional<int32> target = findNearestEnemy( pilot );
        if ( target.has_value() == false )
            return input;
        const float3  offset   = requireWorld().findPilot( *target )->_position - self._position;
        const float3  toTarget = float3( offset._x, 0.0f, offset._z );
        const float32 distance = toTarget.getLength();
        const float3  forward  = toTarget.normalizeOr( self._forward, Internal::kMinDirection );
        if ( bDecision )
        {
            hand._strafeSign = _random.nextChance( Internal::kEvenChance ) ? 1.0f : -1.0f;
            input._bDash     = _random.nextChance( _botDashChance ) ? SW_TRUE : SW_FALSE;
            input._bSpecial  = _random.nextChance( _botSpecialChance ) ? SW_TRUE : SW_FALSE;
            input._bMelee    = distance <= _botMeleeRange ? SW_TRUE : SW_FALSE;
        }
        const bool   bCloseIn = distance > _botKeepDistance;
        const float3 move     = bCloseIn ? forward : float3( forward._z, 0.0f, -forward._x ) * hand._strafeSign;
        input._moveX          = move._x;
        input._moveZ          = move._z;
        input._bFire          = distance <= _botFireRange ? SW_TRUE : SW_FALSE;
        return input;
    }

    hashed_string MechArenaGameModeComponent::findEventSound( const MechArenaEvent& event ) const
    {
        const bool bOwnOnly = event._kind == MechArenaEvent::Kind::Overheated || event._kind == MechArenaEvent::Kind::WokeUp || event._kind == MechArenaEvent::Kind::SkillEnded;
        if ( bOwnOnly && event._pilot != kPlayer )
            return hashed_string{}; // 남의 과열 · 기상 · 스킬 끝은 알리지 않는다
        if ( event._kind == MechArenaEvent::Kind::Fired )
        {
            // 주무기는 무기 표의 소리를 `queueWeaponSound` 가 낸다 — 여기는 특수기뿐이다.
            const MechPilot* const         pPilot = event._pilot.has_value() ? requireWorld().findPilot( *event._pilot ) : nullptr;
            const MechModeDef* const       pMode  = pPilot != nullptr ? pPilot->getMode() : nullptr;
            const MechWeaponSlotDef* const pSlot  = pMode != nullptr ? VectorUtil::findBy<&MechWeaponSlotDef::_id>( pMode->_listWeapon, event._id ) : nullptr;
            return pSlot != nullptr && pSlot->_kind == MechWeaponKind::Special ? pSlot->_fireSound : hashed_string{};
        }
        // 근접의 시작 · 맞음은 기술 표의 소리다.
        const bool                 bMelee = event._kind == MechArenaEvent::Kind::ComboAdvanced || ( event._kind == MechArenaEvent::Kind::Hit && event._id.empty() == false );
        const MoveFrameData* const pMove  = bMelee ? _pMoves->find( event._id ) : nullptr;
        if ( pMove != nullptr )
            return event._kind == MechArenaEvent::Kind::ComboAdvanced ? pMove->_startSound : pMove->_hitSound;
        return _arrEventSound[event._kind];
    }

    void MechArenaGameModeComponent::settle()
    {
        requireWorld().queueWeaponSound( getSoundQueue() );
        _listEvent.clear();
        requireWorld().pollEvents( _listEvent );
        for ( const MechArenaEvent& event : _listEvent )
        {
            const hashed_string sound = findEventSound( event );
            getSoundQueue().queueEvent( sound );
            if ( event._kind == MechArenaEvent::Kind::Destroyed )
            {
                SW_LOG_INFO_ID( "MechArena.Destroyed", "[MechArena] pilot %# destroyed, gauge %# against %#", event._pilot.value(), getPlayerGauge(), requireWorld().getTeamGauge( kEnemyTeam ) );
            }
            else if ( event._kind == MechArenaEvent::Kind::Respawned )
            {
                SW_LOG_INFO_ID( "MechArena.Respawned", "[MechArena] pilot %# launches again with '%#'", event._pilot.value(), event._id.c_str() );
            }
            else if ( event._kind == MechArenaEvent::Kind::MatchEnded )
            {
                MatchResult result = MatchResult::Draw;
                if ( requireWorld().getMatch().getWinningTeam() == kPlayerTeam )
                    result = MatchResult::Win;
                else if ( requireWorld().getMatch().getWinningTeam() == kEnemyTeam )
                    result = MatchResult::Lose;
                finishMatch( result );
                SW_LOG_INFO_ID( "MechArena.MatchEnd", "[MechArena] the match ends - winning team %# (-1 = draw)", requireWorld().getMatch().getWinningTeam().value_or( constant::invalid_index::kInt32 ) );
            }
        }
    }

    void MechArenaGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const bool  bAutoPlay = isAutoPlayOn();
        const int32 stepCount = _timer.consume( frameTime );
        for ( int32 step = 0; step < stepCount && requireWorld().isMatchEnded() == false; ++step )
        {
            for ( int32 pilot = 0; pilot < requireWorld().getPilotCount(); ++pilot )
            {
                const bool bHuman = pilot == kPlayer && bAutoPlay == false;
                requireWorld().setInput( pilot, bHuman ? consumePlayerInput() : makeBotInput( pilot, _timer.getStep() ) );
            }
            requireWorld().update( _timer.getStep() );
        }
        settle();
    }

    void MechArenaGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( MechArenaGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판만 쓰고 읽는다. 열리지 않은 판은 카탈로그도 판도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _world ) == false )
            return;
        // 판은 같은 설정 · 카탈로그로 새로 열어 읽는다(키트 계약). 타이머 · 난수 · 컴퓨터 손놀림은 상태 칸이고, 손놀림 수는 판의 조종사 수와 견준다. 입력 명령은 싣지 않는다.
        if ( io.valueMade( _world, [this]()
        { return makeWorld(); } ) == false )
            return;
        io.check( io.isWriting() || static_cast<int32>( _listBotHand.size() ) == requireWorld().getPilotCount() );
        io.end();
    }
} // namespace sw
