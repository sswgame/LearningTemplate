#include "pch.h"

#include "Engine/Animation/Component/SpriteAnimatorComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Notify/IAnimationNotifyListener.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Sprite/SpriteClipAsset.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Visual/2D/SpriteComponent.h"

namespace sw
{
    // 컴포넌트는 오브젝트마다 만들어진다. 필드 크기 합(베이스 + 필드 + 비트필드 한 바이트)을 정렬로 올린 값을 넘으면 필드 사이에 구멍이 생긴 것이다.
    static_assert( sizeof( SpriteAnimatorComponent ) <=
                       ( sizeof( SceneComponent ) + sizeof( string ) * 2 + sizeof( AssetRef<AnimationGraphAsset> ) + sizeof( AnimationGraphAsset ) + sizeof( vector<string> ) + sizeof( float32 ) +
                         sizeof( SpriteAnimatorClipSource ) + sizeof( SpriteClipPlayable ) + sizeof( AnimationGraphPlayer ) + sizeof( vector<AnimationFiredNotify> ) +
                         sizeof( IAnimationNotifyListener* ) + sizeof( SpriteAnimatorLODClient ) + sizeof( Subscription ) + sizeof( int32 ) * 3 + sizeof( uint32 ) + sizeof( AnimationLODState ) +
                         sizeof( const SpriteClipAsset* ) + sizeof( AnimationSubsystem* ) + sizeof( uint8 ) + alignof( SpriteAnimatorComponent ) - 1 ) /
                           alignof( SpriteAnimatorComponent ) * alignof( SpriteAnimatorComponent ),
                   "SpriteAnimatorComponent has padding between fields (or a field was added without adding its size here)" );

    SpriteAnimatorClipSource::SpriteAnimatorClipSource( SpriteAnimatorComponent& owner )
        : _owner{ owner }
    {
    }

    const IAnimationPlayable* SpriteAnimatorClipSource::findPlayable( const hashed_string& name ) const
    {
        // 상태 기계가 넘어간 상태의 구간으로 하나뿐인 재생할 것을 맞춘다 — 스프라이트는 두 구간을 섞지 않는다(크로스페이드 0).
        (void)_owner.configurePlayable( string( name.c_str() ) );
        return &_owner._playable;
    }

    SpriteAnimatorLODClient::SpriteAnimatorLODClient( SpriteAnimatorComponent& owner )
        : _owner{ owner }
    {
    }

    bool SpriteAnimatorLODClient::findAnimationLODBounds( float3& outCenter, float32& outRadius ) const
    {
        const SpriteComponent* pSprite = _owner.findSprite();
        return pSprite != nullptr && pSprite->getWorldBounds( outCenter, outRadius );
    }

    bool SpriteAnimatorLODClient::isRendered() const
    {
        // 스프라이트가 없으면 경계도 없어 늘 보이는 쪽으로 판정한다(`findAnimationLODBounds`) — 그와 같은 답이다.
        const SpriteComponent* pSprite = _owner.findSprite();
        return pSprite == nullptr || pSprite->isVisible();
    }

    void SpriteAnimatorLODClient::applyAnimationLOD( const AnimationLODState& state )
    {
        _owner._lodState = state;
    }

    const Component* SpriteAnimatorLODClient::findRewindTarget() const
    {
        return _owner._bPlaying == SW_TRUE ? &_owner : nullptr;
    }

    void SpriteAnimatorLODClient::collectDebugState( AnimationDebugState& inoutState ) const
    {
        inoutState._stateName   = _owner._graphPlayer.getCurrentStateName().empty() ? hashed_string( _owner._currentAnimation ) : _owner._graphPlayer.getCurrentStateName();
        inoutState._stateTime   = _owner._graphPlayer.getPlayer().getCurrentTime();
        inoutState._spriteFrame = _owner._currentFrame >= 0 ? optional<int32>{ _owner._currentFrame } : nullopt;
    }

    void SpriteAnimatorLODClient::applyRewindState( const AnimationDebugState& state )
    {
        if ( state._spriteFrame.has_value() == false )
            return;
        _owner._currentFrame = MathUtil::clamp( *state._spriteFrame, 0, MathUtil::max( _owner._totalFrames - 1, 0 ) );
        _owner.updateSpriteFrame();
        _owner._bFrameStale = SW_TRUE; // 되감기가 끝나면 지금 프레임으로 다시 맞춘다
    }

