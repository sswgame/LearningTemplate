#include "pch.h"

#include "Engine/Animation/Graph/AnimationGraphPlayer.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"

namespace sw
{
    AnimationGraphPlayer::AnimationGraphPlayer()
        : _player{}
        , _currentStateName{}
        , _pGraph{ nullptr }
        , _pSource{ nullptr }
        , _currentNodeID{ 0 }
        , _defaultBlend{ Duration::fromMilliseconds( 150 ) }
    {
    }

    void AnimationGraphPlayer::setGraph( const AnimationGraphAsset* pGraph )
    {
        stop();
        _pGraph = pGraph;
    }

    bool AnimationGraphPlayer::play( const hashed_string& stateName, LoopMode loopMode, Duration blendSeconds )
    {
        if ( _pGraph != nullptr )
        {
            // 이름이 비었으면 진입 노드, 그래프에 없는 이름이면 그래프 밖에서 그 이름을 바로 재생한다(전이 없음).
            const AnimationGraphNode* pNode = stateName.empty() ? _pGraph->findEntryNode() : _pGraph->findNodeByName( stateName.c_str() );
            if ( pNode != nullptr )
                return enterNode( *pNode, loopMode, AnimationBlendMode::Crossfade, blendSeconds );
        }
        _currentNodeID    = 0;
        _currentStateName = stateName;
        return startPlayable( stateName, loopMode, AnimationBlendMode::Crossfade, blendSeconds );
    }

    void AnimationGraphPlayer::playPlayable( const hashed_string& stateName, const IAnimationPlayable* pPlayable, LoopMode loopMode )
    {
        const AnimationGraphNode* pNode = ( _pGraph != nullptr && stateName.empty() == false ) ? _pGraph->findNodeByName( stateName.c_str() ) : nullptr;
        _currentNodeID                  = pNode != nullptr ? pNode->_id : 0;
        _currentStateName               = stateName;
        (void)_player.play( pPlayable, loopMode, stateName );
    }

    AnimationGraphPlayerState AnimationGraphPlayer::captureState() const
    {
        AnimationGraphPlayerState state;
        state._stateName = _currentStateName;
        state._player    = _player.captureState();
        return state;
    }

    bool AnimationGraphPlayer::restoreState( const AnimationGraphPlayerState& state )
    {
        if ( _pSource == nullptr || _player.restoreState( state._player, *_pSource ) == false )
            return false;
        const AnimationGraphNode* pNode = ( _pGraph != nullptr && state._stateName.empty() == false ) ? _pGraph->findNodeByName( state._stateName.c_str() ) : nullptr;
        _currentNodeID                  = pNode != nullptr ? pNode->_id : 0;
        _currentStateName               = state._stateName;
        return true;
    }

    void AnimationGraphPlayer::stop()
    {
        _player.stop();
        _currentNodeID    = 0;
        _currentStateName = hashed_string{};
    }

    void AnimationGraphPlayer::update( float32 deltaSeconds, AnimationParameterSet* pParameter, vector<AnimationFiredNotify>* pOutListFired )
    {
        const bool bCanEvaluateLinks = _pGraph != nullptr && _currentNodeID != 0 && pParameter != nullptr;
        if ( bCanEvaluateLinks )
        {
            for ( const AnimationStateTransition& link : _pGraph->_listLink )
            {
                if ( link._fromNode != _currentNodeID || link._condition == AnimationConditionType::None )
                    continue;
                if ( link.isConditionMet( pParameter->getValueByName( link._parameter ) ) == false )
                    continue;
                if ( link._condition == AnimationConditionType::Trigger )
                    pParameter->consumeTriggerByName( link._parameter );
                const AnimationGraphNode* pTarget = _pGraph->findNode( link._toNode );
                if ( pTarget != nullptr )
                    (void)enterNodeThroughTransition( *pTarget, link, nullopt );
                break;
            }
        }

        _player.update( deltaSeconds, pOutListFired );

        const bool bStateNotFinished = _pGraph == nullptr || _currentNodeID == 0 || _player.hasFinished() == false;
        if ( bStateNotFinished )
            return;
        // 재생할 것이 없는 상태는 길이가 0 이라 곧 "끝났다"가 된다. 그래도 다음으로 바로 넘어가지 않고 머문다(다음 advance 나 play 까지).
        if ( _player.getCurrentPlayable() == nullptr )
            return;
        const AnimationStateTransition* pFinish = _pGraph->findFinishTransition( _currentNodeID );
        const AnimationGraphNode*       pNext   = pFinish != nullptr ? _pGraph->findNode( pFinish->_toNode ) : nullptr;
        if ( pNext != nullptr )
            (void)enterNodeThroughTransition( *pNext, *pFinish, LoopMode::Once );
    }

    bool AnimationGraphPlayer::advance()
    {
        if ( _pGraph == nullptr )
            return false;
        if ( _currentNodeID == 0 )
            return play( hashed_string{}, LoopMode::Once, Duration::zero() );
        const AnimationStateTransition* pFinish = _pGraph->findFinishTransition( _currentNodeID );
        const AnimationGraphNode*       pNext   = pFinish != nullptr ? _pGraph->findNode( pFinish->_toNode ) : nullptr;
        if ( pNext == nullptr )
            return false;
        (void)enterNodeThroughTransition( *pNext, *pFinish, LoopMode::Once );
        return true;
    }

    bool AnimationGraphPlayer::enterNodeThroughTransition( const AnimationGraphNode& node, const AnimationStateTransition& link, const optional<LoopMode>& loopWhenUnspecified )
    {
        const optional<Duration> blendSeconds = link._blendMode == AnimationBlendMode::Inertialization ? optional<Duration>{ link._halfLife } : link._blend;
        return enterNode( node, loopWhenUnspecified, link._blendMode, blendSeconds );
    }

    bool AnimationGraphPlayer::enterNode( const AnimationGraphNode& node, const optional<LoopMode>& loopWhenUnspecified, AnimationBlendMode blendMode, const optional<Duration>& blendSeconds )
    {
        _currentNodeID          = node._id;
        _currentStateName       = hashed_string( node._name );
        optional<LoopMode> loop = node._loopMode.has_value() ? node._loopMode : loopWhenUnspecified;
        if ( loop.has_value() == false )
        {
            const IAnimationPlayable* pPlayable = ( _pSource != nullptr ) ? _pSource->findPlayable( _currentStateName ) : nullptr;
            loop                                = pPlayable != nullptr ? pPlayable->getDefaultLoopMode() : LoopMode::Once;
        }
        // inertialization 의 반감기는 로드에서 0 보다 큼을 확인했다.
        return startPlayable( _currentStateName, *loop, blendMode, blendSeconds.value_or( _defaultBlend ) );
    }

    bool AnimationGraphPlayer::startPlayable( const hashed_string& name, LoopMode loopMode, AnimationBlendMode blendMode, Duration blendSeconds )
    {
        const IAnimationPlayable* pPlayable = ( _pSource != nullptr && name.empty() == false ) ? _pSource->findPlayable( name ) : nullptr;
        if ( pPlayable == nullptr )
        {
            _player.stop();
            return false;
        }
        if ( blendMode == AnimationBlendMode::Inertialization )
            return _player.inertialize( pPlayable, blendSeconds, loopMode, name );
        if ( blendSeconds > Duration::zero() )
            return _player.crossfade( pPlayable, blendSeconds, loopMode, name );
        return _player.play( pPlayable, loopMode, name );
    }
} // namespace sw
