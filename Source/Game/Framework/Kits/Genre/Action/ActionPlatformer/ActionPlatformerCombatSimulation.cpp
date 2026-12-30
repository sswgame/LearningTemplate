#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCombatSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/PlatformerMotor2D.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        /** @brief 화면의 탄이 묻는 세계입니다. 맞는 것은 벽 칸뿐이고, 사람 · 적의 맞음은 게임이 `takeProjectileHits` 로 꺼낸다. */
        class ActionTileProjectileWorld : public IProjectileWorld
        {
        public:
            explicit ActionTileProjectileWorld( const PlatformTileMap& map )
                : _map{ map }
            {
            }

            bool sweep( const ProjectileState& /*projectile*/, const float3& from, const float3& to, ProjectileHit& outHit ) const override
            {
                const optional<PlatformTileMap::Hit> wall = _map.findSolidOnSegment( float2{ from._x, from._y }, float2{ to._x, to._y } );
                if ( wall.has_value() == false )
                    return false;
                outHit._position = float3::fromPlanar( wall->_position );
                outHit._normal   = float3::fromPlanar( wall->_normal );
                outHit._type     = ProjectileHitType::Surface;
                return true;
            }

        private:
            const PlatformTileMap& _map;
        };
    } // namespace

    ActionPlatformerCombatSimulation::ActionPlatformerCombatSimulation( const ActionPlatformerCatalog& catalog, const MoveCatalog& moves )
        : _pCatalog{ &catalog }
        , _pMoves{ &moves }
        , _pCombo{ nullptr }
        , _timeline{}
        , _listEndedShot{}
        , _eventBuffer{}
        , _bGunEquipped{ SW_FALSE }
    {
        _projectiles.setPlaneNormal( float3{ 0.0f, 0.0f, 1.0f } ); // 화면 평면(XY)
    }

    ProjectileState ActionPlatformerCombatSimulation::makeProjectile( const float2& position, const float2& velocity, int32 team, float32 damage, Duration lifetimeSeconds )
    {
        ProjectileState projectile;
        projectile._position         = float3::fromPlanar( position );
        projectile._previousPosition = projectile._position;
        projectile._velocity         = float3::fromPlanar( velocity );
        projectile._damage           = damage;
        projectile._lifetime         = lifetimeSeconds;
        projectile._team             = team;
        return projectile;
    }

    bool ActionPlatformerCombatSimulation::initialize( const hashed_string& comboID )
    {
        _pCombo = _pMoves->findCombo( comboID );
        cancelActions();
        _projectiles.clear();
        _listEndedShot.clear();
        _eventBuffer.clear();
        _switchCooldownFrames = 0;
        return _pCombo != nullptr;
    }

    bool ActionPlatformerCombatSimulation::switchCombo( const hashed_string& comboID )
    {
        const MoveComboDef* const pNext     = _pMoves->findCombo( comboID );
        const bool                bUnusable = pNext == nullptr || pNext == _pCombo;
        if ( bUnusable || _switchCooldownFrames > 0 )
            return false;
        const MoveComboDef* const pPrevious = _pCombo;
        _pCombo                             = pNext;
        if ( _timeline.isPlaying() )
        {
            const bool bCanEnter = pNext->_switchMove.empty() == false && _timeline.canCancelInto( *_pMoves->find( pNext->_switchMove ) ) &&
                                   playMove( pNext->_switchMove, constant::InvalidIndex::kInt32 );
            if ( bCanEnter == false )
            {
                _pCombo = pPrevious;
                return false;
            }
        }
        _switchCooldownFrames = pNext->_switchCooldownFrames;
        pushEvent( ActionPlatformerCombatEventType::ComboSwitched, comboID, _chainCount );
        return true;
    }

    hashed_string ActionPlatformerCombatSimulation::getComboID() const
    {
        return _pCombo != nullptr ? _pCombo->_id : hashed_string{};
    }

    bool ActionPlatformerCombatSimulation::equipGun( const WeaponDef& weapon, const ProjectileDef& projectile, int32 reserveAmmo, WorldSeed seed )
    {
        if ( projectile._speed <= 0.0f )
        {
            SW_LOG_ERROR_ID( "ActionPlatformerCombatSimulation.GunNeedsFlyingProjectile", "ActionPlatformerCombatSimulation: weapon '%#' loads projectile '%#' with speed 0 - 2D shots must fly (set speed)", weapon._id.c_str(),
                             projectile._id.c_str() );
            return false;
        }
        if ( _gun.equip( weapon, projectile, reserveAmmo, seed ) == false )
            return false;
        _bGunEquipped = SW_TRUE;
        return true;
    }

    int32 ActionPlatformerCombatSimulation::toFrames( Duration duration )
    {
        return MathUtil::roundToIntClamped<int32>( duration.toSecondsFloat32() / kFrameTime );
    }

    void ActionPlatformerCombatSimulation::pressAttack()
    {
        _attackBufferFrames = MathUtil::max( 1, _pCombo != nullptr ? _pCombo->_attackBufferFrames : 1 );
    }

    void ActionPlatformerCombatSimulation::pressGuard()
    {
        const DefenseRules& rules = _pCatalog->getDefenseRules();
        _defense.pressGuard( rules );
        pushEvent( ActionPlatformerCombatEventType::ParryStarted, hashed_string{}, toFrames( rules._reflectTime ) );
    }

    WeaponFireResult ActionPlatformerCombatSimulation::fireGun( const float2& origin, const float2& aim, bool bTriggerJustPressed )
    {
        if ( _bGunEquipped == SW_FALSE )
            return WeaponFireResult::OutOfAmmo;
        const float32 aimLength = aim.getLength();
        const float2  direction = aimLength > MathUtil::kLooseEpsilon ? aim * ( 1.0f / aimLength ) : float2{ 1.0f, 0.0f };
        Ray           ray;
        ray._origin    = float3::fromPlanar( origin );
        ray._direction = float3::fromPlanar( direction );
        WeaponState::Shot      shot;
        const WeaponFireResult result = _gun.pullTrigger( ray, bTriggerJustPressed, shot );
        if ( result != WeaponFireResult::Fired )
            return result;
        for ( const Ray& pellet : shot._listRay )
        {
            // 퍼짐 원뿔은 3D 이므로 화면 평면(z = 0)으로 눌러서 2D 방향으로 쓴다. 중력은 플랫포머 탄이 받지 않는다(받는 탄은 쓰는 쪽이 정한다).
            float2        pelletDirection{ pellet._direction._x, pellet._direction._y };
            const float32 length = pelletDirection.getLength();
            pelletDirection      = length > MathUtil::kLooseEpsilon ? pelletDirection * ( 1.0f / length ) : direction;
            ProjectileState projectile =
                ProjectileState::launch( _gun.getShot(), float3::fromPlanar( origin ), float3::fromPlanar( pelletDirection ), 0.0f );
            projectile._team = kPlayerTeam;
            (void)spawnProjectile( projectile ); // 투사체 id 는 쓰지 않는다
        }
        pushEvent( ActionPlatformerCombatEventType::GunFired, _gun.getDef()._id, static_cast<int32>( shot._listRay.size() ) );
        return result;
    }

    uint32 ActionPlatformerCombatSimulation::spawnProjectile( const ProjectileState& projectile )
    {
        return _projectiles.spawn( projectile );
    }

    void ActionPlatformerCombatSimulation::onMeleeContact( bool bBlocked )
    {
        if ( _timeline.isPlaying() == false )
            return;
        _timeline.registerContact( bBlocked );
        startHitstop( _timeline.getMove()._hitstop );
    }

    void ActionPlatformerCombatSimulation::advanceFrame( const PlatformTileMap& map, const float2& playerPosition )
    {
        // 히트스톱은 세상을 멈춘다. 기술은 자기 히트스톱만 같이 줄인다(남은 수가 같으면 함께 풀린다).
        if ( _hitStop.consumeFrame() )
        {
            if ( _timeline.isInHitStop() )
                (void)_timeline.advanceFrame();
            return;
        }

        if ( _switchCooldownFrames > 0 )
            --_switchCooldownFrames;

        // 근접 공격이다. 쉬고 있으면 첫 기술을 내고, 기술 중이면 다음 기술의 캔슬 창이 열렸을 때 이어서 낸다(콤보의 기술이 카탈로그에 있는 것은 그 읽기가 보았다).
        bool       bStarted        = false;
        const bool bCanStartAttack = _attackBufferFrames > 0 && _pCombo != nullptr;
        if ( bCanStartAttack )
        {
            const int32 nextIndex = _comboIndex + 1;
            if ( _timeline.isPlaying() == false )
                bStarted = startMove( 0 );
            else if ( nextIndex < static_cast<int32>( _pCombo->_listMove.size() ) && _timeline.canCancelInto( *_pMoves->find( _pCombo->_listMove[static_cast<size_t>( nextIndex )] ) ) )
                bStarted = startMove( nextIndex );
            if ( bStarted )
                _attackBufferFrames = 0;
            else
                --_attackBufferFrames;
        }
        if ( bStarted == false && _timeline.isPlaying() )
        {
            (void)_timeline.advanceFrame();
            if ( _timeline.isPlaying() == false )
            {
                pushEvent( ActionPlatformerCombatEventType::ComboEnded, hashed_string{}, _chainCount );
                _comboIndex = constant::InvalidIndex::kInt32;
                _chainCount = 0;
            }
        }

        if ( _bGunEquipped == SW_TRUE )
            _gun.update( StepSeconds{ kFrameTime } ); // 한 화면 걸음

        // 패리다. 창 안이면 가까운 적 탄을 왔던 쪽으로 되받아친다(내 편 탄이 되고 더 세진다).
        const DefenseRules& rules      = _pCatalog->getDefenseRules();
        const float3        player     = float3::fromPlanar( playerPosition );
        bool                bReflected = false;
        for ( ProjectileState& projectile : _projectiles.getMutableProjectiles() )
        {
            if ( projectile._team != kEnemyTeam || _defense.tryReflect( rules, projectile, player, kPlayerTeam ) == false )
                continue;
            bReflected = true;
            pushEvent( ActionPlatformerCombatEventType::ProjectileReflected, hashed_string{}, static_cast<int32>( projectile._id ) );
        }
        _defense.update( rules, StepSeconds{ kFrameTime } );
        const DefenseCueDef* const pParryCue = rules.findCue( DefenseType::Parried );
        if ( bReflected && pParryCue != nullptr )
            startHitstop( toFrames( pParryCue->_hitstop ) );

        // 투사체는 움직이다가, 시간 · 사거리가 다 되거나 벽에 닿으면 없앤다(공통 발사체 시뮬레이션).
        const ActionTileProjectileWorld query( map );
        _listEndedShot.clear();
        for ( const ProjectileEvent& event : _projectiles.step( kFrameTime, query ) )
        {
            if ( event._projectile._bAlive == SW_FALSE )
                _listEndedShot.push_back( event._projectile );
        }
    }

    void ActionPlatformerCombatSimulation::cancelActions()
    {
        _timeline.cancel();
        _comboIndex         = constant::InvalidIndex::kInt32;
        _chainCount         = 0;
        _attackBufferFrames = 0;
        _defense            = DefenseState{};
        _hitStop.clear();
    }

    int32 ActionPlatformerCombatSimulation::takeProjectileHits( int32 team, const float2& center, float32 radius, vector<ProjectileState>& outListHit )
    {
        outListHit.clear();
        if ( radius < 0.0f )
            return 0; // 제곱하면 음수 반경이 양수 반경처럼 맞는다
        const float3 point = float3::fromPlanar( center );
        // 끝 자리만 보면 한 프레임에 몸을 지나친 빠른 탄이 맞지 않는다.
        const auto isHit = [team, &point, radius]( const ProjectileState& projectile )
        {
            const float3 closest = float3::getClosestPointOnSegment( point, projectile._previousPosition, projectile._position );
            return projectile._team == team && float3::isWithinDistance( closest, point, radius );
        };
        for ( ProjectileState& projectile : _projectiles.getMutableProjectiles() )
        {
            if ( isHit( projectile ) == false )
                continue;
            outListHit.push_back( projectile );
            projectile._bAlive = SW_FALSE;
        }
        _projectiles.removeDead();
        for ( const ProjectileState& ended : VectorUtil::extractIf( _listEndedShot, isHit ) )
        {
            outListHit.push_back( ended );
        }
        return static_cast<int32>( outListHit.size() );
    }

    void ActionPlatformerCombatSimulation::pollEvents( vector<ActionPlatformerCombatEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    bool ActionPlatformerCombatSimulation::startMove( int32 comboIndex )
    {
        return playMove( _pCombo->_listMove[static_cast<size_t>( comboIndex )], comboIndex );
    }

    bool ActionPlatformerCombatSimulation::playMove( const hashed_string& moveID, int32 comboIndex )
    {
        const MoveFrameData* pMove = _pMoves->find( moveID );
        if ( pMove == nullptr || _timeline.start( *pMove ) == false )
            return false;
        _comboIndex = comboIndex;
        ++_chainCount;
        pushEvent( ActionPlatformerCombatEventType::MoveStarted, moveID, comboIndex );
        return true;
    }

    void ActionPlatformerCombatSimulation::startHitstop( int32 frames )
    {
        if ( _hitStop.request( frames ) == false )
            return;
        pushEvent( ActionPlatformerCombatEventType::HitstopStarted, hashed_string{}, frames );
    }

    void ActionPlatformerCombatSimulation::pushEvent( ActionPlatformerCombatEventType type, const hashed_string& id, int32 value )
    {
        ActionPlatformerCombatEvent event;
        event._type  = type;
        event._id    = id;
        event._value = value;
        _eventBuffer.push( event );
    }

    void ActionPlatformerCombatSimulation::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 투사체 · 총 · 콤보 인덱스 · 버퍼 · 패리 · 히트스톱 — 바닥은 칸의 `PROPERTY( Min )`, 탄 수치 · id 는 시뮬레이션의 값 코덱이 본다
        io.reference( _pCombo, [this]( const hashed_string& comboID )
        { return _pMoves->findCombo( comboID ); } );
        _timeline.serializeState( io, _pMoves );
        io.expect( _bGunEquipped );
        const int32 comboMoveCount = _pCombo != nullptr ? static_cast<int32>( _pCombo->_listMove.size() ) : 0;
        if ( io.validate( _comboIndex < comboMoveCount ) == false ) // 칸 사이 검사 — 상한은 읽은 콤보가 정한다
            return;
        // 탄의 편과 화면 평면은 여기서 본다.
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const ProjectileState& projectile : _projectiles.getProjectiles() )
        {
            const bool bTeamValid = projectile._team == kPlayerTeam || projectile._team == kEnemyTeam;
            io.validate( bTeamValid && projectile._position._z == 0.0f && projectile._velocity._z == 0.0f );
        }
        _eventBuffer.clear();
    }

} // namespace sw