    SpriteAnimatorComponent::SpriteAnimatorComponent()
        : _graph{}
        , _clipSource{ *this }
        , _playable{}
        , _graphPlayer{}
        , _listFiredNotify{}
        , _pNotifyListener{ nullptr }
        , _lodClient{ *this }
        , _pRangeClip{ nullptr }
        , _pAnimationSystem{ nullptr }
        , _firstClipFrame{ 0 }
        , _updatePhase{ 0 }
        , _lodState{}
        , _bPlaying{ SW_FALSE }
        , _bPaused{ SW_FALSE }
        , _bGraphLoaded{ SW_FALSE }
        , _bRootWarned{ SW_FALSE }
        , _bRangeChanged{ SW_FALSE }
        , _bFrameStale{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( true );
        _graphPlayer.setPlayableSource( &_clipSource );
        _graphPlayer.setDefaultBlendSeconds( Duration::zero() );
    }

    void SpriteAnimatorComponent::onBeginPlay()
    {
        Component::onBeginPlay();

        if ( _loopMode == LoopMode::PingPong )
        {
            SW_LOG_ERROR_ID( "SpriteAnimator.PingPongUnsupported", "SpriteAnimator cannot ping-pong; use Once or Loop - nothing plays" );
            return;
        }
        tryLoadAnimationGraph();

        // 그래프가 없으면 클립의 이름 붙은 구간이 애니메이션 목록이다. 구간 이름이 없는 클립은 프레임 전체가 애니메이션 하나다.
        const SpriteClipAsset* pClip = findClip();
        if ( _listAnimation.empty() && pClip != nullptr )
        {
            for ( const SpriteClipAnimation& animation : pClip->_listAnimation )
            {
                _listAnimation.push_back( animation._name );
            }
        }

        if ( _listAnimation.empty() == false )
        {
            const string startAnimation = findStartAnimation();
            if ( startAnimation.empty() == false )
                play( startAnimation, _loopMode );
        }
        else if ( pClip != nullptr && pClip->getFrameCount() > 0 )
        {
            play( string{}, _loopMode );
        }
    }

    void SpriteAnimatorComponent::onEndPlay()
    {
        stop();
        Component::onEndPlay();
    }

