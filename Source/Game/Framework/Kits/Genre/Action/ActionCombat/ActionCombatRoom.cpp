#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoom.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/DamageMath.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        /** @brief 룸의 적 탄이 묻는 세계입니다. 벽이 없고 유도하지 않으며, 플레이어 맞음은 걸음 뒤에 룸이 본다(무적이 한 프레임 한 번을 정한다). */
        class ActionCombatRoomProjectileQuery : public IProjectileWorld
        {
        public:
            bool sweep( const ProjectileState& /*projectile*/, const float3& /*from*/, const float3& /*to*/, ProjectileHit& /*outHit*/ ) const override { return false; }
        };

        struct ActionCombatRoomInternal
        {
            /** @brief 패턴 프레임 하나의 길이입니다. 패턴의 `frames` 는 60 Hz 프레임이다(플랫포머 · 메트로배니아의 패턴과 같은 단위). */
            static constexpr Duration kPatternFrame = Duration::fromSeconds( constant::time::kDefaultFixedStepSeconds );
            /** @brief 한 걸음에 몰아 돌리는 패턴 프레임의 상한입니다(한 프레임 시간 상한 `kDefaultMaxFrameSeconds` 만큼). 멈춘 프레임 뒤에 패턴이 쏟아지지 않는다. */
            static constexpr int32 kMaxPatternFramesPerStep = static_cast<int32>( constant::time::kDefaultMaxFrameSeconds / constant::time::kDefaultFixedStepSeconds );

            /** @brief 룸 평면 (x, y) 의 중심 · 반경을 충돌 판정의 상자(XZ 평면, 높이 1)로 만듭니다. 플레이어 · 적 · 탄의 상자가 모두 이 모양입니다. */
            [[nodiscard]] static AABB makeRoomBox( float32 x, float32 y, float32 radius )
            {
                return AABB{
                    float3{x - radius, 0.0f, y - radius},
                    float3{x + radius, 1.0f, y + radius}
                };
            }

            /**
             * @brief 이 행동 유형이 플레이어 쪽으로 움직이는지 반환합니다.
             * @details 벽 · 높이가 없는 방에서는 근접 순찰 · 비행 추적 · 돌진이 모두 같은 추적이다. 사격수는 제자리에서 쏜다(속도 칸이 있어도 움직이지 않는다).
             */
            [[nodiscard]] static bool shouldChasePlayer( MonsterArchetype archetype )
            {
                switch ( archetype )
                {
                    case MonsterArchetype::RangedShooter:
                        return false;
                    case MonsterArchetype::MeleePatrol:
                    case MonsterArchetype::FlyingPursuer:
                    case MonsterArchetype::ChargerRush:
                        return true;
                }
                return true;
            }

            /**
             * @brief 종 @p def 의 사격 줄마다 탄 정의를 찾아 풉니다. 쏘지 않는 종은 빈 목록으로 true 입니다.
             * @details 탄 카탈로그는 몬스터 카탈로그와 같은 길(게임 서비스)로 받는다. 방에는 벽이 없어 수명도 사거리도 없는 탄은 영원히 남으므로 받지 않는다.
             */
            [[nodiscard]] static bool resolveShots( const MonsterDef& def, vector<ResolvedShot>& outListShot )
            {
                outListShot.clear();
                if ( def._listShot.empty() )
                    return true;
                const ProjectileCatalog* pProjectiles = game::findSubsystem<const ProjectileCatalog>();
                if ( pProjectiles == nullptr )
                {
                    SW_LOG_ERROR_ID( "ActionCombatRoom.ShooterNoProjectileCatalog", "Monster '%#' shoots but no ProjectileCatalog is registered as a game service - the action room does not spawn it", def._id );
                    return false;
                }
                for ( const MonsterShotDef& shot : def._listShot )
                {
                    const ProjectileDef* pProjectile = pProjectiles->find( shot._projectileID );
                    const bool           bEndless    = pProjectile != nullptr && pProjectile->_lifetime <= Duration::zero() && pProjectile->_range <= 0.0f;
                    if ( pProjectile == nullptr || bEndless )
                    {
                        SW_LOG_ERROR_ID( "ActionCombatRoom.ShotProjectileUnusable", "Monster '%#' shoots projectile '%#' that is not in the projectile catalog or has neither lifetime nor range - the action room does not spawn it",
                                         def._id, shot._projectileID.c_str() );
                        return false;
                    }
                    outListShot.push_back( ResolvedShot::resolve( *pProjectile, {}, {} ) );
                }
                return true;
            }
        };
    } // namespace

    ActionCombatRoom::ActionCombatRoom()
        : _site{}
        , _settings{}
        , _layout{}
        , _layers{}
        , _listMonsterDef{}
        , _listMonsterShot{}
        , _pPatternTable{}
        , _listBrain{}
        , _bCleared{ SW_FALSE }
        , _reserved{ 0 }
    {
        _layers.resetDefaults();
        _layers.setLayerCollision( kLayerPlayer, kLayerPlayer, false );
        _layers.setLayerCollision( kLayerPlayerAtk, kLayerPlayer, false );
        _layers.setLayerCollision( kLayerPlayerAtk, kLayerProjectile, false );
        _layers.setLayerCollision( kLayerEnemy, kLayerEnemy, false );
        _layers.setLayerCollision( kLayerProjectile, kLayerEnemy, false );
        _projectiles.setPlaneNormal( float3{ 0.0f, 0.0f, 1.0f } ); // 룸 평면 (x, y)
    }

    void ActionCombatRoom::clear()
    {
        _type = ActionCombatRoomType::None;
        _listCombatant.clear();
        _projectiles.clear();
        _listMonsterDef.clear();
        _listMonsterShot.clear();
        _listBrain.clear(); // 표를 빌린 두뇌를 표보다 먼저 지운다
        _pPatternTable.reset();
        _attackCooldown.clear();
        _dashCooldown.clear();
        _invulnerable.clear();
        _bCleared = SW_FALSE;
    }

    void ActionCombatRoom::startEntrance()
    {
        startFight( ActionCombatRoomType::Hall, _layout._listEntranceSpawn, "entrance" );
    }

    void ActionCombatRoom::startHall()
    {
        startFight( ActionCombatRoomType::Hall, _layout._listHallSpawn, "hall" );
    }

    void ActionCombatRoom::startBoss()
    {
        startFight( ActionCombatRoomType::Boss, _layout._listBossSpawn, "boss" );
    }

    void ActionCombatRoom::startFight( ActionCombatRoomType type, const vector<ActionCombatRoomSpawnDef>& listSpawn, const utf8* pTypeName )
    {
        clear();
        _type = type;
        // 들어오면 문이 닫힌다. 진입이 닫은 것이다(오버월드는 이 존의 워프를 막는다).
        sendGateState( true, true );
        if ( listSpawn.empty() )
            SW_LOG_ERROR_ID( "Action.RoomLayoutNoSpawns", "Action room layout has no %# spawns - the fight starts without enemies (ActionCombatRoom::setLayout)", pTypeName );
        for ( const ActionCombatRoomSpawnDef& spawn : listSpawn )
        {
            spawnMonster( spawn._monsterID, spawn._position );
        }
    }

    void ActionCombatRoom::onPlayerDefeated()
    {
        if ( _type == ActionCombatRoomType::None )
            return;
        PlayerDefeatedInRoomEvent defeated;
        defeated._returnMapPath = _site._returnMapPath;
        GameEventUtil::send( defeated );
        // 싸움이 끝났다. 문을 열고 룸을 비운다(다시 들어오면 처음부터 시작한다).
        sendGateState( false, false );
        clear();
    }

    void ActionCombatRoom::sendGateState( bool bLocked, bool bTriggered ) const
    {
        ClearGateStateChangedEvent gate;
        gate._zoneID     = _site._zoneID;
        gate._bLocked    = bLocked ? SW_TRUE : SW_FALSE;
        gate._bTriggered = bTriggered ? SW_TRUE : SW_FALSE;
        GameEventUtil::send( gate );
    }

    float32 ActionCombatRoom::getDashFill() const
    {
        if ( _dashCooldown.isActive() == false )
            return 1.0f; // 걸려 있지 않으면 길이를 보지 않는다(0 초 쿨다운이면 `getProgress` 가 멈춘다)
        return _dashCooldown.getProgress( _settings._dashCooldown );
    }

    float32 ActionCombatRoom::getBossHPFill() const
    {
        if ( _type != ActionCombatRoomType::Boss )
            return 0.0f;
        // 보스 룸 적 전부의 HP 합이다. 보스가 하나면 그 보스의 비율이고, 쓰러진 적은 0이다.
        float32 hp    = 0.0f;
        float32 hpMax = 0.0f;
        for ( const Combatant& combatant : _listCombatant )
        {
            hp += combatant._hp;
            hpMax += static_cast<float32>( _listMonsterDef[combatant._defIndex]._stats._maxHP );
        }
        if ( hpMax <= 0.0f )
            return 0.0f;
        return MathUtil::saturate( hp / hpMax );
    }

    int32 ActionCombatRoom::getAliveEnemyCount() const
    {
        return ContainerUtil::countIf( _listCombatant, []( const Combatant& combatant )
        { return combatant._bAlive == SW_TRUE; } );
    }

    void ActionCombatRoom::collectLockCandidates( vector<LockOnCandidate>& outListCandidate ) const
    {
        outListCandidate.clear();
        for ( size_t index = 0; index < _listCombatant.size(); ++index )
        {
            const Combatant& combatant = _listCombatant[index];
            if ( combatant._bAlive == SW_FALSE )
                continue;
            LockOnCandidate candidate;
            candidate._position = float3::fromHorizontal( combatant._position );
            candidate._id       = static_cast<uint64>( index ) + 1;
            outListCandidate.push_back( candidate );
        }
    }

    void ActionCombatRoom::collectEnemies( vector<ActionCombatRoomEnemy>& outListEnemy ) const
    {
        outListEnemy.clear();
        for ( size_t index = 0; index < _listCombatant.size(); ++index )
        {
            const Combatant&       combatant = _listCombatant[index];
            const MonsterStatsDef& stats     = _listMonsterDef[combatant._defIndex]._stats;
            ActionCombatRoomEnemy  enemy;
            enemy._position    = combatant._position;
            enemy._healthRatio = combatant._bAlive == SW_TRUE && stats._maxHP > 0 ? combatant._hp / static_cast<float32>( stats._maxHP ) : 0.0f;
            enemy._radius      = stats._radius;
            enemy._index       = static_cast<uint32>( index );
            enemy._bAlive      = combatant._bAlive == SW_TRUE;
            enemy._bHeld       = combatant._holdTimer.isActive();
            enemy._bDormant    = combatant._bDormant == SW_TRUE;
            outListEnemy.push_back( enemy );
        }
    }

    bool ActionCombatRoom::strikeEnemy( uint32 index, float32 damage, ActionCombatRoomFrameResult& outResult )
    {
        const bool bHit = index < _listCombatant.size() && _listCombatant[index]._bAlive == SW_TRUE && damage > 0.0f;
        if ( bHit == false )
            return false;
        Combatant&    combatant = _listCombatant[index];
        const float32 defense   = static_cast<float32>( _listMonsterDef[combatant._defIndex]._stats._def );
        ++outResult._hitCount;
        if ( DepletionUtil::take( combatant._hp, DamageMath::applyArmor( damage, defense, 0.0f, 1.0f ) )._bDepleted == SW_FALSE )
        {
            if ( _listBrain[index].has_value() )
                (void)_listBrain[index]->notifyHit(); // 상자 밖 타격은 맞은 뒤 무적을 걸지 않는다(위 설명) — 패턴의 `onHit` 만 알린다
            return true;
        }
        combatant._bAlive = SW_FALSE;
        outResult._listDefeatedMonster.push_back( _listMonsterDef[combatant._defIndex]._id );
        return true;
    }

    void ActionCombatRoom::holdEnemy( uint32 index, Duration duration )
    {
        if ( index < _listCombatant.size() )
            _listCombatant[index]._holdTimer.extendTo( duration );
    }

    void ActionCombatRoom::setEnemyDormant( uint32 index, bool bDormant )
    {
        if ( index < _listCombatant.size() )
            _listCombatant[index]._bDormant = bDormant ? SW_TRUE : SW_FALSE;
    }

    ActionCombatRoomFrameResult ActionCombatRoom::update( GameSeconds frameTime, const ActionCombatRoomFrameInput& input )
    {
        const float32               deltaTime = frameTime.count();
        ActionCombatRoomFrameResult result{};
        // 음수 시간은 적과 탄을 거꾸로 움직인다.
        if ( _type == ActionCombatRoomType::None || deltaTime < 0.0f )
            return result;

        _attackCooldown.update( frameTime );
        _dashCooldown.update( frameTime );
        _invulnerable.update( frameTime );
        for ( Combatant& combatant : _listCombatant )
        {
            (void)combatant._invulnerableTimer.update( frameTime ); // 이번 걸음의 공격 판정이 보기 전에 흘린다
        }

        if ( input._bDashPressed == SW_TRUE && _dashCooldown.isActive() == false )
        {
            _dashCooldown.start( _settings._dashCooldown );
            // 줄이지 않는다. 그냥 대입하면 맞아서 얻은 0.7초짜리 무적이 대시 한 번에
            // 0.22초로 깎인다. 대시가 피해를 덜 받게 해야 하는데 오히려 더 받게 된다.
            _invulnerable.extendTo( _settings._dashInvulnerable );
            result._bDashStarted = SW_TRUE;
        }

        tryPlayerAttack( input, result );
        updateCombatant( frameTime, input._playerPosition._x, input._playerPosition._y, result );
        const vector<ProjectileEvent>& listProjectileEvent = updateProjectiles( deltaTime );
        resolvePlayerHits( input._playerPosition._x, input._playerPosition._y, listProjectileEvent, result );
        refreshCleared( result );
        return result;
    }

    bool ActionCombatRoom::willAttackHit( GameSeconds frameTime, const ActionCombatRoomFrameInput& input ) const
    {
        const bool bCanSwing = input._bAttackPressed == SW_TRUE && isActive() && isAttackReadyAfter( frameTime );
        if ( bCanSwing == false )
            return false;
        const AABB attackBox = playerAttackBox( input._playerPosition._x, input._playerPosition._y, input._facing );
        return ContainerUtil::containsIf( _listCombatant, [&]( const Combatant& combatant )
        { return canStrike( attackBox, combatant, frameTime ); } );
    }

    bool ActionCombatRoom::canStrike( const AABB& attackBox, const Combatant& combatant, GameSeconds elapsed ) const
    {
        // 맞은 뒤 무적이 남은 적은 공격이 닿지 않는다(쿨다운이 무적보다 짧은 설정에서 연타가 같은 적을 연속으로 깎지 못한다).
        return combatant._bAlive == SW_TRUE && combatant._invulnerableTimer.getRemaining() <= elapsed.count() &&
               CollisionLayers::isOverlapping( attackBox, kLayerPlayerAtk, computeCombatantBounds( combatant ), kLayerEnemy, _layers );
    }

    bool ActionCombatRoom::hasPassedThrough( const ProjectileState& projectile, const AABB& hurtBox )
    {
        // 룸 평면 (x, y) 를 상자의 (x, z) 로 둔다. 선분과 넓힌 상자의 겹침은 움직인 상자끼리의 겹침과 같다.
        const float3 from{ projectile._previousPosition._x, 0.5f, projectile._previousPosition._y };
        const float3 to{ projectile._position._x, 0.5f, projectile._position._y };
        const float3 segment = to - from;
        const AABB   reach   = hurtBox.expandBy( projectile._radius );
        Ray          path;
        path._origin          = from;
        path._direction       = segment.normalizedOr( float3{}, MathUtil::kEpsilon );
        float32 enterDistance = 0.0f;
        return Ray::intersectAABB( path, reach._min, reach._max, segment.getLength(), enterDistance );
    }

    void ActionCombatRoom::spawnMonster( const hashed_string& monsterID, const float2& position )
    {
        const int32 defIndex = getOrCreateMonsterDef( monsterID );
        if ( defIndex < 0 )
            return;
        const MonsterDef& def = _listMonsterDef[static_cast<size_t>( defIndex )];

        Combatant combatant{};
        combatant._position = position;
        combatant._hp       = static_cast<float32>( def._stats._hp );
        combatant._defIndex = static_cast<uint16>( defIndex );
        optional<AIPatternBrain> brain;
        if ( def._patternID.empty() == false )
        {
            // 표와 패턴은 `getOrCreateMonsterDef` 가 보았다. 시작 상태가 없는 패턴이면 두뇌가 서지 않아 그 적을 세우지 않는다(다른 움직임으로 대신하지 않는다).
            brain.emplace( *_pPatternTable );
            if ( brain->initialize( *_pPatternTable->find( def._patternID ) ) == false )
            {
                SW_LOG_ERROR_ID( "ActionCombatRoom.PatternNoStart", "몬스터 '%#' 의 패턴 '%#' 에 시작 상태가 없다 - 액션 룸이 세우지 않는다", def._id.c_str(), def._patternID.c_str() );
                return;
            }
            combatant._attackTimer.start( ActionCombatRoomInternal::kPatternFrame ); // 첫 패턴 프레임은 한 프레임 뒤다
        }
        else if ( def._listShot.empty() == false )
        {
            // 쏘는 종만 시간을 측정한다. 첫 발은 나타난 뒤 `_firstAttackDelay` 가 지나야 나간다.
            combatant._attackTimer.start( def._ai._firstAttackDelay );
        }
        _listCombatant.push_back( combatant );
        _listBrain.push_back( std::move( brain ) );
    }

    int32 ActionCombatRoom::getOrCreateMonsterDef( const hashed_string& monsterID )
    {
        const optional<int32> found = VectorUtil::findIndexBy<&MonsterDef::_id, int32>( _listMonsterDef, monsterID );
        if ( found.has_value() )
            return *found;

        // 정의의 출처는 게임이 등록한 카탈로그 하나다. 코드 폴백이 없어 데이터 오타가 내장 수치로 조용히 바뀌지 않는다.
        const MonsterCatalog* pCatalog = game::findSubsystem<const MonsterCatalog>();
        if ( pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "ActionCombatRoom.MonsterNoMonsterCatalogRegistered", "Monster '%#': no MonsterCatalog is registered as a game service - the action room does not spawn it", monsterID.c_str() );
            return constant::invalid_index::kInt32;
        }
        const MonsterDef* pFound = pCatalog->find( monsterID );
        if ( pFound == nullptr )
        {
            SW_LOG_ERROR_ID( "Action.RoomMonsterNotInCatalog", "Monster '%#' is not in the monster catalog - the action room does not spawn it", monsterID.c_str() );
            return constant::invalid_index::kInt32;
        }
        vector<ResolvedShot> listShot;
        if ( ActionCombatRoomInternal::resolveShots( *pFound, listShot ) == false )
            return constant::invalid_index::kInt32;
        if ( pFound->_patternID.empty() == false )
        {
            // 패턴 표는 이번 싸움의 첫 패턴 종에서 통째로 한 번 뜬다 — 뒤에 더하지 않으므로 두뇌가 빌린 패턴의 주소가 바뀌지 않고, 싸움 도중 카탈로그를 다시 읽어도 그대로다.
            if ( _pPatternTable == nullptr )
                _pPatternTable = sw::make_shared<const GameCatalog<AIPatternDef>>( pCatalog->getPatternCatalog() );
            if ( _pPatternTable->find( pFound->_patternID ) == nullptr )
            {
                SW_LOG_ERROR_ID( "ActionCombatRoom.PatternNotInCatalog", "몬스터 '%#' 의 패턴 '%#' 이 몬스터 표에 없다 - 액션 룸이 세우지 않는다", monsterID.c_str(), pFound->_patternID.c_str() );
                return constant::invalid_index::kInt32;
            }
        }
        _listMonsterDef.push_back( *pFound );
        _listMonsterShot.push_back( std::move( listShot ) );
        return static_cast<int32>( _listMonsterDef.size() - 1 );
    }

    void ActionCombatRoom::tryPlayerAttack( const ActionCombatRoomFrameInput& input, ActionCombatRoomFrameResult& outResult )
    {
        if ( _attackCooldown.isActive() )
            return;
        if ( input._bAttackPressed == SW_FALSE )
            return;

        _attackCooldown.start( _settings._attackCooldown );
        const AABB atk = playerAttackBox( input._playerPosition._x, input._playerPosition._y, input._facing );
        for ( size_t index = 0; index < _listCombatant.size(); ++index )
        {
            Combatant& combatant = _listCombatant[index];
            if ( canStrike( atk, combatant, GameSeconds{ 0.0f } ) == false ) // 무적은 이번 걸음만큼 이미 흘렀다
                continue;
            // 방어 공식은 유닛 스탯과 같다(고정 방어를 빼고 최소 1을 보장한다). 같은 몬스터 정의를 두 곳이 다르게 읽지 않는다.
            ++outResult._hitCount;
            const MonsterStatsDef& stats   = _listMonsterDef[combatant._defIndex]._stats;
            const float32          defense = static_cast<float32>( stats._def );
            if ( DepletionUtil::take( combatant._hp, DamageMath::applyArmor( input._attackDamage.value_or( _settings._playerAttackDamage ), defense, 0.0f, 1.0f ) )._bDepleted == SW_FALSE )
            {
                combatant._invulnerableTimer.start( Duration::fromSeconds( stats._invincibility ) );
                if ( _listBrain[index].has_value() )
                    (void)_listBrain[index]->notifyHit(); // 패턴의 `onHit`(경직)
                continue;
            }
            combatant._bAlive = SW_FALSE;
            outResult._listDefeatedMonster.push_back( _listMonsterDef[combatant._defIndex]._id );
        }
    }

    void ActionCombatRoom::updateCombatant( GameSeconds frameTime, float32 playerX, float32 playerY, ActionCombatRoomFrameResult& outResult )
    {
        const float32 deltaTime = frameTime.count();
        for ( size_t index = 0; index < _listCombatant.size(); ++index )
        {
            Combatant& combatant = _listCombatant[index];
            if ( combatant._bAlive == SW_FALSE )
                continue;
            const MonsterDef& def = _listMonsterDef[combatant._defIndex];
            (void)combatant._holdTimer.update( frameTime );
            if ( combatant._holdTimer.isActive() || combatant._bDormant == SW_TRUE )
                continue;
            if ( _listBrain[index].has_value() )
            {
                updatePattern( index, frameTime, float2{ playerX, playerY }, outResult );
                continue;
            }

            if ( ActionCombatRoomInternal::shouldChasePlayer( def._archetype ) )
            {
                const float2 toPlayer = float2{ playerX - combatant._position._x, playerY - combatant._position._y }.normalized();
                combatant._position._x += toPlayer._x * def._stats._speed * deltaTime;
                combatant._position._y += toPlayer._y * def._stats._speed * deltaTime;
            }

            if ( def._listShot.empty() )
                continue;
            if ( combatant._attackTimer.updateRepeat( frameTime, def._ai._attackCoolTime, true ) == false )
                continue;
            ++outResult._enemyVolleyCount;
            fireVolley( combatant, float2{ playerX, playerY } );
        }
    }

    void ActionCombatRoom::fireVolley( const Combatant& combatant, const float2& player )
    {
        // 탄은 정의의 줄마다 한 발이다. 겨냥 방향을 `_angle` 만큼 돌린 쪽으로 난다(0은 겨냥 방향, π/2 는 (−y, x) 방향). 수치는 그 줄의 탄 정의다.
        const MonsterDef&           def      = _listMonsterDef[combatant._defIndex];
        const float2                aim      = float2{ player._x - combatant._position._x, player._y - combatant._position._y }.normalized();
        const vector<ResolvedShot>& listShot = _listMonsterShot[combatant._defIndex];
        for ( size_t shotIndex = 0; shotIndex < def._listShot.size(); ++shotIndex )
        {
            const float32 radian = def._listShot[shotIndex]._angle.radians();
            const float32 cosine = MathUtil::cos( radian );
            const float32 sine   = MathUtil::sin( radian );
            const float3  origin{ combatant._position._x, combatant._position._y, 0.0f };
            const float3  direction{ aim._x * cosine - aim._y * sine, aim._x * sine + aim._y * cosine, 0.0f };
            // 룸 평면(법선 Z)에는 중력이 없다 — −Y 중력을 넘기면 평면 안에서 탄을 끌어내린다.
            (void)_projectiles.spawn( ProjectileState::launch( listShot[shotIndex], origin, direction, 0.0f ) ); // 탄 id 는 쓰지 않는다
        }
    }

    void ActionCombatRoom::updatePattern( size_t index, GameSeconds frameTime, const float2& player, ActionCombatRoomFrameResult& outResult )
    {
        Combatant&        combatant  = _listCombatant[index];
        AIPatternBrain&   brain      = *_listBrain[index];
        const MonsterDef& def        = _listMonsterDef[combatant._defIndex];
        const float32     frameWalk  = def._stats._speed * ActionCombatRoomInternal::kPatternFrame.toSecondsFloat32();
        const int32       frameCount = combatant._attackTimer.updateRepeatCount( frameTime, ActionCombatRoomInternal::kPatternFrame, ActionCombatRoomInternal::kMaxPatternFramesPerStep );
        for ( int32 frame = 0; frame < frameCount; ++frame )
        {
            if ( brain.enterPhase( combatant._hp / static_cast<float32>( def._stats._maxHP ) ) )
                SW_LOG_INFO_ID( "ActionCombatRoom.PatternPhase", "[ActionCombat] '%#' 의 패턴이 %# 단계로 넘어갔다", def._id.c_str(), brain.getPhaseCount() );
            // 걷기는 플레이어를 잇는 선 위다: `moveX` 가 양수면 다가가고(플레이어를 지나치지 않는다) 음수면 물러난다.
            const float2          toPlayer = float2{ player._x - combatant._position._x, player._y - combatant._position._y };
            const float32         distance = toPlayer.getLength();
            const AIPatternAction action   = brain.advanceFrame( distance );
            const float32         walk     = brain.computeWalkDelta( action, frameWalk, distance );
            if ( distance > MathUtil::kEpsilon )
            {
                combatant._position._x += toPlayer._x * ( walk / distance );
                combatant._position._y += toPlayer._y * ( walk / distance );
            }
            if ( action._bFire == SW_FALSE )
                continue;
            ++outResult._enemyVolleyCount;
            fireVolley( combatant, player );
        }
    }

    bool ActionCombatRoom::hasContactDamage( size_t index ) const
    {
        const optional<AIPatternBrain>& brain = _listBrain[index];
        if ( brain.has_value() == false )
            return true;
        // 두뇌가 선 적의 패턴은 이번 싸움의 표에 있다(`spawnMonster`).
        const AIPatternDef* const pPattern = _pPatternTable->find( _listMonsterDef[_listCombatant[index]._defIndex]._patternID );
        const optional<int32>     state    = pPattern != nullptr ? pPattern->findStateIndex( brain->getStateID() ) : optional<int32>{};
        return state.has_value() && pPattern->_listState[static_cast<size_t>( *state )]._bAttack;
    }

    const vector<ProjectileEvent>& ActionCombatRoom::updateProjectiles( float32 deltaTime )
    {
        const ActionCombatRoomProjectileQuery query;
        return _projectiles.step( deltaTime, query );
    }

    void ActionCombatRoom::resolvePlayerHits( float32 playerX, float32 playerY, const vector<ProjectileEvent>& listProjectileEvent,
                                              ActionCombatRoomFrameResult& outResult )
    {
        if ( _invulnerable.isActive() )
            return;

        // 룸이 반환하는 피해는 방어를 빼기 전 값이다. 플레이어의 방어와 HP 는 게임이 가진다.
        const AABB hurt = playerHurtBox( playerX, playerY );
        for ( size_t index = 0; index < _listCombatant.size(); ++index )
        {
            const Combatant& combatant = _listCombatant[index];
            if ( combatant._bAlive == SW_FALSE || hasContactDamage( index ) == false )
                continue;
            if ( CollisionLayers::isOverlapping( hurt, kLayerPlayer, computeCombatantBounds( combatant ), kLayerEnemy, _layers ) == false )
                continue;
            outResult._damageToPlayer += _listMonsterDef[combatant._defIndex]._stats._atk;
            _invulnerable.start( _settings._hitInvulnerable );
            return;
        }
        for ( ProjectileState& projectile : _projectiles.getMutableProjectiles() )
        {
            if ( hasPassedThrough( projectile, hurt ) == false )
                continue;
            outResult._damageToPlayer += static_cast<int32>( projectile._damage ); // 쏠 때 탄 정의의 피해다. 룸의 피해는 정수라 소수는 버린다
            projectile._bAlive = SW_FALSE;
            _projectiles.removeDead();
            _invulnerable.start( _settings._hitInvulnerable );
            return;
        }
        // 사거리 끝에 닿은 탄은 `step` 이 이미 뺐다. 끝나기 전에 지난 길은 사건의 탄으로 본다(수명이 다한 탄은 움직이지 않아 볼 길이 없다).
        for ( const ProjectileEvent& event : listProjectileEvent )
        {
            const ProjectileState& ended        = event._projectile;
            const bool             bMoved       = float3::getDistanceSquared( ended._previousPosition, ended._position ) > 0.0f;
            const bool             bEndedMoving = event._type == ProjectileEvent::Type::Expired && bMoved;
            if ( bEndedMoving == false || hasPassedThrough( ended, hurt ) == false )
                continue;
            outResult._damageToPlayer += static_cast<int32>( ended._damage );
            _invulnerable.start( _settings._hitInvulnerable );
            return;
        }
    }

    void ActionCombatRoom::refreshCleared( ActionCombatRoomFrameResult& outResult )
    {
        if ( _bCleared == SW_TRUE )
            return;
        if ( getAliveEnemyCount() > 0 )
            return;
        _bCleared                    = SW_TRUE;
        outResult._bClearedThisFrame = SW_TRUE;
        // 적을 하나도 세우지 못한 보스 룸(배치 없음 · 카탈로그 오류)은 비어서 끝난 것이지 보스를 쓰러뜨린 것이 아니다.
        if ( _type == ActionCombatRoomType::Boss && _listCombatant.empty() == false )
            outResult._bBossDefeated = SW_TRUE;
        // 이긴 방에서 남은 탄에 맞아 지지 않게 탄을 지운다(건전 · 하데스처럼 클리어가 탄을 거둔다).
        _projectiles.clear();

        // 클리어는 한 번만 알린다(위의 `_bCleared` 가 막는다). 결과를 알리고 문을 연다.
        RoomClearedEvent cleared;
        cleared._mapPath       = _site._mapPath;
        cleared._bBossDefeated = outResult._bBossDefeated;
        GameEventUtil::send( cleared );
        sendGateState( false, false );
    }

    AABB ActionCombatRoom::computeCombatantBounds( const Combatant& combatant ) const
    {
        return ActionCombatRoomInternal::makeRoomBox( combatant._position._x, combatant._position._y, _listMonsterDef[combatant._defIndex]._stats._radius );
    }

    AABB ActionCombatRoom::playerHurtBox( float32 x, float32 y ) const
    {
        return ActionCombatRoomInternal::makeRoomBox( x, y, _settings._playerRadius );
    }

    AABB ActionCombatRoom::playerAttackBox( float32 x, float32 y, FacingDirection facing ) const
    {
        const float32 centerX = x + _settings._attackReach * static_cast<float32>( FacingDirectionInfo::getStepX( facing ) );
        const float32 centerY = y + _settings._attackReach * static_cast<float32>( FacingDirectionInfo::getStepY( facing ) );
        return ActionCombatRoomInternal::makeRoomBox( centerX, centerY, _settings._attackRadius );
    }

    void ActionCombatRoom::serializeState( StateIO& io )
    {
        io.reflected( *this );

        // 종 정의는 id 로 다시 찾는다. 같은 순서로 추가하므로 적의 종 인덱스가 그대로 맞는다.
        uint32 defCount = static_cast<uint32>( _listMonsterDef.size() );
        io.count( 4, defCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            _listMonsterDef.clear();
            _listMonsterShot.clear();
            _listBrain.clear();
            _pPatternTable.reset();
        }
        for ( uint32 defIndex = 0; defIndex < defCount; ++defIndex )
        {
            hashed_string monsterID = io.isWriting() ? _listMonsterDef[defIndex]._id : hashed_string{};
            io.value( monsterID );
            if ( io.isReading() == false )
                continue;
            if ( io.isOk() == false || io.validate( getOrCreateMonsterDef( monsterID ) == static_cast<int32>( defIndex ) ) == false )
                return;
        }

        // 적 · 탄은 리플렉션 칸으로 이미 읽었다. 종 인덱스와 체력 범위는 다시 찾은 정의로 본다.
        // 패턴 두뇌는 패턴이 있는 종의 적만 싣는다(있고 없음은 종 정의가 정한다 — 패턴 종이 없는 싸움의 바이트는 그대로다). 두뇌는 위에서 다시 뜬 이번 싸움의 표를 빌린다.
        if ( io.isReading() )
            _listBrain.resize( _listCombatant.size() );
        for ( size_t index = 0; index < _listCombatant.size(); ++index )
        {
            const Combatant& combatant = _listCombatant[index];
            if ( io.validate( combatant._defIndex < defCount ) == false )
                return;
            const MonsterDef& def = _listMonsterDef[combatant._defIndex];
            if ( io.validate( 0.0f <= combatant._hp && combatant._hp <= static_cast<float32>( def._stats._maxHP ) ) == false )
                return;
            if ( def._patternID.empty() )
                continue;
            if ( io.isReading() )
                _listBrain[index].emplace( *_pPatternTable );
            io.value( *_listBrain[index] );
            if ( io.isOk() == false )
                return;
        }
        if ( io.isReading() == false )
            return;
        // 탄 수치(유한 · 음수 아닌 반지름 · 수명)는 시뮬레이션이 보고, 룸 평면과 피해는 여기서 본다.
        for ( const ProjectileState& projectile : _projectiles.getProjectiles() )
        {
            io.validate( 0.0f <= projectile._damage && projectile._position._z == 0.0f && projectile._velocity._z == 0.0f );
        }
    }

} // namespace sw
