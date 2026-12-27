#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/Component/MechArenaGameModeComponent.h"

#include "Core/Algorithm/NearestTracker.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct MechArenaGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "MAGM" };

            static constexpr uint32      kBotSalt      = 1; ///< 판 씨앗에서 컴퓨터 손놀림의 수열을 뽑는 소금
            static constexpr float32     kEvenChance   = 0.5f;
            static constexpr float32     kMinDirection = MathUtil::kCoarseEpsilon;
            static constexpr const utf8* kHangarFile   = "mecharena.hangar"; ///< 플랫폼 클라우드 저장의 파일 이름
        };
    } // namespace

    MechArenaGameModeComponent::MechArenaGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pMechs{}
        , _pWeapons{}
        , _pProjectiles{}
        , _pMoves{}
        , _pHangarCatalog{}
        , _hangar{}
        , _listSortie{}
        , _simulation{}
        , _bBotIdle{ SW_FALSE }
        , _listEvent{}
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
        if ( _listEnemyPlacement.empty() || _listSortie.empty() )
        {
            SW_LOG_ERROR_ID( "MechArena.TeamEmpty", "Mech arena game mode: the player deck (%#) and the enemies (%#) must not be empty - the match does not open", _listSortie.size(),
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
        player._listMechID = _listSortie;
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
        _simulation.reset(); // 못 연 판은 앞 판을 남기지 않는다
        if ( openHangar() == false )
            return false;
        optional<MechArenaSimulation> opened = makeWorld();
        if ( opened.has_value() == false )
            return false;
        _simulation.emplace( std::move( *opened ) );
        requireSimulation().start();
        _timer  = FixedStepTimer{ _rules._fixedStep, constant::time::kDefaultMaxFrameSeconds };
        _random = DeterministicRandom32( DeterministicRandom32::deriveSeed( _rules._seed, MechArenaGameModeComponentInternal::kBotSalt ) );
        _listAIState.assign( static_cast<size_t>( requireSimulation().getPilotCount() ), MechArenaAIState{} );
        _command = MechInput{};
        return true;
    }

    bool MechArenaGameModeComponent::openHangar()
    {
        _hangar = MechHangar{};
        _pHangarCatalog.reset();
        if ( _hangarTreePath.path().empty() == false )
        {
            if ( acquireRequiredSnapshot( _hangarTreePath.path(), _pHangarCatalog ) == false )
                return false;
            const SkillTreeDef* const pTree = _pHangarCatalog->find( _hangarTreeID );
            if ( pTree == nullptr )
            {
                SW_LOG_ERROR_ID( "MechArena.HangarTreeMissing", "Mech arena game mode: '%#' has no development tree '%#' - the match does not open", _hangarTreePath.path(),
                                 _hangarTreeID.c_str() );
                return false;
            }
            _hangar.initialize( pTree );
            PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
            if ( pStats != nullptr && pStats->readProgress( MechArenaGameModeComponentInternal::kHangarFile, _hangar ) == false )
            {
                SW_LOG_ERROR_ID( "MechArena.HangarSaveRefused", "Mech arena game mode: the saved hangar '%#' does not fit the development tree - it starts empty",
                                 MechArenaGameModeComponentInternal::kHangarFile );
            }
        }
        _listSortie.clear();
        for ( const CatalogKey<MechDef>& mech : _listPlayerMech )
        {
            if ( _hangar.isOwned( mech.key() ) )
                _listSortie.push_back( mech.key() );
        }
        return true;
    }

    void MechArenaGameModeComponent::saveHangar() const
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr || pStats->writeProgress( MechArenaGameModeComponentInternal::kHangarFile, _hangar ) == false )
            SW_LOG_WARNING_ID( "MechArena.HangarNotSaved", "Mech arena game mode: the hangar could not be saved - it is lost when this game ends" );
    }

    bool MechArenaGameModeComponent::unlockNextMech()
    {
        const optional<hashed_string> developed = _hangar.unlockNextMech();
        if ( developed.has_value() == false )
            return false;
        saveHangar();
        SW_LOG_INFO_ID( "MechArena.Developed", "[MechArena] '%#' developed, %# points left", developed->c_str(), _hangar.getPoints() );
        return true;
    }

    bool MechArenaGameModeComponent::paintNextLivery()
    {
        if ( _pHangarCatalog == nullptr || isStarted() == false )
            return false;
        const MechPilot* const   pPilot     = requireSimulation().findPilot( kPlayer );
        const vector<LiveryDef>& listLivery = _pMechs->getLiveries();
        const bool               bNoMech    = pPilot == nullptr || pPilot->getMech() == nullptr;
        if ( bNoMech || listLivery.empty() )
            return false;
        const hashed_string mechID  = pPilot->getMech()->_id;
        const hashed_string current = _hangar.getLivery( mechID );
        size_t              next    = 0;
        for ( size_t index = 0; index < listLivery.size(); ++index )
        {
            if ( listLivery[index]._id == current )
                next = ( index + 1 ) % listLivery.size();
        }
        _hangar.setLivery( mechID, listLivery[next]._id );
        saveHangar();
        SW_LOG_INFO_ID( "MechArena.Painted", "[MechArena] '%#' painted '%#'", mechID.c_str(), listLivery[next]._id.c_str() );
        return true;
    }

    const LiveryDef* MechArenaGameModeComponent::findPlayerLivery() const
    {
        if ( isStarted() == false )
            return nullptr;
        const MechPilot* const pPilot = requireSimulation().findPilot( kPlayer );
        if ( pPilot == nullptr || pPilot->getMech() == nullptr )
            return nullptr;
        return _pMechs->findLivery( _hangar.getLivery( pPilot->getMech()->_id ) );
    }

    string MechArenaGameModeComponent::describePlayerLivery() const
    {
        const LiveryDef* const pLivery = findPlayerLivery();
        return pLivery != nullptr ? string( pLivery->_id.c_str() ) : string( "(none)" );
    }

    string MechArenaGameModeComponent::describePlayerMech() const
    {
        const MechPilot* const pPilot = _simulation.has_value() ? _simulation->findPilot( kPlayer ) : nullptr;
        return pPilot != nullptr && pPilot->getMech() != nullptr ? string( pPilot->getMech()->_id.c_str() ) : string( "(none)" );
    }

    optional<int32> MechArenaGameModeComponent::findPlayerLockTarget() const
    {
        return _simulation.transform( []( const MechArenaSimulation& world )
        { return world.findLockedPilot( kPlayer ).value_or( constant::invalid_index::kInt32 ); } );
    }

    optional<float32> MechArenaGameModeComponent::findPlayerBoostHeat() const
    {
        const MechPilot* const pPilot = _simulation.has_value() ? _simulation->findPilot( kPlayer ) : nullptr;
        return pPilot != nullptr ? optional<float32>( pPilot->_boost.getRatio() ) : nullopt;
    }

    optional<int32> MechArenaGameModeComponent::findPlayerOverheated() const
    {
        const MechPilot* const pPilot = _simulation.has_value() ? _simulation->findPilot( kPlayer ) : nullptr;
        return pPilot != nullptr ? optional<int32>( pPilot->_boost.isOverheated() ? 1 : 0 ) : nullopt;
    }

    bool MechArenaGameModeComponent::devHurt( int32 pilot, float32 damage )
    {
        const bool bPilotFound = isAcceptingInput() && requireSimulation().findPilot( pilot ) != nullptr;
        if ( bPilotFound == false || damage <= 0.0f )
            return false;
        requireSimulation().applyDamage( constant::invalid_index::kInt32, pilot, damage, 0.0f, Duration::zero() );
        return true;
    }

    bool MechArenaGameModeComponent::devPlace( int32 pilot, float32 x, float32 z )
    {
        if ( isAcceptingInput() == false || requireSimulation().findPilot( pilot ) == nullptr )
            return false;
        requireSimulation().teleport( pilot, float3{ x, 0.0f, z } );
        return true;
    }

    void MechArenaGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "MechArena.Started", "[MechArena] %# pilots, gauge %# against %# - the player input arrives as commands", requireSimulation().getPilotCount(), getPlayerGauge(), requireSimulation().getTeamGauge( kEnemyTeam ) );
    }

    bool MechArenaGameModeComponent::submitPlayerInput( const MechInput& input )
    {
        if ( isAcceptingInput() == false )
            return false;
        const MechInput queued = _command;
        _command               = input;
        _command.mergeQueuedPresses( queued );
        return true;
    }

    bool MechArenaGameModeComponent::requestNextMech()
    {
        const MechPilot* const pPilot = isAcceptingInput() ? requireSimulation().findPilot( kPlayer ) : nullptr;
        if ( pPilot == nullptr || pPilot->_listDeckMech.size() <= 1 )
            return false;
        const int32 next = ( pPilot->_nextDeckIndex + 1 ) % static_cast<int32>( pPilot->_listDeckMech.size() );
        return requireSimulation().requestMechSwap( kPlayer, next ) == MechSwapResult::Ok;
    }

    AbsolutePosition MechArenaGameModeComponent::getPilotPosition( int32 pilot ) const
    {
        if ( _simulation.has_value() == false )
            return AbsolutePosition{}; // 카메라는 판이 열리기 전에도 초점을 묻는다
        const MechPilot* const pPilot = _simulation->findPilot( pilot );
        return pPilot != nullptr ? AbsolutePosition{ pPilot->_position } : AbsolutePosition{};
    }

    float32 MechArenaGameModeComponent::computeHealthRatio( int32 pilot ) const
    {
        const MechPilot* const pPilot        = requireSimulation().findPilot( pilot );
        const bool             bPilotOnField = pPilot != nullptr && ( pPilot->_state == MechPilotState::Active || pPilot->_state == MechPilotState::Down );
        if ( bPilotOnField == false )
            return 0.0f;
        return pPilot->_healthStateMachine.getHealthRatio();
    }

    optional<int32> MechArenaGameModeComponent::findPlayerAmmo() const
    {
        if ( _simulation.has_value() == false )
            return nullopt;
        const MechPilot* const pPilot = _simulation->findPilot( kPlayer );
        const optional<int32>  shot   = pPilot != nullptr ? _simulation->findSlot( *pPilot, MechWeaponKind::Shot ) : nullopt;
        return shot.has_value() ? pPilot->_listWeaponState[static_cast<size_t>( *shot )].getMagazineAmmo() : 0;
    }

    optional<MechPilotState> MechArenaGameModeComponent::findPlayerState() const
    {
        if ( _simulation.has_value() == false )
            return nullopt;
        const MechPilot* const pPilot = _simulation->findPilot( kPlayer );
        return pPilot != nullptr ? pPilot->_state : MechPilotState::Waiting;
    }

    bool MechArenaGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( getPilotPosition( kPlayer )._value, outFocusObject, outFocusPosition );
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
        const MechPilot&                         self = *requireSimulation().findPilot( pilot );
        NearestTracker<int32, NearestTie::First> nearest; // 같은 거리면 번호가 작은 쪽
        for ( int32 other = 0; other < requireSimulation().getPilotCount(); ++other )
        {
            if ( requireSimulation().isEnemyTarget( self._team, other ) == false )
                continue;
            nearest.offer( float3::getDistanceSquared( self._position, requireSimulation().findPilot( other )->_position ), other );
        }
        return nearest.getBest();
    }

    MechInput MechArenaGameModeComponent::makeBotInput( int32 pilot, StepSeconds step )
    {
        using Internal              = MechArenaGameModeComponentInternal;
        MechArenaAIState& hand      = _listAIState[static_cast<size_t>( pilot )];
        const bool        bDecision = hand._think.updateRepeat( step, _botThink, true );
        const MechPilot&  self      = *requireSimulation().findPilot( pilot );
        MechInput         input;
        if ( self._state != MechPilotState::Active || _bBotIdle == SW_TRUE ) // 못 뛰는 조종사는 가까운 적을 찾지 않는다
            return input;
        const optional<int32> target = findNearestEnemy( pilot );
        if ( target.has_value() == false )
            return input;
        const float3  offset   = requireSimulation().findPilot( *target )->_position - self._position;
        const float3  toTarget = float3( offset._x, 0.0f, offset._z );
        const float32 distance = toTarget.getLength();
        const float3  forward  = toTarget.normalizedOr( self._forward, Internal::kMinDirection );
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
            const MechPilot* const         pPilot = event._pilot.has_value() ? requireSimulation().findPilot( *event._pilot ) : nullptr;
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
        requireSimulation().queueWeaponSound( getSoundQueue() );
        _listEvent.clear();
        requireSimulation().pollEvents( _listEvent );
        for ( const MechArenaEvent& event : _listEvent )
        {
            const hashed_string sound = findEventSound( event );
            getSoundQueue().queueEvent( sound );
            if ( event._kind != MechArenaEvent::Kind::Fired && event._pilot.has_value() ) // 사격은 초마다 여러 번이라 남기지 않는다
                SW_LOG_INFO_ID( "MechArena.Event", "[MechArena] %# - pilot %#, '%#', value %#", getEnumName( event._kind ), *event._pilot, event._id.c_str(), event._value );
            if ( event._kind == MechArenaEvent::Kind::Destroyed )
            {
                SW_LOG_INFO_ID( "MechArena.Destroyed", "[MechArena] pilot %# destroyed, gauge %# against %#", event._pilot.value(), getPlayerGauge(), requireSimulation().getTeamGauge( kEnemyTeam ) );
            }
            else if ( event._kind == MechArenaEvent::Kind::Respawned )
            {
                SW_LOG_INFO_ID( "MechArena.Respawned", "[MechArena] pilot %# launches again with '%#'", event._pilot.value(), event._id.c_str() );
            }
            else if ( event._kind == MechArenaEvent::Kind::MatchEnded )
            {
                MatchResult result = MatchResult::Draw;
                if ( requireSimulation().getMatch().getWinningTeam() == kPlayerTeam )
                    result = MatchResult::Win;
                else if ( requireSimulation().getMatch().getWinningTeam() == kEnemyTeam )
                    result = MatchResult::Lose;
                finishMatch( result );
                if ( _pHangarCatalog != nullptr )
                {
                    _hangar.earn( result == MatchResult::Win ? _developPointsWin : _developPointsLoss );
                    saveHangar();
                }
                SW_LOG_INFO_ID( "MechArena.MatchEnd", "[MechArena] the match ends - winning team %# (-1 = draw)", requireSimulation().getMatch().getWinningTeam().value_or( constant::invalid_index::kInt32 ) );
            }
        }
    }

    void MechArenaGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const bool bAutoPlay = isAutoPlayOn();
        for ( const StepSeconds stepTime : _timer.consume( frameTime ) )
        {
            if ( requireSimulation().isMatchEnded() )
                break;
            for ( int32 pilot = 0; pilot < requireSimulation().getPilotCount(); ++pilot )
            {
                const bool bHuman = pilot == kPlayer && bAutoPlay == false;
                requireSimulation().setInput( pilot, bHuman ? consumePlayerInput() : makeBotInput( pilot, stepTime ) );
            }
            requireSimulation().update( stepTime );
        }
        settle();
    }

    void MechArenaGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( MechArenaGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판만 쓰고 읽는다. 열리지 않은 판은 카탈로그도 판도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _simulation ) == false )
            return;
        // 판은 같은 설정 · 카탈로그로 새로 열어 읽는다(키트 계약). 타이머 · 난수 · 컴퓨터 손놀림은 상태 칸이고, 손놀림 수는 판의 조종사 수와 견준다. 입력 명령은 싣지 않는다.
        if ( io.optionalValue( _simulation, [this]()
        { return makeWorld(); } ) == false )
            return;
        io.validate( io.isWriting() || static_cast<int32>( _listAIState.size() ) == requireSimulation().getPilotCount() );
        io.end();
    }
} // namespace sw
