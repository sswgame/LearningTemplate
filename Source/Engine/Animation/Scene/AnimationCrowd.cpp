#include "pch.h"

#include "Engine/Animation/Scene/AnimationCrowd.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Scene/MeshVertexAnimationBaker.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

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

            /** @brief 요청의 상태 칸으로 묶음 키를 채웁니다. 섞기 칸(`_pNextClip` · `_fade`)과 변형 번호는 부르는 쪽이 채운다. */
            static AnimationCrowdBucketKey makeKey( const AnimationSharedPoseRequest& request, const Skeleton& skeleton, const Mesh& sourceMesh )
            {
                AnimationCrowdBucketKey key{};
                key._pSkeleton         = &skeleton;
                key._skinDataID        = sourceMesh.getContentID();
                key._pClip             = request._pClip;
                key._playRate          = request._playRate;
                key._bAnchorRootMotion = request._bAnchorRootMotion;
                key._skinningMethod    = request._skinningMethod;
                return key;
            }

            /** @brief @p source 의 정점 · 인덱스 · 구간을 옮긴 새 메시입니다(이미 검사한 원본이라 결과는 본다). */
            static shared_ptr<Mesh> createGeometryCopy( const Mesh& source )
            {
                shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
                (void)mesh->setGeometryWithTangents( vector<MeshVertex>( source.getCPUView().getVertices() ), vector<uint32>( source.getIndices() ) );
                (void)mesh->setSections( source.getSections() );
                return mesh;
            }
        };
    } // namespace

    bool AnimationCrowdSettings::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadDesc( assetID, *this );
    }

    // 첫 쓰임은 군중 유닛이 처음 나타난 플레이 프레임이다. 거기서 읽으면 게임 스레드가 디스크를 기다린다.
    const AnimationCrowdSettings& AnimationCrowdSettings::getLoaded( const EngineDefaultAssetsSubsystem& startup )
    {
        return startup.getSettings<EngineDefaultSettings<AnimationCrowdSettings, &EngineDefaultAssets::_animationCrowdSettings>>();
    }

    AnimationCrowdBucket::AnimationCrowdBucket( AnimationCrowdBucketKey key, shared_ptr<const Skeleton> skeleton, shared_ptr<const AnimationClip> clip,
                                                shared_ptr<const AnimationClip> nextClip, shared_ptr<Mesh> mesh, uint32 variationCount, float64 clock )
        : _key{ std::move( key ) }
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
        , _idleStartTime{ clock }
        , _variationSpan{ static_cast<float64>( _clip->getPlayLength() ) / static_cast<float64>( MathUtil::max( variationCount, 1u ) ) }
        , _blendStartClock{ 0.0 }
        , _nextStartTime{ 0.0f }
        , _blendAlpha{ 0.0f }
        , _memberCount{ 0 }
        , _visibleMemberCount{ 0 }
        , _referenceCount{ 0 }
        , _poseRevision{ 0 }
    {
        // 오류는 함수가 남겼고 있는 본은 재생한다.
        (void)_clip->tryMakeTrackToBoneMap( *_skeleton, _listTrackToBone );
        if ( _nextClip != nullptr )
            (void)_nextClip->tryMakeTrackToBoneMap( *_skeleton, _listNextTrackToBone );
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
        return static_cast<float32>( MathUtil::repeat( clock * static_cast<float64>( _key._playRate ) + static_cast<float64>( _key._variation ) * _variationSpan, duration ) );
    }

    float32 AnimationCrowdBucket::computeNextTime( float64 clock ) const
    {
        const float64 duration = _nextClip != nullptr ? static_cast<float64>( _nextClip->getPlayLength() ) : 0.0;
        if ( duration <= 0.0 )
            return 0.0f;
        const float64 elapsed = ( clock - _blendStartClock ) * static_cast<float64>( _key._playRate );
        return static_cast<float32>( MathUtil::repeat( static_cast<float64>( _nextStartTime ) + elapsed, duration ) );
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
        ++_poseRevision;
        refreshSkinPalette();
    }

    void AnimationCrowdBucket::beginFrame()
    {
        _memberCount        = 0;
        _visibleMemberCount = 0;
    }

    void AnimationCrowdBucket::recordMember( bool bVisible )
    {
        ++_memberCount;
        if ( bVisible )
            ++_visibleMemberCount;
    }

    void AnimationCrowdBucket::releaseReference()
    {
        if ( _referenceCount > 0 )
            --_referenceCount;
    }

    bool AnimationCrowdBucket::updateIdle( float64 clock, Duration keep )
    {
        if ( _memberCount > 0 || _referenceCount > 0 )
        {
            _idleStartTime = clock;
            return false;
        }
        return clock - _idleStartTime >= keep.toSeconds();
    }

    void AnimationCrowdBucket::startBlend( float64 clock, float32 nextTime )
    {
        _blendStartClock = clock;
        _nextStartTime   = nextTime;
    }

    AnimationCrowd::AnimationCrowd()
        : _settings{}
        , _listBucket{}
        , _mapBucket{}
        , _listScratchEvaluate{}
        , _mapVertexAnimation{}
        , _vertexAnimationTaskGroup{}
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
            bucket->beginFrame();
        }
    }

    uint32 AnimationCrowd::selectVariation( const AnimationSharedPoseRequest& request, Duration duration ) const
    {
        const float64 clipLength = duration.toSeconds();
        // 묶음 v 의 시각 = 시계 × 속도 + v × (길이 / 칸 수). 유닛 시각과의 차이를 칸 폭으로 나눠 반올림하면 가장 가까운 칸이다.
        const uint32  variationCount = MathUtil::max( _settings._variationsPerClip, 1u );
        const float64 span           = clipLength / static_cast<float64>( variationCount );
        const float64 offset         = MathUtil::repeat( static_cast<float64>( request._time ) - _clock * static_cast<float64>( request._playRate ), clipLength );
        return MathUtil::roundToInt<uint32>( offset / span ) % variationCount;
    }

    AnimationCrowdBucket* AnimationCrowd::joinBucket( AnimationCrowdBucket* pCurrent, const AnimationSharedPoseRequest& request, const shared_ptr<const Skeleton>& skeleton,
                                                      const shared_ptr<Mesh>& sourceMesh, const shared_ptr<const AnimationClip>& clip )
    {
        const bool bInvalidBucketRequest = request._pClip == nullptr || skeleton == nullptr || sourceMesh == nullptr || clip == nullptr || clip.get() != request._pClip ||
                                           clip->getPlayLength() <= 0.0f;
        if ( bInvalidBucketRequest )
            return nullptr;
        // 같은 상태면 칸을 바꾸지 않는다 — 유닛 시각과 묶음 시각은 같은 dt 로 흘러 어긋나지 않는다(바꾸면 메시가 바뀌어 배치가 다시 짜인다).
        if ( pCurrent != nullptr && pCurrent->getKey().isRequestedState( request, *skeleton, sourceMesh->getContentID() ) )
            return pCurrent;
        AnimationCrowdBucketKey key = AnimationCrowdInternal::makeKey( request, *skeleton, *sourceMesh );
        key._variation              = selectVariation( request, clip->getDuration() );
        bool bCreated               = false;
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
        AnimationCrowdBucketKey key = AnimationCrowdInternal::makeKey( request, *skeleton, *sourceMesh );
        key._pNextClip              = request._pNextClip;
        key._fade                   = request._fade;
        // 이미 같은 전이의 섞기 묶음이면 그대로 — 시작 프레임은 처음 든 프레임이다.
        const bool bSameBlend = pCurrent != nullptr && pCurrent->isBlend() && pCurrent->getKey().isSameTransition( key );
        if ( bSameBlend )
        {
            pCurrent->setBlendAlpha( request._blendAlpha );
            return pCurrent;
        }
        // 출발 칸 — 같은 출발 상태의 묶음에서 왔으면 그 칸(보이던 포즈), 아니면 유닛 시각에 가까운 칸.
        AnimationCrowdBucketKey fromKey = key;
        fromKey._pNextClip              = nullptr;
        fromKey._fade                   = Duration::zero();
        const bool bFromSameState       = pCurrent != nullptr && pCurrent->isBlend() == false && pCurrent->getKey().isSameState( fromKey );
        key._variation                  = bFromSameState ? pCurrent->getKey()._variation : selectVariation( request, clip->getDuration() );
        key._blendStartFrame            = _frameIndex;
        bool                  bCreated  = false;
        AnimationCrowdBucket* pBucket   = getOrCreateBucket( key, skeleton, clip, nextClip, sourceMesh, bCreated );
        if ( bCreated )
            pBucket->startBlend( _clock, request._nextTime );
        pBucket->setBlendAlpha( request._blendAlpha );
        return pBucket;
    }

    AnimationCrowdBucket* AnimationCrowd::joinFollowerBucket( AnimationCrowdBucket* pCurrent, const AnimationCrowdBucket& leaderBucket,
                                                              const shared_ptr<const Skeleton>& skeleton, const shared_ptr<Mesh>& sourceMesh, SkinningMethod skinningMethod )
    {
        if ( skeleton == nullptr || sourceMesh == nullptr )
            return nullptr;
        // 클립 · 속도 · 루트 고정 · 변형 칸까지 리더 묶음과 같다 — 같은 시각을 재생한다. 스켈레톤과 스킨 원본만 따르는 유닛의 것이다.
        // 리더가 칸을 옮기면 따라 옮긴다(`isSameState` 로 칸을 붙들지 않는다 — 붙들면 부품이 몸과 다른 위상으로 돈다).
        AnimationCrowdBucketKey key   = leaderBucket.getKey();
        key._pSkeleton                = skeleton.get();
        key._skinDataID               = sourceMesh->getContentID();
        key._skinningMethod           = skinningMethod; // 부품은 제 방식으로 그린다 — 몸과 다르면 다른 묶음이다
        AnimationCrowdBucket* pBucket = ( pCurrent != nullptr && pCurrent->getKey() == key ) ? pCurrent : nullptr;
        if ( pBucket == nullptr )
        {
            bool bCreated = false;
            pBucket       = getOrCreateBucket( key, skeleton, leaderBucket.getClip(), leaderBucket.getNextClip(), sourceMesh, bCreated );
            if ( bCreated )
                pBucket->startBlend( leaderBucket.getBlendStartClock(), leaderBucket.getNextStartTime() );
        }
        // 섞기 묶음이면 가중치도 리더 묶음을 따른다(리더가 이번 프레임에 먼저 정했다).
        pBucket->setBlendAlpha( leaderBucket.getBlendAlpha() );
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
        // 묶음은 원본 메시를 그린다 — 결과는 묶음의 스킨 칸 하나라 사본이 필요 없다(AnimationSkinAllocation).
        unique_ptr<AnimationCrowdBucket> bucket  = sw::make_unique<AnimationCrowdBucket>( key, skeleton, clip, nextClip, sourceMesh, _settings._variationsPerClip, _clock );
        AnimationCrowdBucket*            pBucket = bucket.get();
        _listBucket.push_back( std::move( bucket ) );
        _mapBucket.emplace( key, pBucket );
        return pBucket;
    }

    void AnimationCrowd::evaluateBuckets()
    {
        _listScratchEvaluate.clear();
        for ( const unique_ptr<AnimationCrowdBucket>& bucket : _listBucket )
        {
            // 보이는 멤버가 없는 묶음은 쉰다 — 멤버가 모두 화면 밖이면 포즈를 만들 이유가 없다(유닛의 화면 밖 규칙과 같다).
            if ( bucket->getVisibleMemberCount() > 0 )
                _listScratchEvaluate.push_back( bucket.get() );
        }
        _evaluatedBucketCount = static_cast<uint32>( _listScratchEvaluate.size() );
        if ( _listScratchEvaluate.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Animation.crowdBuckets" );
        AnimationCrowdInternal::EvaluateJob job{};
        job._ppBucket = _listScratchEvaluate.data();
        job._clock    = _clock;
        EngineThreadAccess::parallelFor( static_cast<uint32>( _listScratchEvaluate.size() ), ParallelSchedule::serialBelow( AnimationCrowdInternal::kParallelBucketCount ),
                                         SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationCrowdInternal::EvaluateJob::runRange, &job ) );
    }

    void AnimationCrowd::endFrame()
    {
        // 멤버 · 참조가 없는 묶음은 쉰 지 오래면 지운다. 가리키는 유닛이 있으면(참조 수) 지우지 않는다.
        for ( size_t bucketIndex = 0; bucketIndex < _listBucket.size(); )
        {
            AnimationCrowdBucket& bucket = *_listBucket[bucketIndex];
            if ( bucket.updateIdle( _clock, _settings._bucketKeep ) == false )
            {
                ++bucketIndex;
                continue;
            }
            _mapBucket.erase( bucket.getKey() );
            VectorUtil::removeAtSwap( _listBucket, bucketIndex );
        }
    }

    void AnimationCrowd::VertexAnimationBake::run()
    {
        SW_PROFILE_SCOPE( "Task.Animation.bakeVertexAnimation" );
        shared_ptr<MeshVertexAnimation> animation          = make_shared<MeshVertexAnimation>();
        const bool                      bCookedBinaryFound = _cookedPath.empty() == false && AssetIO::hasAsset( AssetID{ _cookedPath } ) && animation->loadFromAsset( AssetID{ _cookedPath } );
        // 쿠킹본은 같은 조건(정점 수 · 루트 묶기)일 때만 쓴다 — 아니면 베이크한다.
        const bool bCookedUsable = bCookedBinaryFound && animation->_vertexCount == _skinMesh->getVertexCount() && animation->_bAnchorRootMotion == _bAnchorRootMotion;
        if ( bCookedUsable == false && MeshVertexAnimationBaker::bake( *_skinMesh, *_skeleton, *_clip, _framesPerSecond, _bAnchorRootMotion == SW_TRUE, *animation ) == false )
            return;
        _mesh = AnimationCrowdInternal::createGeometryCopy( *_skinMesh );
        _mesh->setVertexAnimation( std::move( animation ) );
        MeshCache::initRHIOnWorker( *_mesh );
    }

    shared_ptr<Mesh> AnimationCrowd::getOrCreateVertexAnimationMesh( const shared_ptr<Mesh>& sourceMesh, const shared_ptr<const Skeleton>& skeleton, const shared_ptr<const AnimationClip>& clip,
                                                                     bool bAnchorRootMotion, SkinningMethod skinningMethod, string_view meshPath )
    {
        const bool bHasSource = sourceMesh != nullptr && skeleton != nullptr && clip != nullptr;
        if ( bHasSource == false || skinningMethod != SkinningMethod::Linear )
            return nullptr;
        AnimationCrowdBucketKey key{};
        key._pSkeleton               = skeleton.get();
        key._skinDataID              = sourceMesh->getContentID();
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
        // 원본에서 이미 검사한 정점 · 인덱스 · 스킨이다. 정점 순서가 원본과 같아 VAT 표(정점 번호)와 구간(인덱스 범위)도 그대로다.
        bake._skinMesh = AnimationCrowdInternal::createGeometryCopy( *sourceMesh );
        (void)bake._skinMesh->setSkin( sourceMesh->getSkinVertices(), sourceMesh->getSkinBinding() );
        // 결정적 실행은 이번 프레임에 끝낸다 — 언제 넘어가느냐가 워커 도착에 달리지 않게. 작업 풀이 없으면(테스트 · 도구) 지금 한다.
        const bool bRunNow = engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false || DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();
        if ( bRunNow )
        {
            bake.run();
            finishVertexAnimation( entry );
            return entry._mesh;
        }
        bake._task = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().launchBackground( _vertexAnimationTaskGroup, "VertexAnimationBake", SW_DELEGATE_METHOD( TaskDelegate, &VertexAnimationBake::run, &bake ) );
        return nullptr;
    }

    void AnimationCrowd::finishVertexAnimation( VertexAnimationEntry& inoutEntry )
    {
        const unique_ptr<VertexAnimationBake> bake = std::move( inoutEntry._bake );
        if ( bake->_mesh == nullptr )
        {
            // 이 조합은 다시 굽지 않는다 — 먼 유닛은 계속 묶음 포즈로 그린다. 까닭은 베이커가 남겼다.
            SW_LOG_WARNING_ID( "AnimationCrowd.VertexAnimationUnavailable", "Vertex animation for clip '%#' could not be made - distant units keep the shared pose", inoutEntry._clip->getName().c_str() );
            return;
        }
        inoutEntry._mesh = std::move( bake->_mesh );
        SW_LOG_INFO_ID( "AnimationCrowd.VertexAnimationReadyFrames", "Vertex animation '%#' ready (%# frames x %# vertices)", inoutEntry._clip->getName().c_str(),
                        inoutEntry._mesh->findVertexAnimation()->_frameCount, inoutEntry._mesh->getVertexCount() );
    }

    void AnimationCrowd::waitForVertexAnimations()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( _vertexAnimationTaskGroup, "AnimationCrowd::waitForVertexAnimations" );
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
    SW_ASSET_TYPE( AnimationCrowd, AssetTypeDesc::makeDataFile( "animationcrowd", AssetTypeDesc::PathRule{ {}, {}, "/animation/animation_crowd.xml" }, AssetTypeLoader::of<AnimationCrowdSettings>() ) );
} // namespace sw
