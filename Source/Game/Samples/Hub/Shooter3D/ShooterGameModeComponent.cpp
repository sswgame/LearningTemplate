#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Telemetry/TelemetryEvent.h"
#include "Engine/Diagnostics/Telemetry/TelemetrySubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/InterpToMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Samples/Hub/Shooter3D/ShooterAutoAimControllerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEffectComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterGameModeComponentInternal
        {
            static constexpr uint32  kSpawnSeedStride = 7919u; ///< 판 씨앗마다 스폰 순번 구간이 겹치지 않게 벌리는 소수
            static constexpr float32 kMaxStepTime     = 0.1f;  ///< 긴 프레임을 자른다
            static constexpr float32 kSpawnSpread     = 1.2f;

            static constexpr StateFormatDesc kStateFormat{ "SHOT" };
            /** @brief 적 기록 하나의 최소 바이트입니다(스폰 id · 복제 번호 · 얼굴 씨앗 · 종류 · 처치 표시 · 보기 표시). */
            static constexpr uint32 kMinEnemyStateBytes = 3 * sizeof( uint32 ) + 2 * sizeof( uint8 ) + sizeof( uint8 );
            /** @brief 플레이어 보기 하나의 바이트입니다(발 · 생사). */
            static constexpr uint32 kPlayerViewBytes = sizeof( float3 ) + sizeof( uint8 );
            /** @brief 감독 프로필의 항목이 고르는 일(`effect`)의 낱말입니다 — 항목 id 는 데이터가 마음대로 짓고, 무엇을 할지만 이 낱말로 적는다. */
            static constexpr const utf8* kEffectElite  = "Elite";  ///< 조우: 정예 종류로 낸다(비우면 보통 종류)
            static constexpr const utf8* kEffectAmmo   = "Ammo";   ///< 보상: 탄약 상자
            static constexpr const utf8* kEffectRepair = "Repair"; ///< 보상: 체력(`scale` × 디렉터의 회복량)

            /** @brief 풀 종류가 받는 `effect` 인지입니다 — 조우는 빈 글 · Elite, 보상은 Ammo · Repair. */
            static bool isKnownEffect( AIDirectorPoolType poolType, const hashed_string& effect )
            {
                if ( poolType == AIDirectorPoolType::Reward )
                    return effect == hashed_string( kEffectAmmo ) || effect == hashed_string( kEffectRepair );
                return effect.empty() || effect == hashed_string( kEffectElite );
            }
            /** @brief 처치 수 값 이름입니다(`hub.minigames.xml` 의 `shooter3d_match` 의 matchScore). */
            static constexpr const utf8* kValueKills     = "kills";
            static constexpr const utf8* kSpawnElite     = "elite"; ///< 개발 명령 `shooter.spawn` 이 정예를 부르는 이름
            static constexpr float32     kBlastFlashSize = 0.5f;    ///< 폭발 반경에 대한 섬광 구 크기
            static constexpr Duration    kBlastFlashTime = Duration::fromMilliseconds( 200 );

            /** @brief 눈에서 점까지 막는 상자가 없으면 true 입니다(시야). */
            static bool isVisible( const float3& eye, const float3& point, const vector<ShooterArenaBox>& listBox )
            {
                const float3  toPoint  = point - eye;
                const float32 distance = toPoint.getLength();
                if ( distance <= MathUtil::kLooseEpsilon )
                    return true;
                Ray ray;
                ray._origin    = eye;
                ray._direction = toPoint * ( 1.0f / distance );
                for ( const ShooterArenaBox& box : listBox )
                {
                    float32 hitDistance = 0.0f;
                    float3  normal{};
                    if ( box.intersectRay( ray, distance, hitDistance, normal ) && hitDistance < distance )
                        return false;
                }
                return true;
            }

            /** @brief 원(XZ) 가운데에서 가장 가까운 상자 위 점입니다. */
            static float3 getClosestPointXZ( const float3& point, const float3& boxMin, const float3& boxMax )
            {
                return float3{ MathUtil::clamp( point._x, boxMin._x, boxMax._x ), point._y, MathUtil::clamp( point._z, boxMin._z, boxMax._z ) };
            }
        };
    } // namespace

    float3 ShooterArenaMath::resolveCircle( const vector<ShooterArenaBox>& listBox, const float3& position, float32 radius )
    {
        float3 resolved = position;
        // 두 번 처리한다. 모서리에서 두 상자에 동시에 닿아도 빠져나온다.
        for ( int32 iteration = 0; iteration < 2; ++iteration )
        {
            for ( const ShooterArenaBox& box : listBox )
            {
                if ( resolved._y >= box.getTop() )
                    continue; // 상자 위다. 뛰어 오른 경우는 막지 않는다(높이가 낮은 상자).
                // 상자 틀에서 축 상자로 밀고 월드로 되돌린다(돌린 상자도 같은 규칙). 닿지 않으면 자리를 건드리지 않는다.
                float3        local   = box.toBoxSpace( resolved );
                const float3& half    = box._halfSize;
                const float3  closest = ShooterGameModeComponentInternal::getClosestPointXZ( local, half * -1.0f, half );
                float3        offset  = float3{ local._x - closest._x, 0.0f, local._z - closest._z };
                const float32 length  = offset.getLength();
                if ( length >= radius )
                    continue;
                if ( length < MathUtil::kEpsilon )
                {
                    // 중심이 상자 안이면 가장 얕은 면으로 민다.
                    const float32 arrPush[4] = { local._x + half._x, half._x - local._x, local._z + half._z, half._z - local._z };
                    int32         shallow    = 0;
                    for ( int32 sideIndex = 1; sideIndex < 4; ++sideIndex )
                    {
                        shallow = arrPush[sideIndex] < arrPush[shallow] ? sideIndex : shallow;
                    }
                    if ( shallow == 0 )
                        local._x = -half._x - radius;
                    else if ( shallow == 1 )
                        local._x = half._x + radius;
                    else if ( shallow == 2 )
                        local._z = -half._z - radius;
                    else
                        local._z = half._z + radius;
                }
                else
                {
                    offset = offset * ( radius / length );
                    local  = float3{ closest._x + offset._x, local._y, closest._z + offset._z };
                }
                const float3 pushed = box.fromBoxSpace( local );
                resolved            = float3{ pushed._x, resolved._y, pushed._z };
            }
        }
        return resolved;
    }

    ShooterGameModeComponent::ShooterGameModeComponent( GameObject& owner )
        : MatchGameModeComponent( owner, Duration::zero() ) // 결과를 보이지 않고 바로 끝낸다 — 매치 결과는 돌아간 맵이 보인다
        , _listBox{}
        , _listFloor{}
        , _floorStepStartSeconds{ 0.0 }
        , _listEnemyView{}
        , _pProfile{}
        , _pTable{}
        , _director{}
        , _listDirectorEvent{}
        , _listEnemy{}
        , _effectPool{ string{}, 0, SpawnLifetime::Derived }
        , _tracerPool{ string{}, 0, SpawnLifetime::Derived }
        , _listPendingEnemy{}
        , _listRestoredEnemy{}
        , _listReplicaSample{}
        , _listPendingReplica{}
        , _tintCache{}
        , _autoPlay{}
        , _listPlayerView{}
        , _listPlayerScratch{}
        , _resultKillCount{}
        , _pendingHeal{ 0.0f }
        , _profileReload{}
        , _enemyNetIDAllocator{}
        , _bSpawnEnemies{ SW_TRUE }
        , _bAmmoPending{ SW_FALSE }
        , _bPacingReady{ SW_FALSE }
        , _bReplica{ SW_FALSE }
        , _reserved{ 0 }
    {
        _enemyNetIDAllocator.restore( ShooterNetPawnComponent::kEnemyNetObjectIDBase ); // 그 아래 번호는 자리마다의 몸 복제 객체 몫이다
    }

    ShooterGameModeComponent::~ShooterGameModeComponent() = default;

    bool ShooterGameModeComponent::startGame()
    {
        collectBoxes();
        collectFloors();
        _listRestoredEnemy.clear(); // 앞 판에서 읽고 세우기 전에 끝난 기록이다
        const SceneNetContext* pLink = SceneNetContextSubsystem::findBoundFor( *this );
        _bReplica                    = pLink != nullptr && pLink->_role == NetPeerRole::Client ? SW_TRUE : SW_FALSE;
        if ( _bReplica == SW_FALSE )
        {
            startPacing();
            if ( getDeferredStateRestore().hasHeldBytes() == false )
                requestBoss(); // 이어 할 상태를 들고 있으면 보스가 섰는지 · 쓰러졌는지는 그 상태가 정한다
        }
        _killCount = 0;
        _listPlayerView.clear(); // 앞 판의 보기다 — 복원한 상태가 채우거나 `onGameStarted` 가 지금 자리로 채운다
        // 자동 플레이로 시작하면 플레이어 조종자가 폰을 먼저 조종하지 않게 한다(마우스를 잠갔다 풀지 않게 하려는 것이다). 첫 플러시가 자동 조준 AI 에게 넘긴다.
        PawnComponent* pPawn = findOn<PawnComponent>( _player );
        if ( pPawn != nullptr && isAutoPlayOn() )
            pPawn->setAutoPossess( PawnAutoPossess::None );
        return true;
    }

    void ShooterGameModeComponent::onGameStarted()
    {
        // 시작 전에 읽은 상태(세이브 · 리플레이 키)가 보기를 채웠으면 그것이 다음 틱이 읽을 값이다 — 지금 자리로 덮지 않는다.
        if ( _listPlayerView.empty() )
            updatePlayerView();
    }

    void ShooterGameModeComponent::serializeGameState( StateIO& io )
    {
        // 처치 수는 상태 칸이다(`GameModeComponent::serializeState`). 감독 유무는 지금 판과 대조만 하고 덮지 않아 손 본문에 남는다.
        uint8 bPacing = static_cast<uint8>( _bPacingReady );
        io.header( ShooterGameModeComponentInternal::kStateFormat );
        io.flag( bPacing );
        if ( io.validate( bPacing != SW_TRUE || _bPacingReady != SW_FALSE ) == false )
            return;
        // 감독은 단계 · 웨이브 · 예산 · 산 스폰까지 잇는다.
        if ( bPacing == SW_TRUE )
            io.value( _director );
        io.value( _enemyNetIDAllocator );
        // 판 보기는 규칙이 틱 뒤에 적고 다음 틱의 조종(AI 감각) · 적의 틱이 읽는다(`kTickReadSafe`). 복원 바로 뒤 틱이 지금 자리로 다시 만든 보기를 읽으면 기록과 한 프레임 어긋난다.
        // 오브젝트 핸들은 월드마다 달라 싣지 않는다 — 플레이어는 보기의 차례로, 적은 다시 세운 기록으로 짝짓는다.
        vector<ShooterPlayerView> listPlayerView;
        if ( io.isWriting() )
            listPlayerView = _listPlayerView;
        io.list( listPlayerView, ShooterGameModeComponentInternal::kPlayerViewBytes, [&io]( ShooterPlayerView& view )
        {
            io.value( view._feet._value );
            io.flag( view._bAlive );
        } );
        // 지난 바닥 시각은 다음 걸음의 시작이다 — 없으면 복원 뒤 첫 걸음이 엉뚱한 구간을 싣는다. 이번 걸음(`_listFloorStep`)은 상태 칸이다.
        float64 floorSeconds = _floorStepStartSeconds;
        io.value( floorSeconds );
        io.validate( floorSeconds >= 0.0 ); // NaN 도 거절한다
        // 적은 복원 뒤 걷히고(`onViewsDespawned`) 다음 플러시가 이 기록대로 다시 세운다. 무리 · 정예와 쓰러져 시체 시간을 기다리는 적도 싣는다.
        // 적 몸의 상태(규칙 · 래그돌 · 폰)는 베이스가 복제 번호 열쇠로 싣는다 — 여기는 어느 적을 왜 세웠는지만 싣는다.
        vector<RestoredEnemy> listEnemy;
        if ( io.isWriting() && _bReplica == SW_FALSE )
        {
            for ( const EnemyRecord& record : _listEnemy )
            {
                RestoredEnemy& saved = listEnemy.emplace_back();
                saved._record        = record;
                if ( const ShooterEnemyView* pView = VectorUtil::findBy<&ShooterEnemyView::_object>( _listEnemyView, record._object ) )
                    saved._view = *pView;
            }
        }
        io.list( listEnemy, ShooterGameModeComponentInternal::kMinEnemyStateBytes, [this, &io]( RestoredEnemy& enemy )
        {
            EnemyRecord& record = enemy._record;
            io.value( record._spawnID );
            io.value( record._netObjectID );
            io.value( record._appearanceSeed );
            io.value( record._typeIndex );
            io.flag( record._bCounted );
            io.validate( isKnownType( record._typeIndex ) );
            uint8 bHasView = enemy._view.has_value() ? SW_TRUE : SW_FALSE;
            io.flag( bHasView );
            if ( bHasView == SW_TRUE )
            {
                if ( io.isReading() )
                    enemy._view.emplace();
                ShooterEnemyView& view = *enemy._view;
                io.value( view._position._value );
                io.value( view._radius );
                io.value( view._height );
                io.value( view._chestHeight );
                io.value( view._yaw );
                io.enumValue( view._phase );
            }
        } );
        io.end();
        if ( io.isReading() == false || io.isOk() == false )
            return;
        _listRestoredEnemy = std::move( listEnemy );
        collectPlayerObjects();
        size_t viewIndex = 0;
        for ( const GameObjectHandle object : _listPlayerScratch )
        {
            if ( viewIndex < listPlayerView.size() && findOn<ShooterPlayerComponent>( object ) != nullptr )
                listPlayerView[viewIndex++]._object = object;
        }
        _listPlayerView        = std::move( listPlayerView );
        _floorStepStartSeconds = floorSeconds;
    }

    void ShooterGameModeComponent::applyReloadedProfile()
    {
        if ( _profileReload.takeChanged() == false )
            return;
        shared_ptr<const AIDirectorProfile> pReloaded = SharedAssetCache<AIDirectorProfile>::load( _pacingProfile ).snapshot();
        if ( pReloaded == nullptr || pReloaded == _pProfile )
            return; // 다른 프로필이 다시 읽혔거나 읽지 못했다(읽기가 오류를 남겼다) — 쥔 프로필로 계속 돈다
        // 판을 이어 간다 — 국면 · 풀 번호 · 시계 · 예산을 새 프로필로 옮긴다. 구조가 바뀌었으면 옛 프로필로 이 판을 끝까지 돌고 다음 시작에서 새 것을 쓴다.
        if ( _director.rebindProfile( pReloaded.get() ) )
        {
            _pProfile = std::move( pReloaded );
            SW_LOG_INFO_ID( "ShooterGameMode.PacingProfileReloaded", "[Shooter] pacing profile '%#' reloaded - the run continues in phase '%#'", _pacingProfile.c_str(), _director.getPhase().c_str() );
            return;
        }
        SW_LOG_WARNING_ID( "ShooterGameMode.PacingProfileShapeChanged", "[Shooter] pacing profile '%#' changed its phases or pools - this run keeps the previous profile, the next start uses the new one",
                           _pacingProfile.c_str() );
    }

    void ShooterGameModeComponent::updateGame( GameSeconds frameTime )
    {
        updatePlayerView();
        updateFloorSteps();
        refreshBoxes();
        MatchGameModeComponent::updateGame( frameTime );
    }

    void ShooterGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        const float32 step      = MathUtil::min( deltaTime, ShooterGameModeComponentInternal::kMaxStepTime );
        if ( _bReplica == SW_TRUE )
        {
            updateReplicaEnemies(); // 복제 쪽도 자동 플레이 조종자를 세운다(그 의도가 서버로 가는 입력이다) — 틱 뒤 플러시가 맞춘다
            return;
        }
        updateEnemies();
        if ( _bPacingReady == SW_TRUE )
        {
            applyReloadedProfile();
            _director.update( step );
            applyDirectorEvents();
        }
    }

    bool ShooterGameModeComponent::hasPendingSpawn() const
    {
        const GameObjectManager* const pManager       = findManager();
        const bool                     bAutoPlayStale = pManager != nullptr && _autoPlay.isStale( *pManager, findAutoPlayPawn(), isAutoPlayOn() );
        return _listPendingEnemy.empty() == false || _listPendingReplica.empty() == false || _bAmmoPending == SW_TRUE || _pendingHeal > 0.0f || bAutoPlayStale;
    }

    void ShooterGameModeComponent::onViewsDespawned()
    {
        _autoPlay.reset(); // 자동 플레이 AI 오브젝트도 걷혔다 — 다음 플러시가 다시 세운다
        _listEnemy.clear();
        // 풀의 인스턴스는 풀이 쥔다(스폰 목록에 없다) — 씬 오브젝트로 스냅샷에 실리지 않게 함께 걷는다.
        if ( GameObjectManager* pManager = findMutableManager() )
        {
            _effectPool.destroyAll( *pManager );
            _tracerPool.destroyAll( *pManager );
        }
        _listEnemyView.clear();
        _listPendingEnemy.clear(); // 판을 열며 쌓은 요청이다. 복원한 적은 `_listRestoredEnemy` 가 다음 플러시에서 다시 세운다
    }

    void ShooterGameModeComponent::restartRound()
    {
        clearEnemies();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            for ( ExplosiveBarrelComponent* pBarrel : pManager->getComponentRegistry().getAll<ExplosiveBarrelComponent>() )
            {
                pBarrel->restore(); // 터진 드럼통 · 가스통도 새 판에는 다시 서 있다
            }
        }
        _killCount   = 0;
        _pendingHeal = 0.0f;
        _resultKillCount.reset();
        if ( _bPacingReady == SW_TRUE )
            _director.restart();
        _listDirectorEvent.clear();
        requestBoss(); // 매치 서버도 모두 나가면 이 길로 판을 다시 연다 — 다음 사람들에게 새 보스가 선다
    }

    bool ShooterGameModeComponent::requestMatchEnd( uint32 killCount )
    {
        if ( isMatchEnded() )
            return true; // 돌아갈 맵을 기다린다
        const SceneNetContext* const   pLink       = SceneNetContextSubsystem::findBoundFor( *this );
        const MinigameSubsystem* const pFlow       = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        const MinigameDef* const       pActive     = pFlow != nullptr ? pFlow->findActiveDefinition() : nullptr;
        const bool                     bServer     = pLink != nullptr && pLink->_role == NetPeerRole::Server; // 매치 서버의 판은 다음에 배정받은 사람이 잇는다
        const bool                     bLocalMatch = bServer == false && pActive != nullptr && pActive->isMatch();
        if ( bLocalMatch == false || pFlow->isObserving() )
            return false;
        setResultKillCount( killCount );
        finishMatch( MatchResult::Lose );
        return true;
    }

    void ShooterGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        outListValue.push_back( MinigameResultValue{ hashed_string( ShooterGameModeComponentInternal::kValueKills ), static_cast<int64>( _resultKillCount.has_value() ? *_resultKillCount : _killCount ) } );
    }

    void ShooterGameModeComponent::clearEnemies()
    {
        GameObjectManager* pManager = findMutableManager();
        for ( EnemyRecord& enemy : _listEnemy )
        {
            if ( pManager != nullptr )
                retireEnemy( *pManager, enemy._typeIndex, enemy._object );
        }
        _listEnemy.clear();
        _listEnemyView.clear();
        _listPendingEnemy.clear();
    }

    void ShooterGameModeComponent::reportPlayerDamage( float32 amount )
    {
        if ( _bPacingReady == SW_TRUE )
            (void)_director.getBuiltinIntensityModel().addSignal( hashed_string( "damageTaken" ), amount );
    }

    void ShooterGameModeComponent::spawnEffect( const float3& position, float32 size, const float4& linearColor, Duration lifetimeSeconds )
    {
        GameObjectManager* pManager = findMutableManager();
        MeshComponent*     pMesh    = pManager != nullptr ? spawnPooledMesh( *pManager, _effectPool, _effectPoolSize, "ShotEffect", lifetimeSeconds ) : nullptr;
        if ( pMesh == nullptr )
            return;
        pMesh->setLocalPosition( position );
        pMesh->setLocalRotation( float3{ 0.0f, 0.0f, 0.0f } );
        pMesh->setLocalScale( float3{ size } );
        (void)_tintCache.applyLinear( *pMesh, linearColor ); // 풀에서 꺼낼 때마다 다시 칠한다
        pMesh->setVisible( true );
    }

    void ShooterGameModeComponent::spawnTracer( const float3& from, const float3& to, float32 width, const float4& linearColor, Duration lifetimeSeconds )
    {
        const float3  span   = to - from;
        const float32 length = span.getLength();
        if ( length < MathUtil::kCoarseEpsilon )
            return;
        GameObjectManager* pManager = findMutableManager();
        MeshComponent*     pMesh    = pManager != nullptr ? spawnPooledMesh( *pManager, _tracerPool, _tracerPoolSize, "Tracer", lifetimeSeconds ) : nullptr;
        if ( pMesh == nullptr )
            return;
        // 단위 상자를 선분 가운데에 두고 진행 방향(요 · 피치)으로 돌려 Z 로 늘린다.
        const float3  direction = span * ( 1.0f / length );
        const float32 yaw       = OrientationUtil::computeYaw( direction );
        const float32 pitch     = -MathUtil::asin( MathUtil::clamp( direction._y, -1.0f, 1.0f ) );
        pMesh->setLocalPosition( from + span * 0.5f );
        pMesh->setLocalRotation( float3{ pitch, yaw, 0.0f } );
        pMesh->setLocalScale( float3{ width, width, length } );
        (void)_tintCache.applyLinear( *pMesh, linearColor ); // 풀에서 꺼낼 때마다 다시 칠한다
        pMesh->setVisible( true );
    }

    // ------------------------------------------------------------------------------
    // 배치 · 스폰
    // ------------------------------------------------------------------------------
    void ShooterGameModeComponent::collectBoxes()
    {
        _listBox.clear();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        // 씬에 놓인 벽과 엄폐물이다. 에디터에서 옮기면 충돌도 따라온다.
        for ( ShooterBlockerComponent* pBlocker : pManager->getComponentRegistry().getAll<ShooterBlockerComponent>() )
        {
            if ( pBlocker->isBlocking() )
                _listBox.push_back( pBlocker->computeBox() );
        }
    }

    void ShooterGameModeComponent::refreshBoxes()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        // 방금 터진 드럼통 · 설치물의 섬광과 플레이어 피해다(적과 다른 드럼통은 폭발이 때린다). 냈는지는 드럼통의 상태 칸이라 저장이 사이에 끼어도 한 번이다.
        vector<const ExplosiveBarrelComponent*> listExploded;
        for ( ExplosiveBarrelComponent* pBarrel : pManager->getComponentRegistry().getAll<ExplosiveBarrelComponent>() )
        {
            if ( pBarrel->consumeBlast() )
                listExploded.push_back( pBarrel );
        }
        for ( const ExplosiveBarrelComponent* pBarrel : listExploded )
        {
            presentBlast( *pBarrel );
        }
        // 수만 견주면 한 프레임에 하나가 사라지고 하나가 돌아온 것을 놓친다. 막는 소품의 주인을 모은 차례대로 견준다.
        size_t sameCount = 0;
        bool   bSame     = true;
        for ( const ShooterBlockerComponent* pBlocker : pManager->getComponentRegistry().getAll<ShooterBlockerComponent>() )
        {
            if ( pBlocker->isBlocking() == false )
                continue;
            bSame = sameCount < _listBox.size() && _listBox[sameCount]._ownerID == pBlocker->getOwner().getObjectID();
            if ( bSame == false )
                break;
            ++sameCount;
        }
        if ( bSame == false || sameCount != _listBox.size() )
            collectBoxes();
    }

    void ShooterGameModeComponent::presentBlast( const ExplosiveBarrelComponent& barrel )
    {
        GameObjectManager*    pManager = findMutableManager();
        const SceneComponent* pScene   = barrel.getOwner().getPrimarySceneComponent();
        const float32         radius   = barrel.getRadius();
        const bool            bNoBlast = pManager == nullptr || pScene == nullptr || radius <= 0.0f;
        if ( bNoBlast )
            return;
        const float3 center = pScene->getWorldPosition();
        spawnEffect( center, radius * ShooterGameModeComponentInternal::kBlastFlashSize, _blastFlashColor, ShooterGameModeComponentInternal::kBlastFlashTime );
        collectPlayerObjects();
        for ( const GameObjectHandle object : _listPlayerScratch )
        {
            GameObject*             pPlayerObject = pManager->resolveGameObject( object );
            ShooterPlayerComponent* pPlayer       = pPlayerObject != nullptr ? pPlayerObject->getComponent<ShooterPlayerComponent>() : nullptr;
            const SceneComponent*   pBody         = pPlayerObject != nullptr ? pPlayerObject->getPrimarySceneComponent() : nullptr;
            const bool              bNoTarget     = pPlayer == nullptr || pBody == nullptr;
            if ( bNoTarget || _bReplica == SW_TRUE )
                continue;
            const float32 distance = float3::getDistance( pBody->getWorldPosition(), center );
            if ( distance < radius )
                pPlayer->takeDamage( barrel.getDamage() * GimmickUtil::computeBlastScale( distance, radius, 0.0f ) );
        }
    }

    void ShooterGameModeComponent::collectFloors()
    {
        _listFloor.clear();
        _listFloorStep.clear();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        vector<InterpToMovementComponent*> listMover;
        for ( InterpToMovementComponent* pMover : pManager->getComponentRegistry().getAll<InterpToMovementComponent>() )
        {
            listMover.push_back( pMover );
        }
        VectorUtil::sort( listMover, []( const InterpToMovementComponent* pLeft, const InterpToMovementComponent* pRight )
        { return string_view{ pLeft->getOwner().getName().c_str() } < string_view{ pRight->getOwner().getName().c_str() }; } );
        for ( const InterpToMovementComponent* pMover : listMover )
        {
            const RigidBodyComponent* pBody     = pMover->getOwner().getComponent<RigidBodyComponent>();
            const bool                bHasShape = pBody != nullptr && pBody->getShapes().empty() == false;
            if ( bHasShape == false || pBody->getShapes().front()._type != PhysicsShapeType3D::Box )
                continue; // 상자가 아닌 장치는 디딜 윗면이 없다
            if ( _listFloor.size() >= kMaxFloor )
            {
                SW_LOG_ERROR_ID( "ShooterGameMode.TooManyFloors", "[Shooter] the scene has more than %# moving floors - the further ones do not carry bodies", kMaxFloor );
                return;
            }
            _listFloor.push_back( ArenaFloor{ pMover->getOwner().getHandle(), pBody->getShapes().front()._halfExtents } );
        }
    }

    bool ShooterGameModeComponent::tryComputeFloorPose( uint8 floorNumber, float64 seconds, float3& outPosition, float32& outYaw ) const
    {
        const GameObjectManager* pManager    = findManager();
        const bool               bFloorKnown = floorNumber != 0 && floorNumber <= _listFloor.size();
        if ( pManager == nullptr || bFloorKnown == false )
            return false;
        const GameObject*                pObject = pManager->resolveGameObject( _listFloor[floorNumber - 1u]._object );
        const InterpToMovementComponent* pMover  = pObject != nullptr ? pObject->getComponent<InterpToMovementComponent>() : nullptr;
        quaternion                       rotation;
        if ( pMover == nullptr || pMover->tryComputePose( seconds, outPosition, rotation ) == false )
            return false;
        outPosition = pManager->getWorldOrigin().toAbsolute( outPosition );
        outYaw      = rotation.getEulerAngles()._y;
        return true;
    }

    void ShooterGameModeComponent::computeFloorSteps( float64 fromSeconds, float64 toSeconds, vector<ShooterFloorStep>& outListFloor ) const
    {
        outListFloor.clear();
        for ( size_t floorIndex = 0; floorIndex < _listFloor.size(); ++floorIndex )
        {
            const uint8       floorNumber = static_cast<uint8>( floorIndex + 1u );
            ShooterFloorStep& step        = outListFloor.emplace_back();
            const bool        bPosed      = tryComputeFloorPose( floorNumber, fromSeconds, step._fromPosition, step._fromYaw ) && tryComputeFloorPose( floorNumber, toSeconds, step._toPosition, step._toYaw );
            if ( bPosed )
                step._halfSize = _listFloor[floorIndex]._halfSize; // 사라진 바닥은 크기가 0 이다 — 번호는 그대로다
        }
    }

    void ShooterGameModeComponent::updateFloorSteps()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || _listFloor.empty() )
            return;
        for ( const ArenaFloor& floor : _listFloor )
        {
            const GameObject*                pObject = pManager->resolveGameObject( floor._object );
            const InterpToMovementComponent* pMover  = pObject != nullptr ? pObject->getComponent<InterpToMovementComponent>() : nullptr;
            const optional<float64>          seconds = pMover != nullptr ? pMover->findCurrentSeconds( *pManager ) : optional<float64>{};
            if ( seconds.has_value() == false )
                continue;
            computeFloorSteps( _floorStepStartSeconds, *seconds, _listFloorStep );
            _floorStepStartSeconds = *seconds;
            return;
        }
        _listFloorStep.clear();
    }

    void ShooterGameModeComponent::startPacing()
    {
        _bPacingReady = SW_FALSE;
        // 적 종류(프리팹 + 프리셋)는 씬 데이터가 정본이다(C++ 에 기본값이 없다). 비었거나 외형 표에 없는 프리셋이면 이유를 남기고 적을 내지 않는다.
        const AppearanceDatabase*          pAppearance = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
        const bool                         bEnemiesSet = _listEnemyType.empty() == false && _eliteEnemyType._prefab.empty() == false;
        const ShooterAutoPlayParams* const pParams     = GameInstanceSubsystem::findSubsystem<ShooterAutoPlayParams>();
        if ( pParams != nullptr && pParams->isEnemiesOff() )
            return; // 개발 스위치 — 적 없는 판(두 사람 대전 시나리오)
        if ( _bSpawnEnemies == SW_FALSE )
            return; // 사람끼리만 두는 맵이다(씬 데이터)
        if ( pAppearance == nullptr || bEnemiesSet == false )
        {
            SW_LOG_ERROR_ID( "ShooterGameMode.EnemyPresetsNotSet", "[Shooter] enemy types are not set (or no appearance database) - no enemies will come" );
            return;
        }
        if ( ConfigRangeUtil::validateRanges( _enemyGrowth, "ShooterGameMode enemy growth" ) == false )
            return;
        bool bPresetsKnown = pAppearance->getPresets().findPreset( _eliteEnemyType._preset.key() ) != nullptr;
        if ( bPresetsKnown == false )
            SW_LOG_ERROR_ID( "ShooterGameMode.ElitePresetNotAppearance", "[Shooter] elite preset '%#' is not in the appearance presets", _eliteEnemyType._preset.c_str() );
        for ( const ShooterEnemyType& type : _listEnemyType )
        {
            if ( pAppearance->getPresets().findPreset( type._preset.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "ShooterGameMode.EnemyPresetNotAppearance", "[Shooter] enemy preset '%#' is not in the appearance presets", type._preset.c_str() );
            bPresetsKnown = false;
        }
        if ( bPresetsKnown == false )
            return;
        _profileReload.markSeen();
        if ( loadRequiredSnapshot( _pacingProfile, _pProfile ) == false )
            return;
        if ( loadRequired( _spawnTable, _pTable ) == false )
            return;
        // 감독은 항목의 `effect` 를 그대로 건넨다. 이 게임이 모르는 낱말은 아무 일도 하지 않으므로 데이터 오타를 여기서 알리고 서지 않는다.
        if ( hasKnownEffects( *_pProfile, _pacingProfile.c_str() ) == false )
            return;
        if ( matchesSpawnTable( *_pTable, _listEnemyType, _spawnTable.c_str() ) == false )
            return;
        _director.initialize( _pProfile.get(), _pTable.get(), static_cast<uint32>( _pacingSeed ) );
        _bPacingReady = SW_TRUE;
        // 시작 단계 사건(첫 적 세우기)은 새 판에서만 돈다. 판을 연 뒤 입힐 상태(스냅숏 · 리플레이 키)를 들고 있으면 감독은 단계와 산 적을 그 상태에서 받는다.
        // 여기서 돌리면 키에 없던 적이 더 서서 물리 상태의 바디 수가 키와 어긋났다. `startGame` 은 열기(`DeferredStateRestore::open`) 앞이라 든 바이트로 가른다.
        if ( getDeferredStateRestore().hasHeldBytes() == false )
            applyDirectorEvents();
    }

    bool ShooterGameModeComponent::hasKnownEffects( const AIDirectorProfile& profile, string_view profileName )
    {
        bool bEffectsKnown = true;
        for ( const AIDirectorPoolDef& pool : profile.getPools() )
        {
            for ( const AIDirectorEncounterDef& encounter : pool._listEncounter )
            {
                if ( ShooterGameModeComponentInternal::isKnownEffect( pool._type, encounter._effect ) )
                    continue;
                SW_LOG_ERROR_ID( "ShooterGameMode.PacingProfileUnknownEffect", "[Shooter] pacing profile '%#': '%#' in pool '%#' has effect '%#' this game does not know (encounters: empty or Elite, rewards: Ammo or Repair)",
                                 profileName, encounter._id.c_str(), pool._id.c_str(), encounter._effect.c_str() );
                bEffectsKnown = false;
            }
        }
        return bEffectsKnown;
    }

    bool ShooterGameModeComponent::matchesSpawnTable( const SpawnTable& table, const vector<ShooterEnemyType>& listType, string_view tableName )
    {
        bool bMatches = true;
        for ( const ShooterEnemyType& type : listType )
        {
            if ( table.findEntry( type._spawnEntryID ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "ShooterGameMode.SpawnEntryUnknown", "[Shooter] enemy type '%#' stands for spawn entry '%#', which spawn table '%#' does not have - no enemies will come", type._preset.c_str(),
                             type._spawnEntryID.c_str(), tableName );
            bMatches = false;
        }
        for ( const SpawnEntryDef& entry : table.getEntries() )
        {
            if ( VectorUtil::findIndexBy<&ShooterEnemyType::_spawnEntryID>( listType, entry._id ).has_value() )
                continue;
            SW_LOG_ERROR_ID( "ShooterGameMode.SpawnEntryUnknown", "[Shooter] spawn table '%#' has entry '%#', but no enemy type stands for it - no enemies will come", tableName, entry._id.c_str() );
            bMatches = false;
        }
        return bMatches;
    }

    void ShooterGameModeComponent::requestEnemies( int32 count, float32 healthScale, uint32 spawnID, bool bElite )
    {
        // 웨이브(감독 순환 + 1)마다 체력과 속도가 오른다. 감독이 정하는 것은 언제 몇 기를 낼지이고, 적 한 기의 세기는 규칙 데이터(`_enemyGrowth`)다.
        const float32 health = computeEnemyHealth( healthScale );
        const float32 speed  = computeEnemySpeed();
        for ( int32 enemyIndex = 0; enemyIndex < count; ++enemyIndex )
        {
            EnemyRequest request;
            request._health  = health;
            request._speed   = speed;
            request._slot    = _spawnCursor++;
            request._spawnID = spawnID;
            // 종류는 정예면 정예, 나머지는 목록을 차례로 쓴다.
            request._typeIndex = bElite ? kEliteTypeIndex : static_cast<uint8>( request._slot % static_cast<uint32>( _listEnemyType.size() ) );
            _listPendingEnemy.push_back( request );
        }
    }

    void ShooterGameModeComponent::requestBoss()
    {
        const bool bNoBoss   = _bossType._prefab.empty() || _bReplica == SW_TRUE;
        const bool bStanding = VectorUtil::findBy<&EnemyRecord::_typeIndex>( _listEnemy, kBossTypeIndex ) != nullptr;
        const bool bPending  = VectorUtil::findBy<&EnemyRequest::_typeIndex>( _listPendingEnemy, kBossTypeIndex ) != nullptr;
        const bool bCalled   = bStanding || bPending;
        if ( bNoBoss || bCalled )
            return;
        EnemyRequest request;
        request._health    = _bossHealth;
        request._speed     = computeEnemySpeed();
        request._slot      = _spawnCursor++;
        request._typeIndex = kBossTypeIndex;
        _listPendingEnemy.push_back( request );
    }

    float32 ShooterGameModeComponent::computeEnemyHealth( float32 healthScale ) const
    {
        return ( _enemyGrowth._baseHealth + _enemyGrowth._healthPerWave * static_cast<float32>( getWave() ) ) * MathUtil::max( _enemyGrowth._minHealthScale, healthScale );
    }

    float32 ShooterGameModeComponent::computeEnemySpeed() const
    {
        return MathUtil::min( _enemyGrowth._maxSpeed, _enemyGrowth._baseSpeed + _enemyGrowth._speedPerWave * static_cast<float32>( getWave() ) );
    }

    uint32 ShooterGameModeComponent::getEliteCount() const
    {
        uint32 eliteCount = 0;
        for ( const ShooterEnemyView& view : _listEnemyView )
        {
            eliteCount += view._typeIndex == kEliteTypeIndex ? 1u : 0u;
        }
        return eliteCount;
    }

    bool ShooterGameModeComponent::spawnTypeAt( const hashed_string& type, float32 x, float32 z )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr || _bReplica == SW_TRUE )
            return false;
        optional<uint8> typeIndex;
        if ( type == hashed_string( ShooterGameModeComponentInternal::kSpawnElite ) )
            typeIndex = kEliteTypeIndex;
        for ( uint32 index = 0; index < static_cast<uint32>( _listEnemyType.size() ) && typeIndex.has_value() == false; ++index )
        {
            if ( _listEnemyType[index]._preset.key() == type )
                typeIndex = static_cast<uint8>( index );
        }
        if ( typeIndex.has_value() == false )
            return false;
        return standEnemy( *pManager, *typeIndex, static_cast<uint32>( _pacingSeed ), float3{ x, 0.0f, z }, computeEnemyHealth( 1.0f ), computeEnemySpeed(), 0 ).isValid();
    }

    void ShooterGameModeComponent::applyDirectorEvents()
    {
        _listDirectorEvent.clear();
        _director.pollEvents( _listDirectorEvent );
        for ( const AIDirectorEvent& event : _listDirectorEvent )
        {
            switch ( event._type )
            {
                case AIDirectorEventType::PhaseChanged:
                {
                    // 쌓기로 돌아왔다 = 새 웨이브. 진행 사건(동의가 없으면 텔레메트리가 버린다).
                    TelemetrySubsystem* pTelemetry = GameInstanceSubsystem::findSubsystem<TelemetrySubsystem>();
                    const bool          bNewWave   = event._source.empty() == false && event._id == _pProfile->getPhases()[static_cast<size_t>( _pProfile->getStartPhaseIndex().value() )]._id;
                    if ( pTelemetry != nullptr && bNewWave )
                    {
                        TelemetryEvent waveReached( "progression.waveReached" );
                        waveReached.setInt( "wave", getWave() ).setInt( "kills", _killCount ).setFloat( "seconds", static_cast<float64>( _director.getTime() ) );
                        (void)pTelemetry->record( waveReached );
                    }
                    PlayerStatsSubsystem* pPlayerStats = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
                    const bool            bStatsActive = pPlayerStats != nullptr && pPlayerStats->isActive();
                    if ( bStatsActive && bNewWave )
                        (void)pPlayerStats->requireStats().submit( _bestWaveStat, static_cast<float64>( getWave() ) ); // 기록이 좋아질 때만 바뀐다
                    SW_LOG_INFO_ID( "ShooterGameMode.PacingWaveIntensity", "[Shooter] pacing '%#' -> '%#' (wave %#, intensity %.2f)", event._source.empty() ? "start" : event._source.c_str(), event._id.c_str(), getWave(),
                                    event._intensity );
                    break;
                }
                case AIDirectorEventType::Spawned:
                {
                    requestEnemies( 1, 1.0f, event._spawnID, false );
                    break;
                }
                case AIDirectorEventType::Encounter:
                {
                    requestEnemies( event._count, event._scale, 0, event._effect == hashed_string( ShooterGameModeComponentInternal::kEffectElite ) );
                    SW_LOG_INFO_ID( "ShooterGameMode.SkeletonsXHealthWave", "[Shooter] %# - %# skeletons (x%.1f health) on wave %#", event._id.c_str(), event._count, event._scale, getWave() );
                    break;
                }
                case AIDirectorEventType::Reward:
                {
                    if ( event._effect == hashed_string( ShooterGameModeComponentInternal::kEffectAmmo ) )
                        _bAmmoPending = SW_TRUE;
                    else if ( event._effect == hashed_string( ShooterGameModeComponentInternal::kEffectRepair ) )
                        _pendingHeal += event._scale * _repairHealthPerScale;
                    break;
                }
                case AIDirectorEventType::Despawned:
                {
                    break;
                }
            }
        }
    }

    void ShooterGameModeComponent::onFlush( GameObjectManager& manager, bool bRespawnViews )
    {
        if ( bRespawnViews )
            spawnEffectPools( manager );
        // 복원한 적이 먼저다 — 적 목록의 차례가 저장한 때와 같아야 다음 틱이 같다.
        for ( const RestoredEnemy& restored : _listRestoredEnemy )
        {
            spawnRestoredEnemy( manager, restored );
        }
        _listRestoredEnemy.clear();
        for ( const EnemyRequest& request : _listPendingEnemy )
        {
            spawnEnemy( manager, request );
        }
        _listPendingEnemy.clear();
        for ( const ShooterReplicatedEnemy& replica : _listPendingReplica )
        {
            spawnReplicaEnemy( manager, replica );
        }
        _listPendingReplica.clear();
        // 어긋났으면 폰은 자동 플레이가 맡는 플레이어 폰이다(`findAutoPlayPawn` 이 네트 서버의 폰을 뺐다).
        PawnComponent* const pAutoPlayPawn = _autoPlay.isStale( manager, findAutoPlayPawn(), isAutoPlayOn() ) ? findOn<PawnComponent>( _player ) : nullptr;
        if ( pAutoPlayPawn != nullptr )
        {
            // 조종자와 그 행동 트리는 프리팹 데이터다(스켈레톤 적의 `enemy_ai.prefab.xml` 과 같은 길). 오브젝트 이름(`ShooterAutoPlay`)은 시나리오가 본다.
            (void)_autoPlay.sync( manager, *pAutoPlayPawn, isAutoPlayOn(), [this, &manager]()
            { return spawnPrefab( manager, _autoPlayPrefab.path(), SpawnedChildKey::make( kAutoPlaySpawnType, 0 ), "ShooterAutoPlay" ); } );
        }
        const bool bPlayerPending = _bAmmoPending == SW_TRUE || _pendingHeal > 0.0f;
        if ( bPlayerPending )
        {
            for ( const ShooterPlayerView& view : _listPlayerView )
            {
                ShooterPlayerComponent* pPlayer = findOn<ShooterPlayerComponent>( view._object );
                if ( pPlayer != nullptr && _bAmmoPending == SW_TRUE )
                    pPlayer->addWaveAmmo();
                if ( pPlayer != nullptr && _pendingHeal > 0.0f )
                    pPlayer->restoreHealth( _pendingHeal );
            }
            _bAmmoPending = SW_FALSE;
            _pendingHeal  = 0.0f;
        }
    }

    const PawnComponent* ShooterGameModeComponent::findAutoPlayPawn() const
    {
        const GameObject* const pPlayerObject = findGameObject( _player );
        if ( pPlayerObject == nullptr )
            return nullptr;
        // 네트 서버의 폰은 원격 조종자가 쥔다 — 자동 플레이는 클라이언트 쪽 조종자가 하고, 그 의도가 선으로 온다.
        const ShooterNetPawnComponent* const pNetPawn = pPlayerObject->getComponent<ShooterNetPawnComponent>();
        if ( pNetPawn != nullptr && pNetPawn->isServer() )
            return nullptr;
        return pPlayerObject->getComponent<PawnComponent>();
    }

    void ShooterGameModeComponent::spawnEffectPools( GameObjectManager& manager )
    {
        // 탄착과 섬광 구, 탄도선 상자를 미리 스폰해 꺼 둔다(오브젝트를 매 발 만들고 지우지 않는다).
        _effectPool = PrefabPool( _effectPrefab.path(), static_cast<uint32>( _effectPoolSize ), SpawnLifetime::Derived );
        _tracerPool = PrefabPool( _tracerPrefab.path(), static_cast<uint32>( _tracerPoolSize ), SpawnLifetime::Derived );
        (void)_effectPool.prewarm( manager, static_cast<uint32>( _effectPoolSize ), "ShotEffect" );
        (void)_tracerPool.prewarm( manager, static_cast<uint32>( _tracerPoolSize ), "Tracer" );
    }

    MeshComponent* ShooterGameModeComponent::spawnPooledMesh( GameObjectManager& manager, PrefabPool& inoutPool, int32 poolSize, const utf8* pName, Duration lifetimeSeconds )
    {
        // 수명이 다해 스스로 숨은 것을 돌려받고 꺼낸다. 모두 쓰고 있으면 가장 먼저 꺼낸 것을 다시 쓴다 — 연사가 풀보다 빨라도 새 탄도선이 보인다.
        inoutPool.releaseIf( manager, []( const GameObject& object )
        {
            const ShooterEffectComponent* pEffect = object.getComponent<ShooterEffectComponent>();
            return pEffect != nullptr && pEffect->isIdle();
        } );
        GameObject*             pObject = inoutPool.acquireRecycling( manager, static_cast<uint32>( poolSize ), pName );
        ShooterEffectComponent* pEffect = pObject != nullptr ? pObject->getComponent<ShooterEffectComponent>() : nullptr;
        MeshComponent*          pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( pEffect == nullptr || pMesh == nullptr )
            return nullptr;
        pEffect->activate( lifetimeSeconds );
        return pMesh;
    }

    void ShooterGameModeComponent::spawnEnemy( GameObjectManager& manager, const EnemyRequest& request )
    {
        // 시드는 스폰 순번이라 같은 판은 같은 얼굴이 나온다.
        const uint32 seed = static_cast<uint32>( _pacingSeed ) * ShooterGameModeComponentInternal::kSpawnSeedStride + request._slot;
        // 스폰 위치를 차례로 돈다. 한 바퀴를 돌 때마다 옆으로 1.2m 비켜서 같은 위치에 겹쳐 스폰하지 않게 한다.
        float3 position{ 0.0f, 0.0f, 0.0f };
        if ( _listSpawnPoint.empty() == false )
        {
            const uint32 pointCount = static_cast<uint32>( _listSpawnPoint.size() );
            const float3 base       = findSpawnPoint( manager, request._slot % pointCount );
            position                = float3{ base._x + static_cast<float32>( request._slot / pointCount % 3u ) * ShooterGameModeComponentInternal::kSpawnSpread, 0.0f, base._z };
        }
        (void)standEnemy( manager, request._typeIndex, seed, position, request._health, request._speed, request._spawnID );
    }

    float3 ShooterGameModeComponent::findSpawnPoint( const GameObjectManager& manager, uint32 index ) const
    {
        const GameObject*     pPoint = manager.resolveGameObject( _listSpawnPoint[index] );
        const SceneComponent* pScene = pPoint != nullptr ? pPoint->getPrimarySceneComponent() : nullptr;
        return pScene != nullptr ? manager.getWorldOrigin().toAbsolute( pScene->getWorldPosition() ) : float3{ 0.0f, 0.0f, 0.0f };
    }

    GameObjectHandle ShooterGameModeComponent::spawnInvader( GameObjectManager& manager, const AbsolutePosition& watcherEye, float32 health, float32 speed )
    {
        if ( _invaderType._prefab.empty() || _listSpawnPoint.empty() )
        {
            SW_LOG_ERROR_ID( "ShooterGameMode.InvaderNotSet", "[Shooter] 난입 저격수 종류(`_invaderType`)나 스폰 자리가 비었다" );
            return GameObjectHandle{};
        }
        // 눈이 보이는 자리가 먼저고 그중 가장 먼 곳이다. 모두 가려졌으면 가장 먼 곳에서 기다린다.
        float3  best{ 0.0f, 0.0f, 0.0f };
        float32 bestDistance = 0.0f;
        bool    bBestClear   = false;
        for ( uint32 index = 0; index < static_cast<uint32>( _listSpawnPoint.size() ); ++index )
        {
            const float3  point    = findSpawnPoint( manager, index );
            const float32 distance = float3::getDistance( point, watcherEye._value );
            const bool    bClear   = hasClearLine( float3{ point._x, watcherEye._value._y, point._z }, watcherEye._value );
            const bool    bFarther = bClear == bBestClear && distance > bestDistance;
            const bool    bBetter  = index == 0 || ( bClear && bBestClear == false ) || bFarther;
            if ( bBetter )
            {
                best         = float3{ point._x, 0.0f, point._z };
                bestDistance = distance;
                bBestClear   = bClear;
            }
        }
        return standEnemy( manager, kInvaderTypeIndex, static_cast<uint32>( _pacingSeed ), best, health, speed, 0 );
    }

    bool ShooterGameModeComponent::hasClearLine( const float3& from, const float3& to ) const
    {
        return ShooterGameModeComponentInternal::isVisible( from, to, _listBox );
    }

    GameObjectHandle ShooterGameModeComponent::standEnemy( GameObjectManager& manager, uint8 typeIndex, uint32 seed, const float3& position, float32 health, float32 speed, uint32 spawnID )
    {
        const uint32           netObjectID = _enemyNetIDAllocator.allocate(); // 늘기만 하는 번호라 짝 열쇠로도 쓴다. 세우지 못하면 번호 하나를 버린다
        ShooterEnemyComponent* pEnemy      = spawnEnemyObject( manager, typeIndex, seed, netObjectID );
        if ( pEnemy == nullptr )
        {
            releaseSpawnSlot( spawnID );
            return GameObjectHandle{};
        }
        GameObjectHandle handle = pEnemy->getOwner().getHandle();
        // 처음에는 아레나 가운데를 본다.
        const float32 yaw = OrientationUtil::computeYaw( position * -1.0f );
        if ( pEnemy->launch( getOwner().getHandle(), AbsolutePosition{ position }, yaw, health, speed ) == false )
        {
            // 체력 설정이 거절됐다(이유는 HealthStateMachine 가 남겼다) — 올려서 대신 세우지 않고 정리한다.
            retireEnemy( manager, typeIndex, handle );
            releaseSpawnSlot( spawnID );
            return GameObjectHandle{};
        }
        EnemyRecord record;
        record._object         = handle;
        record._spawnID        = spawnID;
        record._netObjectID    = netObjectID;
        record._appearanceSeed = seed;
        record._typeIndex      = typeIndex;
        pEnemy->setNetObjectID( record._netObjectID );
        _listEnemy.push_back( record );
        return handle;
    }

    ShooterEnemyComponent* ShooterGameModeComponent::spawnEnemyObject( GameObjectManager& manager, uint8 typeIndex, uint32 seed, uint32 netObjectID )
    {
        const ShooterEnemyType& type = findType( typeIndex );
        // 이름은 종류의 외형 프리셋(QuadShell · SkeletonMinion) - 시나리오 · 로그가 종류로 찾는다
        GameObject*                   pObject     = spawnPrefab( manager, type._prefab, SpawnedChildKey::make( kEnemySpawnType, netObjectID ), type._preset.c_str(), type._pool );
        ShooterEnemyComponent*        pEnemy      = pObject != nullptr ? pObject->getComponent<ShooterEnemyComponent>() : nullptr;
        CharacterAppearanceComponent* pAppearance = pObject != nullptr ? pObject->getComponent<CharacterAppearanceComponent>() : nullptr;
        if ( pEnemy == nullptr )
        {
            GameObjectHandle handle = pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
            if ( pObject != nullptr )
                retireEnemy( manager, typeIndex, handle );
            return nullptr;
        }
        if ( pAppearance != nullptr )
            pAppearance->setPreset( type._preset.key(), seed );
        if ( typeIndex == kInvaderTypeIndex )
            pEnemy->holdPosition(); // 저격수는 제자리에서 쏜다
        return pEnemy;
    }

    void ShooterGameModeComponent::spawnRestoredEnemy( GameObjectManager& manager, const RestoredEnemy& restored )
    {
        const EnemyRecord& saved = restored._record;
        // 몸 상태가 없는 기록은 저장할 때 오브젝트가 이미 없던 적이다. 세우지 않고 아래에서 다음 갱신이 하던 대로 감독에 돌려준다.
        // 세우면 매니저가 꾸미기(외형 프리셋) 뒤에 같은 열쇠의 몸 상태를 입히고(`GameObjectManager::restoreDerivedStates`), 적 규칙은 그 바이트를 받는 때 붙는다.
        const bool             bSaved = hasRestoredDerivedState( SpawnedChildKey::make( kEnemySpawnType, saved._netObjectID ) );
        ShooterEnemyComponent* pEnemy = bSaved ? spawnEnemyObject( manager, saved._typeIndex, saved._appearanceSeed, saved._netObjectID ) : nullptr;
        if ( pEnemy != nullptr && pEnemy->launchRestored( getOwner().getHandle() ) )
        {
            EnemyRecord record = saved;
            record._object     = pEnemy->getOwner().getHandle();
            pEnemy->setNetObjectID( record._netObjectID );
            _listEnemy.push_back( record );
            // 저장할 때의 판 보기로 잇는다 — 다음 규칙 틱 전에 도는 조종(자동 조준) · 랙 보정이 기록과 같은 적 자리를 읽는다. 기록 차례로 세우니 보기 차례도 같다.
            if ( restored._view.has_value() )
            {
                ShooterEnemyView view = *restored._view;
                view._object          = record._object;
                view._netObjectID     = record._netObjectID;
                view._appearanceSeed  = record._appearanceSeed;
                view._typeIndex       = record._typeIndex;
                _listEnemyView.push_back( view );
            }
            return;
        }
        if ( pEnemy != nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterGameMode.RestoredEnemyStateUnreadable", "[Shooter] the saved state of enemy %# could not be read - the enemy is not stood again", saved._netObjectID );
            GameObjectHandle handle = pEnemy->getOwner().getHandle();
            retireEnemy( manager, saved._typeIndex, handle );
        }
        if ( saved._bCounted == SW_FALSE )
            releaseSpawnSlot( saved._spawnID );
    }

    void ShooterGameModeComponent::releaseSpawnSlot( uint32 spawnID )
    {
        if ( spawnID != 0 && _bPacingReady == SW_TRUE )
            (void)_director.notifyDespawned( spawnID );
    }

    ShooterEnemyView& ShooterGameModeComponent::appendEnemyView( const EnemyRecord& record, const ShooterEnemyComponent& enemy, const AbsolutePosition& position, float32 yaw, ShooterEnemyPhase phase )
    {
        ShooterEnemyView& view = _listEnemyView.emplace_back();
        view._object           = record._object;
        view._position         = position;
        view._radius           = enemy.getRadius();
        view._height           = enemy.getHeight();
        view._chestHeight      = enemy.getChestHeight();
        view._netObjectID      = record._netObjectID;
        view._appearanceSeed   = record._appearanceSeed;
        view._yaw              = yaw;
        view._phase            = phase;
        view._typeIndex        = record._typeIndex;
        return view;
    }

    void ShooterGameModeComponent::retireEnemy( GameObjectManager& manager, uint8 typeIndex, GameObjectHandle& inoutHandle )
    {
        const ShooterEnemyType& type = findType( typeIndex );
        if ( type._pool._maxIdleCount > 0 )
        {
            releaseSpawned( manager, type._prefab.path(), inoutHandle );
            return;
        }
        // 풀 없이 매번 스폰한 적 — 투구 · 망토는 씬의 부품 풀에 쉬게 한 뒤 지운다(다음 적이 꺼내 쓴다). 떨어진 무기는 부품 풀이 받지 않아 지워진다.
        GameObject*                   pObject     = manager.resolveGameObject( inoutHandle );
        CharacterAppearanceComponent* pAppearance = pObject != nullptr ? pObject->getComponent<CharacterAppearanceComponent>() : nullptr;
        if ( pAppearance != nullptr )
            pAppearance->destroyOwnerStowingParts();
        else if ( pObject != nullptr )
            manager.destroyGameObject( pObject );
        inoutHandle = GameObjectHandle{};
    }

    void ShooterGameModeComponent::spawnReplicaEnemy( GameObjectManager& manager, const ShooterReplicatedEnemy& replica )
    {
        const bool bKnownType = isKnownType( replica._typeIndex );
        if ( bKnownType == false )
        {
            SW_LOG_ERROR_ID( "ShooterGameMode.ReplicaEnemyTypeUnknown", "[Shooter] the server sent enemy type %# but this scene has %# types - the enemy is not drawn", static_cast<int32>( replica._typeIndex ),
                             static_cast<int32>( _listEnemyType.size() ) );
            return;
        }
        // 이름 · 외형은 서버 쪽과 같은 종류의 프리셋 · 씨앗이다
        ShooterEnemyComponent* pEnemy = spawnEnemyObject( manager, replica._typeIndex, replica._appearanceSeed, replica._netObjectID );
        if ( pEnemy == nullptr )
            return;
        pEnemy->launchReplica( getOwner().getHandle(), replica._position, replica._yaw );
        pEnemy->setReplicatedHealth( replica._health, replica._maxHealth );
        pEnemy->setNetObjectID( replica._netObjectID );
        EnemyRecord record;
        record._object         = pEnemy->getOwner().getHandle();
        record._netObjectID    = replica._netObjectID;
        record._appearanceSeed = replica._appearanceSeed;
        record._typeIndex      = replica._typeIndex;
        _listEnemy.push_back( record );
    }

    // ------------------------------------------------------------------------------
    // 갱신(PrePhysics). 플레이어와 적이 쓰지 않는 그룹이다.
    // ------------------------------------------------------------------------------
    void ShooterGameModeComponent::updateReplicaEnemies()
    {
        GameObjectManager*             pManager = findMutableManager();
        const ShooterNetPawnComponent* pNetPawn = findOn<ShooterNetPawnComponent>( _player );
        _listEnemyView.clear();
        _listReplicaSample.clear();
        if ( pNetPawn == nullptr )
            return;
        pNetPawn->collectReplicatedEnemies( _listReplicaSample );
        for ( size_t enemyIndex = 0; enemyIndex < _listEnemy.size(); )
        {
            const EnemyRecord&            record  = _listEnemy[enemyIndex];
            ShooterEnemyComponent*        pEnemy  = ShooterEnemyComponent::findOn( *pManager, record._object );
            const ShooterReplicatedEnemy* pSample = VectorUtil::findBy<&ShooterReplicatedEnemy::_netObjectID>( _listReplicaSample, record._netObjectID );
            if ( pEnemy == nullptr || pSample == nullptr )
            {
                // 스냅샷에서 빠졌다(서버에서 쓰러졌거나 관심 영역 밖) — 복제 모습은 시체를 남기지 않는다.
                GameObjectHandle handle = record._object;
                retireEnemy( *pManager, record._typeIndex, handle );
                VectorUtil::removeAtSwap( _listEnemy, enemyIndex );
                continue;
            }
            ++enemyIndex;
            pEnemy->setReplicatedPose( pSample->_position, pSample->_velocity, pSample->_yaw, pSample->_phase );
            pEnemy->setReplicatedHealth( pSample->_health, pSample->_maxHealth );
            (void)appendEnemyView( record, *pEnemy, pSample->_position, pSample->_yaw, pSample->_phase );
        }
        for ( const ShooterReplicatedEnemy& sample : _listReplicaSample )
        {
            const bool bSpawned = VectorUtil::findBy<&EnemyRecord::_netObjectID>( _listEnemy, sample._netObjectID ) != nullptr;
            const bool bPending = VectorUtil::findBy<&ShooterReplicatedEnemy::_netObjectID>( _listPendingReplica, sample._netObjectID ) != nullptr;
            if ( bSpawned == false && bPending == false )
                _listPendingReplica.push_back( sample );
        }
    }

    void ShooterGameModeComponent::collectAimCandidates( const float3& eye, vector<LockOnCandidate>& outListCandidate ) const
    {
        outListCandidate.clear();
        outListCandidate.reserve( _listEnemyView.size() );
        for ( const ShooterEnemyView& view : _listEnemyView )
        {
            const float3 point    = view.computeAimPoint();
            const bool   bVisible = ShooterGameModeComponentInternal::isVisible( eye, point, _listBox );
            outListCandidate.push_back( LockOnCandidate{ point, view._object.value(), 0.0f, bVisible ? SW_TRUE : SW_FALSE } );
        }
    }

    GameObjectHandle ShooterGameModeComponent::findEnemyObject( uint32 netObjectID ) const
    {
        const EnemyRecord* const pRecord = VectorUtil::findBy<&EnemyRecord::_netObjectID>( _listEnemy, netObjectID );
        return pRecord != nullptr ? pRecord->_object : GameObjectHandle{};
    }

    void ShooterGameModeComponent::updateEnemies()
    {
        GameObjectManager* pManager = findMutableManager();
        _listEnemyView.clear();
        if ( pManager == nullptr )
            return;
        int32 nearCount = 0;
        for ( size_t enemyIndex = 0; enemyIndex < _listEnemy.size(); )
        {
            EnemyRecord&                 record = _listEnemy[enemyIndex];
            const ShooterEnemyComponent* pEnemy = ShooterEnemyComponent::findOn( *pManager, record._object );
            // 쓰러진 순간 한 번만 처치 수, 신호, 효과음을 내고 감독의 예산 슬롯을 돌려준다. 시체는 시체 시간 동안 남는다.
            const bool bJustDied = pEnemy != nullptr && pEnemy->isDead() && record._bCounted == SW_FALSE;
            if ( bJustDied )
            {
                record._bCounted = SW_TRUE;
                ++_killCount;
                PlayerStatsSubsystem* pPlayerStats = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
                if ( pPlayerStats != nullptr && pPlayerStats->isActive() )
                    (void)pPlayerStats->requireStats().increment( _enemiesKilledStat ); // 업적(`hub.stats.xml`)이 이 통계를 본다
                if ( _bPacingReady == SW_TRUE )
                    (void)_director.getBuiltinIntensityModel().addSignal( hashed_string( "enemyKilled" ), 1.0f );
                releaseSpawnSlot( record._spawnID );
                getSoundQueue().queueEvent( _enemyDownSound, pManager->getWorldOrigin().toLocal( pEnemy->getPosition() ) );
            }
            const bool bGone = pEnemy == nullptr || pEnemy->isRemovable();
            if ( bGone )
            {
                const bool bLostUncounted = pEnemy == nullptr && record._bCounted == SW_FALSE;
                if ( bLostUncounted )
                    releaseSpawnSlot( record._spawnID );
                // 종류의 풀에 돌려준다(래그돌 · 절단 · 애니메이터 · 떨어진 무기 · 빙의를 스폰 상태로) — 풀이 없으면 외형 부품을 쉬게 한 뒤 지운다.
                retireEnemy( *pManager, record._typeIndex, record._object );
                VectorUtil::removeAtSwap( _listEnemy, enemyIndex );
                continue;
            }
            ++enemyIndex;
            if ( pEnemy->isAlive() == false )
                continue;
            const ShooterEnemyView&        view     = appendEnemyView( record, *pEnemy, pEnemy->getPosition(), pEnemy->getYaw(), pEnemy->getPhase() );
            const ShooterPlayerView* const pNearest = findNearestPlayer( view._position );
            nearCount += pNearest != nullptr && ( view._position._value - pNearest->_feet._value ).getLength() < _nearEnemyDistance ? 1 : 0;
        }
        if ( _bPacingReady == SW_TRUE )
            (void)_director.getBuiltinIntensityModel().setSignal( hashed_string( AIDirectorIntensityModel::kEnemiesNearSignal ), static_cast<float32>( nearCount ) );
    }

    void ShooterGameModeComponent::collectPlayerObjects()
    {
        _listPlayerScratch.clear();
        const ShooterNetPawnComponent* pNetPawn = findOn<ShooterNetPawnComponent>( _player );
        if ( pNetPawn != nullptr )
            pNetPawn->collectPlayerObjects( _listPlayerScratch );
        else
            _listPlayerScratch.push_back( _player );
    }

    void ShooterGameModeComponent::updatePlayerView()
    {
        _listPlayerView.clear();
        collectPlayerObjects();
        float32 ammoShortage = 0.0f;
        for ( const GameObjectHandle object : _listPlayerScratch )
        {
            const ShooterPlayerComponent* pPlayer = findOn<ShooterPlayerComponent>( object );
            if ( pPlayer == nullptr )
                continue;
            ShooterPlayerView& view = _listPlayerView.emplace_back();
            view._object            = object;
            view._feet              = pPlayer->getFeetPosition();
            view._bAlive            = pPlayer->isAlive() ? SW_TRUE : SW_FALSE;
            ammoShortage            = MathUtil::max( ammoShortage, pPlayer->computeAmmoShortage() );
        }
        if ( _bPacingReady == SW_TRUE && _listPlayerView.empty() == false )
        {
            static const hashed_string s_lowAmmoSignal( "lowAmmo" );
            (void)_director.getBuiltinIntensityModel().setSignal( s_lowAmmoSignal, ammoShortage );
        }
    }

    const ShooterPlayerView* ShooterGameModeComponent::findNearestPlayer( const AbsolutePosition& from ) const
    {
        const ShooterPlayerView* pNearest = nullptr;
        for ( const ShooterPlayerView& view : _listPlayerView )
        {
            const bool bCloser = pNearest != nullptr && float3::getDistance( view._feet._value, from._value ) < float3::getDistance( pNearest->_feet._value, from._value );
            const bool bBetter = pNearest != nullptr && ( view._bAlive > pNearest->_bAlive || ( view._bAlive == pNearest->_bAlive && bCloser ) );
            if ( pNearest == nullptr || bBetter )
                pNearest = &view;
        }
        return pNearest;
    }

    void ShooterGameModeComponent::logStatus() const
    {
        if ( _bReplica == SW_TRUE )
            return; // 복제 쪽은 규칙을 돌지 않아 남길 상태가 없다
        const ShooterPlayerComponent* pPlayer = findOn<ShooterPlayerComponent>( _player );
        if ( pPlayer == nullptr )
            return;
        // 로그 인자는 배포 빌드에서 평가되지 않는다(`SW_LOG_DISCARDED`) — 값은 인자 자리에서 계산하고 `[[maybe_unused]]` 지역 변수를 두지 않는다
        const WeaponState& weapon = pPlayer->getCurrentWeapon();
        SW_LOG_INFO_ID( "ShooterGameMode.WaveIntensityKillsHP", "[Shooter] wave %# (%#, intensity %.2f) · kills %# · HP %# · %# %#/%# · skeletons %# · accuracy %#%%", getWave(), _director.getPhase().c_str(),
                        _director.getIntensity(), _killCount, static_cast<int32>( pPlayer->getHealth() ), weapon.getDef()._name.c_str(), weapon.getMagazineAmmo(),
                        weapon.getReserveAmmo(), static_cast<uint32>( _listEnemyView.size() ), MathUtil::roundToInt<int32>( pPlayer->computeShotAccuracy() * constant::ratio::kPercent<float64> ) );
    }
} // namespace sw
