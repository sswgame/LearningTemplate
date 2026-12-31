#include "pch.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/System/Config/IGameAutoplayQuery.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Serialization/IStateRestoreValidator.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct GameModeComponentInternal
        {
            /** @brief 세운 핸들 목록을 덜어 내기 시작하는 크기입니다(그 뒤로는 덜어 낸 크기의 두 배마다). */
            static constexpr uint32 kMinCompactThreshold = 64;

            /**
             * @brief @p notify(`onStateRestored` 를 부른다)를 앞뒤 상태 바이트와 함께 개발 구현(`IStateRestoreValidator`)에 알리며 부릅니다.
             * @details 다시 세우기는 월드마다 다른 것(핸들 · 뷰 · 파생 캐시)만 고친다. 읽지 못한 복원(false)은 판이 읽기 전 그대로라 알리지 않는다.
             */
            template <typename TNotify>
            static void notifyRestored( const GameModeComponent& gameMode, bool bRestored, TNotify&& notify )
            {
                if ( bRestored )
                    SW_DEV_CALL( _stateRestore, onRestoreNotifyStarted( gameMode, makeStateBytes( gameMode ) ) );
                notify();
                if ( bRestored )
                    SW_DEV_CALL( _stateRestore, onRestoreNotifyFinished( gameMode, makeStateBytes( gameMode ) ) );
            }

            static vector<uint8> makeStateBytes( const GameModeComponent& gameMode )
            {
                Archive state;
                gameMode.writeState( state );
                return state.releaseBytes();
            }
        };

        /** @brief 바탕 하나로 파생 디렉터가 모두 실린다(코덱은 파생 형식에도 맞고 상태는 가상 `serializeState` 다). 파생은 스스로 등록하지 않는다. */
        SW_COMPONENT_STATE_CODEC( GameModeComponent )
    } // namespace

    GameModeComponent::GameModeComponent( GameObject& owner )
        : Component{ owner }
        , _listSpawned{}
        , _listPool{}
        , _listFollowedAsset{}
        , _restore{}
        , _soundQueue{}
        , _compactThreshold{ GameModeComponentInternal::kMinCompactThreshold }
        , _viewRevision{ 0 }
        , _pendingRuleDeltaTime{}
        , _bStarted{ SW_FALSE }
        , _bViewsSpawned{ SW_FALSE }
        , _bFlushScheduled{ SW_FALSE }
        , _bRuleOnSubTick{ SW_FALSE }
        , _bAutoPlay{ SW_FALSE }
        , _bBotsHeld{ SW_FALSE }
        , _bOpening{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    GameModeComponent::~GameModeComponent() = default;

    void GameModeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( resetAndStartGame() == false )
            return;
        _bStarted = SW_TRUE;
        _bOpening = SW_TRUE;
        addTickAfterPrerequisite();
        (void)_restore.open( *this );
        scheduleFlush();
        onGameStarted();
        _bOpening = SW_FALSE;
    }

    bool GameModeComponent::continueBeginPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        return pManager == nullptr || _bViewsSpawned == SW_FALSE || continueOpening( *pManager );
    }

    void GameModeComponent::onEndPlay()
    {
        _restore.close();
        despawnViews();
        _bStarted = SW_FALSE;
        Component::onEndPlay();
    }

    bool GameModeComponent::resetAndStartGame()
    {
        vector<shared_ptr<BoundAsset>> listPrevious = std::move( _listFollowedAsset ); // 규칙 객체는 `startGame` 이 다시 묶을 때까지 앞 판을 가리킨다
        _listFollowedAsset.clear();
        resetRuntimeState();
        if ( startGame() )
        {
            _autoPlayTimer.start( _autoPlayInterval ); // 첫 자동 플레이 수도 한 간격 뒤다(`consumeAutoPlayStep`)
            if ( _statusLogInterval > Duration::zero() )
                startStatusLog( _statusLogInterval );
            markViewChanged(); // 새 판이다 — 뷰가 앞 판의 모습을 다시 맞춘다
            return true;
        }
        for ( shared_ptr<BoundAsset>& previous : listPrevious )
        {
            _listFollowedAsset.push_back( std::move( previous ) ); // 다시 묶지 못한 규칙 객체가 남았다 — 쥔 채로 둔다
        }
        _bStarted = SW_FALSE; // 다시 열지 못한 판은 닫는다 — 참조는 새 판, 규칙 객체는 앞 판인 채로 돌지 않는다
        return false;
    }

    void GameModeComponent::applyReloadedAssets()
    {
        vector<shared_ptr<BoundAsset>> listReloaded;
        vector<shared_ptr<const void>> listPrevious; // 새 판에 묶지 못하면 되돌릴 판(`listReloaded` 와 같은 순서)
        for ( const shared_ptr<BoundAsset>& pFollowed : _listFollowedAsset )
        {
            shared_ptr<const void> pLatest = pFollowed->_takeLatest();
            if ( pLatest == nullptr || pLatest == pFollowed->_listHeld.back() )
                continue;
            pFollowed->_listHeld.push_back( std::move( pLatest ) );
            listReloaded.push_back( pFollowed );
            listPrevious.push_back( pFollowed->_pBound );
        }
        if ( listReloaded.empty() )
            return;
        Archive state;
        writeState( state ); // 규칙 객체가 묶인 판으로 적는다 — 참조를 옮기기 전이다
        for ( const shared_ptr<BoundAsset>& pReloaded : listReloaded )
        {
            pReloaded->_pBound = pReloaded->_listHeld.back();
        }
        state.setReadModeAndResetPosition( true );
        const bool bRebound = StateIO::readInPlace( *this, state );
        if ( bRebound )
        {
            SW_LOG_INFO_ID( "GameMode.ReloadedAssetApplied", "GameMode '%#': a reloaded asset is applied - the running game is bound to it", getTypeName().c_str() );
        }
        else
        {
            SW_LOG_WARNING_ID( "GameMode.ReloadedAssetRefused", "GameMode '%#': the running game does not fit a reloaded asset (see the messages above)", getTypeName().c_str() );
            for ( size_t index = 0; index < listReloaded.size(); ++index )
            {
                listReloaded[index]->_pBound = listPrevious[index];
            }
            // 제자리에서 여는 규칙 객체(지갑 · 격자를 빌린 쪽)는 새 판에 묶인 채로 남는다 — 앞 판으로 다시 읽어 묶는다.
            state.setReadModeAndResetPosition( true );
            if ( StateIO::readInPlace( *this, state ) == false )
                SW_LOG_ERROR_ID( "GameMode.ReloadedAssetNotReverted", "GameMode '%#': the running game cannot go back to the previous asset either", getTypeName().c_str() );
        }
        GameModeComponentInternal::notifyRestored( *this, bRebound, [this, bRebound]
        { onStateRestored( bRebound ); } );
        markViewChanged();
        despawnViews(); // 새 판의 모습으로 다시 세운다(이번 규칙 틱이 플러시를 잡는다)
    }

    void GameModeComponent::markViewChanged()
    {
        ++_viewRevision;
        if ( _viewRevision == 0 )
            _viewRevision = 1; // 0 은 뷰의 "맞춘 적 없음" 이라 한 바퀴 돈 뒤에도 건너뛴다
    }

    bool GameModeComponent::consumeAutoPlayStep( GameSeconds frameTime )
    {
        return isAutoPlayOn() && _autoPlayTimer.updateRepeat( frameTime, _autoPlayInterval, true );
    }

    void GameModeComponent::resetRuntimeState()
    {
        const TypeInfo* const pType = getCachedTypeInfo();
        if ( pType == nullptr )
            FatalFormat::reportFatalError( "GameModeComponent '%#' has no reflected type - its state fields cannot be reset", getTypeName().c_str() );
        ReflectVisitParams params;
        params._roleMask = ReflectVisitParams::PropertyRoleMask::makeRuntimeState();
        const ReflectPropertyVisitor propertyVisitor{ params };
        // 컴포넌트는 주인 없이 만들 수 없어, 씬 밖 매니저의 빈 오브젝트에 새로 붙인 값이 기본값이다(쿠킹의 기본값 해시와 같은 길). 상태 칸이 없으면 만들지 않는다.
        unique_ptr<GameObjectManager> pScratch;
        const void*                   pFresh = nullptr;
        (void)propertyVisitor.visitProperties( *pType, static_cast<void*>( this ), [this, pType, &pScratch, &pFresh]( const ReflectVisitField& field )
        {
            if ( pScratch == nullptr && pType->_addComponent != nullptr )
            {
                pScratch           = make_unique<GameObjectManager>( getOwner().getManager()->getSceneEngineSubsystems(), GameObjectManager::TransientTag{} );
                GameObject* pOwner = pScratch->createGameObject( pType->_name );
                pFresh             = pOwner != nullptr ? pType->_addComponent( pOwner ) : nullptr;
            }
            const bool bReset = pFresh != nullptr && PropertySerializer::copyPropertyValue( field._property, ObjectAddress{ pFresh }, MutableObjectAddress{ this },
                                                                                            SerializeContext::getDefault( SerializePurpose::Snapshot ) );
            if ( bReset == false )
                FatalFormat::reportFatalError( "state field '%#::%#' cannot be reset to its default before a game opens", pType->_fullyQualifiedName.c_str(), field._property._name.c_str() );
            return ReflectVisitFlow::Continue;
        } );
    }

    void GameModeComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bRuleOnSubTick == SW_FALSE )
            deferRules( context );
    }

    void GameModeComponent::onSubTick( uint32 subTickID, TickContext& context )
    {
        Component::onSubTick( subTickID, context );
        if ( subTickID == kRuleSubTick && _bRuleOnSubTick == SW_TRUE )
            deferRules( context );
        // 상태 로그는 게임 스레드 서브틱이다(`startStatusLog`) — 틱 뒤 큐에서 돌아 파생이 규칙 상태와 남의 오브젝트를 읽어 적는다.
        if ( subTickID == kStatusSubTick && _bStarted == SW_TRUE )
            logStatus();
    }

    void GameModeComponent::startStatusLog( Duration interval )
    {
        (void)registerSubTick( TickGroup::PrePhysics, kStatusSubTick, TickPhase::Normal, 0, interval, SubTickThread::GameThread ); // 핸들은 쓰지 않는다 — id 로 다룬다
    }

    void GameModeComponent::deferRules( TickContext& context )
    {
        // 규칙은 오브젝트를 만들고 지우고 남의 오브젝트를 읽고 쓴다 — 틱(워커)은 시간만 쌓고 규칙은 틱 뒤(게임 스레드, 같은 프레임의 적용 단계)에 돈다.
        // 언리얼 GameMode 가 게임 스레드에서 도는 자리다. 디렉터 사이 순서(`_tickAfter`)는 틱 뒤 큐의 디스패치 순번(뒤 스테이지가 뒤)이 지킨다.
        _pendingRuleDeltaTime += context.getDeltaTime();
        context.deferPostTickOnComponent( *this, []( GameModeComponent& gameMode )
        { gameMode.runPendingRules(); } );
    }

    void GameModeComponent::runPendingRules()
    {
        const GameSeconds frameTime = _pendingRuleDeltaTime;
        _pendingRuleDeltaTime       = GameSeconds{};
        if ( _bStarted == SW_TRUE )
            applyReloadedAssets();
        runRules( frameTime );
    }

    void GameModeComponent::hashCombineState( Hasher& inoutBuilder ) const
    {
        Component::hashCombineState( inoutBuilder );
        if ( _bStarted == SW_FALSE || SceneNetContextSubsystem::findBoundFor( *this ) != nullptr )
            return;
        // 매 틱 불린다. 스레드마다 버퍼 하나를 다시 써서 새 아카이브(문자열 풀의 이름 표) · 바이트 복사본을 만들지 않는다. 바이트는 새 아카이브와 같아 해시도 같다.
        thread_local Archive t_state;
        t_state.resetForWrite();
        writeState( t_state );
        inoutBuilder.add( t_state.getData(), static_cast<size_t>( t_state.getSize() ) );
    }

    SubTickHandle GameModeComponent::getRuleTickHandle() const
    {
        SubTickHandle handle = getTickHandle();
        // 걸 대상이 있으면 아직 시작 전이어도 서브틱 핸들 — 먼저 시작한 뒤쪽 디렉터가 이것을 걸어도 맞는다.
        if ( _tickAfter.isValid() )
            handle._subTickID = kRuleSubTick;
        return handle;
    }

    void GameModeComponent::addTickAfterPrerequisite()
    {
        if ( _tickAfter.isValid() == false )
            return;
        GameObjectManager*       pManager = findMutableManager();
        const GameObject*        pObject  = pManager != nullptr ? pManager->resolveGameObject( _tickAfter ) : nullptr;
        const GameModeComponent* pBefore  = pObject != nullptr ? pObject->getComponent<GameModeComponent>() : nullptr;
        // `_tickAfter` 가 있으면 `getRuleTickHandle` 이 규칙 서브틱을 내준다. 앞을 못 걸어도 서브틱은 세워야 뒤쪽 디렉터가 건 순서가 없는 틱을 가리키지 않는다.
        (void)registerSubTick( TickGroup::PrePhysics, kRuleSubTick ); // 핸들은 쓰지 않는다 — id 로 다룬다
        _bRuleOnSubTick = SW_TRUE;
        if ( pBefore == nullptr || pBefore == this )
        {
            SW_LOG_WARNING_ID( "GameMode.GameDirectorTickAfterDoesNot", "GameMode: _tickAfter 가 다른 게임 모드를 가리키지 않는다 - 규칙은 앞 디렉터와 순서 없이 서브틱에서 돈다" );
            return;
        }
        // 앞 디렉터의 규칙 뒤에만 돌면 된다 — 그 자리를 읽지 않는다
        if ( addTickPrerequisite( kRuleSubTick, pBefore->getRuleTickHandle(), TickPrerequisiteType::OrderOnly ) == false )
            SW_LOG_ERROR_ID( "GameMode.RuleTickPrerequisiteRejected", "GameMode: _tickAfter 디렉터의 규칙 틱에 선행 조건을 걸지 못했다 - 규칙은 앞 디렉터와 순서 없이 서브틱에서 돈다" );
    }

    void GameModeComponent::runRules( GameSeconds frameTime )
    {
        if ( _bStarted == SW_FALSE )
            return;
        if ( _bViewsSpawned == SW_FALSE )
            scheduleFlush(); // 상태 저장 전에 걷었다(또는 처음) — 지금 상태대로 다시 세운다
        // 게임 시간이 멈춘 프레임(로딩 화면 · 일시 정지)은 규칙을 돌리지 않는다 — 조종 시스템도 이 프레임에 빙의 · 의도를 건너뛰어(ControlSystem::runMain),
        // 돌리면 조종자가 붙기 전의 폰을 보고 한 번뿐인 일(자동 탑승)을 실패한다. 언리얼 일시 정지 중 GameMode 틱과 같은 자리.
        const bool bTimeStopped = frameTime.count() <= 0.0f;
        if ( bTimeStopped == false )
        {
            SW_PROFILE_SCOPE( kStepScopeName );
            updateGame( frameTime );
        }
        if ( _soundQueue.isEmpty() == false || hasPendingSpawn() )
            scheduleFlush();
    }

    void GameModeComponent::serializeState( StateIO& io )
    {
        if ( io.isReading() == false && _bStarted == SW_FALSE )
            return; // 열리지 않은 판(편집 중인 씬 · 시작하지 못한 판)에는 실을 상태가 없다 — 빈 바이트는 코덱이 싣지 않는다
        const TypeInfo* const pType = getCachedTypeInfo();
        if ( pType == nullptr )
            FatalFormat::reportFatalError( "GameModeComponent '%#' has no reflected type - its state fields cannot be carried", getTypeName().c_str() );
        io.reflectedAs( *pType, *this );
        if ( io.isOk() )
            io.value( _autoPlayTimer );
        if ( io.isOk() )
            serializeGameState( io );
    }

    void GameModeComponent::despawnViews()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            pManager->destroyGameObjects( _listSpawned );
            for ( PrefabPool& pool : _listPool )
            {
                pool.destroyAll( *pManager );
            }
        }
        _listSpawned.clear();
        _listPool.clear();
        _compactThreshold = GameModeComponentInternal::kMinCompactThreshold;
        _bViewsSpawned    = SW_FALSE;
        onViewsDespawned();
    }

    bool GameModeComponent::isAutoPlayOn( bool bPlayerRequested ) const
    {
        // 콘텐츠 규칙이 끄면 씬 값 · 개발 스위치와 상관없이 AI 는 플레이어를 몰지 않는다(서버 · 방의 규칙이 클라이언트 스위치보다 앞선다).
        static const hashed_string s_autoPlayRule( "auto_play" );
        if ( ContentRulesComponent::isRuleOn( getOwner().getManager(), s_autoPlayRule ) == false )
            return false;
        if ( bPlayerRequested || _bAutoPlay )
            return true;
        // 개발 스위치는 개발 구성에만 있다(Dev/ 의 서브시스템이 칸을 채운다) — 배포본은 칸이 비어 씬 데이터만 본다.
        const IGameAutoplayQuery* pDevSwitch = GameInstanceSubsystem::findSubsystem<IGameAutoplayQuery>();
        return pDevSwitch != nullptr && pDevSwitch->isGameAutoplayOn();
    }

    void GameModeComponent::onStateApplied( bool bRestored )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( bRestored == false && pManager != nullptr )
            pManager->restoreDerivedStates( *this, {} ); // 거절한 상태와 함께 읽은 몸 상태다 — 앞 판으로 다시 세우는 몸에 입히지 않는다
        // 거절은 읽은 쪽(코덱, `DeferredStateRestore`)이 이미 경고했다. 성공 로그는 디렉터마다 두지 않고 여기 한 곳에 둔다.
        if ( bRestored )
            SW_LOG_INFO_ID( "GameMode.StateRestored", "GameMode '%#': the saved state is restored", getTypeName().c_str() );
        // 새 판을 열며 쌓은 소리(첫 짓기 · 웨이브)는 복원한 판의 것이 아니다.
        _soundQueue.clear();
        GameModeComponentInternal::notifyRestored( *this, bRestored, [this, bRestored]
        { onStateRestored( bRestored ); } );
        markViewChanged(); // 읽은 상태든 되돌린 상태든 뷰가 맞춘 모습과 다를 수 있다
        // 지금 상태대로 다시 세운다. 틱 밖(상태 복원 · 시작)이면 그 자리에서 세워, 리플레이 키 복원이 세운 바디를 (디렉터, 상태의 열쇠)로 짝짓는다(`Component::recordSpawnedChild`).
        despawnViews();
        scheduleFlush();
    }

    // ------------------------------------------------------------------------------
    // 틱 뒤 플러시(게임 스레드)
    // ------------------------------------------------------------------------------
    void GameModeComponent::scheduleFlush()
    {
        if ( _bFlushScheduled == SW_TRUE )
            return;
        const GameObjectManager* pManager = findManager(); // 틱(규칙)에서도 부른다 — 명령 버퍼만 쓴다
        if ( pManager == nullptr )
            return;
        _bFlushScheduled = SW_TRUE;
        // 틱 안이면 틱 뒤로 미뤄진다. 그 사이에 디렉터가 사라질 수 있으니 핸들로 다시 찾는다.
        pManager->executeOrDeferPostTickOnComponent( *this, []( GameModeComponent& gameMode )
        { gameMode.flushPending(); } );
    }

    void GameModeComponent::flushPending()
    {
        _bFlushScheduled            = SW_FALSE;
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || _bStarted == SW_FALSE )
            return;
        const bool bRespawnViews = _bViewsSpawned == SW_FALSE;
        _bViewsSpawned           = SW_TRUE;
        onFlush( *pManager, bRespawnViews );
        _soundQueue.playAll();
        compactSpawned( *pManager );
    }

    GameObject* GameModeComponent::spawnPrefab( GameObjectManager& manager, string_view prefabPath, SpawnedChildKey key, const utf8* pName )
    {
        if ( prefabPath.empty() )
            return nullptr;
        GameObject* pObject = PrefabCache::spawnInScene( manager, prefabPath, SpawnLifetime::Derived, pName );
        if ( pObject != nullptr )
            trackSpawned( *pObject, key );
        return pObject;
    }

    GameObject* GameModeComponent::spawnPrefab( GameObjectManager& manager, string_view prefabPath, SpawnedChildKey key, const utf8* pName, const PrefabPoolPolicy& pool )
    {
        if ( pool._maxIdleCount == 0 )
            return spawnPrefab( manager, prefabPath, key, pName );
        PrefabPool* pPool = findPool( prefabPath );
        if ( pPool == nullptr )
            pPool = &_listPool.emplace_back( string( prefabPath ), pool._maxIdleCount, SpawnLifetime::Derived );
        GameObject* const pObject = pPool->acquire( manager, pName );
        if ( pObject != nullptr )
            recordSpawnedChild( *pObject, key ); // 쉬던 인스턴스도 꺼낼 때마다 새 열쇠를 받는다(쉬는 동안은 꺼져 있어 차례에 들지 않는다)
        return pObject;
    }

    void GameModeComponent::releaseSpawned( GameObjectManager& manager, string_view prefabPath, GameObjectHandle& inoutHandle )
    {
        PrefabPool* const pPool = findPool( prefabPath );
        if ( pPool == nullptr )
        {
            destroySpawned( manager, inoutHandle ); // 풀 정책 0 — 매번 스폰한 것이다
            return;
        }
        pPool->release( manager, inoutHandle );
        inoutHandle = GameObjectHandle{};
    }

    PrefabPool* GameModeComponent::findPool( string_view prefabPath )
    {
        return VectorUtil::findIf( _listPool, [prefabPath]( const PrefabPool& pool )
        { return string_view( pool.getPrefabPath() ) == prefabPath; } );
    }

    uint64 GameModeComponent::getPooledCreatedCount() const
    {
        uint64 createdCount = 0;
        for ( const PrefabPool& pool : _listPool )
        {
            createdCount += pool.getCreatedCount().get();
        }
        return createdCount;
    }

    void GameModeComponent::trackSpawned( GameObject& object, SpawnedChildKey key )
    {
        recordSpawnedChild( object, key );
        _listSpawned.push_back( object.getHandle() );
    }

    void GameModeComponent::destroySpawned( GameObjectManager& manager, GameObjectHandle& inoutHandle )
    {
        manager.destroyGameObject( inoutHandle );
        inoutHandle = GameObjectHandle{};
    }

    const GameObject* GameModeComponent::findGameObject( GameObjectHandle handle ) const
    {
        const GameObjectManager* pManager = findManager();
        return pManager != nullptr ? pManager->resolveGameObject( handle ) : nullptr;
    }

    GameObject* GameModeComponent::findGameObject( GameObjectHandle handle )
    {
        GameObjectManager* pManager = findMutableManager();
        return pManager != nullptr ? pManager->resolveGameObject( handle ) : nullptr;
    }

    const GameObject* GameModeComponent::requirePlayerState() const
    {
        const GameObject* const pPlayerState = findPlayerState();
        if ( pPlayerState == nullptr )
        {
            SW_LOG_ERROR_ID( "GameMode.PlayerStateMissing", "GameMode '%#': Player State does not point at an object (the player controller object with the wallet) - the game cannot start",
                             getTypeName().c_str() );
        }
        return pPlayerState;
    }

    void GameModeComponent::reportMissingAsset( string_view path )
    {
        SW_LOG_ERROR_ID( "GameMode.RequiredAssetMissing", "GameMode: the required asset '%#' could not be loaded - the game cannot start", path );
    }

    void GameModeComponent::reportMissingCatalog( string_view type )
    {
        SW_LOG_ERROR_ID( "GameMode.BoundCatalogMissing",
                         "GameMode: catalog '%#' is not bound in the game scope - the minigame (features, catalogs) or gamesettings gameFeatures must load it; the game cannot start", type );
    }

    void GameModeComponent::compactSpawned( const GameObjectManager& manager )
    {
        if ( _listSpawned.size() < _compactThreshold )
            return;
        // 지운 것(파괴 대기 포함)은 풀리지 않는다 — 스스로 사라지는 투사체 · 갈아 세운 건물의 핸들이 쌓이지 않게 덜어 낸다.
        VectorUtil::removeIf( _listSpawned, [&manager]( const GameObjectHandle& handle )
        { return manager.resolveGameObject( handle ) == nullptr; } );
        _compactThreshold = MathUtil::max( GameModeComponentInternal::kMinCompactThreshold, static_cast<uint32>( _listSpawned.size() * 2 ) );
    }

    bool GameModeComponent::tryMakeCameraFocus( const float3& absoluteFocus, GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        outFocusObject                          = GameObjectHandle{};
        const GameObjectManager* const pManager = findManager();
        if ( isStarted() == false || pManager == nullptr )
            return false;
        outFocusPosition = pManager->getWorldOrigin().toLocal( absoluteFocus );
        return true;
    }
} // namespace sw
