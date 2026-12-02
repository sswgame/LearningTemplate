#include "pch.h"

#include "GameFramework/Runtime/Foundation/GameMode/GameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/BuildConfig.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Config/IGameAutoplayQuery.h"
#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Reflection/ReflectPropertyVisitor.h"
#include "Engine/Reflection/ReflectedInstance.h"
#include "Engine/Reflection/TypeFqn.h"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"

#include "GameFramework/Runtime/Foundation/Minigame/MinigameStack.h"
#include "GameFramework/Runtime/Foundation/Minigame/MinigameSubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct GameModeComponentInternal
        {
            /** @brief 세운 핸들 목록을 덜어 내기 시작하는 크기입니다(그 뒤로는 덜어 낸 크기의 두 배마다). */
            static constexpr uint32 kMinCompactThreshold = 64;

            /**
             * @brief @p notify(`onStateRestored` 를 부른다)가 실린 상태를 덮지 않았는지 검사 구성에서 봅니다. 앞뒤 상태 바이트가 다르면 오류입니다.
             * @details 다시 세우기는 월드마다 다른 것(핸들 · 뷰 · 파생 캐시)만 고친다. 실린 칸을 덮으면 키 복원 · 리플레이 재생이 기록과 갈린다.
             *          읽지 못한 복원(false)은 판이 읽기 전 그대로라 보지 않는다.
             */
            template <typename TNotify>
            static void notifyKeepingState( const GameModeComponent& gameMode, bool bRestored, TNotify&& notify )
            {
                const bool    bCheck = build::kDoChecks && bRestored;
                vector<uint8> before;
                if ( bCheck )
                    writeBytes( gameMode, before );
                notify();
                if ( bCheck == false )
                    return;
                vector<uint8> after;
                writeBytes( gameMode, after );
                if ( before == after )
                    return;
                SW_LOG_ERROR_ID( "GameMode.StateRestoreOverwroteState", "GameMode '%#': onStateRestored changed carried state - carry the field in serializeGameState instead of resetting it there",
                                 gameMode.getTypeName().c_str() );
            }

            static void writeBytes( const GameModeComponent& gameMode, vector<uint8>& outBytes )
            {
                Archive state;
                gameMode.writeState( state );
                state.writeData( outBytes );
            }

            /** @brief 세운 몸의 상태 구간입니다(`serializeDerivedBodies`). */
            static constexpr FormatDesc kDerivedBodyFormat{ "GMDB" };
            /** @brief 몸 하나의 최소 바이트입니다(열쇠 + 바이트 개수). */
            static constexpr uint32 kMinDerivedBodyBytes = sizeof( uint64 ) + sizeof( uint32 );
        };
    } // namespace
} // namespace sw

namespace sw
{
    GameModeComponent::GameModeComponent()
        : _listSpawned{}
        , _listPool{}
        , _listFollowedAsset{}
        , _pendingStateBytes{}
        , _listRestoredBody{}
        , _soundQueue{}
        , _compactThreshold{ GameModeComponentInternal::kMinCompactThreshold }
        , _pendingRuleDeltaTime{}
        , _bStarted{ SW_FALSE }
        , _bViewsSpawned{ SW_FALSE }
        , _bFlushScheduled{ SW_FALSE }
        , _bRuleOnSubTick{ SW_FALSE }
        , _bAutoPlay{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( true );
    }

    GameModeComponent::~GameModeComponent() = default;

