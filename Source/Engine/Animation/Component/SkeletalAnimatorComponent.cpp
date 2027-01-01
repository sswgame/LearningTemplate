#include "pch.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/AnimationSet.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/IAnimationNotifyListener.h"
#include "Engine/Animation/Scene/AnimationDebugState.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    /**
     * @class PoseNodeSampler
     * @brief 포즈 노드가 입력(클립 · 블렌드 스페이스 상태 · 앞 포즈 노드)을 샘플할 때 부르는 쪽입니다. 같은 스켈레톤 · 본 LOD 마스크로 `samplePlayableIntoPose` 를 다시 부릅니다.
     */
    class SkeletalAnimatorComponent::PoseNodeSampler final : public IAnimationPoseSampler
    {
    public:
        PoseNodeSampler( SkeletalAnimatorComponent& owner, const Skeleton& skeleton, const uint8* pBoneMask );
        void samplePose( const IAnimationPlayable& playable, float32 time, Pose& inoutPose ) override;

    private:
        SkeletalAnimatorComponent* _pOwner;
        const Skeleton*            _pSkeleton;
        const uint8*               _pBoneMask;
    };

    /**
     * @class PoseNodeRootMotionSource
     * @brief 포즈 노드가 입력의 루트 모션을 물을 때 부르는 쪽입니다. `computePlayableRootMotion` 을 다시 부른다(입력이 블렌드 스페이스 · 앞 포즈 노드여도 같은 길).
     */
    class SkeletalAnimatorComponent::PoseNodeRootMotionSource final : public IAnimationRootMotionSource
    {
    public:
        explicit PoseNodeRootMotionSource( const SkeletalAnimatorComponent& owner );
        BoneTransform computeRootMotion( const IAnimationPlayable& playable, const AnimationTimeStep& step ) const override;

    private:
        const SkeletalAnimatorComponent* _pOwner;
    };

    /**
     * @class PlayableClipSink
     * @brief 재생할 것을 클립까지 풀어 @p TClipVisit( 클립, 시각, 가중치 ) 를 부릅니다. 포즈 노드는 입력으로, 블렌드 스페이스는 표본으로 내려갑니다(커브와 진단 상태가 같은 풀이를 씁니다).
     */
    template <typename TClipVisit>
    class SkeletalAnimatorComponent::PlayableClipSink final : public IAnimationCurveSink
    {
    public:
        PlayableClipSink( const SkeletalAnimatorComponent& owner, TClipVisit visit )
            : _pOwner{ &owner }
            , _visit{ std::move( visit ) }
        {
        }

        void accumulateCurves( const IAnimationPlayable& playable, float32 time, float32 weight ) override
        {
            // 포즈 노드는 입력마다 그 입력의 시각 · 포즈와 같은 가중치로 다시 부른다.
            const IAnimationPoseNode* pPoseNode = playable.findPoseNode();
            if ( pPoseNode != nullptr )
            {
                pPoseNode->accumulateCurves( _pOwner->_parameters, time, weight, *this );
                return;
            }
            const BlendSpaceState* pState = _pOwner->findBlendSpaceState( &playable );
            if ( pState == nullptr )
            {
                _visit( static_cast<const AnimationClip&>( playable ), time, weight );
                return;
            }
            pState->forEachActiveSample( [&]( uint32 sampleIndex, float32 sampleWeight )
            {
                _visit( pState->getSampleClip( sampleIndex ), pState->computeSampleTime( sampleIndex, time ), weight * sampleWeight );
            } );
        }

    private:
        const SkeletalAnimatorComponent* _pOwner;
        TClipVisit                       _visit;
    };

    SW_COMPONENT_STATE_CODEC( SkeletalAnimatorComponent )

    void SkeletalAnimatorComponent::prepareAnimationFrame( SkeletalMeshComponent& /*skeletalMesh*/, const AnimationFrameContext& /*context*/ )
    {
        refreshReloadedClips();
    }

    bool SkeletalAnimatorComponent::isPrepareNeeded() const
    {
        // 클립을 읽는 동안은 지은 것이 없다 — 다 읽은 뒤 받는다
        const bool bClipsLoaded = hasBegunPlay() && _clipLoads.isWaiting() == false;
        return bClipsLoaded && _clipReload.isStale();
    }

    void SkeletalAnimatorComponent::runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context )
    {
        if ( phase == AnimationPhase::Time )
            advanceTime( context );
        else if ( phase == AnimationPhase::BasePose )
            populateBasePose( skeletalMesh );
    }

    AnimationPlayer* SkeletalAnimatorComponent::findSyncPlayer( hashed_string& outGroupName, float32& outWeight )
    {
        if ( _syncGroup.empty() )
            return nullptr;
        outGroupName = _syncGroup;
        outWeight    = _syncWeight;
        return &_mainGraph.getGraphPlayer().getPlayer();
    }

    void SkeletalAnimatorComponent::captureAnimationResult( const SkeletalMeshComponent& /*skeletalMesh*/ )
    {
        // 워커의 포즈 단계 뒤다 — 시간 단계 · 동기 그룹 · 블렌드 스페이스가 옮긴 시각이 모두 끝난 값을 비춘다(이 컴포넌트만의 칸이다).
        capturePlayback();
    }

    void SkeletalAnimatorComponent::finishAnimationFrame( SkeletalMeshComponent& skeletalMesh )
    {
        if ( isFinishNeeded( skeletalMesh ) == false )
            return;
        // 게임 스레드에서 다시 비추는 것은 바깥 코드를 부른 유닛뿐이다. 받는 쪽이 부르다가 구독을 풀 수 있어 부르기 전에 본다.
        const bool bCallsOut = _notifyDispatch.getListener() != nullptr || _listRootMotionModifier.empty() == false;
        // 알림이 먼저다 — 받는 쪽(모션 워핑 창)이 이번 프레임의 루트 모션을 바꿀 수 있다.
        dispatchNotifies();
        applyRootMotion( skeletalMesh );
        if ( bCallsOut )
            capturePlayback(); // 받는 쪽이 재생을 바꿨을 수 있다 — 프레임 끝의 키 · 해시가 그 값을 읽는다
    }

    bool SkeletalAnimatorComponent::isFinishNeeded( const SkeletalMeshComponent& /*skeletalMesh*/ ) const
    {
        // `finishAnimationFrame` 이 하는 일은 알림 보내기(받는 쪽이 있을 때) · 루트 모션 적용(뽑을 때) · 바깥 코드를 부른 뒤의 다시 비추기(받는 쪽 · 수정자가 있을 때)뿐이다.
        // `finishAnimationFrame` 도 첫 줄에서 이것을 물어, 조건에 없는 일은 평가 밖에서도 돌지 않는다.
        const bool bCallsOut = _notifyDispatch.getListener() != nullptr || _listRootMotionModifier.empty() == false;
        return bCallsOut || _bExtractRootMotion == SW_TRUE;
    }

    void SkeletalAnimatorComponent::onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh )
    {
        _phaseTaskLink.onMeshDetached( skeletalMesh );
    }

    shared_ptr<const AnimationClip> SkeletalAnimatorComponent::findSharedPoseClip( const AnimationClip* pClip ) const
    {
        return _clipTable.findSnapshot( pClip );
    }

    void SkeletalAnimatorComponent::collectDebugState( AnimationDebugState& inoutState ) const
    {
        inoutState._stateName = _mainGraph.getGraphPlayer().getCurrentStateName();
        inoutState._stateTime = getStateTime();
        for ( const AnimationFiredNotify& notify : _notifyDispatch.getFired() )
        {
            inoutState._listNotify.push_back( notify._name );
        }
        inoutState._listCurveName.insert( inoutState._listCurveName.end(), _curves.getNames().begin(), _curves.getNames().end() );
        inoutState._listCurveValue.insert( inoutState._listCurveValue.end(), _curves.getValues().begin(), _curves.getValues().end() );
        inoutState._rootMotionTranslation = _rootMotionDelta._translation;
        inoutState._rootMotionRotation    = _rootMotionDelta._rotation;

        // 층 — 포즈 단계(`populateBasePose`)와 같은 차례다.
        appendDebugLayer( hashed_string( "Base" ), hashed_string{}, 1.0f, _mainGraph.getGraphPlayer().getPlayer(), inoutState );
        for ( const LayerState& layer : _listGraphLayer )
        {
            const AnimationPlayer& player = layer._pLinkedGraph != nullptr ? layer._pLinkedGraph->getGraphPlayer().getPlayer() : layer._player;
            appendDebugLayer( layer._pGraphLayer->_name, layer._pGraphLayer->_maskName, layer.computeAppliedWeight(), player, inoutState );
        }
        for ( const LayerState& layer : _listLayer )
        {
            appendDebugLayer( layer._desc._clipName, layer._desc._maskRootBone, layer.computeAppliedWeight(), layer._player, inoutState );
        }

        AnimationDebugLayer sequencer;
        sequencer._name     = hashed_string( "Sequencer" );
        float32 totalWeight = 0.0f;
        for ( const SequencerOverrideStack::Entry& entry : _sequencerOverrides.getEntries() )
        {
            totalWeight += MathUtil::max( entry._weight, 0.0f );
        }
        if ( totalWeight <= 0.0f )
            return;
        for ( const SequencerOverrideStack::Entry& entry : _sequencerOverrides.getEntries() )
        {
            if ( entry._weight > 0.0f )
                sequencer.addClip( _clipTable.findClipName( *entry._clip, hashed_string{} ), entry._weight / totalWeight );
        }
        sequencer._from   = sequencer._listClip.front()._name;
        sequencer._weight = MathUtil::saturate( totalWeight );
        inoutState._listLayer.push_back( std::move( sequencer ) );
    }

    void SkeletalAnimatorComponent::appendDebugLayer( const hashed_string& layerName, const hashed_string& maskName, float32 weight, const AnimationPlayer& player, AnimationDebugState& inoutState ) const
    {
        const IAnimationPlayable* pCurrent = player.getCurrentPlayable();
        if ( pCurrent == nullptr )
            return;
        const AnimationPlayerState playerState = player.captureState(); // 슬롯 이름 · 페이드 경과를 읽는다
        AnimationDebugLayer&       layer       = inoutState._listLayer.emplace_back();
        layer._name                            = layerName;
        layer._mask                            = maskName;
        layer._weight                          = weight;
        layer._from                            = playerState._current._name;

        hashed_string             slotName = playerState._current._name;
        PlayableClipSink          sink( *this, [this, &layer, &slotName]( const AnimationClip& clip, float32 /*time*/, float32 clipWeight )
        {
            layer.addClip( _clipTable.findClipName( clip, slotName ), clipWeight );
        } );
        const IAnimationPlayable* pNext = player.getNextPlayable();
        if ( pNext != nullptr )
        {
            layer._to            = playerState._next._name;
            layer._blendAlpha    = player.getBlendAlpha();
            layer._fadeRemaining = MathUtil::max( playerState._fade.toSecondsFloat32() - playerState._fadeElapsed, 0.0f );
        }
        sink.accumulateCurves( *pCurrent, player.getCurrentTime(), 1.0f - layer._blendAlpha );
        if ( pNext == nullptr )
            return;
        slotName = playerState._next._name;
        sink.accumulateCurves( *pNext, player.getNextTime(), layer._blendAlpha );
    }

    SkeletalAnimatorComponent::GraphInstance::GraphInstance( AnimationClipTable& clipTable, const hashed_string& slot )
        : _clipTable{ clipTable }
        , _slot{ slot }
        , _graphPath{}
        , _pGraph{}
        , _player{}
        , _listBlendSpace{}
        , _poseNodes{}
    {
        _player.setPlayableSource( this );
    }

    bool SkeletalAnimatorComponent::GraphInstance::load( const AssetRef<AnimationGraphAsset>& graphPath )
    {
        release();
        _graphPath = graphPath.path();
        _pGraph    = graphPath.load().snapshot();
        return graphPath.empty() || _pGraph != nullptr;
    }

    const AnimationGraphAsset& SkeletalAnimatorComponent::GraphInstance::getGraph() const
    {
        static const AnimationGraphAsset s_noGraph{};
        return _pGraph != nullptr ? *_pGraph : s_noGraph;
    }

    bool SkeletalAnimatorComponent::GraphInstance::rebuild( const AssetRef<AnimationSet>& setPath, const AnimationParameterSet& parameters )
    {
        // 워커의 전이는 읽어 둔 클립만 찾으므로 클립은 지금(게임 스레드) 읽는다.
        release();
        bool bPlayable = true;
        for ( const AnimationGraphNode& node : getGraph()._listNode )
        {
            // 포즈 노드는 입력 클립만 읽어 두고 블렌드 스페이스 상태를 다 지은 뒤 만든다(입력이 블렌드 스페이스 상태일 수 있다).
            if ( node.hasPoseNode() )
            {
                for ( const hashed_string& inputName : node._poseNode._listInput )
                {
                    (void)_clipTable.load( inputName, setPath ); // 클립이 아닌 입력(다른 상태)도 있다 — 못 찾으면 노드를 만들 때 오류다
                }
                continue;
            }
            if ( node.hasBlendSpace() == false )
            {
                (void)_clipTable.load( hashed_string( node._name ), setPath ); // 노드 이름이 클립이 아닌 상태(이름만 옮기는 상태)도 있다. 재생할 때 못 찾으면 play 가 오류를 남긴다
                continue;
            }
            vector<const AnimationClip*> listClip;
            for ( const BlendSpace::Sample& sample : node._blendSpace._space.getSamples() )
            {
                const SharedAssetRef<AnimationClip>* const pClip = _clipTable.load( sample._clipName, setPath );
                if ( pClip == nullptr )
                    SW_LOG_ERROR_ID( "SkeletalAnimator.BlendSpaceStateSample", "Blend space state '%#' sample clip '%#' was not found in '%#'", node._name.c_str(), sample._clipName.c_str(), setPath.c_str() );
                listClip.push_back( pClip != nullptr ? pClip->get() : nullptr );
            }
            // 표본 클립이 하나라도 없으면 그래프를 쓰지 않는다 — 없는 표본을 빼고 섞으면 데이터가 말한 것과 다른 포즈가 된다.
            if ( VectorUtil::contains( listClip, nullptr ) )
            {
                bPlayable = false;
                continue;
            }
            unique_ptr<BlendSpaceState> state = sw::make_unique<BlendSpaceState>( hashed_string( node._name ), node._blendSpace, std::move( listClip ), node._maxLODGrade );
            state->updateWeights( parameters );
            _listBlendSpace.push_back( std::move( state ) );
        }
        if ( _poseNodes.rebuild( getGraph(), *this ) == false )
        {
            SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationGraphPoseNodes", "Animation graph '%#' has a pose node that could not be built (errors above)", _graphPath );
            bPlayable = false;
        }
        if ( bPlayable == false )
            release();
        return bPlayable;
    }

    void SkeletalAnimatorComponent::GraphInstance::release()
    {
        _player.setGraph( nullptr ); // 재생도 멈춘다
        _poseNodes.clear();
        _listBlendSpace.clear();
    }

    void SkeletalAnimatorComponent::GraphInstance::advance( float32 deltaSeconds, AnimationParameterSet& parameters, vector<AnimationFiredNotify>* pOutListFired )
    {
        updateBlendSpaceWeights( parameters );
        _player.update( deltaSeconds, &parameters, pOutListFired );
    }

    void SkeletalAnimatorComponent::GraphInstance::updateBlendSpaceWeights( const AnimationParameterSet& parameters )
    {
        AnimationPlayer& player = _player.getPlayer();
        for ( const unique_ptr<BlendSpaceState>& state : _listBlendSpace )
        {
            const float32 previousLength = state->getPlayLength();
            state->updateWeights( parameters );
            const float32 length = state->getPlayLength();
            // 한 바퀴 길이가 바뀌면 같은 시각이 다른 위상이 된다(걷기 → 달리기에서 발이 튄다). 현재 슬롯은 위상을 지키게 시각을 옮긴다.
            const bool bRescale = player.getCurrentPlayable() == state.get() && previousLength > 0.0f && length > 0.0f && previousLength != length;
            if ( bRescale )
                player.setCurrentTime( player.getCurrentTime() * ( length / previousLength ) );
        }
    }

    void SkeletalAnimatorComponent::GraphInstance::updateLODFades( const AnimationLODState& lodState, float32 deltaSeconds )
    {
        for ( const unique_ptr<BlendSpaceState>& state : _listBlendSpace )
        {
            state->updateLODFade( lodState, deltaSeconds );
        }
    }

    const IAnimationPlayable* SkeletalAnimatorComponent::GraphInstance::findPlayable( const hashed_string& name ) const
    {
        // 블렌드 스페이스 노드는 그 상태를, 포즈 노드는 그 노드를, 보통 노드(또는 그래프 밖 이름)는 같은 이름의 클립을 낸다.
        for ( const unique_ptr<BlendSpaceState>& state : _listBlendSpace )
        {
            if ( state->getStateName() == name )
                return state.get();
        }
        const IAnimationPoseNode* pPoseNode = _poseNodes.findNode( name );
        if ( pPoseNode != nullptr )
            return pPoseNode;
        return _clipTable.findClip( name );
    }

    const SkeletalAnimatorComponent::BlendSpaceState* SkeletalAnimatorComponent::GraphInstance::findBlendSpaceState( const IAnimationPlayable* pPlayable ) const
    {
        for ( const unique_ptr<BlendSpaceState>& state : _listBlendSpace )
        {
            if ( state.get() == pPlayable )
                return state.get();
        }
        return nullptr;
    }

    void SkeletalAnimatorComponent::PoseHistory::beginInertialization( PoseInertializer& inoutInertializer, const Pose& targetPose, Duration halfLife ) const
    {
        const Pose* pSource = findLast();
        if ( pSource == nullptr )
        {
            inoutInertializer.reset(); // 화면 밖 프레임이 끼었다 — 아무도 보지 않았으므로 새 포즈에서 바로 시작한다
            return;
        }
        // 출발 속도는 한 기록 전 포즈에서 구한다. 본 수가 다르면(스켈레톤이 바뀜) begin 이 오류를 남기고 섞지 않는다 — 새 포즈를 그대로 쓴다.
        const bool bPreviousUsable = _bPreviousValid == SW_TRUE && _previous.getBoneCount() == _last.getBoneCount();
        (void)inoutInertializer.begin( *pSource, bPreviousUsable ? &_previous : nullptr, targetPose, nullptr, _recordDeltaSeconds, halfLife );
    }

    SkeletalAnimatorComponent::PoseTransition::PoseTransition()
        : _history{}
        , _carryOverPose{}
        , _inertializer{}
        , _carryOverDuration{ Duration::zero() }
        , _carryOverElapsed{ 0.0f }
        , _seenInterruptCount{ 0 }
        , _seenInertializationCount{ 0 }
        , _bCarryingOver{ SW_FALSE }
        , _bInertializationPending{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void SkeletalAnimatorComponent::PoseTransition::advance( const AnimationPlayer& player, float32 deltaSeconds, bool bHistoryBroken )
    {
        _history.advance( deltaSeconds );
        if ( bHistoryBroken )
            _history.invalidate();

        if ( player.getInterruptCount() != _seenInterruptCount )
        {
            _seenInterruptCount    = player.getInterruptCount();
            const Pose* pShownPose = _history.findLast();
            if ( pShownPose != nullptr )
            {
                _carryOverPose     = *pShownPose;
                _carryOverElapsed  = 0.0f;
                _carryOverDuration = MathUtil::max( player.getFadeDuration(), Duration::fromMilliseconds( 1 ) );
                _bCarryingOver     = SW_TRUE;
            }
        }
        else if ( _bCarryingOver == SW_TRUE )
        {
            _carryOverElapsed += deltaSeconds;
            if ( _carryOverElapsed >= _carryOverDuration.toSecondsFloat32() )
                _bCarryingOver = SW_FALSE;
        }

        // inertialization 전이 — 새 포즈를 샘플한 뒤(`apply`) 지난 포즈와의 차이를 잡는다. 그 차이가 이어 주므로 이어 섞기는 그만둔다.
        if ( player.getInertializationCount() != _seenInertializationCount )
        {
            _seenInertializationCount = player.getInertializationCount();
            _bInertializationPending  = _history.findLast() != nullptr ? SW_TRUE : SW_FALSE;
            _bCarryingOver            = SW_FALSE;
        }
        else
        {
            _inertializer.update( deltaSeconds );
        }
    }

    void SkeletalAnimatorComponent::PoseTransition::apply( const AnimationPlayer& player, Pose& inoutPose )
    {
        if ( _bCarryingOver == SW_TRUE && _carryOverPose.getBoneCount() == inoutPose.getBoneCount() )
            Pose::blend( _carryOverPose, inoutPose, MathUtil::saturate( _carryOverElapsed / _carryOverDuration.toSecondsFloat32() ), inoutPose );
        if ( _bInertializationPending == SW_TRUE )
        {
            _bInertializationPending = SW_FALSE;
            _history.beginInertialization( _inertializer, inoutPose, player.getInertializationHalfLife() );
        }
        _inertializer.apply( inoutPose );
        _history.record( inoutPose );
    }

    void SkeletalAnimatorComponent::PoseTransition::reset( const AnimationPlayer& player )
    {
        _history.invalidate();
        _inertializer.reset();
        _carryOverDuration        = Duration::zero();
        _carryOverElapsed         = 0.0f;
        _seenInterruptCount       = player.getInterruptCount();
        _seenInertializationCount = player.getInertializationCount();
        _bCarryingOver            = SW_FALSE;
        _bInertializationPending  = SW_FALSE;
    }

    SkeletalAnimatorComponent::PoseNodeSampler::PoseNodeSampler( SkeletalAnimatorComponent& owner, const Skeleton& skeleton, const uint8* pBoneMask )
        : _pOwner{ &owner }
        , _pSkeleton{ &skeleton }
        , _pBoneMask{ pBoneMask }
    {
    }

    void SkeletalAnimatorComponent::PoseNodeSampler::samplePose( const IAnimationPlayable& playable, float32 time, Pose& inoutPose )
    {
        _pOwner->samplePlayableIntoPose( playable, time, *_pSkeleton, inoutPose, _pBoneMask );
    }

    SkeletalAnimatorComponent::PoseNodeRootMotionSource::PoseNodeRootMotionSource( const SkeletalAnimatorComponent& owner )
        : _pOwner{ &owner }
    {
    }

    BoneTransform SkeletalAnimatorComponent::PoseNodeRootMotionSource::computeRootMotion( const IAnimationPlayable& playable, const AnimationTimeStep& step ) const
    {
        return _pOwner->computePlayableRootMotion( playable, step );
    }

    SkeletalAnimatorComponent::BlendSpaceState::BlendSpaceState( const hashed_string& stateName, const AnimationGraphBlendSpaceDef& def, vector<const AnimationClip*>&& listClip, optional<int32> maxLODGrade )
        : _stateName{ stateName }
        , _pDef{ &def }
        , _listClip{ std::move( listClip ) }
        , _listLength{}
        , _listWeight{}
        , _playLength{ 0.0f }
        , _maxLODGrade{ maxLODGrade }
        , _lodFade{}
    {
        _listLength.reserve( _listClip.size() );
        for ( const AnimationClip* pClip : _listClip )
        {
            _listLength.push_back( pClip->getPlayLength() );
        }
        _listWeight.assign( _listClip.size(), 0.0f );
    }

    void SkeletalAnimatorComponent::BlendSpaceState::updateWeights( const AnimationParameterSet& parameters )
    {
        const float2 parameter{ parameters.getValueByName( _pDef->_parameterX ), _pDef->_parameterY.empty() ? 0.0f : parameters.getValueByName( _pDef->_parameterY ) };
        _pDef->_space.computeSampleWeights( parameter, _listWeight );
        BlendSpace::foldToHeaviest( _listWeight, _lodFade._weight ); // 접는 가지가 길이에도 들어가야 위상이 맞는다
        _playLength = BlendSpace::computeBlendedLength( _listLength, _listWeight );
    }

    uint32 SkeletalAnimatorComponent::BlendSpaceState::countActiveSamples() const
    {
        uint32 active = 0;
        forEachActiveSample( [&active]( uint32, float32 )
        { ++active; } );
        return active;
    }

    uint32 SkeletalAnimatorComponent::countActiveBlendSpaceSamples() const
    {
        // 재생 중인 슬롯(현재 · 페이드로 들어오는 다음)의 블렌드 스페이스만 센다 — 그래프의 다른 블렌드 스페이스 상태도 가중치를 늘 다시 구하지만 샘플하지 않는다.
        const AnimationPlayer& player   = _mainGraph.getGraphPlayer().getPlayer();
        const BlendSpaceState* pCurrent = findBlendSpaceState( player.getCurrentPlayable() );
        const BlendSpaceState* pNext    = player.isCrossfading() ? findBlendSpaceState( player.getNextPlayable() ) : nullptr;
        uint32                 active   = pCurrent != nullptr ? pCurrent->countActiveSamples() : 0u;
        if ( pNext != nullptr && pNext != pCurrent )
            active += pNext->countActiveSamples();
        return active;
    }

    float32 SkeletalAnimatorComponent::BlendSpaceState::computeSampleTime( uint32 sampleIndex, float32 time ) const
    {
        if ( _playLength <= 0.0f )
            return 0.0f;
        return time / _playLength * _listLength[sampleIndex];
    }

    AnimationTimeStep SkeletalAnimatorComponent::BlendSpaceState::computeSampleStep( uint32 sampleIndex, const AnimationTimeStep& step ) const
    {
        // 표본 클립은 같은 위상으로 돈다. 걸음의 양 끝을 그 클립의 시각으로 옮기면 감긴 횟수는 그대로다.
        AnimationTimeStep sampleStep = step;
        sampleStep._previousTime     = computeSampleTime( sampleIndex, step._previousTime );
        sampleStep._currentTime      = computeSampleTime( sampleIndex, step._currentTime );
        return sampleStep;
    }

    bool SkeletalAnimatorComponent::BlendSpaceState::isNotifySample( uint32 sampleIndex ) const
    {
        // 가중치 0 인 표본은 포즈에 없으므로 알림도 내지 않는다(언리얼의 알림 가중치 임계값과 같다).
        const float32 weight = _listWeight[sampleIndex];
        switch ( _pDef->_notifyMode )
        {
            case AnimationBlendSpaceNotifyMode::All:
                return weight > 0.0f;
            case AnimationBlendSpaceNotifyMode::HighestWeight:
                return weight > 0.0f && std::max_element( _listWeight.begin(), _listWeight.end() ) - _listWeight.begin() == static_cast<ptrdiff_t>( sampleIndex );
            case AnimationBlendSpaceNotifyMode::None:
                return false;
        }
        return false;
    }

    void SkeletalAnimatorComponent::BlendSpaceState::collectFiredNotifies( const AnimationTimeStep& step, float32 weight, vector<AnimationFiredNotify>& outListFired ) const
    {
        for ( uint32 sampleIndex = 0; sampleIndex < getSampleCount(); ++sampleIndex )
        {
            if ( isNotifySample( sampleIndex ) )
                _listClip[sampleIndex]->collectFiredNotifies( computeSampleStep( sampleIndex, step ), weight * _listWeight[sampleIndex], outListFired );
        }
    }

    void SkeletalAnimatorComponent::BlendSpaceState::appendNotifySources( vector<const IAnimationPlayable*>& inoutListPlayable ) const
    {
        for ( uint32 sampleIndex = 0; sampleIndex < getSampleCount(); ++sampleIndex )
        {
            if ( isNotifySample( sampleIndex ) )
                inoutListPlayable.push_back( _listClip[sampleIndex] );
        }
    }

    PendingClipLoads::PendingClipLoads()
        : _listRequest{}
        , _deferredPlay{}
        , _bWaiting{ SW_FALSE }
        , _bStartPending{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool PendingClipLoads::contains( const hashed_string& clipName ) const
    {
        return ContainerUtil::containsIf( _listRequest, [&clipName]( const Request& request )
        { return request._clipName == clipName; } );
    }

    void PendingClipLoads::request( const hashed_string& clipName, string_view clipPath )
    {
        Request& added  = _listRequest.emplace_back();
        added._clipName = clipName;
        added._load     = SharedAssetCache<AnimationClip>::request( clipPath );
    }

    bool PendingClipLoads::startWaiting()
    {
        _bWaiting = _listRequest.empty() ? SW_FALSE : SW_TRUE;
        return isWaiting();
    }

    bool PendingClipLoads::isAnyLoading() const
    {
        return ContainerUtil::containsIf( _listRequest, []( const Request& request )
        { return request._load.isLoading(); } );
    }

    vector<PendingClipLoads::Request> PendingClipLoads::takeFinished()
    {
        vector<Request> listFinished = std::move( _listRequest );
        (void)cancel();
        return listFinished;
    }

    bool PendingClipLoads::cancel()
    {
        const bool bWasWaiting = isWaiting();
        _listRequest.clear();
        _bWaiting = SW_FALSE;
        return bWasWaiting;
    }

    void PendingClipLoads::deferPlay( const hashed_string& stateName, LoopMode loopMode, Duration blendSeconds )
    {
        _deferredPlay = DeferredPlay{ stateName, blendSeconds, loopMode };
    }

    optional<PendingClipLoads::DeferredPlay> PendingClipLoads::takeDeferredPlay()
    {
        optional<DeferredPlay> deferredPlay = _deferredPlay;
        _deferredPlay.reset();
        if ( deferredPlay.has_value() )
            _bStartPending = SW_FALSE; // 기다리는 동안 코드가 다른 상태를 재생하라고 했다 — 그것이 이긴다
        return deferredPlay;
    }

    bool PendingClipLoads::takeStartPending()
    {
        const bool bPending = _bStartPending == SW_TRUE;
        _bStartPending      = SW_FALSE;
        return bPending;
    }

    AnimationClipTable::AnimationClipTable()
        : _set{}
        , _listOverrideSet{}
        , _listOverridePath{}
        , _mapClip{}
        , _mapRuntimeClip{}
        , _mapTrackToBone{}
        , _trackMapSkeletonID{}
    {
    }

    void AnimationClipTable::loadSet( const AssetRef<AnimationSet>& setPath )
    {
        _set.reset();
        if ( setPath.empty() == false )
            _set = SharedAssetCache<AnimationSet>::load( setPath ); // 못 읽으면 읽는 쪽이 오류를 남겼다 — 클립을 찾는 쪽도 이름마다 오류를 남긴다
        _listOverrideSet.clear();
        for ( const hashed_string& path : _listOverridePath )
        {
            SharedAssetRef<AnimationSet> overrideSet = SharedAssetCache<AnimationSet>::load( path.view() );
            if ( overrideSet != nullptr )
                _listOverrideSet.push_back( std::move( overrideSet ) );
        }
    }

    bool AnimationClipTable::setOverrides( vector<hashed_string>&& listSetPath )
    {
        if ( _listOverridePath == listSetPath )
            return false;
        _listOverridePath = std::move( listSetPath );
        return true;
    }

    void AnimationClipTable::clearClips()
    {
        _mapClip.clear();
        _mapTrackToBone.clear();
    }

    const SharedAssetRef<AnimationClip>* AnimationClipTable::load( const hashed_string& clipName, const AssetRef<AnimationSet>& setPath )
    {
        if ( clipName.empty() )
            return nullptr;
        const auto itClip = _mapClip.find( clipName );
        if ( itClip != _mapClip.end() )
            return &itClip->second;
        const auto itRuntime = _mapRuntimeClip.find( clipName );
        if ( itRuntime != _mapRuntimeClip.end() )
            return &_mapClip.emplace( clipName, itRuntime->second ).first->second;
        if ( _set == nullptr && setPath.empty() == false )
            loadSet( setPath ); // 시작 전에 부르는 코드(`play` · `addLayer`)
        const string clipPath = makeClipPath( clipName );
        if ( clipPath.empty() )
            return nullptr;
        SharedAssetRef<AnimationClip> clip = SharedAssetCache<AnimationClip>::load( clipPath );
        if ( clip == nullptr )
            return nullptr;
        return &_mapClip.emplace( clipName, std::move( clip ) ).first->second;
    }

    void AnimationClipTable::add( const hashed_string& clipName, shared_ptr<const AnimationClip> clip )
    {
        _mapClip.emplace( clipName, SharedAssetRef<AnimationClip>{ std::move( clip ) } );
    }

    void AnimationClipTable::assign( const hashed_string& clipName, const SharedAssetRef<AnimationClip>& clip )
    {
        _mapClip.insert_or_assign( clipName, clip );
        _mapTrackToBone.clear();
    }

    void AnimationClipTable::assignRuntimeClip( const hashed_string& clipName, const SharedAssetRef<AnimationClip>& clip )
    {
        assign( clipName, clip );
        _mapRuntimeClip.insert_or_assign( clipName, clip );
    }

    const vector<optional<uint32>>& AnimationClipTable::getOrCreateTrackMap( const AnimationClip& clip, const Skeleton& skeleton )
    {
        if ( _trackMapSkeletonID != skeleton.getContentID() )
        {
            _mapTrackToBone.clear();
            _trackMapSkeletonID = skeleton.getContentID();
        }
        vector<optional<uint32>>& listBone = _mapTrackToBone[&clip];
        if ( listBone.size() != clip.getTrackCount() )
            (void)clip.tryMakeTrackToBoneMap( skeleton, listBone ); // 오류는 함수가 남겼고(짝마다 한 번) 있는 본은 재생한다
        return listBone;
    }

    bool AnimationClipTable::contains( const hashed_string& clipName ) const
    {
        return ContainerUtil::contains( _mapClip, clipName ) || ContainerUtil::contains( _mapRuntimeClip, clipName );
    }

    const AnimationClip* AnimationClipTable::findClip( const hashed_string& clipName ) const
    {
        const auto it = _mapClip.find( clipName );
        return it != _mapClip.end() ? it->second.get() : nullptr;
    }

    shared_ptr<const AnimationClip> AnimationClipTable::findSnapshot( const AnimationClip* pClip ) const
    {
        for ( const auto& [name, clip] : _mapClip )
        {
            if ( clip.get() == pClip )
                return clip.snapshot();
        }
        return nullptr;
    }

    hashed_string AnimationClipTable::findClipName( const AnimationClip& clip, const hashed_string& preferredName ) const
    {
        if ( findClip( preferredName ) == &clip )
            return preferredName;
        for ( const auto& [name, entry] : _mapClip )
        {
            if ( entry.get() == &clip )
                return name;
        }
        return clip.getName();
    }

    string AnimationClipTable::makeClipPath( const hashed_string& clipName ) const
    {
        for ( size_t index = _listOverrideSet.size(); index > 0; --index )
        {
            const string* const pOverridePath = _listOverrideSet[index - 1]->findClipPath( clipName );
            if ( pOverridePath != nullptr )
                return *pOverridePath;
        }
        const string* const pClipPath = _set != nullptr ? _set->findClipPath( clipName ) : nullptr;
        return pClipPath != nullptr ? *pClipPath : string{};
    }

    SequencerOverrideStack::SequencerOverrideStack( Subscription::Target<uint64>::ReleaseFunction onReleased )
        : _listEntry{}
        , _subscriptionTarget{ onReleased }
        , _overrideIDAllocator{}
    {
    }

    Subscription SequencerOverrideStack::open( uint64& outOverrideID )
    {
        outOverrideID = _overrideIDAllocator.allocate();
        Entry entry;
        entry._overrideID = outOverrideID;
        _listEntry.push_back( std::move( entry ) );
        return _subscriptionTarget.makeSubscription( outOverrideID );
    }

    void SequencerOverrideStack::close( uint64 overrideID )
    {
        VectorUtil::removeIf( _listEntry, [overrideID]( const Entry& entry )
        { return entry._overrideID == overrideID; } );
    }

    bool SequencerOverrideStack::set( uint64 overrideID, const SharedAssetRef<AnimationClip>& clip, float32 time, float32 weight )
    {
        Entry* const pEntry = VectorUtil::findBy<&Entry::_overrideID>( _listEntry, overrideID );
        if ( pEntry == nullptr )
            return false;
        if ( clip != pEntry->_clip )
            pEntry->_clip = clip; // 프레임마다 같은 클립이 온다 — 같으면 따라가기 목록을 다시 잡지 않는다
        pEntry->_time   = time;
        pEntry->_weight = ( pEntry->_clip != nullptr ) ? MathUtil::saturate( weight ) : 0.0f;
        return true;
    }

    bool SequencerOverrideStack::isBlending() const
    {
        return ContainerUtil::containsIf( _listEntry, []( const Entry& entry )
        { return entry._weight > 0.0f; } );
    }

    SkeletalAnimatorComponent::SkeletalAnimatorComponent( GameObject& owner )
        : Component{ owner }
        , _clipTable{}
        , _mainGraph{ _clipTable, hashed_string{} }
        , _restore{}
        , _clipLoads{}
        , _clipReload{}
        , _listLayer{}
        , _listGraphLayer{}
        , _pListMirroredBone{ nullptr }
        , _listLinkedGraph{}
        , _listScratchSamplePose{}
        , _listScratchSamplePosePointer{}
        , _listScratchSampleWeight{}
        , _notifyDispatch{}
        , _listActivePlayable{}
        , _listRootMotionModifier{}
        , _rootMotionModifierSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<IRootMotionModifier>::ReleaseFunction, &SkeletalAnimatorComponent::releaseRootMotionModifier, this ) }
        , _curves{}
        , _scratchPose{}
        , _scratchTrackPose{}
        , _scratchLayerPose{}
        , _listBaseModelScratch{}
        , _listLayerModelScratch{}
        , _scratchLinkedPose{}
        , _listScratchTrackMask{}
        , _poseTransition{}
        , _sequencerOverrides{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &SkeletalAnimatorComponent::closeSequencerOverride, this ) }
        , _rootMotionDelta{}
        , _phaseTaskLink{}
        , _lastDeltaSeconds{ 0.0f }
        , _initialTime{ 0.0f }
        , _lastTimeFrameIndex{ 0 }
        , _bExtractRootMotion{ SW_FALSE }
        , _bPlayOnBegin{ SW_TRUE }
        , _bRootMotionThroughController{ SW_TRUE }
        , _bPoseShownThisFrame{ SW_FALSE }
        , _bPlaybackRestorePending{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SkeletalAnimatorComponent::~SkeletalAnimatorComponent()
    {
        _phaseTaskLink.unlink();
    }

    void SkeletalAnimatorComponent::refreshReloadedClips()
    {
        if ( isPrepareNeeded() == false || _clipReload.takeChanged() == false )
            return;
        setAnimationSetPath( string( _animationSetPath.path() ) ); // 같은 셋을 다시 건다 — 표가 공유 캐시의 새 판을 받고 빌린 포인터를 모두 다시 짓는다
    }

    void SkeletalAnimatorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _clipReload.markSeen(); // 받기 전에 적는다 — 받는 도중의 다시 읽기를 놓치지 않는다
        // 받은 상태(리플레이 키 · 세이브 · 핫 리로드)는 그래프를 읽기 전에 연다. 그래프 읽기가 되살릴 클립을 함께 요청하고, 그래프가 선 뒤 `startBeginPlayback` 이 되돌린다.
        // 여는 동안 되돌리기 대기를 세워 두어 `onStateApplied` 가 그래프 없이 되돌리지 않게 한다.
        _bPlaybackRestorePending = SW_TRUE;
        _bPlaybackRestorePending = _restore.open( *this ) == GameStateInitResult::Restored ? SW_TRUE : SW_FALSE;
        _mainGraph.getGraphPlayer().setDefaultBlendSeconds( _blend );
        linkToUnit();
        // 스폰이 디스크를 기다리지 않게 클립은 워커가 읽는다. 다 읽힐 때까지 유닛은 그리지 않고(캐릭터는 애니메이션이 준비된 뒤 나타난다),
        // 씬 프레임의 도착 단계가 유닛을 통해 마무리를 묻는다(`pollAnimationAssetsReady`). 묻는 쪽(유닛)이 없으면 그 자리에서 읽는다.
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            loadGraphForBeginPlay();
        else
            loadGraph();
        // 결정적 실행은 요청이 그 자리에서 끝나(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`) 여기서 기다리지 않는다.
        if ( _clipLoads.isWaiting() )
        {
            _clipLoads.setStartPending( _bPlayOnBegin == SW_TRUE || _bPlaybackRestorePending == SW_TRUE );
            _phaseTaskLink.findSkeletalMesh()->markAnimationAssetsPending();
            return;
        }
        startBeginPlayback();
    }

    void SkeletalAnimatorComponent::startBeginPlayback()
    {
        if ( _bPlaybackRestorePending == SW_TRUE )
        {
            if ( isAwaitingRuntimeClip() )
                return; // 클립을 거는 컴포넌트가 아직 시작하지 않았다 — `setClip` 이 되돌린다
            _bPlaybackRestorePending = SW_FALSE;
            (void)restorePlayback(); // 못 되돌리면 오류를 남겼다
            return;
        }
        if ( _bPlayOnBegin == SW_TRUE )
            startInitialState();
    }

    bool SkeletalAnimatorComponent::isAwaitingRuntimeClip() const
    {
        if ( _animationGraphPath.empty() == false || _animationSetPath.empty() == false )
            return false;
        const auto isMissing = [this]( const hashed_string& name )
        {
            return name.empty() == false && _clipTable.contains( name ) == false;
        };
        return isMissing( _playback._player._current._name ) || isMissing( _playback._player._next._name );
    }

    void SkeletalAnimatorComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void SkeletalAnimatorComponent::onStateApplied( bool bRestored )
    {
        // 대기 중이면 시작(또는 클립 도착)이 방금 읽은 값으로 되돌린다.
        if ( bRestored == false || _bPlaybackRestorePending == SW_TRUE )
            return;
        _bPlaybackRestorePending = SW_TRUE;
        if ( _clipLoads.isWaiting() )
        {
            _clipLoads.setStartPending( true );
            return; // 클립이 다 읽히면 `runDeferredPlayback` 이 되돌린다
        }
        startBeginPlayback();
    }

    void SkeletalAnimatorComponent::captureLayerPlayback( const vector<LayerState>& listLayer, vector<AnimationLayerPlayback>& outListPlayback ) const
    {
        outListPlayback.resize( listLayer.size() );
        for ( size_t layerIndex = 0; layerIndex < listLayer.size(); ++layerIndex )
        {
            const LayerState&       layer    = listLayer[layerIndex];
            AnimationLayerPlayback& playback = outListPlayback[layerIndex];
            playback._desc                   = layer._desc;
            if ( layer._pLinkedGraph != nullptr )
            {
                playback._playback = layer._pLinkedGraph->getGraphPlayer().captureState();
                continue;
            }
            playback._playback._stateName = hashed_string{};
            playback._playback._player    = layer._player.captureState();
        }
    }

    void SkeletalAnimatorComponent::capturePlayback()
    {
        // 읽은 값을 아직 되돌리지 않았으면 그 값이 상태다 — 클립을 기다리는 동안의 빈 플레이어로 덮지 않는다.
        if ( _bPlaybackRestorePending == SW_TRUE )
            return;
        _playback = _mainGraph.getGraphPlayer().captureState();
        captureLayerPlayback( _listGraphLayer, _listGraphLayerPlayback );
        captureLayerPlayback( _listLayer, _listCodeLayerPlayback );
    }

    bool SkeletalAnimatorComponent::restorePlayback()
    {
        // 그래프 밖 이름(클립)은 표에 있어야 풀이가 찾는다 — 슬롯과 코드 레이어의 클립을 그 자리에서 읽어 둔다(그래프 노드 · 블렌드 스페이스 이름이면 셋에 없어 건너뛴다).
        (void)preloadClip( _playback._player._current._name );
        (void)preloadClip( _playback._player._next._name );
        bool bRestored = _mainGraph.getGraphPlayer().restoreState( _playback );
        if ( _listGraphLayerPlayback.size() == _listGraphLayer.size() )
        {
            for ( size_t layerIndex = 0; layerIndex < _listGraphLayer.size(); ++layerIndex )
            {
                LayerState&                   layer = _listGraphLayer[layerIndex];
                const AnimationLayerPlayback& saved = _listGraphLayerPlayback[layerIndex];
                layer._desc._weight                 = saved._desc._weight;
                const bool bLayerRestored           = layer._pLinkedGraph != nullptr ? layer._pLinkedGraph->getGraphPlayer().restoreState( saved._playback )
                                                                                     : layer._player.restoreState( saved._playback._player, _mainGraph );
                bRestored                           = bLayerRestored && bRestored;
            }
        }
        else
        {
            bRestored = false; // 그래프 데이터가 저장한 뒤 바뀌었다 — 다른 레이어 차례로 읽지 않는다
        }
        // 코드 레이어는 같은 차례로 다시 단다 — 번호를 쥔 쪽(래그돌 움찔)이 그 번호로 잇는다.
        const vector<AnimationLayerPlayback> listCodeLayer = _listCodeLayerPlayback;
        clearLayers();
        for ( const AnimationLayerPlayback& saved : listCodeLayer )
        {
            const expected<uint32> layerIndex = addLayer( saved._desc ); // 못 찾은 클립은 addLayer 가 오류를 남겼다
            bRestored                         = layerIndex.has_value() && _listLayer[*layerIndex]._player.restoreState( saved._playback._player, _mainGraph ) && bRestored;
        }
        // 이어 섞기 · inertialization 은 포즈 버퍼에서 나와 싣지 않는다. 되돌린 슬롯에서 새로 시작하고, 플레이어의 세기는 본 것으로 맞춰 끊김으로 읽지 않는다.
        _poseTransition.reset( _mainGraph.getGraphPlayer().getPlayer() );
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
        if ( bRestored == false )
        {
            SW_LOG_ERROR_ID( "SkeletalAnimator.RestoredPlaybackUnresolved", "'%#': the restored animation state '%#' does not match graph '%#' and set '%#' - the animator does not resume it",
                             getOwnerName().c_str(), _playback._stateName.c_str(), _animationGraphPath.c_str(), _animationSetPath.c_str() );
        }
        capturePlayback();
        return bRestored;
    }

    SpawnStateReset SkeletalAnimatorComponent::resetToSpawnState()
    {
        _parameters.resetToDefaults();
        (void)_clipLoads.takeDeferredPlay(); // 지난 삶이 미룬 재생이다
        clearLayers();                       // 코드 레이어는 실행 중에 단 것이다(래그돌 움찔) — 단 쪽도 자기 번호를 잊는다
        _bPlaybackRestorePending = SW_FALSE;
        // 지난 삶의 포즈(쓰러진 자세)에서 이어 섞지 않는다 — 다시 켜진 첫 포즈가 시작 상태다.
        _poseTransition.reset( _mainGraph.getGraphPlayer().getPlayer() );
        if ( hasBegunPlay() == false )
        {
            _mainGraph.getGraphPlayer().stop(); // 시작 전에는 재생이 없다 — 비춘 값도 비운다
            capturePlayback();
            return SpawnStateReset::Reset;
        }
        if ( _clipLoads.isWaiting() )
            _clipLoads.setStartPending( _bPlayOnBegin == SW_TRUE );
        else if ( _bPlayOnBegin == SW_TRUE )
            startInitialState();
        else
            stop();
        capturePlayback();
        return SpawnStateReset::Reset;
    }

    void SkeletalAnimatorComponent::startInitialState()
    {
        if ( crossfade( hashed_string( _initialState ), LoopMode::Loop, Duration::zero() ) && _initialTime > 0.0f )
        {
            _mainGraph.getGraphPlayer().getPlayer().setCurrentTime( _initialTime );
            capturePlayback();
        }
    }

    void SkeletalAnimatorComponent::loadGraphAssets()
    {
        _clipTable.loadSet( _animationSetPath );
        if ( _mainGraph.load( _animationGraphPath ) == false )
            SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationGraphCouldNot", "Animation graph '%#' could not be loaded", _animationGraphPath.c_str() );
        loadLinkedGraphs();
        declareParameters();
    }

    void SkeletalAnimatorComponent::loadGraphForBeginPlay()
    {
        loadGraphAssets();
        requestClipLoads();
        if ( _clipLoads.startWaiting() == false )
        {
            applyGraphPlayables();
            return;
        }
        (void)finishClipLoadsIfComplete(); // 모두 이미 읽혀 있었으면(같은 클립을 쓰는 캐릭터가 먼저 읽었다) 바로 끝난다
    }

    void SkeletalAnimatorComponent::requestClipLoad( const hashed_string& clipName )
    {
        const bool bKnown = _clipTable.contains( clipName ) || _clipLoads.contains( clipName );
        if ( clipName.empty() || bKnown )
            return;
        const string clipPath = _clipTable.makeClipPath( clipName );
        if ( clipPath.empty() )
            return; // 셋에 없는 이름 — 노드 이름이 클립이 아닌 상태가 있다. 재생할 때 못 찾으면 play 가 오류를 남긴다
        _clipLoads.request( clipName, clipPath );
    }

    void SkeletalAnimatorComponent::requestNodeClipLoads( const AnimationGraphAsset& graph )
    {
        for ( const AnimationGraphNode& node : graph._listNode )
        {
            if ( node.hasPoseNode() )
            {
                // 입력 이름은 클립이거나 같은 그래프의 다른 상태다 — 셋에 없는 이름은 `requestClipLoad` 가 건너뛴다.
                for ( const hashed_string& inputName : node._poseNode._listInput )
                {
                    requestClipLoad( inputName );
                }
                continue;
            }
            if ( node.hasBlendSpace() == false )
            {
                requestClipLoad( hashed_string( node._name ) );
                continue;
            }
            for ( const BlendSpace::Sample& sample : node._blendSpace._space.getSamples() )
            {
                requestClipLoad( sample._clipName );
            }
        }
    }

    void SkeletalAnimatorComponent::requestClipLoads()
    {
        (void)_clipLoads.cancel();
        // 그래프를 짓는 것(`applyGraphPlayables`)과 같은 이름을 모은다 — 노드(블렌드 스페이스면 표본), 레이어, 연결 레이어 그래프의 노드. 그래프가 없으면 시작 상태가 곧 클립이다.
        const AnimationGraphAsset& graph = _mainGraph.getGraph();
        requestNodeClipLoads( graph );
        for ( const unique_ptr<GraphInstance>& linked : _listLinkedGraph )
        {
            requestNodeClipLoads( linked->getGraph() );
        }
        for ( const AnimationGraphLayerDef& def : graph._listLayer )
        {
            requestClipLoad( def._clipName );
        }
        if ( graph._listNode.empty() )
        {
            requestClipLoad( _playback._player._current._name ); // 되살린 인스턴스가 이어 갈 클립
            requestClipLoad( _playback._player._next._name );
            requestClipLoad( hashed_string( _initialState ) );
        }
    }

    void SkeletalAnimatorComponent::loadLinkedGraphs()
    {
        _listGraphLayer.clear(); // 슬롯 레이어가 그래프를 빌렸다
        _listLinkedGraph.clear();
        for ( const AnimationLinkedLayerBinding& binding : _listLinkedLayer )
        {
            if ( binding._graphPath.empty() )
                continue; // 비워 둔 슬롯이다
            unique_ptr<GraphInstance> linked = sw::make_unique<GraphInstance>( _clipTable, hashed_string( binding._slot ) );
            // 못 읽으면 빈 그래프로 남고 `rebuildLinkedGraphs` 가 그래프를 쓰지 않게 한다.
            if ( linked->load( binding._graphPath ) == false )
                SW_LOG_ERROR_ID( "SkeletalAnimator.LinkedLayerGraphCouldNot", "Linked layer graph '%#' for slot '%#' could not be loaded", binding._graphPath.c_str(), binding._slot.c_str() );
            _listLinkedGraph.push_back( std::move( linked ) );
        }
    }

    void SkeletalAnimatorComponent::declareParameters()
    {
        // 연결 레이어 그래프도 같은 파라미터 칸을 읽는다 — 선언을 합친다. 같은 이름이 다른 종류면 declare 가 오류를 남긴다.
        vector<AnimationParameterEntry> listDeclared = _mainGraph.getGraph()._listParameter;
        for ( const unique_ptr<GraphInstance>& linked : _listLinkedGraph )
        {
            for ( const AnimationParameterEntry& parameter : linked->getGraph()._listParameter )
            {
                listDeclared.push_back( parameter );
            }
        }
        if ( _parameters.declare( listDeclared ) == false )
            SW_LOG_ERROR_ID( "SkeletalAnimator.ParameterTypeConflict", "'%#': graph '%#' and its linked layer graphs declare a parameter with two types (errors above)", getOwnerName().c_str(), _animationGraphPath.c_str() );
    }

    bool SkeletalAnimatorComponent::finishClipLoadsIfComplete()
    {
        if ( _clipLoads.isWaiting() == false )
            return true;
        if ( _clipLoads.isAnyLoading() )
            return false;
        // 다 끝났다. 읽은 것만 표에 넣는다 — 못 읽은 이름은 그래프를 지을 때(`applyGraphPlayables`) · 재생할 때 오류가 드러난다.
        for ( const PendingClipLoads::Request& request : _clipLoads.takeFinished() )
        {
            shared_ptr<const AnimationClip> clip = request._load.get();
            if ( clip != nullptr )
                _clipTable.add( request._clipName, std::move( clip ) );
        }
        applyGraphPlayables();
        runDeferredPlayback();
        return true;
    }

    void SkeletalAnimatorComponent::runDeferredPlayback()
    {
        const optional<PendingClipLoads::DeferredPlay> deferredPlay = _clipLoads.takeDeferredPlay();
        if ( deferredPlay.has_value() )
        {
            _bPlaybackRestorePending = SW_FALSE;
            (void)crossfade( deferredPlay->_stateName, deferredPlay->_loopMode, deferredPlay->_blend );
        }
        else if ( _clipLoads.takeStartPending() )
        {
            startBeginPlayback();
        }
    }

    void SkeletalAnimatorComponent::onEndPlay()
    {
        if ( _bPlaybackRestorePending == SW_TRUE && isAwaitingRuntimeClip() )
        {
            SW_LOG_ERROR_ID( "SkeletalAnimator.RuntimeClipNeverSet", "'%#': 되살릴 클립 '%#' 을 거는 쪽이 없어 재생을 되돌리지 못했습니다", getOwnerName().c_str(),
                             _playback._player._current._name.c_str() );
        }
        _phaseTaskLink.unlink();
        _restore.close();
        Component::onEndPlay();
    }

    void SkeletalAnimatorComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( SkeletalAnimatorComponent, _animationGraphPath ) )
        {
            const hashed_string state = _mainGraph.getGraphPlayer().getCurrentStateName();
            loadGraph();
            (void)crossfade( state.empty() ? hashed_string( _initialState ) : state, LoopMode::Loop, Duration::zero() );
        }
        else if ( propertyName == SW_PROPERTY_NAME( SkeletalAnimatorComponent, _animationSetPath ) )
        {
            const string path = _animationSetPath.path();
            setAnimationSetPath( path ); // 재생 중이던 상태는 세터가 잇는다
            if ( _mainGraph.getGraphPlayer().getCurrentStateName().empty() )
                (void)crossfade( hashed_string( _initialState ), LoopMode::Loop, Duration::zero() );
        }
        else if ( propertyName == SW_PROPERTY_NAME( SkeletalAnimatorComponent, _blend ) )
        {
            _mainGraph.getGraphPlayer().setDefaultBlendSeconds( _blend );
        }
        else if ( propertyName == SW_PROPERTY_NAME( SkeletalAnimatorComponent, _listLinkedLayer ) )
        {
            refreshLinkedLayers();
        }
    }

    void SkeletalAnimatorComponent::linkToUnit()
    {
        SkeletalMeshComponent*                   pSkeletalMesh = getOwner().getComponent<SkeletalMeshComponent>();
        static constexpr AnimationPhaseTaskTable kPhaseTask =
            AnimationPhaseTaskTable::make<&SkeletalAnimatorComponent::isAnimationActive, &SkeletalAnimatorComponent::getPoseAccess, &SkeletalAnimatorComponent::runAnimationPhase>()
                .with<&AnimationPhaseTaskTable::_assetsReady, &SkeletalAnimatorComponent::finishClipLoadsIfComplete>()
                .with<&AnimationPhaseTaskTable::_prepare, &SkeletalAnimatorComponent::prepareAnimationFrame>()
                .with<&AnimationPhaseTaskTable::_prepareNeeded, &SkeletalAnimatorComponent::isPrepareNeeded>()
                .with<&AnimationPhaseTaskTable::_syncPlayer, &SkeletalAnimatorComponent::findSyncPlayer>()
                .with<&AnimationPhaseTaskTable::_capture, &SkeletalAnimatorComponent::captureAnimationResult>()
                .with<&AnimationPhaseTaskTable::_finish, &SkeletalAnimatorComponent::finishAnimationFrame>()
                .with<&AnimationPhaseTaskTable::_finishNeeded, &SkeletalAnimatorComponent::isFinishNeeded>()
                .withSharedPose<&SkeletalAnimatorComponent::describeSharedPose, &SkeletalAnimatorComponent::findSharedPoseClip>()
                .with<&AnimationPhaseTaskTable::_meshDetached, &SkeletalAnimatorComponent::onAnimationMeshDetached>()
                .with<&AnimationPhaseTaskTable::_debugState, &SkeletalAnimatorComponent::collectDebugState>();
        const bool bChanged = _phaseTaskLink.link( pSkeletalMesh, kPhaseTask, *this );
        if ( bChanged && pSkeletalMesh == nullptr )
            SW_LOG_WARNING_ID( "SkeletalAnimator.SkeletalAnimatorNoSkeletalMeshComponent", "'%#': skeletal animator has no SkeletalMeshComponent on its object", getOwnerName().c_str() );
    }

    void SkeletalAnimatorComponent::loadGraph()
    {
        // 코드가 그래프를 바꿨다 — 시작 때 요청해 둔 로드는 버리고 그 자리에서 다시 읽는다(동기 API). 미룬 시작 재생은 아래 뒤에 한다.
        const bool bWasPending = _clipLoads.cancel();
        loadGraphAssets();
        applyGraphPlayables();
        if ( bWasPending )
            runDeferredPlayback();
    }

    void SkeletalAnimatorComponent::applyGraphPlayables()
    {
        releaseGraphPlayables();
        bool bPlayable = _mainGraph.rebuild( _animationSetPath, _parameters );
        bPlayable      = rebuildLinkedGraphs() && bPlayable;
        bPlayable      = rebuildGraphLayers() && bPlayable;
        if ( bPlayable )
        {
            _mainGraph.bindGraph();
            return;
        }
        // 빠진 것만 빼고 돌지 않는다 — 파일을 못 읽은 그래프와 같이 플레이어에 그래프를 걸지 않는다. 데이터는 남겨 셋을 바꾸면 다시 맞춰 본다.
        SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationGraphNotUsed", "Animation graph '%#' is not used - it names what SkeletalAnimatorComponent cannot play (errors above)", _animationGraphPath.c_str() );
        releaseGraphPlayables();
    }

    bool SkeletalAnimatorComponent::rebuildLinkedGraphs()
    {
        bool bPlayable = true;
        for ( const unique_ptr<GraphInstance>& linked : _listLinkedGraph )
        {
            // 레이어 슬롯을 적지 않은 주 그래프는 채울 곳이 없다. 빠뜨린 자리를 짐작하지 않고 데이터 오류로 알린다.
            const bool bSlotDeclared = ContainerUtil::containsIf( _mainGraph.getGraph()._listLayer, [&linked]( const AnimationGraphLayerDef& def )
            { return def._slotName == linked->getSlot(); } );
            if ( bSlotDeclared == false )
            {
                SW_LOG_ERROR_ID( "SkeletalAnimator.LinkedLayerSlotUnknown", "Linked layer slot '%#' is not in animation graph '%#'", linked->getSlot().c_str(), _animationGraphPath.c_str() );
                bPlayable = false;
            }
            if ( linked->getGraph()._listNode.empty() )
            {
                SW_LOG_ERROR_ID( "SkeletalAnimator.LinkedLayerGraphEmpty", "Linked layer graph '%#' has no states to play", linked->getGraphPath().c_str() );
                bPlayable = false;
                continue;
            }
            if ( linked->getGraph()._listLayer.empty() == false )
            {
                SW_LOG_ERROR_ID( "SkeletalAnimator.LinkedLayerGraphHasLayers", "Linked layer graph '%#' has layers of its own, which a linked layer does not evaluate", linked->getGraphPath().c_str() );
                bPlayable = false;
                continue;
            }
            if ( linked->rebuild( _animationSetPath, _parameters ) == false )
            {
                bPlayable = false;
                continue;
            }
            linked->getGraphPlayer().setDefaultBlendSeconds( _blend );
            linked->bindGraph();
        }
        return bPlayable;
    }

    void SkeletalAnimatorComponent::releaseGraphPlayables()
    {
        _listGraphLayer.clear(); // 슬롯 레이어가 연결 그래프를 빌렸다
        for ( const unique_ptr<GraphInstance>& linked : _listLinkedGraph )
        {
            linked->release();
        }
        _mainGraph.release();
    }

    SkeletalAnimatorComponent::GraphInstance* SkeletalAnimatorComponent::findLinkedGraph( const hashed_string& slot ) const
    {
        for ( const unique_ptr<GraphInstance>& linked : _listLinkedGraph )
        {
            if ( linked->getSlot() == slot && linked->getGraphPlayer().getGraph() != nullptr )
                return linked.get();
        }
        return nullptr;
    }

    bool SkeletalAnimatorComponent::rebuildGraphLayers()
    {
        _listGraphLayer.clear();
        bool                       bPlayable = true;
        const AnimationGraphAsset& graph     = _mainGraph.getGraph();
        for ( const AnimationGraphLayerDef& def : graph._listLayer )
        {
            const bool                                 bSlot = def._slotName.empty() == false;
            const SharedAssetRef<AnimationClip>* const pClip = bSlot ? nullptr : _clipTable.load( def._clipName, _animationSetPath );
            if ( bSlot == false && pClip == nullptr )
            {
                SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationGraphLayerClip", "Animation graph layer '%#' clip '%#' was not found in '%#'", def._name.c_str(), def._clipName.c_str(), _animationSetPath.c_str() );
                bPlayable = false;
                continue;
            }
            LayerState layer{};
            layer._desc._clipName = def._clipName;
            layer._desc._weight   = def._weight;
            layer._desc._blend    = def._blend;
            layer._desc._loopMode = def._loopMode;
            layer._desc._halfLife = def._halfLife;
            layer._pGraphLayer    = &def;
            layer._pBoneMask      = def._maskName.empty() ? nullptr : graph.findBoneMask( def._maskName );
            if ( bSlot )
            {
                // 진입 상태부터 돈다. 비어 있는 슬롯은 레이어만 있고 얹을 포즈가 없다(`applyLayer`).
                layer._pLinkedGraph = findLinkedGraph( def._slotName );
                if ( layer._pLinkedGraph != nullptr )
                    (void)layer._pLinkedGraph->getGraphPlayer().play( hashed_string{}, def._loopMode, Duration::zero() );
            }
            else
            {
                layer._clip = *pClip;
                (void)layer._player.play( layer._clip.get(), def._loopMode, def._clipName );
            }
            _listGraphLayer.push_back( std::move( layer ) );
        }
        return bPlayable;
    }

    void SkeletalAnimatorComponent::refreshLinkedLayers()
    {
        if ( hasBegunPlay() == false )
            return; // 시작이 표를 읽어 짓는다
        loadLinkedGraphs();
        if ( _clipLoads.isWaiting() )
            return; // 시작 때 읽는 중이다 — 다 읽히면 레이어까지 짓는다(`applyGraphPlayables`)
        const bool bPlayable = rebuildLinkedGraphs() && rebuildGraphLayers();
        if ( bPlayable == false )
            SW_LOG_ERROR_ID( "SkeletalAnimator.LinkedLayersNotUsed", "The linked layers of '%#' are not used (errors above)", _animationGraphPath.c_str() );
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void SkeletalAnimatorComponent::setAnimationSetPath( string_view path )
    {
        // 셋은 교체표다(유니티 Animator Override Controller) — 상태 기계는 그대로 두고 내용만 바꾸므로 같은 상태를 같은 위상으로 잇는다.
        AnimationPlayer&    player   = _mainGraph.getGraphPlayer().getPlayer();
        const hashed_string state    = _mainGraph.getGraphPlayer().getCurrentStateName();
        const LoopMode      loopMode = player.getCurrentPlayable() == nullptr ? LoopMode::Loop : player.getCurrentLoopMode();
        const float32       phase    = player.getCurrentPlayable() != nullptr ? player.getCurrentNormalizedTime() : 0.0f;
        const bool          bResume  = state.empty() == false;
        // 플레이어가 빌린 클립 포인터를 먼저 놓고 표를 비운다.
        _mainGraph.getGraphPlayer().stop();
        _animationSetPath = string{ path };
        _clipTable.clearClips();
        _clipTable.loadSet( _animationSetPath );
        // 시작 때 요청해 둔 클립은 옛 셋의 것이다 — 버리고 새 셋에서 그 자리에서 읽는다(동기 API).
        const bool bWasPending = _clipLoads.cancel();
        applyGraphPlayables();
        rebindCodeLayers();
        if ( bWasPending )
            runDeferredPlayback();
        else if ( bResume && crossfade( state, loopMode, Duration::zero() ) )
            player.setNormalizedTime( phase );
        capturePlayback();
    }

    void SkeletalAnimatorComponent::setAnimationSetOverrides( vector<hashed_string>&& listSetPath )
    {
        if ( _clipTable.setOverrides( std::move( listSetPath ) ) == false || hasBegunPlay() == false )
            return; // 시작 전이면 시작이 읽는다
        setAnimationSetPath( string( _animationSetPath.path() ) );
    }

    void SkeletalAnimatorComponent::rebindCodeLayers()
    {
        // 코드 레이어도 클립 이름(슬롯)으로 더했다 — 옛 셋의 클립을 계속 재생하지 않게 새 셋에서 다시 찾는다. 위상은 잇고, 가산 기준은 다음 평가가 새 클립으로 다시 뜬다.
        for ( LayerState& layer : _listLayer )
        {
            const float32 phase = layer._player.getCurrentNormalizedTime();
            layer._player.stop();
            layer._clip.reset();
            layer._maskSkeletonID.reset();
            const SharedAssetRef<AnimationClip>* const pClip = _clipTable.load( layer._desc._clipName, _animationSetPath );
            if ( pClip == nullptr )
            {
                SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationLayerClipNot", "Animation layer clip '%#' was not found in '%#'", layer._desc._clipName.c_str(), _animationSetPath.c_str() );
                continue;
            }
            layer._clip = *pClip;
            (void)layer._player.play( layer._clip.get(), layer._desc._loopMode, layer._desc._clipName );
            layer._player.setNormalizedTime( phase );
        }
    }

    bool SkeletalAnimatorComponent::preloadClipFile( const hashed_string& clipName, const AssetID& clipAssetID )
    {
        if ( clipName.empty() || clipAssetID.isEmpty() )
            return false;
        SharedAssetRef<AnimationClip> clip = SharedAssetCache<AnimationClip>::load( clipAssetID.view() );
        if ( clip == nullptr )
            return false;
        const shared_ptr<const AnimationClip> oldClip = _clipTable.findSnapshot( _clipTable.findClip( clipName ) );
        _clipTable.assign( clipName, clip );
        rebuildForReplacedClip( oldClip.get(), clip.get() );
        return true;
    }

    void SkeletalAnimatorComponent::setClip( const hashed_string& clipName, shared_ptr<const AnimationClip> clip )
    {
        if ( clipName.empty() || clip == nullptr )
            return;
        _mainGraph.getGraphPlayer().stop();
        const shared_ptr<const AnimationClip> oldClip = _clipTable.findSnapshot( _clipTable.findClip( clipName ) );
        const AnimationClip* const            pClip   = clip.get();
        _clipTable.assignRuntimeClip( clipName, SharedAssetRef<AnimationClip>{ std::move( clip ) } );
        rebuildForReplacedClip( oldClip.get(), pClip );
        if ( _bPlaybackRestorePending == SW_TRUE && _clipLoads.isWaiting() == false )
            startBeginPlayback(); // 이 클립을 기다리던 되돌리기
    }

    void SkeletalAnimatorComponent::rebuildForReplacedClip( const AnimationClip* pOldClip, const AnimationClip* pNewClip )
    {
        const bool bReplaced = pOldClip != nullptr && pOldClip != pNewClip;
        if ( bReplaced && _clipLoads.isWaiting() == false ) // 읽는 중이면 지은 것이 아직 없다
            applyGraphPlayables();
    }

    bool SkeletalAnimatorComponent::preloadClip( const hashed_string& clipName )
    {
        return _clipTable.load( clipName, _animationSetPath ) != nullptr;
    }

    bool SkeletalAnimatorComponent::play( const hashed_string& stateName, LoopMode loopMode )
    {
        return crossfade( stateName, loopMode, _blend );
    }

    bool SkeletalAnimatorComponent::crossfade( const hashed_string& stateName, LoopMode loopMode, Duration blendSeconds )
    {
        // 시작 때 요청한 클립을 읽는 중이다 — 그래프가 아직 없으니 재생을 미루고, 다 읽히면 한다(`runDeferredPlayback`). 없는 클립은 그때 오류가 난다.
        if ( _clipLoads.isWaiting() )
        {
            _clipLoads.deferPlay( stateName, loopMode, blendSeconds );
            return true;
        }
        _bPlaybackRestorePending        = SW_FALSE; // 코드가 재생하라고 했다 — 아직 못 되살린 값보다 그것이 이긴다
        const AnimationGraphNode* pNode = stateName.empty() ? _mainGraph.getGraph().findEntryNode() : _mainGraph.getGraph().findNodeByName( stateName.c_str() );
        // 블렌드 스페이스 노드의 표본은 그래프를 읽을 때 읽었다. 가중치와 길이는 지금 파라미터로 맞춰 둔다(길이 0 이면 재생되지 않는다).
        if ( pNode != nullptr && pNode->hasBlendSpace() )
            _mainGraph.updateBlendSpaceWeights( _parameters );
        else if ( pNode == nullptr || pNode->hasPoseNode() == false )                          // 포즈 노드는 그래프를 읽을 때 지었다
            (void)preloadClip( pNode != nullptr ? hashed_string( pNode->_name ) : stateName ); // 못 찾으면 아래 play 가 오류를 남긴다
        const bool bFound = _mainGraph.getGraphPlayer().play( stateName, loopMode, blendSeconds );
        capturePlayback();
        if ( bFound == false && stateName.empty() == false )
            SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationClipNotFound", "Animation clip '%#' was not found in '%#'", stateName.c_str(), _animationSetPath.c_str() );
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
        return bFound;
    }

    bool SkeletalAnimatorComponent::seekCurrentTime( float32 seconds )
    {
        const IAnimationPlayable* pPlaying = _mainGraph.getGraphPlayer().getPlayer().getCurrentPlayable();
        if ( pPlaying == nullptr )
        {
            SW_LOG_ERROR_ID( "SkeletalAnimator.CannotSeekNothingPlaying", "Cannot seek to %# s - nothing is playing", seconds );
            return false;
        }
        const float32 playLength = pPlaying->getPlayLength();
        const bool    bFinite    = MathUtil::isFinite( seconds );
        const bool    bInRange   = 0.0f <= seconds && seconds <= playLength;
        if ( bFinite == false || bInRange == false )
        {
            SW_LOG_ERROR_ID( "SkeletalAnimator.CannotSeekTimeMust", "Cannot seek to %# s - the time must be within 0..%# s", seconds, playLength );
            return false;
        }
        _mainGraph.getGraphPlayer().getPlayer().setCurrentTime( seconds );
        capturePlayback();
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
        return true;
    }

    void SkeletalAnimatorComponent::stop()
    {
        _bPlaybackRestorePending = SW_FALSE;
        _mainGraph.getGraphPlayer().stop();
        capturePlayback();
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    expected<uint32> SkeletalAnimatorComponent::addLayer( const AnimationLayerDef& desc )
    {
        if ( desc._loopMode == LoopMode::PingPong )
        {
            SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationLayerPingPong", "Animation layer '%#' cannot ping-pong; use Once or Loop", desc._clipName.c_str() );
            return unexpected( Error{ Error::Type::InvalidArgument, "the animation layer loop mode must be Once or Loop", desc._clipName.c_str() } );
        }
        const SharedAssetRef<AnimationClip>* const pClip = _clipTable.load( desc._clipName, _animationSetPath );
        if ( pClip == nullptr )
        {
            SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationLayerClipNot", "Animation layer clip '%#' was not found in '%#'", desc._clipName.c_str(), _animationSetPath.c_str() );
            return unexpected( Error{ Error::Type::NotFound, "the animation layer clip was not found", desc._clipName.c_str() } );
        }
        LayerState layer{};
        layer._desc         = desc;
        layer._desc._weight = MathUtil::saturate( desc._weight ); // setLayerWeight 와 같은 제한
        layer._clip         = *pClip;
        (void)layer._player.play( layer._clip.get(), desc._loopMode, desc._clipName );
        _listLayer.push_back( std::move( layer ) );
        capturePlayback();
        return static_cast<uint32>( _listLayer.size() - 1 );
    }

    void SkeletalAnimatorComponent::setLayerWeight( uint32 layerIndex, float32 weight )
    {
        if ( layerIndex >= _listLayer.size() )
            return;
        _listLayer[layerIndex]._desc._weight = MathUtil::saturate( weight );
        // 프레임마다 부르는 쪽(래그돌 움찔)이 있어 이 칸만 비춘다. 읽은 값을 아직 되돌리기 전이면 목록 길이가 달라 다음 비추기에 맡긴다.
        if ( layerIndex < _listCodeLayerPlayback.size() )
            _listCodeLayerPlayback[layerIndex]._desc._weight = _listLayer[layerIndex]._desc._weight;
    }

    void SkeletalAnimatorComponent::restartLayer( uint32 layerIndex )
    {
        if ( layerIndex >= _listLayer.size() )
            return;
        LayerState& layer = _listLayer[layerIndex];
        (void)layer._player.play( layer._clip.get(), layer._desc._loopMode, layer._desc._clipName );
        // 반감기가 있으면 다음 평가가 끊긴 레이어 포즈에서 새 포즈로 이어 간다(얹은 적이 없으면 이어 갈 포즈가 없다).
        layer._bRestartPending = ( layer._desc._halfLife > Duration::zero() && layer._history.findLast() != nullptr ) ? SW_TRUE : SW_FALSE;
        if ( layerIndex < _listCodeLayerPlayback.size() )
            _listCodeLayerPlayback[layerIndex]._playback._player = layer._player.captureState();
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void SkeletalAnimatorComponent::clearLayers()
    {
        _listLayer.clear();
        _listCodeLayerPlayback.clear();
    }

    Subscription SkeletalAnimatorComponent::openSequencerOverride( uint64& outOverrideID )
    {
        return _sequencerOverrides.open( outOverrideID );
    }

    void SkeletalAnimatorComponent::closeSequencerOverride( uint64 overrideID )
    {
        _sequencerOverrides.close( overrideID );
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void SkeletalAnimatorComponent::setSequencerOverride( uint64 overrideID, const SharedAssetRef<AnimationClip>& clip, float32 time, float32 weight )
    {
        const bool bSet = _sequencerOverrides.set( overrideID, clip, time, weight );
        if ( bSet && _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    float32 SkeletalAnimatorComponent::getCurveValue( const hashed_string& curveName ) const
    {
        return _curves.getValue( curveName );
    }

    bool SkeletalAnimatorComponent::describeSharedPose( AnimationSharedPoseRequest& outRequest ) const
    {
        const AnimationPlayer&    player   = _mainGraph.getGraphPlayer().getPlayer();
        const IAnimationPlayable* pPlaying = player.getCurrentPlayable();
        // 끊긴 페이드를 이어 섞는 중 · inertialization · 레이어 · 블렌드 스페이스(파라미터가 캐릭터마다 다르다) · 시퀀서 덮어쓰기는 캐릭터마다 다르다.
        // 반복하지 않는 클립은 시작 시각이 캐릭터마다 달라 칸으로 묶지 않는다. 반복 클립 둘 사이의 페이드는 섞기 묶음으로 나눈다(`AnimationCrowd::joinBlendBucket`).
        const IAnimationPlayable* pNext         = player.getNextPlayable();
        const bool                bLayered      = _listLayer.empty() == false || _listGraphLayer.empty() == false;
        const bool                bNotClip      = pPlaying == nullptr || findBlendSpaceState( pPlaying ) != nullptr || pPlaying->findPoseNode() != nullptr;
        const bool                bNextNotClip  = pNext != nullptr && ( findBlendSpaceState( pNext ) != nullptr || pNext->findPoseNode() != nullptr || player.getNextLoopMode() != LoopMode::Loop );
        const bool                bNotShareable = bNotClip || bNextNotClip || _poseTransition.isActive() || player.getCurrentLoopMode() != LoopMode::Loop || bLayered ||
                                                  _sequencerOverrides.isBlending();
        if ( bNotShareable )
            return false;
        outRequest._pClip             = static_cast<const AnimationClip*>( pPlaying );
        outRequest._time              = player.getCurrentTime();
        outRequest._playRate          = _playRate;
        outRequest._bAnchorRootMotion = _bExtractRootMotion;
        outRequest._pNextClip         = static_cast<const AnimationClip*>( pNext );
        outRequest._nextTime          = pNext != nullptr ? player.getNextTime() : 0.0f;
        outRequest._blendAlpha        = pNext != nullptr ? player.getBlendAlpha() : 0.0f;
        outRequest._fade              = pNext != nullptr ? player.getFadeDuration() : Duration::zero();
        return true;
    }

    bool SkeletalAnimatorComponent::isAnimationActive() const
    {
        const bool bPlaying = _mainGraph.getGraphPlayer().getPlayer().getCurrentPlayable() != nullptr;
        const bool bLayered = _listLayer.empty() == false || _listGraphLayer.empty() == false;
        return bPlaying || bLayered || _sequencerOverrides.isBlending();
    }

    void SkeletalAnimatorComponent::appendPlayerPlayables( const AnimationPlayer& player, vector<const IAnimationPlayable*>& inoutListPlayable ) const
    {
        for ( const IAnimationPlayable* pPlayable : { player.getCurrentPlayable(), player.getNextPlayable() } )
        {
            if ( pPlayable == nullptr )
                continue;
            inoutListPlayable.push_back( pPlayable );
            // 블렌드 스페이스 상태의 알림은 표본 클립이 출처다 — 그 클립이 빠지면 받는 쪽이 열린 구간 알림을 닫는다.
            const BlendSpaceState* pState = findBlendSpaceState( pPlayable );
            if ( pState != nullptr )
                pState->appendNotifySources( inoutListPlayable );
        }
    }

    void SkeletalAnimatorComponent::collectActivePlayables( vector<const IAnimationPlayable*>& outListPlayable ) const
    {
        outListPlayable.clear();
        appendPlayerPlayables( _mainGraph.getGraphPlayer().getPlayer(), outListPlayable );
        for ( const LayerState& layer : _listGraphLayer )
        {
            if ( layer._pLinkedGraph != nullptr )
                appendPlayerPlayables( layer._pLinkedGraph->getGraphPlayer().getPlayer(), outListPlayable );
            if ( layer._clip != nullptr )
                outListPlayable.push_back( layer._clip.get() );
        }
        for ( const LayerState& layer : _listLayer )
        {
            if ( layer._clip != nullptr )
                outListPlayable.push_back( layer._clip.get() );
        }
    }

    void SkeletalAnimatorComponent::dispatchNotifies()
    {
        if ( _notifyDispatch.getListener() == nullptr )
            return;
        collectActivePlayables( _listActivePlayable );
        _notifyDispatch.dispatch( vector_reference<const IAnimationPlayable* const>{ _listActivePlayable.data(), _listActivePlayable.size() }, _lastDeltaSeconds, false, false );
    }

    Subscription SkeletalAnimatorComponent::registerRootMotionModifier( IRootMotionModifier* pModifier )
    {
        // 수정자는 캐릭터 하나에 붙은 컴포넌트가 하나씩 올린다(수 개 이하). 호출 순서가 등록 순서라 vector 를 둔다. 구독 하나가 등록 하나다.
        if ( pModifier == nullptr )
            return {};
        _listRootMotionModifier.push_back( pModifier );
        return _rootMotionModifierSubscriptionTarget.makeSubscription( pModifier );
    }

    void SkeletalAnimatorComponent::applyRootMotion( SkeletalMeshComponent& skeletalMesh )
    {
        // 루트 모션은 오브젝트 트랜스폼에 쓴다 — 게임 스레드에서, 모든 단계가 끝난 뒤다(아래 트랜스폼 플러시가 반영한다).
        if ( _bExtractRootMotion == SW_FALSE )
            return;
        SceneComponent* pRoot = skeletalMesh.getOwner().getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return;
        // 움직임은 캐릭터 공간(루트 본의 부모 = 모델 공간)의 값이다 — 오브젝트의 월드 회전 · 배율로 돌려 월드 이동으로 바꾼다.
        const AnimationPlayer&    player   = _mainGraph.getGraphPlayer().getPlayer();
        const AnimationTimeStep&  step     = player.getCurrentStep();
        const IAnimationPlayable* pPlaying = player.getCurrentPlayable();
        // 포즈 노드 · 블렌드 스페이스 상태가 아니면 클립이다(`GraphInstance::findPlayable`). 그 둘은 걸음 시각이 클립 시각이 아니라 싣지 않는다.
        const bool      bPlayingClip = pPlaying != nullptr && pPlaying->findPoseNode() == nullptr && findBlendSpaceState( pPlaying ) == nullptr;
        RootMotionFrame frame{};
        frame._worldTranslation = float3::transformVector( _rootMotionDelta._translation, pRoot->getWorldMatrix() );
        frame._rotation         = _rootMotionDelta._rotation;
        frame._pClip            = bPlayingClip ? static_cast<const AnimationClip*>( pPlaying ) : nullptr;
        frame._previousClipTime = step._previousTime;
        frame._clipTime         = step._currentTime;
        frame._deltaSeconds     = _lastDeltaSeconds;
        frame._bClipWrapped     = step._wrapCount > 0 ? SW_TRUE : SW_FALSE;
        for ( IRootMotionModifier* pModifier : _listRootMotionModifier )
        {
            pModifier->modifyRootMotion( *this, frame );
        }

        const bool bMoves = frame._worldTranslation.getLengthSquared() > 0.0f;
        if ( bMoves )
        {
            CharacterControllerComponent* pController =
                _bRootMotionThroughController == SW_TRUE ? skeletalMesh.getOwner().getComponent<CharacterControllerComponent>() : nullptr;
            if ( pController != nullptr && pController->hasBegunPlay() )
                pController->addRootMotionDisplacement( frame._worldTranslation );
            else
                pRoot->setWorldPosition( pRoot->getWorldPosition() + frame._worldTranslation );
        }
        if ( frame._rotation != quaternion::Identity )
        {
            const quaternion turned = ( quaternion::makeFromYawPitchRoll( pRoot->getLocalRotation() ) * frame._rotation ).normalized();
            pRoot->setLocalRotation( turned.getEulerAngles() );
        }
    }

    void SkeletalAnimatorComponent::advanceTime( const AnimationFrameContext& context )
    {
        const float32 deltaSeconds = context._deltaSeconds * _playRate;
        _lastDeltaSeconds          = deltaSeconds;
        // 지난 프레임에 포즈가 화면에 보이지 않았거나(화면 밖 · 숨김 · 군중 묶음이 대신 냈다) 쉬어서 시간 단계가 끊겼으면, 기록한 포즈는 아무도 보지 않은 옛 포즈다.
        // 다음 전이가 거기서 출발하면 다시 보일 때 옛 포즈로 튄다 — 무효로 표시해 새 포즈에서 바로 시작한다.
        const bool bHistoryBroken = _bPoseShownThisFrame == SW_FALSE || context._frameIndex != _lastTimeFrameIndex + 1;
        _lastTimeFrameIndex       = context._frameIndex;
        // 포즈를 만들지 않아도 화면 안이면 지난 포즈(또는 그 보간)가 그대로 보인다(LOD 주기). 만들면 `populateBasePose` 가 참으로 둔다.
        _bPoseShownThisFrame = context._bPoseNeeded == SW_FALSE && context._bOnScreen == SW_TRUE ? SW_TRUE : SW_FALSE;
        for ( vector<LayerState>* pListLayer : { &_listGraphLayer, &_listLayer } )
        {
            for ( LayerState& layer : *pListLayer )
            {
                layer._history.advance( deltaSeconds );
                if ( bHistoryBroken )
                    layer._history.invalidate();
            }
        }
        vector<AnimationFiredNotify>* const pListFired = _notifyDispatch.beginFrame();
        updateLODFades( context._deltaSeconds );
        _mainGraph.advance( deltaSeconds, _parameters, pListFired );
        for ( LayerState& layer : _listGraphLayer )
        {
            if ( layer._pGraphLayer->_weightParameter.empty() == false )
                layer._desc._weight = MathUtil::saturate( _parameters.getValueByName( layer._pGraphLayer->_weightParameter ) );
            if ( layer._pLinkedGraph != nullptr )
            {
                layer._pLinkedGraph->advance( deltaSeconds, _parameters, pListFired );
                continue;
            }
            layer._player.update( deltaSeconds, pListFired );
        }
        for ( LayerState& layer : _listLayer )
        {
            layer._player.update( deltaSeconds, pListFired );
        }

        const AnimationPlayer& player = _mainGraph.getGraphPlayer().getPlayer();
        _poseTransition.advance( player, deltaSeconds, bHistoryBroken );

        const IAnimationPlayable* pCurrent = player.getCurrentPlayable();
        const IAnimationPlayable* pNext    = player.getNextPlayable();
        const float32             alpha    = player.getBlendAlpha();

        // 루트 모션 — 두 칸의 움직임을 섞임 가중치로 섞는다.
        _rootMotionDelta = BoneTransform{};
        if ( _bExtractRootMotion == SW_TRUE && pCurrent != nullptr )
        {
            _rootMotionDelta = computePlayableRootMotion( *pCurrent, player.getCurrentStep() );
            if ( pNext != nullptr )
                _rootMotionDelta = BoneTransform::blend( _rootMotionDelta, computePlayableRootMotion( *pNext, player.getNextStep() ), alpha );
        }

        // 커브 — 두 칸의 값을 섞는다. 한쪽에만 있는 커브는 그쪽 가중치만큼입니다.
        _curves.clear();
        if ( pCurrent != nullptr )
            accumulatePlayableCurves( *pCurrent, player.getCurrentTime(), 1.0f - alpha );
        if ( pNext != nullptr )
            accumulatePlayableCurves( *pNext, player.getNextTime(), alpha );
    }

    void SkeletalAnimatorComponent::updateLODFades( float32 deltaSeconds )
    {
        const AnimationLODState lodState = _phaseTaskLink.findSkeletalMesh() != nullptr ? _phaseTaskLink.findSkeletalMesh()->getAnimationLODState() : AnimationLODState{};
        for ( LayerState& layer : _listGraphLayer )
        {
            layer._lodFade.update( lodState.isNodeOn( layer._pGraphLayer->_maxLODGrade ), deltaSeconds, lodState._nodeFade );
        }
        _mainGraph.updateLODFades( lodState, deltaSeconds );
        for ( const unique_ptr<GraphInstance>& linked : _listLinkedGraph )
        {
            linked->updateLODFades( lodState, deltaSeconds );
        }
    }

    void SkeletalAnimatorComponent::sampleClipIntoPose( const AnimationClip& clip, float32 time, const Skeleton& skeleton, Pose& inoutPose, const uint8* pBoneMask )
    {
        const vector<optional<uint32>>& listTrackToBone = _clipTable.getOrCreateTrackMap( clip, skeleton );
        // 본 LOD — 빠진 본의 트랙은 코덱이 풀지 않고(ACL 트랙 건너뛰기) 포즈에도 옮기지 않는다(레퍼런스로 부모를 따른다).
        const uint8* pTrackMask = nullptr;
        if ( pBoneMask != nullptr )
        {
            const size_t trackCount = listTrackToBone.size();
            _listScratchTrackMask.resize( trackCount );
            const optional<uint32>* const pTrackBone = listTrackToBone.data();
            uint8* const                  pMask      = _listScratchTrackMask.data();
            for ( size_t trackIndex = 0; trackIndex < trackCount; ++trackIndex )
            {
                const optional<uint32> boneIndex = pTrackBone[trackIndex];
                pMask[trackIndex]                = ( boneIndex.has_value() && pBoneMask[*boneIndex] != 0 ) ? SW_TRUE : SW_FALSE;
            }
            pTrackMask = pMask;
        }
        (void)clip.samplePose( skeleton, time, listTrackToBone, inoutPose, _scratchTrackPose, _bExtractRootMotion == SW_TRUE, pTrackMask );
    }

    void SkeletalAnimatorComponent::refreshLayerMask( LayerState& layer, const Skeleton& skeleton )
    {
        if ( layer._maskSkeletonID == skeleton.getContentID() )
            return;
        layer._maskSkeletonID  = skeleton.getContentID();
        const uint32 boneCount = skeleton.getBoneCount();
        if ( layer._pBoneMask != nullptr )
        {
            // 데이터 마스크(roots 퍼뜨림 + bones 예외)다. 스켈레톤에 없는 본을 가리키면 모두 0 이라 이 레이어는 아무것도 바꾸지 않는다.
            if ( layer._pBoneMask->tryComputeBoneWeights( skeleton, layer._listBoneWeight ) == false )
                SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationGraphLayerOff", "Animation graph layer '%#' is off: bone mask '%#' does not fit the skeleton", layer._pGraphLayer->_name.c_str(), layer._pBoneMask->_name.c_str() );
        }
        else
        {
            layer._listBoneWeight.assign( boneCount, layer._desc._maskRootBone.empty() ? 1.0f : 0.0f );
            const optional<uint32> maskRoot = layer._desc._maskRootBone.empty() ? optional<uint32>{} : skeleton.findBoneIndex( layer._desc._maskRootBone );
            if ( layer._desc._maskRootBone.empty() == false && maskRoot.has_value() == false )
                SW_LOG_ERROR_ID( "SkeletalAnimator.AnimationLayerMaskBone", "Animation layer mask bone '%#' is not in the skeleton", layer._desc._maskRootBone.c_str() );
            // 부모가 앞에 있으므로 한 번 훑으면 마스크 본의 자손이 모두 1 이 된다.
            for ( uint32 boneIndex = 0; maskRoot.has_value() && boneIndex < boneCount; ++boneIndex )
            {
                const int32 parentIndex          = skeleton.getBone( boneIndex )._parentIndex;
                const bool  bInMask              = boneIndex == *maskRoot || ( parentIndex >= 0 && layer._listBoneWeight[static_cast<uint32>( parentIndex )] > 0.0f );
                layer._listBoneWeight[boneIndex] = bInMask ? 1.0f : 0.0f;
            }
        }
        // 가산 기준은 레이어 클립의 시각 0 본 포즈다. 연결 레이어는 클립 하나가 아니므로 스켈레톤의 기준 포즈다.
        layer._additiveReference.setToReference( skeleton );
        if ( layer._clip != nullptr )
            sampleClipIntoPose( *layer._clip, 0.0f, skeleton, layer._additiveReference );
    }

    const SkeletalAnimatorComponent::BlendSpaceState* SkeletalAnimatorComponent::findBlendSpaceState( const IAnimationPlayable* pPlayable ) const
    {
        const BlendSpaceState* pState = _mainGraph.findBlendSpaceState( pPlayable );
        for ( size_t linkedIndex = 0; pState == nullptr && linkedIndex < _listLinkedGraph.size(); ++linkedIndex )
        {
            pState = _listLinkedGraph[linkedIndex]->findBlendSpaceState( pPlayable );
        }
        return pState;
    }

    void SkeletalAnimatorComponent::samplePlayerIntoPose( const AnimationPlayer& player, const Skeleton& skeleton, Pose& inoutPose, Pose& scratchPose, const uint8* pBoneMask )
    {
        // 지금 칸을 들어온 포즈 위에 샘플하고, 페이드 중이면 다음 칸을 따로 샘플해 섞는다.
        const IAnimationPlayable* pCurrent = player.getCurrentPlayable();
        if ( pCurrent != nullptr )
            samplePlayableIntoPose( *pCurrent, player.getCurrentTime(), skeleton, inoutPose, pBoneMask );
        const IAnimationPlayable* pNext = player.getNextPlayable();
        if ( pNext == nullptr )
            return;
        scratchPose.setToReference( skeleton );
        samplePlayableIntoPose( *pNext, player.getNextTime(), skeleton, scratchPose, pBoneMask );
        Pose::blend( inoutPose, scratchPose, player.getBlendAlpha(), inoutPose );
    }

    void SkeletalAnimatorComponent::samplePlayableIntoPose( const IAnimationPlayable& playable, float32 time, const Skeleton& skeleton, Pose& inoutPose, const uint8* pBoneMask )
    {
        const IAnimationPoseNode* pPoseNode = playable.findPoseNode();
        if ( pPoseNode != nullptr )
        {
            PoseNodeSampler     sampler( *this, skeleton, pBoneMask );
            AnimationPoseParams params;
            params._pSampler          = &sampler;
            params._pParameter        = &_parameters;
            params._pSkeleton         = &skeleton;
            params._pListMirroredBone = _pListMirroredBone;
            (void)pPoseNode->evaluatePose( params, time, inoutPose ); // 못 하면 노드가 오류를 남겼고 포즈는 들어온 그대로다
            return;
        }
        const BlendSpaceState* pState = findBlendSpaceState( &playable );
        if ( pState == nullptr )
        {
            // 이 애니메이터가 상태 기계에 주는 재생할 것은 포즈 노드 · 블렌드 스페이스 상태가 아니면 클립뿐이다(`GraphInstance::findPlayable`).
            sampleClipIntoPose( static_cast<const AnimationClip&>( playable ), time, skeleton, inoutPose, pBoneMask );
            return;
        }
        const uint32 sampleCount = pState->getSampleCount();
        if ( _listScratchSamplePose.size() < sampleCount )
            _listScratchSamplePose.resize( sampleCount );
        _listScratchSamplePosePointer.clear();
        _listScratchSampleWeight.clear();
        // 가중치가 0 인 표본은 샘플하지 않는다(1D 는 많아야 둘, 2D 는 삼각형이라 많아야 셋).
        pState->forEachActiveSample( [&]( uint32 sampleIndex, float32 weight )
        {
            Pose& samplePose = _listScratchSamplePose[sampleIndex];
            samplePose.setToReference( skeleton );
            sampleClipIntoPose( pState->getSampleClip( sampleIndex ), pState->computeSampleTime( sampleIndex, time ), skeleton, samplePose, pBoneMask );
            _listScratchSamplePosePointer.push_back( &samplePose );
            _listScratchSampleWeight.push_back( weight );
        } );
        if ( _listScratchSamplePosePointer.empty() )
            return;
        Pose::blendWeighted( _listScratchSamplePosePointer.data(), _listScratchSampleWeight.data(), static_cast<uint32>( _listScratchSamplePosePointer.size() ), inoutPose );
    }

    BoneTransform SkeletalAnimatorComponent::computePlayableRootMotion( const IAnimationPlayable& playable, const AnimationTimeStep& step ) const
    {
        // 포즈 노드는 입력마다 그 입력의 시각 구간으로 옮겨 다시 묻고 자기 규칙으로 합친다(섞기 · 비추기 · 섹션 잇기).
        const IAnimationPoseNode* pPoseNode = playable.findPoseNode();
        if ( pPoseNode != nullptr )
            return pPoseNode->computeRootMotion( _parameters, step, PoseNodeRootMotionSource( *this ) );
        const BlendSpaceState* pState = findBlendSpaceState( &playable );
        if ( pState == nullptr )
            return static_cast<const AnimationClip&>( playable ).computeRootMotionDelta( step );
        // 표본마다 같은 위상 구간의 움직임을 구해 가중치로 섞는다(누적 평균: 앞의 합과 새 값을 새 가중치의 몫만큼).
        BoneTransform result{};
        float32       accumulatedWeight = 0.0f;
        pState->forEachActiveSample( [&]( uint32 sampleIndex, float32 weight )
        {
            const BoneTransform delta = pState->getSampleClip( sampleIndex ).computeRootMotionDelta( pState->computeSampleStep( sampleIndex, step ) );
            accumulatedWeight += weight;
            result = BoneTransform::blend( result, delta, weight / accumulatedWeight );
        } );
        return result;
    }

    void SkeletalAnimatorComponent::accumulatePlayableCurves( const IAnimationPlayable& playable, float32 time, float32 weight )
    {
        PlayableClipSink sink( *this, [this]( const AnimationClip& clip, float32 clipTime, float32 clipWeight )
        {
            accumulateClipCurves( clip, clipTime, clipWeight );
        } );
        sink.accumulateCurves( playable, time, weight );
    }

    void SkeletalAnimatorComponent::accumulateClipCurves( const AnimationClip& clip, float32 time, float32 weight )
    {
        for ( const AnimationClipCurve& curve : clip.getCurves() )
        {
            _curves.add( curve._name, curve.evaluate( time ) * weight );
        }
    }

    void SkeletalAnimatorComponent::applyLayer( LayerState& layer, const SkeletalMeshComponent& skeletalMesh, Pose& inoutPose, const uint8* pBoneMask )
    {
        // inertialization 의 시간은 가중치가 0 이어도 흐른다(다시 켰을 때 오래된 오프셋이 남지 않게).
        layer._inertializer.update( _lastDeltaSeconds );
        // 비어 있는 슬롯 · 재생할 것이 없는 연결 그래프는 얹을 포즈가 없다 — 기준 포즈를 덮어 쓰지 않는다.
        const bool    bLinkedPose = layer._pLinkedGraph != nullptr && layer._pLinkedGraph->getGraphPlayer().getPlayer().getCurrentPlayable() != nullptr;
        const float32 weight      = layer.computeAppliedWeight(); // LOD 로 다 꺼진 레이어는 샘플하지 않는다
        const bool    bNoPose     = layer._clip == nullptr && bLinkedPose == false;
        // 외형을 입기 전의 암묵 스켈레톤에는 마스크가 가리키는 본이 없다 — 데이터 스켈레톤을 받으면 얹는다.
        const bool bAwaitingSkeleton = layer.isMasked() && skeletalMesh.hasDataSkeleton() == false;
        const bool bNothingToApply   = bNoPose || bAwaitingSkeleton;
        if ( bNothingToApply || weight <= 0.0f )
        {
            layer._history.invalidate(); // 얹지 않은 프레임이다 — 다시 켰을 때 옛 레이어 포즈에서 출발하지 않는다
            return;
        }
        const Skeleton& skeleton = skeletalMesh.getSkeleton();
        refreshLayerMask( layer, skeleton );
        _scratchLayerPose.setToReference( skeleton );
        if ( bLinkedPose )
            samplePlayerIntoPose( layer._pLinkedGraph->getGraphPlayer().getPlayer(), skeleton, _scratchLayerPose, _scratchLinkedPose, pBoneMask );
        else
            sampleClipIntoPose( *layer._clip, layer._player.getCurrentTime(), skeleton, _scratchLayerPose, pBoneMask );
        if ( layer._desc._halfLife > Duration::zero() )
        {
            if ( layer._bRestartPending == SW_TRUE )
            {
                // 출발은 끊기기 직전에 화면에 얹힌 레이어 포즈(와 그 전 기록), 도착은 다시 시작한 첫 포즈다.
                layer._history.beginInertialization( layer._inertializer, _scratchLayerPose, layer._desc._halfLife );
                layer._bRestartPending = SW_FALSE;
            }
            layer._inertializer.apply( _scratchLayerPose );
            layer._history.record( _scratchLayerPose );
        }
        if ( layer._desc._blend != AnimationLayerBlend::Additive )
        {
            if ( layer._desc._blend == AnimationLayerBlend::OverrideMeshSpace )
                alignMaskRootsInMeshSpace( skeleton, inoutPose, layer._listBoneWeight.data(), _scratchLayerPose );
            Pose::blendMasked( inoutPose, _scratchLayerPose, weight, layer._listBoneWeight.data(), inoutPose );
        }
        else
        {
            Pose::makeAdditive( _scratchLayerPose, layer._additiveReference, _scratchPose );
            inoutPose.applyAdditive( _scratchPose, weight, layer._listBoneWeight.data() );
        }
    }

    void SkeletalAnimatorComponent::alignMaskRootsInMeshSpace( const Skeleton& skeleton, const Pose& basePose, const float32* pBoneWeight, Pose& inoutLayerPose )
    {
        const vector<int32>& listParent = skeleton.getParentIndices();
        // 레이어의 루트(움직임 · 방향 뼈)는 기준 포즈의 것으로 잰다 — 레이어는 몸의 방향을 바꾸지 않는다(클립이 루트에 담은 요가 상체를 옆으로 돌리지 않게).
        if ( inoutLayerPose.getBoneCount() > 0 && basePose.getBoneCount() > 0 )
            inoutLayerPose.setBoneTransform( 0, basePose.getBoneTransform( 0 ) );
        basePose.computeModelSpace( listParent, _listBaseModelScratch );
        inoutLayerPose.computeModelSpace( listParent, _listLayerModelScratch );
        const uint32       boneCount = MathUtil::min( inoutLayerPose.getBoneCount(), static_cast<uint32>( _listBaseModelScratch.size() ) );
        const int32* const pParent   = listParent.data(); // 유닛들이 함께 읽는 표라 본마다 `vector` 를 다시 읽지 않는다(`Pose.cpp` 머리 주석)
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const int32 parentIndex = pParent[boneIndex];
            const bool  bMaskRoot   = pBoneWeight[boneIndex] > 0.0f && ( parentIndex < 0 || pBoneWeight[static_cast<uint32>( parentIndex )] <= 0.0f );
            if ( bMaskRoot == false || parentIndex < 0 )
                continue;
            // 행벡터 규약(모델 = 로컬 × 부모 모델) — 레이어의 메시 공간 방향을 기준 포즈의 부모 아래에 놓는 로컬이다. 회전만 바꾼다(뼈 길이 · 스케일은 레이어 그대로).
            const float4x4 local = _listLayerModelScratch[boneIndex] * _listBaseModelScratch[static_cast<uint32>( parentIndex )].inverseAffine();
            float3         scale;
            quaternion     rotation;
            float3         translation;
            if ( local.decomposeLossy( scale, rotation, translation ) == false )
                continue;
            BoneTransform transform = inoutLayerPose.getBoneTransform( boneIndex );
            transform._rotation     = rotation.normalized();
            inoutLayerPose.setBoneTransform( boneIndex, transform );
        }
    }

    void SkeletalAnimatorComponent::populateBasePose( SkeletalMeshComponent& skeletalMesh )
    {
        const Skeleton&        skeleton = skeletalMesh.getSkeleton();
        Pose&                  pose     = skeletalMesh.getLocalPose();
        const AnimationPlayer& player   = _mainGraph.getGraphPlayer().getPlayer();
        const uint8*           pMask    = skeletalMesh.findBoneLODMask();
        _pListMirroredBone              = skeletalMesh.getOrCreateMirroredBones(); // 포즈 노드 `Mirror` 가 받는다 — 표가 없으면 nullptr 이고 노드가 오류를 남긴다

        // pose 는 유닛이 레퍼런스(또는 리더 포즈)로 채워 둔 상태다.
        samplePlayerIntoPose( player, skeleton, pose, _scratchPose, pMask );
        _poseTransition.apply( player, pose );
        _bPoseShownThisFrame = SW_TRUE;

        // 그래프 레이어(데이터)를 먼저, 코드 레이어(게임이 그 위에 덮는 것)를 나중에 얹는다.
        for ( LayerState& layer : _listGraphLayer )
        {
            applyLayer( layer, skeletalMesh, pose, pMask );
        }
        for ( LayerState& layer : _listLayer )
        {
            applyLayer( layer, skeletalMesh, pose, pMask );
        }

        // 겹친 시퀀서 덮어쓰기는 먼저 가중치 비율로 서로 섞고 합(1 까지)만큼 아래 포즈를 덮는다. 하나씩 차례로 덮으면 크로스페이드 가운데에서 아래 포즈가 비친다
        // (언리얼 · 유니티의 구간 겹침도 가중치를 정규화한다).
        float32 totalWeight = 0.0f;
        for ( const SequencerOverrideStack::Entry& entry : _sequencerOverrides.getEntries() )
        {
            if ( entry._weight <= 0.0f )
                continue;
            _scratchPose.setToReference( skeleton );
            sampleClipIntoPose( *entry._clip, entry._time, skeleton, _scratchPose, pMask );
            if ( totalWeight <= 0.0f )
                _scratchLayerPose.setToReference( skeleton );
            totalWeight += entry._weight;
            Pose::blend( _scratchLayerPose, _scratchPose, entry._weight / totalWeight, _scratchLayerPose );
        }
        if ( totalWeight > 0.0f )
            Pose::blend( pose, _scratchLayerPose, MathUtil::saturate( totalWeight ), pose );

        // 모프 타깃 커브 — 이름이 그리는 메시의 모프 타깃과 같은 커브는 그 가중치가 된다(임포트가 glTF weights 채널을 타깃 이름의 커브로 싣는다).
        if ( skeletalMesh.getMorphTargetCount() == 0 )
            return;
        const vector<hashed_string>& listCurveName  = _curves.getNames();
        const vector<float32>&       listCurveValue = _curves.getValues();
        for ( size_t curveIndex = 0; curveIndex < listCurveName.size(); ++curveIndex )
        {
            // 모프 타깃이 아닌 커브(일반 애니메이션 커브)는 없음이 정상이다.
            const optional<uint32> targetIndex = skeletalMesh.findMorphTargetIndex( listCurveName[curveIndex] );
            if ( targetIndex.has_value() )
                skeletalMesh.addMorphWeight( *targetIndex, listCurveValue[curveIndex] );
        }
    }
} // namespace sw
