#include "pch.h"

#include "Engine/Animation/Notify/AnimationNotifyComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/LogOnce.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Component/SpriteAnimatorComponent.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/Gameplay/Behavior/Interface/IGameplayContextSource.h"
#include "Engine/World/Character/Socket/SocketSetComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

namespace sw
{
    AnimationNotifyComponent::ListenerAdapter::ListenerAdapter( AnimationNotifyComponent& owner )
        : _owner{ owner }
    {
    }

    void AnimationNotifyComponent::ListenerAdapter::onAnimationNotifiesFired( const AnimationNotifyFrame& frame )
    {
        if ( frame._bFromTick == SW_TRUE )
            _owner.deferFrame( frame );
        else
            _owner.processFrame( frame );
    }

    bool AnimationNotifyComponent::ListenerAdapter::hasNotify( const hashed_string& notify ) const
    {
        return _owner.findEntry( notify ) != nullptr;
    }

    bool AnimationNotifyComponent::ListenerAdapter::processExternalNotify( const AnimationFiredNotify& fired )
    {
        return _owner.processExternalNotify( fired );
    }

    AnimationNotifyComponent::AnimationNotifyComponent( GameObject& owner )
        : Component{ owner }
        , _binding{ *this }
        , _table{}
        , _listActiveState{}
        , _listAction{}
        , _listPendingFired{}
        , _listPendingActive{}
        , _listFootContact{}
        , _pFootContactTable{ nullptr }
        , _animator{}
        , _teleport{}
        , _pendingDeltaSeconds{ 0.0f }
        , _conditionRollCount{ 0 }
        , _tableReload{}
        , _boneRequirement{}
        , _bPendingFrame{ SW_FALSE }
        , _bPendingRestarted{ SW_FALSE }
    {
        // 애니메이터가 호출한다. 자기 틱은 없다.
        setCanEverTick( false );
    }

    AnimationNotifyComponent::~AnimationNotifyComponent()
    {
        unlinkFromAnimator();
    }

