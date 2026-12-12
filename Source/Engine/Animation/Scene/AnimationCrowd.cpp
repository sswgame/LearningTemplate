#include "pch.h"

#include "Engine/Animation/Scene/AnimationCrowd.h"

#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Scene/MeshVertexAnimationBaker.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/FrameTimeBudget.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AnimationCrowdInternal
        {
            /** @brief 묶음 평가를 워커에 나누는 잡입니다. */
            struct EvaluateJob
            {
                AnimationCrowdBucket* const* _ppBucket{ nullptr };
                float64                      _clock{ 0.0 };

                void runRange( uint32 start, uint32 end ) const
                {
                    for ( uint32 index = start; index < end; ++index )
                    {
                        _ppBucket[index]->evaluate( _clock );
                    }
                }
            };

            /** @brief 묶음 하나가 본 수십 개의 샘플 · 팔레트라 이 수 이상이면 나눈다. */
            static constexpr uint32 kParallelBucketCount = 8;

            /** @brief 0 이상 @p period 미만으로 감습니다. */
            static float64 wrap( float64 value, float64 period ) { return value - MathUtil::floor( value / period ) * period; }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool AnimationCrowdSettings::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        XMLDocument       document;
        XMLNode           root;
        ValidationContext context( sourceLabel );
        const bool        bLoaded = loadFromRoot( XMLReadUtil::parseRoot( document, xml, sourceLabel, "AnimationCrowdSettings", root ), root, context );
        (void)context.report();
        return bLoaded;
    }

    bool AnimationCrowdSettings::loadFromRoot( XMLRootStatus status, const XMLNode& root, ValidationContext& context )
    {
        if ( status != XMLRootStatus::Found )
        {
            context.addError( "AnimationCrowd.AnimationCrowdSettingsMalformed", "malformed XML (expected an <AnimationCrowdSettings> root)" );
            return false;
        }
        return StagedRead::into( *this, [&]( AnimationCrowdSettings& staged )
        { return staged.parseRoot( root, context ); } );
    }

    bool AnimationCrowdSettings::loadFromAsset( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        string            text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "AnimationCrowd.AnimationCrowdSettingsCould", "Animation crowd settings '%#' could not be read", path );
            return false;
        }
        XMLDocument       document;
        XMLNode           root;
        ValidationContext context( path );
        const bool        bLoaded = loadFromRoot( XMLReadUtil::parseAssetRoot( document, text, assetID, "AnimationCrowdSettings", root ), root, context );
        (void)context.report();
        return bLoaded;
    }

    bool AnimationCrowdSettings::parseRoot( const XMLNode& root, ValidationContext& context )
    {
        // 셋 다 필수다. 범위 밖 값은 자르지 않고 거절한다(칸 · 범위는 PROPERTY 가 정본이다).
        auto [settings, bRead] = XMLFields::readProperties<AnimationCrowdSettings>( root, context );
        *this                  = std::move( settings );
        return bRead && root.reportUnknownChildren( nullptr, 0, context );
    }

    AnimationCrowdBucket::AnimationCrowdBucket( const AnimationCrowdBucketKey& key, shared_ptr<const Skeleton> skeleton, shared_ptr<const AnimationClip> clip,
                                                shared_ptr<const AnimationClip> nextClip, shared_ptr<Mesh> mesh )
        : _key{ key }
        , _skeleton{ std::move( skeleton ) }
        , _clip{ std::move( clip ) }
        , _nextClip{ std::move( nextClip ) }
        , _mesh{ std::move( mesh ) }
        , _listTrackToBone{}
        , _listNextTrackToBone{}
        , _localPose{}
        , _nextPose{}
        , _scratchTrackPose{}
        , _listModelSpace{}
        , _listSkinPalette{}
        , _idleStartTime{ 0.0 }
        , _variationSpan{ 0.0 }
        , _blendStartClock{ 0.0 }
        , _nextStartTime{ 0.0f }
        , _blendAlpha{ 0.0f }
        , _memberCount{ 0 }
        , _visibleMemberCount{ 0 }
        , _referenceCount{ 0 }
        , _evaluationCount{ 0 }
    {
        // 오류는 함수가 남겼고 있는 본은 재생한다.
        (void)_clip->makeTrackToBoneMap( *_skeleton, _listTrackToBone );
        if ( _nextClip != nullptr )
            (void)_nextClip->makeTrackToBoneMap( *_skeleton, _listNextTrackToBone );
        _localPose.setToReference( *_skeleton );
        _localPose.computeModelSpace( _skeleton->getParentIndices(), _listModelSpace );
        refreshSkinPalette();
    }

    void AnimationCrowdBucket::refreshSkinPalette()
    {
        if ( _mesh != nullptr )
            Pose::computeSkinPalette( _mesh->getSkinBinding()._listInverseBind, _listModelSpace, _listSkinPalette );
    }

    float32 AnimationCrowdBucket::computeTime( float64 clock ) const
    {
        const float64 duration = static_cast<float64>( _clip->getPlayLength() );
        if ( duration <= 0.0 )
            return 0.0f;
        return static_cast<float32>( AnimationCrowdInternal::wrap( clock * static_cast<float64>( _key._playRate ) + static_cast<float64>( _key._variation ) * _variationSpan,
                                                                   duration ) );
    }

    float32 AnimationCrowdBucket::computeNextTime( float64 clock ) const
    {
        const float64 duration = _nextClip != nullptr ? static_cast<float64>( _nextClip->getPlayLength() ) : 0.0;
        if ( duration <= 0.0 )
            return 0.0f;
        const float64 elapsed = ( clock - _blendStartClock ) * static_cast<float64>( _key._playRate );
        return static_cast<float32>( AnimationCrowdInternal::wrap( static_cast<float64>( _nextStartTime ) + elapsed, duration ) );
    }

    void AnimationCrowdBucket::evaluate( float64 clock )
    {
        _localPose.setToReference( *_skeleton );
        (void)_clip->samplePose( *_skeleton, computeTime( clock ), _listTrackToBone, _localPose, _scratchTrackPose, _key._bAnchorRootMotion == SW_TRUE );
        const AnimationClip* const pNextClip = _nextClip.get();
        if ( pNextClip != nullptr )
        {
            // 섞기 묶음 — 애니메이터의 페이드와 같은 식(나가는 포즈와 들어가는 포즈를 가중치로 섞는다).
            _nextPose.setToReference( *_skeleton );
            (void)pNextClip->samplePose( *_skeleton, computeNextTime( clock ), _listNextTrackToBone, _nextPose, _scratchTrackPose, _key._bAnchorRootMotion == SW_TRUE );
            Pose::blend( _localPose, _nextPose, _blendAlpha, _localPose );
        }
        _localPose.computeModelSpace( _skeleton->getParentIndices(), _listModelSpace );
        refreshSkinPalette();
        ++_evaluationCount;
    }

    AnimationCrowd::AnimationCrowd()
        : _settings{}
        , _listBucket{}
        , _mapBucket{}
        , _listScratchEvaluate{}
        , _mapVertexAnimation{}
        , _vertexAnimationStage{}
        , _clock{ 0.0 }
        , _frameIndex{ 0 }
        , _evaluatedBucketCount{ 0 }
    {
    }

    AnimationCrowd::~AnimationCrowd()
    {
        waitForVertexAnimations();
    }

    void AnimationCrowd::beginFrame( float32 deltaSeconds )
    {
        _clock += static_cast<float64>( MathUtil::max( deltaSeconds, 0.0f ) );
        ++_frameIndex;
        for ( const unique_ptr<AnimationCrowdBucket>& bucket : _listBucket )
        {
            bucket->_memberCount        = 0;
            bucket->_visibleMemberCount = 0;
        }
    }

    uint32 AnimationCrowd::selectVariation( const AnimationSharedPoseRequest& request, Duration duration ) const
    {
        const float64 clipLength = duration.toSeconds();
        // 묶음 v 의 시각 = 시계 × 속도 + v × (길이 / 칸 수). 유닛 시각과의 차이를 칸 폭으로 나눠 반올림하면 가장 가까운 칸이다.
        const uint32  variationCount = MathUtil::max( _settings._variationsPerClip, 1u );
        const float64 span           = clipLength / static_cast<float64>( variationCount );
        const float64 offset         = AnimationCrowdInternal::wrap( static_cast<float64>( request._time ) - _clock * static_cast<float64>( request._playRate ),
                                                                     clipLength );
        return MathUtil::roundToInt<uint32>( offset / span ) % variationCount;
    }

    AnimationCrowdBucket* AnimationCrowd::joinBucket( AnimationCrowdBucket* pCurrent, const AnimationSharedPoseRequest& request, const shared_ptr<const Skeleton>& skeleton,
                                                      const shared_ptr<Mesh>& sourceMesh, const shared_ptr<const AnimationClip>& clip )
    {
        const bool bInvalidBucketRequest = request._pClip == nullptr || skeleton == nullptr || sourceMesh == nullptr || clip == nullptr || clip.get() != request._pClip ||
                                           clip->getPlayLength() <= 0.0f;
        if ( bInvalidBucketRequest )
            return nullptr;
        AnimationCrowdBucketKey key{};
        key._pSkeleton         = skeleton.get();
        key._skinDataID        = sourceMesh->getSkinDataID();
        key._pClip             = request._pClip;
        key._playRate          = request._playRate;
        key._bAnchorRootMotion = request._bAnchorRootMotion;
        key._skinningMethod    = request._skinningMethod;
        // 같은 상태면 칸을 바꾸지 않는다 — 유닛 시각과 묶음 시각은 같은 dt 로 흘러 어긋나지 않는다(바꾸면 메시가 바뀌어 배치가 다시 짜인다).
        if ( pCurrent != nullptr && pCurrent->_key.isSameState( key ) )
            return pCurrent;
        key._variation = selectVariation( request, clip->getDuration() );
        bool bCreated  = false;
        return getOrCreateBucket( key, skeleton, clip, nullptr, sourceMesh, bCreated );
    }

    AnimationCrowdBucket* AnimationCrowd::joinBlendBucket( AnimationCrowdBucket* pCurrent, const AnimationSharedPoseRequest& request, const shared_ptr<const Skeleton>& skeleton,
                                                           const shared_ptr<Mesh>& sourceMesh, const shared_ptr<const AnimationClip>& clip,
                                                           const shared_ptr<const AnimationClip>& nextClip )
    {
        const bool bMissingInput        = request._pClip == nullptr || request._pNextClip == nullptr || skeleton == nullptr || sourceMesh == nullptr || clip == nullptr || nextClip == nullptr;
        const bool bInvalidBlendRequest = bMissingInput || clip.get() != request._pClip || nextClip.get() != request._pNextClip || clip->getPlayLength() <= 0.0f ||
                                          nextClip->getPlayLength() <= 0.0f;
        if ( bInvalidBlendRequest )
            return nullptr;
        AnimationCrowdBucketKey key{};
        key._pSkeleton         = skeleton.get();
        key._skinDataID        = sourceMesh->getSkinDataID();
        key._pClip             = request._pClip;
        key._playRate          = request._playRate;
        key._bAnchorRootMotion = request._bAnchorRootMotion;
        key._pNextClip         = request._pNextClip;
        key._fadeSeconds       = request._fadeSeconds;
        key._skinningMethod    = request._skinningMethod;
        // 이미 같은 전이의 섞기 묶음이면 그대로 — 시작 프레임은 처음 든 프레임이다.
        const bool bSameBlend = pCurrent != nullptr && pCurrent->isBlend() && pCurrent->_key._pSkeleton == key._pSkeleton && pCurrent->_key._skinDataID == key._skinDataID &&
                                pCurrent->_key._pClip == key._pClip && pCurrent->_key._pNextClip == key._pNextClip && pCurrent->_key._playRate == key._playRate &&
                                pCurrent->_key._fadeSeconds == key._fadeSeconds && pCurrent->_key._bAnchorRootMotion == key._bAnchorRootMotion &&
                                pCurrent->_key._skinningMethod == key._skinningMethod;
        if ( bSameBlend )
        {
            pCurrent->_blendAlpha = request._blendAlpha;
            return pCurrent;
        }
        // 출발 칸 — 같은 출발 상태의 묶음에서 왔으면 그 칸(보이던 포즈), 아니면 유닛 시각에 가까운 칸.
        AnimationCrowdBucketKey fromKey = key;
        fromKey._pNextClip              = nullptr;
        fromKey._fadeSeconds            = Duration::zero();
        const bool bFromSameState       = pCurrent != nullptr && pCurrent->isBlend() == false && pCurrent->_key.isSameState( fromKey );
        key._variation                  = bFromSameState ? pCurrent->_key._variation : selectVariation( request, clip->getDuration() );
        key._blendStartFrame            = _frameIndex;
        bool                  bCreated  = false;
        AnimationCrowdBucket* pBucket   = getOrCreateBucket( key, skeleton, clip, nextClip, sourceMesh, bCreated );
        if ( bCreated )
        {
            pBucket->_blendStartClock = _clock;
            pBucket->_nextStartTime   = request._nextTime;
        }
        pBucket->_blendAlpha = request._blendAlpha;
        return pBucket;
    }

    AnimationCrowdBucket* AnimationCrowd::joinFollowerBucket( AnimationCrowdBucket* pCurrent, const AnimationCrowdBucket& leaderBucket,
                                                              const shared_ptr<const Skeleton>& skeleton, const shared_ptr<Mesh>& sourceMesh, SkinningMethod skinningMethod )
    {
        if ( skeleton == nullptr || sourceMesh == nullptr )
            return nullptr;
        // 클립 · 속도 · 루트 고정 · 변형 칸까지 리더 묶음과 같다 — 같은 시각을 재생한다. 스켈레톤과 스킨 원본만 따르는 유닛의 것이다.
        // 리더가 칸을 옮기면 따라 옮긴다(`isSameState` 로 칸을 붙들지 않는다 — 붙들면 부품이 몸과 다른 위상으로 돈다).
        AnimationCrowdBucketKey key   = leaderBucket._key;
        key._pSkeleton                = skeleton.get();
        key._skinDataID               = sourceMesh->getSkinDataID();
        key._skinningMethod           = skinningMethod; // 부품은 제 방식으로 그린다 — 몸과 다르면 다른 묶음이다
        AnimationCrowdBucket* pBucket = ( pCurrent != nullptr && pCurrent->_key == key ) ? pCurrent : nullptr;
        if ( pBucket == nullptr )
        {
            bool bCreated = false;
            pBucket       = getOrCreateBucket( key, skeleton, leaderBucket._clip, leaderBucket._nextClip, sourceMesh, bCreated );
            if ( bCreated )
            {
                pBucket->_blendStartClock = leaderBucket._blendStartClock;
                pBucket->_nextStartTime   = leaderBucket._nextStartTime;
            }
        }
        // 섞기 묶음이면 가중치도 리더 묶음을 따른다(리더가 이번 프레임에 먼저 정했다).
        pBucket->_blendAlpha = leaderBucket._blendAlpha;
        return pBucket;
    }

    AnimationCrowdBucket* AnimationCrowd::getOrCreateBucket( const AnimationCrowdBucketKey& key, const shared_ptr<const Skeleton>& skeleton,
                                                             const shared_ptr<const AnimationClip>& clip, const shared_ptr<const AnimationClip>& nextClip,
                                                             const shared_ptr<Mesh>& sourceMesh, bool& outbCreated )
    {
        const auto found = _mapBucket.find( key );
        outbCreated      = found == _mapBucket.end();
        if ( outbCreated == false )
            return found->second;
        // 묶음은 원본 메시를 그린다 — 결과는 묶음의 스킨 칸 하나라 사본이 필요 없다(AnimationSkinSlot).
        unique_ptr<AnimationCrowdBucket> bucket = sw::make_unique<AnimationCrowdBucket>( key, skeleton, clip, nextClip, sourceMesh );
        bucket->_variationSpan                  = static_cast<float64>( clip->getPlayLength() ) / static_cast<float64>( MathUtil::max( _settings._variationsPerClip, 1u ) );
        bucket->_idleStartTime                  = _clock;
        AnimationCrowdBucket* pBucket           = bucket.get();
        _listBucket.push_back( std::move( bucket ) );
        _mapBucket.emplace( key, pBucket );
        return pBucket;
    }

    void AnimationCrowd::addReference( AnimationCrowdBucket* pBucket )
    {
        if ( pBucket != nullptr )
            ++pBucket->_referenceCount;
    }

    void AnimationCrowd::releaseReference( AnimationCrowdBucket* pBucket )
    {
        if ( pBucket != nullptr && pBucket->_referenceCount > 0 )
            --pBucket->_referenceCount;
    }

    void AnimationCrowd::countMember( AnimationCrowdBucket& bucket, bool bVisible )
    {
        ++bucket._memberCount;
        if ( bVisible )
            ++bucket._visibleMemberCount;
    }

    void AnimationCrowd::evaluateBuckets()
    {
        _listScratchEvaluate.clear();
        for ( const unique_ptr<AnimationCrowdBucket>& bucket : _listBucket )
        {
            // 보이는 멤버가 없는 묶음은 쉰다 — 멤버가 모두 화면 밖이면 포즈를 만들 이유가 없다(유닛의 화면 밖 규칙과 같다).
            if ( bucket->_visibleMemberCount > 0 )
                _listScratchEvaluate.push_back( bucket.get() );
        }
        _evaluatedBucketCount = static_cast<uint32>( _listScratchEvaluate.size() );
        if ( _listScratchEvaluate.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Animation.crowdBuckets" );
        AnimationCrowdInternal::EvaluateJob job{};
        job._ppBucket = _listScratchEvaluate.data();
        job._clock    = _clock;
        engine::parallelFor( static_cast<uint32>( _listScratchEvaluate.size() ), ParallelSchedule::serialBelow( AnimationCrowdInternal::kParallelBucketCount ),
                             SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationCrowdInternal::EvaluateJob::runRange, &job ) );
    }

    void AnimationCrowd::endFrame()
    {
        // 멤버 · 참조가 없는 묶음은 쉰 지 오래면 지운다. 가리키는 유닛이 있으면(참조 수) 지우지 않는다.
        for ( size_t bucketIndex = 0; bucketIndex < _listBucket.size(); )
        {
            AnimationCrowdBucket& bucket = *_listBucket[bucketIndex];
            if ( bucket._memberCount > 0 || bucket._referenceCount > 0 )
            {
                bucket._idleStartTime = _clock;
                ++bucketIndex;
                continue;
            }
            if ( _clock - bucket._idleStartTime < _settings._bucketKeepSeconds.toSeconds() )
            {
                ++bucketIndex;
                continue;
            }
            _mapBucket.erase( bucket._key );
            _listBucket[bucketIndex] = std::move( _listBucket.back() );
            _listBucket.pop_back();
        }
    }

    void AnimationCrowd::VertexAnimationBake::run()
    {
        SW_PROFILE_SCOPE( "Task.Animation.bakeVertexAnimation" );
        const bool bCookedBinaryFound = _cookedPath.empty() == false && AssetIO::hasAsset( AssetID{ _cookedPath } ) && _animation->loadFromAsset( AssetID{ _cookedPath } );
        // 쿠킹본은 같은 조건(정점 수 · 루트 묶기)일 때만 쓴다 — 아니면 베이크한다.
        const bool bCookedUsable = bCookedBinaryFound && _animation->_vertexCount == _skinMesh->getVertexCount() && _animation->_bAnchorRootMotion == _bAnchorRootMotion;
        if ( bCookedUsable )
            _bReady = SW_TRUE;
        else
            _bReady = MeshVertexAnimationBaker::bake( *_skinMesh, *_skeleton, *_clip, _framesPerSecond, _bAnchorRootMotion == SW_TRUE, *_animation ) ? SW_TRUE : SW_FALSE;
    }

    shared_ptr<Mesh> AnimationCrowd::findVertexAnimationMesh( const shared_ptr<Mesh>& sourceMesh, const shared_ptr<const Skeleton>& skeleton, const shared_ptr<const AnimationClip>& clip,
                                                              bool bAnchorRootMotion, SkinningMethod skinningMethod, string_view meshPath )
    {
        const bool bHasSource = sourceMesh != nullptr && skeleton != nullptr && clip != nullptr;
        if ( bHasSource == false || skinningMethod != SkinningMethod::Linear )
            return nullptr;
        AnimationCrowdBucketKey key{};
        key._pSkeleton               = skeleton.get();
        key._skinDataID              = sourceMesh->getSkinDataID();
        key._pClip                   = clip.get();
        key._bAnchorRootMotion       = bAnchorRootMotion ? SW_TRUE : SW_FALSE;
        const auto [entryIter, bNew] = _mapVertexAnimation.try_emplace( key );
        VertexAnimationEntry& entry  = entryIter->second;
        if ( bNew == false )
        {
            if ( entry._bake != nullptr && entry._bake->_task.isCompleted() )
                finishVertexAnimation( entry );
            return entry._mesh; // 굽는 중이거나 베이크하지 못한 조합(다시 베이크하지 않는다)이면 비어 있다
        }

        // 쿠킹본이 있으면(배포본의 팩) 읽고, 없으면 처음 쓸 때 베이크한다 — 같은 원본 · 클립의 먼 캐릭터는 이 메시 하나를 나눈다.
        entry._skeleton           = skeleton;
        entry._clip               = clip;
        entry._bake               = make_unique<VertexAnimationBake>();
        VertexAnimationBake& bake = *entry._bake;
        bake._skeleton            = skeleton;
        bake._clip                = clip;
        bake._cookedPath          = MeshVertexAnimation::makeCookedPath( meshPath, clip->getName() );
        bake._framesPerSecond     = _settings._vertexAnimationFramesPerSecond;
        bake._bAnchorRootMotion   = key._bAnchorRootMotion;
        bake._animation           = make_shared<MeshVertexAnimation>();
        bake._skinMesh            = Mesh::create( MeshCPUAccess::Keep );
        // 원본에서 이미 검사한 정점 · 인덱스 · 스킨이다. 정점 순서가 원본과 같아 VAT 표(정점 번호)와 구간(인덱스 범위)도 그대로다.
        (void)bake._skinMesh->setGeometryWithTangents( vector<MeshVertex>( sourceMesh->getCPUView().getVertices() ), vector<uint32>( sourceMesh->getIndices() ) );
        (void)bake._skinMesh->setSections( sourceMesh->getSections() );
        (void)bake._skinMesh->setSkin( sourceMesh->getSkinVertices(), sourceMesh->getSkinBinding() );
        // 결정적 실행은 이번 프레임에 끝낸다 — 언제 넘어가느냐가 워커 도착에 달리지 않게. 작업 풀이 없으면(테스트 · 도구) 지금 한다.
        const bool bRunNow = engine::isEveryEngineSubsystemBound() == false || FrameJobCompletion::current().shouldFinishThisFrame();
        if ( bRunNow )
        {
            bake.run();
            finishVertexAnimation( entry );
            return entry._mesh;
        }
        TaskSubsystem& taskManager = engine::getSubsystem<TaskSubsystem>();
        bake._task                 = taskManager.emplaceTask( "VertexAnimationBake", SW_DELEGATE_METHOD( TaskDelegate, &VertexAnimationBake::run, &bake ) );
        taskManager.addToStage( _vertexAnimationStage, bake._task, "VertexAnimationBake" );
        bake._task.submit();
        return nullptr;
    }

    void AnimationCrowd::finishVertexAnimation( VertexAnimationEntry& inoutEntry )
    {
        const unique_ptr<VertexAnimationBake> bake = std::move( inoutEntry._bake );
        if ( bake->_bReady == SW_FALSE )
        {
            // 이 조합은 다시 굽지 않는다 — 먼 유닛은 계속 묶음 포즈로 그린다. 까닭은 베이커가 남겼다.
            SW_LOG_WARNING_ID( "AnimationCrowd.VertexAnimationUnavailable", "Vertex animation for clip '%#' could not be made - distant units keep the shared pose", inoutEntry._clip->getName().c_str() );
            return;
        }
        inoutEntry._mesh = Mesh::create( MeshCPUAccess::Keep );
        (void)inoutEntry._mesh->setGeometryWithTangents( vector<MeshVertex>( bake->_skinMesh->getCPUView().getVertices() ), vector<uint32>( bake->_skinMesh->getIndices() ) );
        (void)inoutEntry._mesh->setSections( bake->_skinMesh->getSections() );
        inoutEntry._mesh->setVertexAnimation( std::move( bake->_animation ) );
        SW_LOG_INFO_ID( "AnimationCrowd.VertexAnimationReadyFrames", "Vertex animation '%#' ready (%# frames x %# vertices)", inoutEntry._clip->getName().c_str(),
                        inoutEntry._mesh->findVertexAnimation()->_frameCount, inoutEntry._mesh->getVertexCount() );
    }

    void AnimationCrowd::waitForVertexAnimations()
    {
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<TaskSubsystem>().waitStage( _vertexAnimationStage, "AnimationCrowd::waitForVertexAnimations" );
    }

    void AnimationCrowd::clear()
    {
        _mapBucket.clear();
        _listBucket.clear();
        _listScratchEvaluate.clear();
        waitForVertexAnimations();
        _mapVertexAnimation.clear();
        _evaluatedBucketCount = 0;
    }

    /** @brief 군중 공유 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( AnimationCrowd, AssetTypeDef::makeDataFile( "animationcrowd", AssetPathRule{ {}, {}, "/animation/animationcrowd.xml" }, AssetTypeLoader::of<AnimationCrowdSettings>() ) );
} // namespace sw