    void SpriteAnimatorComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _pAnimationSystem = &manager.getSubsystem<AnimationSubsystem>();
        _lodRegistration  = _pAnimationSystem->registerLODClient( &_lodClient );
        _updatePhase      = _pAnimationSystem->takeUpdatePhase();
    }

    void SpriteAnimatorComponent::onUnregister( GameObjectManager& manager )
    {
        _lodRegistration.reset();
        _pAnimationSystem = nullptr;
        Component::onUnregister( manager );
    }

    void SpriteAnimatorComponent::onTick( TickContext& context )
    {
        if ( _bPlaying == SW_FALSE || _bPaused == SW_TRUE )
            return;
        // 관찰자가 평가를 대신하는 동안(되감기)에는 흐르지 않는다 — 애니메이션 시스템 쪽이 기록된 프레임을 건다.
        if ( _pAnimationSystem != nullptr && _pAnimationSystem->isEvaluationReplaced() )
            return;

        // 스프라이트의 클립이 바뀌었으면(늦게 붙었다 · 경로를 고쳤다) 구간을 다시 잡는다. 반복 여부는 재생을 시작할 때 정한 그대로다.
        if ( findClip() != _pRangeClip )
            (void)configurePlayable( _currentAnimation );

        // 시간 · 반복 · 끝 · "끝나면 다음" 은 상태 기계가 한다(스켈레탈 애니메이터와 같은 `AnimationGraphPlayer`).
        _listFiredNotify.clear();
        _graphPlayer.update( context.getDeltaTime().count(), nullptr, _pNotifyListener != nullptr ? &_listFiredNotify : nullptr );
        syncStateFromPlayer();
        if ( _pNotifyListener != nullptr )
        {
            // 워커다 — 받는 쪽(알림 디스패치)이 베껴 두고 틱 뒤 게임 스레드에서 처리한다.
            const IAnimationPlayable* const arrActive[1] = { &_playable };
            AnimationNotifyFrame            frame{};
            frame._listFired          = vector_reference<const AnimationFiredNotify>{ _listFiredNotify.data(), _listFiredNotify.size() };
            frame._listActivePlayable = vector_reference<const IAnimationPlayable* const>{ arrActive, 1 };
            frame._deltaSeconds       = context.getDeltaTime().count();
            frame._bFromTick          = SW_TRUE;
            frame._bRestarted         = _bRangeChanged;
            _bRangeChanged            = SW_FALSE;
            _pNotifyListener->onAnimationNotifiesFired( frame );
        }

        const AnimationPlayer& player        = _graphPlayer.getPlayer();
        const int32            previousFrame = _currentFrame;
        _currentFrame                        = _playable.findFrameAtTime( player.getCurrentTime() );
        if ( player.hasFinished() )
        {
            // 반복하지 않는 구간이 끝났고 그래프에 다음이 없다 — 마지막 프레임에서 멈춘다.
            _currentFrame = _totalFrames - 1;
            _bPlaying     = SW_FALSE;
        }

        // LOD: 안 보이거나 주기 밖이면 스프라이트에 넘기지 않는다(시간 · 상태는 위에서 흘렀다). 보이게 되면 그 틱에 맞춘다.
        const uint64 frameIndex = ( _pAnimationSystem != nullptr ) ? _pAnimationSystem->getUpdateFrame() : 0u;
        const bool   bOnRate    = AnimationLODState::isOnUpdateFrame( frameIndex, _updatePhase, MathUtil::max( _lodState._updateRateDivisor, 1u ) );
        if ( _lodState._bVisible == SW_FALSE || bOnRate == false )
        {
            if ( _currentFrame != previousFrame )
                _bFrameStale = SW_TRUE;
            return;
        }
        if ( _currentFrame != previousFrame || _bFrameStale == SW_TRUE )
            updateSpriteFrame();
        _bFrameStale = SW_FALSE;
        // 키는 프레임 사이에서도 보간된다 — 프레임이 그대로여도 매 틱 다시 읽는다.
        applyTransformKeys();
    }

    void SpriteAnimatorComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        static const hashed_string s_graphPathName( "_animationGraphPath" );
        if ( propertyName != s_graphPathName )
            return;

        const float32 resumeTime  = _graphPlayer.getPlayer().getCurrentTime();
        const int32   resumeFrame = _currentFrame;
        tryLoadAnimationGraph();
        if ( _bPlaying == SW_FALSE || _bGraphLoaded == SW_FALSE )
            return;
        // 지금 애니메이션이 새 그래프에도 있으면 그대로 잇는다. 없으면 그 이름은 이제 "끝나면 다음" 을 찾지 못한다 — 시작 애니메이션으로.
        if ( _graph.findNodeByName( _currentAnimation ) == nullptr )
        {
            const string startAnimation = findStartAnimation();
            if ( startAnimation.empty() == false )
                play( startAnimation, _loopMode );
            return;
        }
        // 그래프를 바꾸면 상태 기계가 멈춘다 — 같은 애니메이션을 같은 시각에서 다시 잇는다.
        play( _currentAnimation, _loopMode );
        _graphPlayer.getPlayer().setCurrentTime( resumeTime );
        _currentFrame = MathUtil::clamp( resumeFrame, 0, _totalFrames - 1 );
        updateSpriteFrame();
    }

    void SpriteAnimatorComponent::play( const string& animationName )
    {
        if ( _frameRate <= 0.0f )
            _frameRate = 12.0f;
        _currentAnimation = animationName;
        _bPlaying         = SW_TRUE;
        _bPaused          = SW_FALSE;
        _currentFrame     = 0;
        _bRootWarned      = SW_FALSE;
        _loopMode         = configurePlayable( animationName );
        // 구간은 방금 맞췄다 — 상태 기계에는 그 재생할 것을 바로 준다(이름이 그래프 노드면 그 노드의 "끝나면 다음" 을 따른다).
        _graphPlayer.playPlayable( hashed_string( animationName ), &_playable, _loopMode );
        updateSpriteFrame();
        applyTransformKeys();
    }

    void SpriteAnimatorComponent::play( const string& animationName, LoopMode loopMode )
    {
        play( animationName );
        (void)setLoopMode( loopMode );
    }

    void SpriteAnimatorComponent::stop()
    {
        _bPlaying     = SW_FALSE;
        _bPaused      = SW_FALSE;
        _currentFrame = 0;
        _graphPlayer.getPlayer().setCurrentTime( 0.0f );
    }

    void SpriteAnimatorComponent::pause()
    {
        _bPaused = SW_TRUE;
    }

    void SpriteAnimatorComponent::resume()
    {
        _bPaused = SW_FALSE;
    }

    void SpriteAnimatorComponent::setFrame( int32 frame )
    {
        _currentFrame = MathUtil::clamp( frame, 0, MathUtil::max( _totalFrames - 1, 0 ) );
        _graphPlayer.getPlayer().setCurrentTime( _playable.computeFrameStart( _currentFrame ) );
        updateSpriteFrame();
        applyTransformKeys();
    }

    string SpriteAnimatorComponent::getCurrentAnimation() const
    {
        return _currentAnimation;
    }

    void SpriteAnimatorComponent::setCurrentAnimation( const string& animation )
    {
        _currentAnimation = animation;
    }

    LoopMode SpriteAnimatorComponent::getLoopMode() const
    {
        return _loopMode;
    }

    bool SpriteAnimatorComponent::setLoopMode( LoopMode loopMode )
    {
        if ( _graphPlayer.getPlayer().setCurrentLoopMode( loopMode ) == false )
            return false; // `PingPong` 은 플레이어가 오류를 남기고 거절했다
        _loopMode = loopMode;
        return true;
    }

    float32 SpriteAnimatorComponent::getFrameRate() const
    {
        return _frameRate;
    }

    void SpriteAnimatorComponent::setFrameRate( float32 rate )
    {
        _frameRate = rate;
        // 시간이 없는 프레임의 길이가 바뀐다 — 구간 길이를 다시 센다.
        if ( _playable.configure( _playable.getClip(), _playable.getFirstFrame(), _playable.getFrameCount(), _playable.getDefaultLoopMode(), getFallbackFrameSeconds() ) == false )
            SW_LOG_ERROR_ID( "SpriteAnimator.SpriteAnimatorFrameRateGives", "SpriteAnimator: the frame rate %# gives no valid frame length - the playable keeps its previous range", rate );
    }

    int32 SpriteAnimatorComponent::getTotalFrames() const
    {
        return _totalFrames;
    }

    int32 SpriteAnimatorComponent::getCurrentFrame() const
    {
        return _currentFrame;
    }

    bool SpriteAnimatorComponent::isPlaying() const
    {
        return _bPlaying == SW_TRUE;
    }

    bool SpriteAnimatorComponent::isPaused() const
    {
        return _bPaused == SW_TRUE;
    }

    void SpriteAnimatorComponent::tryLoadAnimationGraph()
    {
        _bGraphLoaded = SW_FALSE;
        _graphPlayer.setGraph( nullptr );
        _graph = AnimationGraphAsset{};
        if ( _animationGraphPath.empty() )
            return;
        if ( _graph.loadFromAsset( AssetID{ _animationGraphPath } ) == false )
            return;
        _bGraphLoaded = SW_TRUE;
        _graphPlayer.setGraph( &_graph );
        _graph.collectNodeNames( _listAnimation );
    }

    string SpriteAnimatorComponent::findStartAnimation() const
    {
        // 시작은 한 곳에서만 온다: 그래프가 있으면 그 entry, 없으면 _startAnimation. 둘 다 적으면 어느 쪽인지 XML 만 보고 알 수 없어 오류다.
        if ( _bGraphLoaded == SW_TRUE )
        {
            if ( _startAnimation.empty() == false )
            {
                SW_LOG_ERROR_ID( "SpriteAnimator.StartAnimationWithGraph",
                                 "SpriteAnimator _startAnimation '%#' is set but the animation graph '%#' starts at its entry node - nothing plays (clear _startAnimation, or the graph)",
                                 _startAnimation.c_str(), _animationGraphPath.c_str() );
                return string{};
            }
            const AnimationGraphNode* pEntry = _graph.findEntryNode();
            if ( pEntry != nullptr )
                return pEntry->_name;
            SW_LOG_ERROR_ID( "SpriteAnimator.GraphHasNoEntry", "SpriteAnimator animation graph '%#' has no nodes - nothing plays", _animationGraphPath.c_str() );
            return string{};
        }
        if ( _startAnimation.empty() == false && VectorUtil::contains( _listAnimation, _startAnimation ) )
            return _startAnimation;
        SW_LOG_ERROR_ID( "SpriteAnimator.StartAnimationUnknown", "SpriteAnimator _startAnimation '%#' is empty or not one of its animations - nothing plays (set it, or give the animator a graph)",
                         _startAnimation.c_str() );
        return string{};
    }

    void SpriteAnimatorComponent::syncStateFromPlayer()
    {
        const hashed_string& state = _graphPlayer.getCurrentStateName();
        if ( state.empty() || StringUtil::equals( state.view(), _currentAnimation ) ) // 스프라이트마다 틱마다 지난다(워커) — 글을 intern 하지 않고 철자를 맞댄다
            return;
        // "끝나면 다음" 으로 넘어갔다 — 이름 · 반복(다음 상태는 반복하지 않는다)과 구간은 상태 기계가 풀어 둔 것을 따른다.
        _currentAnimation = state.c_str();
        _loopMode         = _graphPlayer.getPlayer().getCurrentLoopMode();
        _bRootWarned      = SW_FALSE;
        _currentFrame     = constant::invalid_index::kInt32; // 새 구간의 첫 프레임을 스프라이트에 넘기게 한다
    }

    SpriteComponent* SpriteAnimatorComponent::findSprite() const
    {
        GameObject* pGameObject = getOwner();
        return ( pGameObject != nullptr ) ? pGameObject->getComponent<SpriteComponent>() : nullptr;
    }

    const SpriteClipAsset* SpriteAnimatorComponent::findClip() const
    {
        const SpriteComponent* pSprite = findSprite();
        return ( pSprite != nullptr ) ? pSprite->getClip() : nullptr;
    }

    float32 SpriteAnimatorComponent::getFallbackFrameSeconds() const
    {
        return 1.0f / MathUtil::max( _frameRate, 1.0f );
    }

    LoopMode SpriteAnimatorComponent::configurePlayable( const string& animationName )
    {
        const SpriteClipAsset* pClip = findClip();
        _pRangeClip                  = pClip;
        _firstClipFrame              = 0;
        _totalFrames                 = 1;
        LoopMode            loopMode = LoopMode::Loop;
        SpriteClipAnimation range{};
        if ( pClip != nullptr )
        {
            if ( pClip->findFrameRange( animationName, range ) )
            {
                _firstClipFrame = range._firstFrame;
                _totalFrames    = MathUtil::max( range._frameCount, 1 );
                loopMode        = range._loopMode;
            }
            else
            {
                SW_LOG_WARNING_ID( "SpriteAnimator.SpriteClipNoAnimation", "Sprite clip has no animation '%#' - showing frame 0", animationName );
            }
        }
        if ( _playable.configure( pClip, _firstClipFrame, _totalFrames, loopMode, getFallbackFrameSeconds() ) == false )
            SW_LOG_ERROR_ID( "SpriteAnimator.SpriteAnimatorClipRangeCould", "SpriteAnimator: the clip range could not be configured - the playable keeps its previous range" );
        _currentFrame  = MathUtil::clamp( _currentFrame, 0, _totalFrames - 1 );
        _bRangeChanged = SW_TRUE;
        return loopMode;
    }

    void SpriteAnimatorComponent::updateSpriteFrame()
    {
        SpriteComponent* pSprite = findSprite();
        if ( pSprite == nullptr )
            return;
        pSprite->setClipFrame( _firstClipFrame + MathUtil::max( _currentFrame, 0 ) );
    }

    float32 SpriteAnimatorComponent::computeClipTime() const
    {
        return _playable.computeClipTime( _graphPlayer.getPlayer().getCurrentTime() );
    }

    void SpriteAnimatorComponent::applyTransformKeys()
    {
        const SpriteClipAsset* pClip = findClip();
        if ( pClip == nullptr || pClip->hasTransformKeys() == false )
            return;
        SpriteComponent* pSprite = findSprite();
        if ( pSprite == nullptr )
            return;

        const GameObject* pOwner        = getOwner();
        const bool        bSpriteIsRoot = ( pOwner != nullptr ) && ( pOwner->getPrimarySceneComponent() == pSprite );
        if ( bSpriteIsRoot )
        {
            if ( _bRootWarned == SW_FALSE )
            {
                _bRootWarned = SW_TRUE;
                SW_LOG_WARNING_ID( "Animation.SpriteClipKeysOnRootSprite", "'%#': the sprite clip has transform keys but the sprite is the object's root - keys are not applied; attach the sprite under a root",
                                   pOwner->getName().c_str() );
            }
            return;
        }

        SpriteClipKey key{};
        if ( pClip->sampleTransformKey( computeClipTime(), key ) == false )
            return;
        const float3 localPosition = pSprite->getLocalPosition();
        float3       localRotation = pSprite->getLocalRotation();
        localRotation._z           = key._angle.radians();
        pSprite->setLocalPosition( float3{ key._position._x, key._position._y, localPosition._z } );
        pSprite->setLocalRotation( localRotation );
    }
} // namespace sw