    void GameModeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( resetAndStartGame() == false )
            return;
        _bStarted = SW_TRUE;
        hookTickAfter();
        if ( _pendingStateBytes.empty() == false )
            applyPendingState();
        scheduleFlush();
        onGameStarted();
    }

    void GameModeComponent::onEndPlay()
    {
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
            return true;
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
        GameModeComponentInternal::notifyKeepingState( *this, bRebound, [this, bRebound]()
        { onStateRestored( bRebound ); } );
        despawnViews(); // 새 판의 모습으로 다시 세운다(이번 규칙 틱이 플러시를 잡는다)
    }

    void GameModeComponent::resetRuntimeState()
    {
        const TypeInfo* const pType = findCachedTypeInfo();
        if ( pType == nullptr )
            reportFatalError( "GameModeComponent '%#' has no reflected type - its state fields cannot be reset", getTypeName().c_str() );
        ReflectVisitParams params;
        params._roleMask = PropertyRoleMask::makeRuntimeState();
        const ReflectPropertyVisitor propertyVisitor{ params };
        ReflectedInstance            fresh; // 기본 생성자의 값이 기본값이다 — 상태 칸이 없는 디렉터는 만들지 않는다
        (void)propertyVisitor.visitProperties( *pType, static_cast<void*>( this ), [this, pType, &fresh]( const ReflectVisitField& field )
        {
            if ( fresh.isValid() == false )
                fresh = ReflectedInstance::create( *pType );
            const bool bReset = fresh.isValid() && PropertySerializer::copyPropertyValue( field._property, ObjectAddress{ fresh.get() }, MutableObjectAddress{ this },
                                                                                          SerializeContext::getDefault( SerializePurpose::Snapshot ) );
            if ( bReset == false )
                reportFatalError( "state field '%#::%#' cannot be reset to its default before a game opens", pType->_fullyQualifiedName.c_str(), field._property._name.c_str() );
            return ReflectVisitFlow::Continue;
        } );
    }

    void GameModeComponent::addMoneyResult( vector<MinigameResultValue>& outListValue, int64 profit )
    {
        if ( profit > 0 )
            outListValue.push_back( MinigameResultValue{ hashed_string( MinigameResultValue::kMoneyName ), profit } );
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
        if ( subTickID == kStatusSubTick )
        {
            context.deferPostTickOnComponent( *this, []( GameModeComponent& gameMode )
            {
                if ( gameMode._bStarted == SW_TRUE )
                    gameMode.logStatus();
            } );
        }
    }

    void GameModeComponent::startStatusLog( Duration interval )
    {
        (void)registerSubTick( TickGroup::PrePhysics, kStatusSubTick, TickPhase::Normal, 0, interval ); // 핸들은 쓰지 않는다 — id 로 다룬다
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

    void GameModeComponent::foldStateHash( Hasher& inoutBuilder ) const
    {
        Component::foldStateHash( inoutBuilder );
        if ( _bStarted == SW_FALSE || SceneNetLinkSubsystem::findBoundFor( *this ) != nullptr )
            return;
        Archive state;
        writeState( state );
        vector<uint8> bytes;
        state.writeData( bytes );
        inoutBuilder.add( bytes.data(), bytes.size() );
    }

    SubTickHandle GameModeComponent::getRuleTickHandle() const
    {
        SubTickHandle handle = getTickHandle();
        // 걸 대상이 있으면 아직 시작 전이어도 서브틱 핸들 — 먼저 시작한 뒤쪽 디렉터가 이것을 걸어도 맞는다.
        if ( _tickAfter.isValid() )
            handle._subTickID = kRuleSubTick;
        return handle;
    }

    void GameModeComponent::hookTickAfter()
    {
        if ( _tickAfter.isValid() == false )
            return;
        GameObjectManager*       pManager = getObjectManager();
        const GameObject*        pObject  = pManager != nullptr ? pManager->resolveGameObject( _tickAfter ) : nullptr;
        const GameModeComponent* pBefore  = pObject != nullptr ? pObject->getComponent<GameModeComponent>() : nullptr;
        if ( pBefore == nullptr || pBefore == this )
        {
            SW_LOG_WARNING_ID( "GameMode.GameDirectorTickAfterDoesNot", "GameMode: _tickAfter does not point at another game mode - the rules stay on the main tick" );
            return;
        }
        (void)registerSubTick( TickGroup::PrePhysics, kRuleSubTick );                                                // 핸들은 쓰지 않는다 — id 로 다룬다
        (void)addSubTickPrerequisite( kRuleSubTick, pBefore->getRuleTickHandle(), TickPrerequisiteKind::OrderOnly ); // 앞 디렉터의 규칙 뒤에만 돌면 된다 — 그 자리를 읽지 않는다
        _bRuleOnSubTick = SW_TRUE;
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
        const TypeInfo* const pType = findCachedTypeInfo();
        if ( pType == nullptr )
            reportFatalError( "GameModeComponent '%#' has no reflected type - its state fields cannot be carried", getTypeName().c_str() );
        io.reflectedAs( *pType, *this );
        if ( io.isOk() )
            serializeDerivedBodies( io ); // 파생 본문 앞이다 — 파생은 본문 끝에 `io.end()` 를 부른다
        if ( io.isOk() )
            serializeGameState( io );
    }

    void GameModeComponent::serializeDerivedBodies( StateIO& io )
    {
        // 세운 몸(적 · 유닛)은 씬 섹션에 실리지 않는다. 몸의 컴포넌트 상태를 디렉터마다 손으로 싣지 않고 여기서 (짝 열쇠, 코덱 바이트)로 싣는다.
        vector<DerivedBodyState> listBody;
        if ( io.isWriting() )
            collectDerivedBodies( listBody );
        io.section( GameModeComponentInternal::kDerivedBodyFormat, [&listBody]( StateIO& bodyIO )
        {
            bodyIO.list( listBody, GameModeComponentInternal::kMinDerivedBodyBytes, [&bodyIO]( DerivedBodyState& body )
            {
                bodyIO.value( body._orderKey );
                bodyIO.list( body._bytes );
            } );
        } );
        if ( io.isWriting() )
            return;
        for ( size_t index = 1; index < listBody.size() && io.isOk(); ++index )
        {
            io.check( listBody[index - 1]._orderKey < listBody[index]._orderKey ); // 쓰기는 열쇠 차례로 겹치지 않게 놓는다
        }
        if ( io.isOk() )
            _listRestoredBody = std::move( listBody );
    }

    void GameModeComponent::collectDerivedBodies( vector<DerivedBodyState>& outListBody )
    {
        outListBody.clear();
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getManager() : nullptr; // 상태 해시(`foldStateHash`)도 부른다 — 읽기 매니저만 쓴다
        if ( pManager != nullptr )
        {
            vector<DerivedSpawnRecord> listRecord;
            pManager->collectDerivedSpawns( listRecord ); // 풀에서 쉬는 인스턴스(꺼진 것)는 빠진다
            for ( const DerivedSpawnRecord& record : listRecord )
            {
                const GameObject* const pBody = pManager->resolveComponent( record._spawner ) == this ? pManager->resolveGameObject( record._object ) : nullptr;
                if ( pBody == nullptr )
                    continue;
                DerivedBodyState body;
                body._orderKey = record._orderKey;
                ComponentStateCodec::captureObject( *pBody, body._bytes );
                if ( body._bytes.empty() == false )
                    outListBody.push_back( std::move( body ) ); // 코덱 상태가 없는 모습(효과 · 표시)은 실을 것이 없다
            }
        }
        // 읽고 아직 다시 세우지 않은 몸은 읽은 바이트 그대로 잇는다(복원과 다시 세우기 사이에 찍은 상태).
        for ( const DerivedBodyState& restored : _listRestoredBody )
        {
            if ( VectorUtil::findBy<&DerivedBodyState::_orderKey>( outListBody, restored._orderKey ) == nullptr )
                outListBody.push_back( restored );
        }
        VectorUtil::sort( outListBody, []( const DerivedBodyState& lhs, const DerivedBodyState& rhs )
        { return lhs._orderKey < rhs._orderKey; } );
        size_t keptCount = 0;
        for ( size_t index = 0; index < outListBody.size(); )
        {
            size_t sharedEnd = index + 1;
            while ( sharedEnd < outListBody.size() && outListBody[sharedEnd]._orderKey == outListBody[index]._orderKey )
            {
                ++sharedEnd;
            }
            if ( sharedEnd - index == 1 )
            {
                if ( keptCount != index )
                    outListBody[keptCount] = std::move( outListBody[index] );
                ++keptCount;
            }
            else
            {
                SW_LOG_WARNING_ID( "GameMode.DerivedBodyKeyShared", "GameMode '%#': %# spawned bodies share the order key %# - their state is not carried (give each body its own key)",
                                   getTypeName().c_str(), static_cast<uint32>( sharedEnd - index ), outListBody[index]._orderKey );
            }
            index = sharedEnd;
        }
        outListBody.resize( keptCount );
    }

    bool GameModeComponent::hasRestoredDerivedState( uint64 orderKey ) const
    {
        return VectorUtil::findBy<&DerivedBodyState::_orderKey>( _listRestoredBody, orderKey ) != nullptr;
    }

    void GameModeComponent::applyRestoredDerivedState( GameObject& object, uint64 orderKey )
    {
        for ( size_t index = 0; index < _listRestoredBody.size(); ++index )
        {
            if ( _listRestoredBody[index]._orderKey != orderKey )
                continue;
            // 디렉터가 몸을 꾸미기(`launch` · 프리셋) 전, 시작(onBeginPlay) 전이다 — 씬 섹션 오브젝트가 상태를 받는 때와 같다.
            ComponentStateCodec::restoreObject( object, _listRestoredBody[index]._bytes );
            if ( index + 1 != _listRestoredBody.size() )
                _listRestoredBody[index] = std::move( _listRestoredBody.back() );
            _listRestoredBody.pop_back();
            return;
        }
    }

    bool GameModeComponent::readStateOrRevert( Archive& archive )
    {
        Archive previous;
        writeState( previous );
        if ( StateIO::readInPlace( *this, archive ) )
            return true;
        previous.setReadModeAndResetPosition( true );
        if ( StateIO::readInPlace( *this, previous ) == false )
            SW_LOG_ERROR_ID( "GameMode.StateNotReverted", "GameMode '%#': a refused state was read halfway and the state before it cannot be read back", getTypeName().c_str() );
        return false;
    }

    void GameModeComponent::restoreState( vector<uint8>&& bytes )
    {
        _pendingStateBytes = std::move( bytes );
        if ( _bStarted == SW_TRUE )
            applyPendingState();
    }

    void GameModeComponent::despawnViews()
    {
        GameObjectManager* pManager = getObjectManager();
        if ( pManager != nullptr )
        {
            for ( GameObjectHandle& handle : _listSpawned )
            {
                destroySpawned( *pManager, handle );
            }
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

    bool GameModeComponent::isAutoPlayOn() const
    {
        if ( _bAutoPlay )
            return true;
        // 개발 스위치는 개발 구성에만 있다(Dev/ 의 서브시스템이 칸을 채운다) — 배포본은 칸이 비어 씬 데이터만 본다.
        const IGameAutoplayQuery* pDevSwitch = game::findSubsystem<IGameAutoplayQuery>();
        return pDevSwitch != nullptr && pDevSwitch->isGameAutoplayOn();
    }

    void GameModeComponent::applyPendingState()
    {
        Archive    archive( _pendingStateBytes.data(), _pendingStateBytes.size() );
        const bool bRestored = readStateOrRevert( archive );
        _pendingStateBytes.clear();
        // 새 판을 열며 쌓은 소리(첫 짓기 · 웨이브)는 복원한 판의 것이 아니다.
        _soundQueue.clear();
        GameModeComponentInternal::notifyKeepingState( *this, bRestored, [this, bRestored]()
        { onStateRestored( bRestored ); } );
        // 지금 상태대로 다시 세운다. 틱 밖(상태 복원 · 시작)이면 그 자리에서 세워, 리플레이 키 복원이 세운 바디를 (디렉터, 상태의 열쇠)로 짝짓는다(`GameObjectManager::recordDerivedSpawn`).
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
        const GameObjectManager* pManager = getOwner() != nullptr ? getOwner()->getManager() : nullptr; // 틱(규칙)에서도 부른다 — 명령 버퍼만 쓴다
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
        GameObjectManager* pManager = getObjectManager();
        if ( pManager == nullptr || _bStarted == SW_FALSE )
            return;
        const bool bRespawnViews = _bViewsSpawned == SW_FALSE;
        _bViewsSpawned           = SW_TRUE;
        onFlush( *pManager, bRespawnViews );
        if ( bRespawnViews )
            _listRestoredBody.clear(); // 다시 세우지 않은 몸의 상태다 — 다음에 세우는 몸은 새 판의 몸이다
        _soundQueue.playAll();
        compactSpawned( *pManager );
    }

    GameObject* GameModeComponent::spawnPrefab( GameObjectManager& manager, string_view prefabPath, uint64 orderKey, const utf8* pName )
    {
        AssetManager* pAssetManager = game::findSubsystem<AssetManager>();
        if ( pAssetManager == nullptr || prefabPath.empty() )
            return nullptr;
        GameObject* pObject = pAssetManager->getAssetCache<PrefabCache>().spawn( &manager, prefabPath, SpawnLifetime::Derived, pName );
        if ( pObject != nullptr )
            trackSpawned( *pObject, orderKey );
        return pObject;
    }

    GameObject* GameModeComponent::spawnPrefab( GameObjectManager& manager, string_view prefabPath, uint64 orderKey, const utf8* pName, const PrefabPoolPolicy& pool )
    {
        if ( pool._maxIdleCount == 0 )
            return spawnPrefab( manager, prefabPath, orderKey, pName );
        PrefabPool* pPool = nullptr;
        for ( PrefabPool& existing : _listPool )
        {
            if ( string_view( existing.getPrefabPath() ) == prefabPath )
                pPool = &existing;
        }
        if ( pPool == nullptr )
            pPool = &_listPool.emplace_back( string( prefabPath ), pool._maxIdleCount, SpawnLifetime::Derived );
        GameObject* const pObject = pPool->acquire( manager, pName );
        if ( pObject != nullptr )
        {
            manager.recordDerivedSpawn( *pObject, *this, orderKey ); // 쉬던 인스턴스도 꺼낼 때마다 새 열쇠를 받는다(쉬는 동안은 꺼져 있어 차례에 들지 않는다)
            applyRestoredDerivedState( *pObject, orderKey );
        }
        return pObject;
    }

    void GameModeComponent::releaseSpawned( GameObjectManager& manager, string_view prefabPath, GameObjectHandle& inoutHandle )
    {
        for ( PrefabPool& pool : _listPool )
        {
            if ( string_view( pool.getPrefabPath() ) != prefabPath )
                continue;
            pool.release( manager, inoutHandle );
            inoutHandle = GameObjectHandle{};
            return;
        }
        destroySpawned( manager, inoutHandle ); // 풀 정책 0 — 매번 스폰한 것이다
    }

    void GameModeComponent::trackSpawned( GameObject& object, uint64 orderKey )
    {
        GameObjectManager* const pManager = object.getMutableManager();
        if ( pManager != nullptr )
            pManager->recordDerivedSpawn( object, *this, orderKey );
        _listSpawned.push_back( object.getHandle() );
        applyRestoredDerivedState( object, orderKey );
    }

    void GameModeComponent::destroySpawned( GameObjectManager& manager, GameObjectHandle& inoutHandle )
    {
        GameObject* pObject = manager.resolveGameObject( inoutHandle );
        if ( pObject != nullptr )
            manager.destroyGameObject( pObject );
        inoutHandle = GameObjectHandle{};
    }

    void GameModeComponent::destroySpawned( GameObjectManager& manager, vector<GameObjectHandle>& inoutListHandle )
    {
        for ( GameObjectHandle& handle : inoutListHandle )
        {
            destroySpawned( manager, handle );
        }
        inoutListHandle.clear();
    }

    const GameObject* GameModeComponent::findGameObject( GameObjectHandle handle ) const
    {
        const GameObjectManager* pManager = getObjectManager();
        return pManager != nullptr ? pManager->resolveGameObject( handle ) : nullptr;
    }

    GameObject* GameModeComponent::findGameObject( GameObjectHandle handle )
    {
        GameObjectManager* pManager = getObjectManager();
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

    void GameModeComponent::reportMissingCatalog( string_view kind )
    {
        SW_LOG_ERROR_ID( "GameMode.BoundCatalogMissing",
                         "GameMode: catalog '%#' is not bound in the game scope - the minigame (features, catalogs) or gamesettings gameFeatures must load it; the game cannot start", kind );
    }

    void GameModeComponent::compactSpawned( const GameObjectManager& manager )
    {
        if ( _listSpawned.size() < _compactThreshold )
            return;
        // 지운 것(파괴 대기 포함)은 풀리지 않는다 — 스스로 사라지는 투사체 · 갈아 세운 건물의 핸들이 쌓이지 않게 덜어 낸다.
        size_t keptCount = 0;
        for ( const GameObjectHandle& handle : _listSpawned )
        {
            if ( manager.resolveGameObject( handle ) != nullptr )
                _listSpawned.data()[keptCount++] = handle;
        }
        _listSpawned.resize( keptCount );
        _compactThreshold = MathUtil::max( GameModeComponentInternal::kMinCompactThreshold, static_cast<uint32>( keptCount * 2 ) );
    }

    const GameObjectManager* GameModeComponent::getObjectManager() const
    {
        const GameObject* pOwner = getOwner();
        return pOwner != nullptr ? pOwner->getManager() : nullptr;
    }

    bool GameModeComponent::answerCameraFocus( const float3& absoluteFocus, GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        outFocusObject                          = GameObjectHandle{};
        const GameObjectManager* const pManager = getObjectManager();
        if ( isStarted() == false || pManager == nullptr )
            return false;
        outFocusPosition = pManager->getWorldOrigin().toLocal( absoluteFocus );
        return true;
    }

    GameObjectManager* GameModeComponent::getObjectManager()
    {
        GameObject* pOwner = getOwner();
        return pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
    }
} // namespace sw