    void AnimationNotifyComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        loadNotifyTable();
        linkToAnimator();
    }

    SpawnStateReset AnimationNotifyComponent::resetToSpawnState()
    {
        closeAllStates();
        _listPendingFired.clear();
        _listFootContact.clear(); // 다음 처리에서 표 크기로 다시 만든다(`processFootContacts`)
        return SpawnStateReset::Reset;
    }

    void AnimationNotifyComponent::onWorldOriginShifted( const float3& delta )
    {
        for ( ActiveState& state : _listActiveState )
        {
            for ( float3& point : state._data._listPreviousPoint )
            {
                point += delta;
            }
        }
    }

    void AnimationNotifyComponent::onEndPlay()
    {
        closeAllStates();
        unlinkFromAnimator();
        Component::onEndPlay();
    }

    void AnimationNotifyComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( AnimationNotifyComponent, _notifyTablePath ) )
            loadNotifyTable();
    }

    void AnimationNotifyComponent::setNotifyTablePath( string_view path )
    {
        _notifyTablePath = path;
        loadNotifyTable();
    }

    void AnimationNotifyComponent::registerFootBones()
    {
        _boneRequirement.reset();
        SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pUnit == nullptr || _table == nullptr )
            return;
        vector<hashed_string> listBone;
        for ( const AnimationFootContactDef& def : _table->getFootContacts() )
        {
            listBone.push_back( def._bone ); // 소켓 이름이면 스켈레톤에 없어 건너뛴다 — 그 소켓의 부모 본은 소켓 세트가 지킨다
        }
        _boneRequirement = pUnit->requireBones( std::move( listBone ) );
    }

    void AnimationNotifyComponent::validateBonesForHitDetection() const
    {
        const SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pUnit == nullptr || _table == nullptr )
            return;
        for ( const AnimationNotifyDef& entry : _table->getEntries() )
        {
            const IAnimationNotifyHandler* const pHandler = entry.findHandler();
            if ( pHandler != nullptr && pHandler->needsBonesWhenNotRendered() )
            {
                (void)pUnit->validateBonesWhenNotRendered( entry._handlerName.c_str() );
                return; // 한 번 알리면 된다 — 고칠 곳은 유닛의 값 하나다
            }
        }
    }

    void AnimationNotifyComponent::loadNotifyTable()
    {
        // 경로가 비면 코드가 넣은 표(`setNotifyTable`)를 그대로 둔다.
        _tableReload.markSeen();
        if ( _notifyTablePath.empty() )
            return;
        closeAllStates();
        _table = SharedAssetCache<AnimationNotifyCatalog>::load( _notifyTablePath );
        if ( _table == nullptr )
            SW_LOG_ERROR_ID( "AnimationNotify.NotifyTableCouldNot", "'%#': notify table '%#' could not be loaded", getOwnerName().c_str(), _notifyTablePath.c_str() );
        registerFootBones();
        validateBonesForHitDetection();
    }

    void AnimationNotifyComponent::linkToAnimator()
    {
        SkeletalAnimatorComponent* pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator != nullptr )
        {
            pAnimator->setNotifyListener( &_binding );
            _animator = pAnimator->getHandle();
            return;
        }
        SpriteAnimatorComponent* pSprite = getOwner().getComponent<SpriteAnimatorComponent>();
        if ( pSprite != nullptr )
        {
            pSprite->setNotifyListener( &_binding );
            _animator = pSprite->getHandle();
            return;
        }
        SW_LOG_WARNING_ID( "AnimationNotify.AnimationNotifyNoAnimator", "'%#': animation notify has no animator on its object", getOwnerName().c_str() );
    }

    void AnimationNotifyComponent::unlinkFromAnimator()
    {
        GameObjectManager* pManager          = findMutableManager();
        Component*         pTarget           = ( pManager != nullptr && _animator.isValid() ) ? pManager->resolveComponent( _animator ) : nullptr;
        _animator                            = ComponentHandle{};
        SkeletalAnimatorComponent* pSkeletal = TypeCastUtil::castTo<SkeletalAnimatorComponent>( pTarget );
        if ( pSkeletal != nullptr && pSkeletal->getNotifyListener() == &_binding )
            pSkeletal->setNotifyListener( nullptr );
        SpriteAnimatorComponent* pSprite = TypeCastUtil::castTo<SpriteAnimatorComponent>( pTarget );
        if ( pSprite != nullptr && pSprite->getNotifyListener() == &_binding )
            pSprite->setNotifyListener( nullptr );
    }

    const AnimationNotifyDef* AnimationNotifyComponent::findEntry( const hashed_string& notify ) const
    {
        return _table != nullptr ? _table->findEntry( notify ) : nullptr;
    }

    void AnimationNotifyComponent::deferFrame( const AnimationNotifyFrame& frame )
    {
        // 워커(스프라이트 틱)에서는 복사해 두고 틱 뒤 게임 스레드에서 처리한다. 같은 오브젝트의 틱은 한 워커가 돌므로 이 슬롯을 다른 워커가 만지지 않는다.
        _listPendingFired.assign( frame._listFired.begin(), frame._listFired.end() );
        _listPendingActive.assign( frame._listActivePlayable.begin(), frame._listActivePlayable.end() );
        _pendingDeltaSeconds              = frame._deltaSeconds;
        _bPendingRestarted                = ( _bPendingRestarted == SW_TRUE || frame._bRestarted == SW_TRUE ) ? SW_TRUE : SW_FALSE;
        const bool bScheduled             = _bPendingFrame == SW_TRUE;
        _bPendingFrame                    = SW_TRUE;
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || bScheduled )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( AnimationNotifyComponent& component )
        { component.processPendingFrame(); } );
    }

    void AnimationNotifyComponent::processPendingFrame()
    {
        if ( _bPendingFrame == SW_FALSE )
            return;
        _bPendingFrame = SW_FALSE;
        AnimationNotifyFrame frame{};
        frame._listFired          = vector_reference<const AnimationFiredNotify>{ _listPendingFired.data(), _listPendingFired.size() };
        frame._listActivePlayable = vector_reference<const IAnimationPlayable* const>{ _listPendingActive.data(), _listPendingActive.size() };
        frame._deltaSeconds       = _pendingDeltaSeconds;
        frame._bRestarted         = _bPendingRestarted;
        _bPendingRestarted        = SW_FALSE;
        processFrame( frame );
    }

    void AnimationNotifyComponent::callHandler( const AnimationNotifyDef& entry, const AnimationFiredNotify& fired, AnimationNotifyStateData* pState, AnimationNotifyPhase phase, bool bTick,
                                                float32 deltaSeconds )
    {
        GameObject&                          owner    = getOwner();
        const IAnimationNotifyHandler* const pHandler = entry.findHandler();
        if ( pHandler == nullptr )
            return;
        IAnimationNotifyHandler::Context context{ *this, owner, entry, fired, pState, deltaSeconds };
        if ( bTick )
        {
            pHandler->onNotifyTick( context );
            return;
        }
        switch ( phase )
        {
            case AnimationNotifyPhase::Instant:
            {
                if ( evaluateCondition( entry ) )
                    pHandler->onNotify( context );
                break;
            }
            case AnimationNotifyPhase::Begin:
            {
                pHandler->onNotifyBegin( context );
                break;
            }
            case AnimationNotifyPhase::End:
            {
                pHandler->onNotifyEnd( context );
                break;
            }
        }
    }

    bool AnimationNotifyComponent::evaluateCondition( const AnimationNotifyDef& entry )
    {
        if ( entry._when.isEmpty() )
            return true;
        const GameObject& owner = getOwner();
        GameplayContext   context;
        context.setSeed( RandomMix::mix32( static_cast<uint32>( owner.getObjectID() ) ^ RandomMix::mix32( ++_conditionRollCount ) ) );
        const IGameplayContextSource* const pSource = engine::EngineScopeUtil::findSubsystem<IGameplayContextSource>();
        if ( pSource != nullptr )
            pSource->fillSubjectContext( owner, context );
        return entry._when.evaluate( context );
    }

    optional<size_t> AnimationNotifyComponent::findActiveState( const AnimationFiredNotify& fired ) const
    {
        for ( size_t stateIndex = 0; stateIndex < _listActiveState.size(); ++stateIndex )
        {
            const ActiveState& state = _listActiveState[stateIndex];
            if ( state._pSource == fired._pSource && state._eventIndex == fired._eventIndex )
                return stateIndex;
        }
        return nullopt;
    }

    void AnimationNotifyComponent::endState( size_t stateIndex, const AnimationFiredNotify* pEndFired, float32 deltaSeconds )
    {
        // 처리기가 컴포넌트를 바꿀 수 있으므로 꺼내 놓고 부른다.
        ActiveState state = std::move( _listActiveState[stateIndex] );
        VectorUtil::removeAt( _listActiveState, stateIndex );
        AnimationFiredNotify fired = pEndFired != nullptr ? *pEndFired : state._fired;
        fired._phase               = AnimationNotifyPhase::End;
        callHandler( state._entry, fired, &state._data, AnimationNotifyPhase::End, false, deltaSeconds );
    }

    void AnimationNotifyComponent::closeAllStates()
    {
        while ( _listActiveState.empty() == false )
        {
            endState( _listActiveState.size() - 1, nullptr, 0.0f );
        }
    }

    bool AnimationNotifyComponent::processExternalNotify( const AnimationFiredNotify& fired )
    {
        SW_ASSERT( fired._phase == AnimationNotifyPhase::Instant );
        const AnimationNotifyDef* pEntry = findEntry( fired._name );
        if ( pEntry == nullptr || pEntry->findHandler() == nullptr )
            return false;
        callHandler( *pEntry, fired, nullptr, AnimationNotifyPhase::Instant, false, 0.0f );
        return true;
    }

    void AnimationNotifyComponent::processFrame( const AnimationNotifyFrame& frame )
    {
        _listAction.clear();
        // 테이블 파일을 고쳤으면 열린 구간을 이전 항목(복사해 둔 것)으로 닫고 새 테이블로 이어 간다.
        if ( _notifyTablePath.empty() == false && _tableReload.isStale() )
            loadNotifyTable();

        // 순간이동했으면 열린 칼 궤적의 지난 자리를 잊는다 — 지나가지 않은 길을 쓸어 사이의 모두를 맞히지 않는다.
        const SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot != nullptr && _teleport.consume( *pRoot ).has_value() )
        {
            for ( ActiveState& state : _listActiveState )
            {
                state._data._listPreviousPoint.clear();
            }
        }

        // 0) 재생할 것이 바뀌었다(스프라이트가 같은 객체를 다른 구간으로 재생한다). 이전 구간의 열린 알림은 모두 끊긴 것이다.
        if ( frame._bRestarted == SW_TRUE )
            closeAllStates();
        // 1) 클립이 재생에서 빠진 구간은 끊긴 것이다. 끝을 대신 낸다.
        for ( size_t stateIndex = _listActiveState.size(); stateIndex > 0; --stateIndex )
        {
            const ActiveState& state = _listActiveState[stateIndex - 1];
            if ( VectorUtil::contains( frame._listActivePlayable, state._pSource ) == false )
                endState( stateIndex - 1, nullptr, frame._deltaSeconds );
        }

        // 2) 지난 프레임부터 열린 구간의 틱이다. 이번 프레임의 움직임(칼 궤적)을 끝보다 먼저 측정한다.
        // NOLINTNEXTLINE(modernize-loop-convert): 처리기가 컴포넌트를 바꿀 수 있다(`endState`) — 구간 목록이 자라도 색인과 다시 읽는 크기는 유효하다
        for ( size_t stateIndex = 0; stateIndex < _listActiveState.size(); ++stateIndex )
        {
            ActiveState& state = _listActiveState[stateIndex];
            state._data._elapsed += frame._deltaSeconds;
            callHandler( state._entry, state._fired, &state._data, AnimationNotifyPhase::Begin, true, frame._deltaSeconds );
        }

        // 3) 이번 프레임의 알림을 시각 순서로.
        for ( const AnimationFiredNotify& fired : frame._listFired )
        {
            const AnimationNotifyDef* const      pEntry   = findEntry( fired._name );
            const IAnimationNotifyHandler* const pHandler = pEntry != nullptr ? pEntry->findHandler() : nullptr;
            if ( pHandler == nullptr )
                continue;
            // 발 닿음 감지가 내는 알림이면 클립의 같은 이름 알림은 처리하지 않는다(한 걸음에 소리가 두 번 나지 않게, 출처는 하나).
            if ( _table->isFootContactNotify( fired._name ) )
                continue;
            const bool bState = pHandler->supportsState();
            if ( fired._phase == AnimationNotifyPhase::End )
            {
                const optional<size_t> openIndex = findActiveState( fired );
                if ( openIndex.has_value() )
                    endState( *openIndex, &fired, frame._deltaSeconds );
                continue;
            }
            if ( bState == false || fired._phase == AnimationNotifyPhase::Instant )
            {
                // 길이 없는 알림이거나, 구간을 받지 않는 처리기에 온 구간 알림의 시작이다. 한 번 호출한다.
                callHandler( *pEntry, fired, nullptr, AnimationNotifyPhase::Instant, false, frame._deltaSeconds );
                continue;
            }
            // 같은 구간이 이미 열려 있으면(끝을 못 보고 다시 시작한 경우, 즉 시각이 점프한 경우) 먼저 닫는다.
            const optional<size_t> reopenedIndex = findActiveState( fired );
            if ( reopenedIndex.has_value() )
                endState( *reopenedIndex, nullptr, frame._deltaSeconds );
            // 조건은 시작에서 한 번 본다 — 거짓이면 구간을 열지 않아 틱 · 끝도 오지 않는다(끝 알림은 열린 것이 없어 버려진다).
            if ( evaluateCondition( *pEntry ) == false )
                continue;
            ActiveState state{};
            state._entry      = *pEntry;
            state._fired      = fired;
            state._pSource    = fired._pSource;
            state._eventIndex = fired._eventIndex;
            _listActiveState.push_back( std::move( state ) );
            ActiveState& opened = _listActiveState.back();
            callHandler( opened._entry, opened._fired, &opened._data, AnimationNotifyPhase::Begin, false, frame._deltaSeconds );
        }

        // 4) 발 닿음 — 클립 알림이 아니라 지금 포즈의 발 높이에서 낸다.
        processFootContacts( frame._deltaSeconds );
    }

    void AnimationNotifyComponent::processFootContacts( float32 deltaSeconds )
    {
        const bool bNoFootContact = _table == nullptr || _table->getFootContacts().empty() || is2D();
        if ( bNoFootContact )
            return;
        if ( getOwner().getComponent<SkeletalMeshComponent>()->hasDataSkeleton() == false )
            return; // 외형을 입기 전이다 — 발 본은 데이터 스켈레톤과 함께 온다(유닛이 있는 것은 위의 `is2D` 가 봤다)
        const vector<AnimationFootContactDef>& listDef = _table->getFootContacts();
        if ( _pFootContactTable != _table.get() || _listFootContact.size() != listDef.size() )
        {
            _listFootContact.assign( listDef.size(), AnimationFootContactTracker{} );
            _pFootContactTable = _table.get();
        }
        // 발 높이는 모델 공간(오브젝트 루트 기준)이다. 빈 이름은 계약상 오브젝트 루트 변환을 준다(그래서 false 를 버린다).
        float4x4 rootWorld;
        (void)tryGetSocketWorldTransform( hashed_string{}, rootWorld ); // 빈 이름은 오브젝트 루트 변환을 준다(위 설명)
        const float4x4 modelFromWorld = rootWorld.inverse();
        for ( size_t footIndex = 0; footIndex < listDef.size(); ++footIndex )
        {
            const AnimationFootContactDef& def     = listDef[footIndex];
            AnimationFootContactTracker&   tracker = _listFootContact[footIndex];
            float4x4                       boneWorld;
            if ( tryGetSocketWorldTransform( def._bone, boneWorld ) == false )
            {
                if ( tracker.isMissingBoneReported() == false )
                    SW_LOG_ERROR_ID( "AnimationNotify.FootContactBoneNot", "'%#': foot contact bone '%#' was not found", getOwnerName().c_str(), def._bone.c_str() );
                tracker.setMissingBoneReported();
                continue;
            }
            const float32 footHeight = float3::transform( boneWorld.getTranslation(), modelFromWorld )._y;
            if ( tracker.update( def, footHeight, deltaSeconds ) == false )
                continue;
            const AnimationNotifyDef* pEntry = findEntry( def._notify ); // 테이블이 읽을 때 이름을 맞췄다
            if ( pEntry == nullptr )
                continue;
            AnimationFiredNotify fired{};
            fired._name  = def._notify;
            fired._phase = AnimationNotifyPhase::Instant;
            callHandler( *pEntry, fired, nullptr, AnimationNotifyPhase::Instant, false, deltaSeconds );
        }
    }

    bool AnimationNotifyComponent::is2D() const
    {
        return getOwner().getComponent<SkeletalMeshComponent>() == nullptr;
    }

    bool AnimationNotifyComponent::tryGetSocketWorldTransform( const hashed_string& socketName, float4x4& outWorldTransform ) const
    {
        const GameObject& owner = getOwner();
        if ( SocketSetComponent::tryGetSocketWorldTransform( owner, socketName, outWorldTransform ) )
            return true;
        const SceneComponent* pRoot = owner.getPrimarySceneComponent();
        outWorldTransform           = pRoot != nullptr ? pRoot->getWorldMatrix() : float4x4::Identity;
        return false;
    }

    float3 AnimationNotifyComponent::findSocketWorldPosition( const hashed_string& socketName ) const
    {
        float4x4 world;
        if ( tryGetSocketWorldTransform( socketName, world ) == false )
            reportMissingSocket( socketName );
        return world.getTranslation();
    }

    void AnimationNotifyComponent::reportMissingSocket( const hashed_string& socketName ) const
    {
        if ( socketName.empty() )
            return;
        SW_LOG_ERROR_ONCE_FOR_ID( "AnimationNotify.SocketNotFound", socketName.view(), "'%#': notify table '%#' names socket '%#' that neither the object's socket set nor its skeleton has",
                                  getOwnerName().c_str(), _notifyTablePath.c_str(), socketName.c_str() );
    }
} // namespace sw
