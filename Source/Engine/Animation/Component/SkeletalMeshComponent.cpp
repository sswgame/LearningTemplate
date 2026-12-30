#include "pch.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Diagnostics/NanDiagnostic.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Scene/AnimationDebugState.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"
#include "Engine/Animation/Skeletal/SkeletonMirrorTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

namespace sw
{
    namespace
    {
        struct SkeletalMeshComponentInternal
        {
            /** @brief 본 하나("root", 단위 변환)짜리 스켈레톤을 만듭니다. */
            static shared_ptr<const Skeleton> createImplicitSkeleton()
            {
                shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
                (void)skeleton->addBone( hashed_string( "root" ), constant::InvalidIndex::kInt32, BoneTransform{} );
                skeleton->setPartial( true ); // 외형을 입기 전 · 전용 서버의 자리다 — 클립과 리더의 본이 없는 것이 정상이다
                return skeleton;
            }

            /** @brief 스켈레톤이 없는 부품이 받는 본 하나짜리 스켈레톤입니다(프로세스에 하나, 읽기만). */
            static const shared_ptr<const Skeleton>& getImplicitSkeleton()
            {
                static const shared_ptr<const Skeleton> s_skeleton = createImplicitSkeleton();
                return s_skeleton;
            }

#if defined( SW_DO_CHECKS )
            /** @brief 로컬 포즈와 모프 가중치의 바이트 지문입니다 — `ReadsOnly` 를 선언한 작업이 단계 뒤에도 이 값을 그대로 두었는지 `runTasks` 가 본다. */
            static uint64 computePoseDigest( const Pose& pose, const vector<float32>& listMorphWeight )
            {
                // 쓰기를 잡는 지문이라 -0 · NaN 비트가 바뀐 것도 쓰기다. 정규화하지 않고 바이트째 접는다. 배열마다 개수를 앞에 두어 이웃 배열과 경계가 섞이지 않게 한다
                Hasher     hasher;
                const auto addArray = [&hasher]( const auto& listValue )
                {
                    hasher.add( static_cast<uint64>( listValue.size() ) );
                    hasher.add( reinterpret_cast<const uint8*>( listValue.data() ), listValue.size() * sizeof( *listValue.data() ) );
                };
                addArray( pose.getTranslations() );
                addArray( pose.getRotations() );
                addArray( pose.getScales() );
                addArray( pose.getSegmentScales() );
                addArray( listMorphWeight );
                return hasher.finish();
            }

            /** @brief 본 @p boneIndex 의 이름입니다(로그용). 스켈레톤 밖이면 빈 글입니다. */
            static const utf8* getBoneName( const SkeletalMeshComponent& component, uint32 boneIndex )
            {
                const Skeleton& skeleton = component.getSkeleton();
                return boneIndex < skeleton.getBoneCount() ? skeleton.getBone( boneIndex )._name.c_str() : "";
            }

            /**
             * @brief 로컬 포즈에 NaN · 무한대가 든 첫 본을 이름과 함께 한 번 알립니다(언리얼 `DiagnosticCheckNaN`). 단계의 작업이 모두 돈 뒤 배열 셋을 한 번씩 훑는다 — 본마다 검사하지 않는다.
             */
            static void reportNonFinitePose( const SkeletalMeshComponent& component, const Pose& pose, const utf8* pStage )
            {
                const uint32 boneCount = pose.getBoneCount();
                const size_t firstBone = MathUtil::min( NanDiagnostic::findFirstNonFinite( pose.getTranslations().data(), boneCount ),
                                                        MathUtil::min( NanDiagnostic::findFirstNonFinite( pose.getRotations().data(), boneCount ),
                                                                       NanDiagnostic::findFirstNonFinite( pose.getScales().data(), boneCount ) ) );
                if ( firstBone >= boneCount )
                    return;
                const uint32 boneIndex = static_cast<uint32>( firstBone );
                SW_LOG_ERROR_ONCE_FOR_ID( "SkeletalMeshComponent.NonFinitePose", component.getOwnerName().view(),
                                          "'%#' has a non-finite %# at bone '%#' (index %#) - check this phase's animation tasks (clip data, blend weights, IK targets)",
                                          component.getOwnerName().c_str(), pStage, getBoneName( component, boneIndex ), boneIndex );
            }

            /** @brief 스킨 팔레트(본 행렬)에 NaN · 무한대가 든 첫 본을 한 번 알립니다. 포즈가 유한한데 걸리면 메시의 역 바인드 행렬이 깨진 것이다. */
            static void reportNonFinitePalette( const SkeletalMeshComponent& component, const vector<float4x4>& listPalette )
            {
                const size_t firstBone = NanDiagnostic::findFirstNonFinite( listPalette.data(), listPalette.size() );
                if ( firstBone >= listPalette.size() )
                    return;
                const uint32 boneIndex = static_cast<uint32>( firstBone );
                SW_LOG_ERROR_ONCE_FOR_ID( "SkeletalMeshComponent.NonFiniteSkinPalette", component.getOwnerName().view(),
                                          "'%#' has a non-finite skinning matrix at bone '%#' (index %#) - the pose or the mesh's inverse bind matrix is broken",
                                          component.getOwnerName().c_str(), getBoneName( component, boneIndex ), boneIndex );
            }
#endif
        };
    } // namespace

    /**
     * @brief `-gv_animationBoneLOD=0` — 본 LOD 마스크(손 표 · 메시 LOD 자동)를 끕니다. 시나리오가 켜고 끈 두 장 · 풀어낸 본 수(`Animation.EvaluatedBones`)를 견줍니다.
     */
    SW_GLOBAL_VARIABLE( int32, gv_animationBoneLOD, 1, "Bone LOD masks: skip bones the drawn mesh LOD does not use (0 = evaluate every bone)" );

    SkeletalMeshComponent::LODClient::LODClient( SkeletalMeshComponent& owner )
        : _owner{ owner }
    {
    }

    bool SkeletalMeshComponent::LODClient::tryGetAnimationLODBounds( float3& outCenter, float32& outRadius ) const
    {
        return _owner.tryGetWorldBounds( outCenter, outRadius );
    }

    bool SkeletalMeshComponent::LODClient::isRendered() const
    {
        return _owner.isVisible();
    }

    uint32 SkeletalMeshComponent::LODClient::getSignificanceFramePeriod() const
    {
        return SignificanceComponent::findFramePeriod( _owner.getOwner() );
    }

    bool SkeletalMeshComponent::LODClient::isShadowCaster() const
    {
        return _owner.getRenderFlags()._bCastShadow;
    }

    const SkeletonBoneLOD* SkeletalMeshComponent::LODClient::findBoneLOD() const
    {
        return _owner.findBoneLOD();
    }

    optional<uint32> SkeletalMeshComponent::LODClient::findMeshLODIndex() const
    {
        const shared_ptr<Mesh>& mesh = _owner.getMesh();
        if ( mesh == nullptr || mesh->getLODCount() <= 1 )
            return nullopt;
        return _owner.getLODIndex();
    }

    uint32 SkeletalMeshComponent::LODClient::getBoneLODMaskCount() const
    {
        return _owner.getBoneLODMaskCount();
    }

    void SkeletalMeshComponent::LODClient::applyAnimationLOD( const AnimationLODState& state )
    {
        _owner.applyAnimationLOD( state );
    }

    BoneLODMasks::BoneLODMasks()
        : _table{}
        , _maskSet{}
        , _tableRevision{}
        , _skeletonID{}
        , _meshContentID{}
        , _listRequirement{}
        , _listUserBone{}
        , _requirementSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &BoneLODMasks::releaseRequirement, this ) }
        , _requirementIDAllocator{}
        , _bRequirementDirty{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    void BoneLODMasks::setTable( shared_ptr<const SkeletonBoneLOD> table )
    {
        _table             = SharedAssetRef<SkeletonBoneLOD>{ std::move( table ) };
        _bRequirementDirty = SW_TRUE;
    }

    void BoneLODMasks::refresh( const Skeleton& skeleton, bool bDataSkeleton, const Mesh* pMesh, SkeletonBoneLODMaskCache* pCache, string_view sourceLabel )
    {
        const IdentityToken tableRevision = _table != nullptr ? _table->getRevision() : IdentityToken{};
        const IdentityToken meshContentID = pMesh != nullptr ? pMesh->getContentID() : IdentityToken{};
        const bool          bSameAssets   = _tableRevision == tableRevision && _skeletonID == skeleton.getContentID() && _meshContentID == meshContentID;
        if ( _bRequirementDirty == SW_FALSE && bSameAssets )
            return;
        // 구독이 바뀐 프레임에만 본을 다시 모은다. 같은 본을 다시 낸 구독(외형 조립은 조립마다 소켓 본을 새로 낸다)은 마스크가 같아 짓지 않는다 —
        // 차림 교체 200 명에서 교체 프레임마다 200 번 다시 지었다(load/appearance_churn, `Task.Animation.boneLODMasks`).
        if ( _bRequirementDirty == SW_TRUE )
        {
            vector<hashed_string> listUserBone;
            for ( const Requirement& requirement : _listRequirement )
            {
                listUserBone.insert( listUserBone.end(), requirement._listBone.begin(), requirement._listBone.end() );
            }
            _bRequirementDirty = SW_FALSE;
            if ( bSameAssets && listUserBone == _listUserBone )
                return;
            _listUserBone = std::move( listUserBone );
        }
        SW_PROFILE_SCOPE( "Task.Animation.boneLODMasks" ); // 메시 · 스켈레톤 · 표 · 핵심 본이 바뀐 때만 온다(외형 교체)
        _tableRevision = tableRevision;
        _skeletonID    = skeleton.getContentID();
        _meshContentID = meshContentID;
        _maskSet       = nullptr;
        if ( bDataSkeleton == false )
            return;
        _maskSet = pCache != nullptr ? pCache->getOrCreate( skeleton, _table.get(), pMesh, _listUserBone, sourceLabel )
                                     : SkeletonBoneLODMaskCache::createMask( skeleton, _table.get(), pMesh, _listUserBone, sourceLabel );
    }

    Subscription BoneLODMasks::requireBones( vector<hashed_string> listBone )
    {
        const uint64 id = _requirementIDAllocator.allocate();
        _listRequirement.push_back( Requirement{ id, std::move( listBone ) } );
        _bRequirementDirty = SW_TRUE;
        return _requirementSubscriptionTarget.makeSubscription( id );
    }

    void BoneLODMasks::releaseRequirement( uint64 id )
    {
        if ( VectorUtil::removeIf( _listRequirement, [id]( const Requirement& requirement )
        { return requirement._id == id; } ) > 0 )
            _bRequirementDirty = SW_TRUE;
    }

    uint32 BoneLODMasks::getMaskCount() const
    {
        return _maskSet != nullptr ? static_cast<uint32>( _maskSet->_listMask.size() ) : 0u;
    }

    const uint8* BoneLODMasks::findMask( uint32 level, uint32 boneCount, bool bHasDependents ) const
    {
        // 자동 마스크는 이 메시만 보고 지었다 — 이 포즈를 읽는 유닛(리더를 따르는 부품 · 리그 대상)이 있으면 그 유닛이 쓰는 본을 모른다.
        const bool bOff = gv_animationBoneLOD == 0 || level == 0 || level > getMaskCount() || ( _maskSet->_bAuto == SW_TRUE && bHasDependents );
        if ( bOff )
            return nullptr;
        const vector<uint8>& mask = _maskSet->_listMask[level - 1];
        return mask.size() == boneCount ? mask.data() : nullptr;
    }

    uint32 BoneLODMasks::getEvaluatedBoneCount( uint32 level, uint32 boneCount, bool bHasDependents ) const
    {
        return findMask( level, boneCount, bHasDependents ) != nullptr ? _maskSet->_listBoneCount[level - 1u] : boneCount;
    }

    SkeletalMeshComponent::SkeletalMeshComponent( GameObject& owner )
        : MeshComponent{ owner }
        , _skeleton{ SkeletalMeshComponentInternal::getImplicitSkeleton() }
        , _skinSourceMesh{}
        , _skinSourceContentID{}
        , _localPose{}
        , _listModelSpace{}
        , _listSkinPalette{}
        , _listDependency{}
        , _listTask{}
        , _phaseTaskIDAllocator{}
        , _phaseTaskSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &SkeletalMeshComponent::unregisterAnimationPhaseTask, this ) }
        , _listLeaderBone{}
        , _leader{}
        , _leaderMapSkeletonID{}
        , _skinBindingContentID{}
        , _skinBindingSkeletonID{}
        , _pAnimationSystem{ nullptr }
        , _frameContext{}
        , _lodClient{ *this }
        , _lodState{}
        , _boneLODMasks{}
        , _mirrorBoneMap{}
        , _interpolationFrom{}
        , _interpolationTarget{}
        , _listInterpolationTargetModel{}
        , _updatePhase{ 0 }
        , _framesSinceEvaluation{ 0 }
        , _effectiveDivisor{ 1 }
        , _modelSpaceRevision{ 0 }
        , _listMorphWeight{}
        , _pCrowdBucket{ nullptr }
        , _pVertexAnimationClip{ nullptr }
        , _crowdMode{ AnimationCrowdMode::Own }
        , _drawnSkinSlot{ AnimationSkinAllocation::kNone }
        , _bFollowParentPose{ SW_FALSE }
        , _bVisibleHint{ SW_TRUE }
        , _bPoseDirty{ SW_TRUE }
        , _bInterpolateFrame{ SW_FALSE }
        , _bInterpolationReady{ SW_FALSE }
        , _bShareCrowdPose{ SW_FALSE }
        , _bHasDependents{ SW_FALSE }
        , _bRuntimeSkeleton{ SW_FALSE }
        , _bModelSpaceStale{ SW_FALSE }
        , _reserved{ 0 }
    {
        resetPoseBuffers();
    }

    SkeletalMeshComponent::~SkeletalMeshComponent()
    {
        leaveCrowd();
        // 등록된 일에 알린다 — 일이 이 유닛 포인터를 들고 있으면 놓게 한다.
        for ( const AnimationPhaseTask& task : _listTask )
        {
            task.call<&AnimationPhaseTaskTable::_meshDetached>( *this );
        }
        _listTask.clear();
    }

    void SkeletalMeshComponent::onBeginPlay()
    {
        MeshComponent::onBeginPlay();
        if ( _bFollowParentPose == SW_TRUE )
        {
            GameObject* pParent = getOwner().getParent();
            if ( pParent != nullptr )
                setLeaderPose( pParent->getComponent<SkeletalMeshComponent>() );
        }
    }

    void SkeletalMeshComponent::onRegister( GameObjectManager& manager )
    {
        MeshComponent::onRegister( manager );
        _pAnimationSystem = &manager.getSubsystem<AnimationSubsystem>();
        _pAnimationSystem->registerMesh( this );
        _lodRegistration = _pAnimationSystem->getLODBudget().registerClient( &_lodClient );
        _updatePhase     = _pAnimationSystem->takeUpdatePhase();
    }

    void SkeletalMeshComponent::onUnregister( GameObjectManager& manager )
    {
        leaveCrowd();
        _lodRegistration.reset();
        manager.getSubsystem<AnimationSubsystem>().unregisterMesh( this );
        _pAnimationSystem = nullptr;
        MeshComponent::onUnregister( manager );
    }

    void SkeletalMeshComponent::onPropertyChanged( PropertyName propertyName )
    {
        MeshComponent::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( SkeletalMeshComponent, _skeletonPath ) )
            resolveSkeleton();
        else if ( propertyName == SW_PROPERTY_NAME( SkeletalMeshComponent, _updateRateDivisor ) )
            setUpdateRateDivisor( _updateRateDivisor );
        else if ( propertyName == SW_PROPERTY_NAME( SkeletalMeshComponent, _bShareCrowdPose ) )
            setShareCrowdPose( _bShareCrowdPose == SW_TRUE );
    }

    bool SkeletalMeshComponent::pollReadyToAppear()
    {
        // 모든 작업에 묻는다(하나가 거짓이어도 나머지가 마무리할 기회를 갖게 끝까지 돈다).
        bool bReady = true;
        for ( const AnimationPhaseTask& task : _listTask )
        {
            bReady = task.pollAnimationAssetsReady() && bReady;
        }
        return bReady;
    }

    void SkeletalMeshComponent::resolveRenderAssets()
    {
        MeshComponent::resolveRenderAssets();
        resolveSkinInstanceMesh();
        resolveSkeleton();
    }

    void SkeletalMeshComponent::setSkeletonPath( string_view path )
    {
        _skeletonPath     = string{ path };
        _bRuntimeSkeleton = SW_FALSE;
        resolveSkeleton();
    }

    void SkeletalMeshComponent::setSkeleton( shared_ptr<const Skeleton> skeleton )
    {
        // 코드가 정한 스켈레톤은 경로가 빈 동안 렌더 에셋을 다시 풀어도(시작 · 메시 교체) 암묵 스켈레톤으로 돌아가지 않는다.
        _bRuntimeSkeleton = ( skeleton != nullptr ) ? SW_TRUE : SW_FALSE;
        assignSkeleton( std::move( skeleton ) );
    }

    void SkeletalMeshComponent::applyExternalPose()
    {
        _localPose.computeModelSpace( _skeleton->getParentIndices(), _listModelSpace );
        ++_modelSpaceRevision;
        refreshSkinPalette();
        _bPoseDirty = SW_FALSE;
    }

    void SkeletalMeshComponent::assignSkeleton( shared_ptr<const Skeleton> skeleton )
    {
        if ( skeleton == nullptr )
            skeleton = SkeletalMeshComponentInternal::getImplicitSkeleton();
        _skeleton = SharedAssetRef<Skeleton>{ std::move( skeleton ) };
        resetPoseBuffers();
        refreshSkinnedBounds();
    }

    const Skeleton& SkeletalMeshComponent::getSkeleton() const
    {
        return *_skeleton;
    }

    bool SkeletalMeshComponent::hasDataSkeleton() const
    {
        return _skeleton.get() != SkeletalMeshComponentInternal::getImplicitSkeleton().get();
    }

    void SkeletalMeshComponent::setSkinSourceMesh( shared_ptr<Mesh> source )
    {
        // 같은 원본 · 같은 내용을 이미 그리고 있으면 다시 걸지 않는다 — 외형 재조립이 같은 차림의 구운 메시를 다시 건네면 군중 묶음 · 팔로워 메시 · 메시 사건(절단)을 다시 묶었다.
        const bool bDrawing = source != nullptr && source == _skinSourceMesh && source == getMesh() && isMeshLoading() == false;
        if ( bDrawing && source->getContentID() == _skinSourceContentID )
            return;
        leaveCrowd();
        _skinSourceMesh = nullptr;
        _skinSourceContentID.reset();
        setMesh( std::move( source ) ); // `onMeshAssigned` 가 새 원본으로 삼고 알린다
        _bPoseDirty = SW_TRUE;
    }

    void SkeletalMeshComponent::resolveSkeleton()
    {
        // 경로가 비었고 런타임에 정한 스켈레톤이면 그대로 둔다 — 렌더 에셋을 다시 풀어도(resolveRenderAssets) 암묵 스켈레톤으로 덮지 않는다.
        if ( _skeletonPath.empty() && _bRuntimeSkeleton == SW_TRUE )
        {
            resolveBoneLOD();
            resolveMirrorTable();
            return;
        }
        shared_ptr<const Skeleton> skeleton;
        if ( _skeletonPath.empty() == false )
        {
            skeleton = SharedAssetCache<Skeleton>::load( _skeletonPath ).snapshot();
            if ( skeleton == nullptr )
                SW_LOG_ERROR_ID( "SkeletalMeshComponent.SkeletonCouldNotLoaded", "Skeleton '%#' could not be loaded - using a one-bone implicit skeleton", _skeletonPath.c_str() );
        }
        if ( skeleton == nullptr )
            skeleton = SkeletalMeshComponentInternal::getImplicitSkeleton();
        if ( skeleton.get() != _skeleton.get() )
            assignSkeleton( std::move( skeleton ) );
        // 본 LOD · 미러 표는 이 스켈레톤의 곁 파일이다 — 스켈레톤을 정한 뒤다.
        resolveBoneLOD();
        resolveMirrorTable();
    }

    string SkeletalMeshComponent::findSidePath( string ( *pfnMakePath )( string_view ) ) const
    {
        // 곁 파일은 선택이다. 변형은 곁에 없으면 부모의 것을 쓴다(본 이름으로 찾으므로 그대로 맞는다).
        string path = pfnMakePath( _skeletonPath.path() );
        for ( const string& basePath : _skeleton->getBasePaths() )
        {
            if ( path.empty() == false && AssetIO::hasAsset( AssetID{ path } ) )
                break;
            path = pfnMakePath( basePath );
        }
        if ( path.empty() || AssetIO::hasAsset( AssetID{ path } ) == false )
            return string{};
        return path;
    }

    void SkeletalMeshComponent::resolveBoneLOD()
    {
        const string path = findSidePath( &SkeletonBoneLOD::makePathForSkeleton );
        if ( path.empty() )
        {
            _boneLODMasks.setTable( nullptr ); // 없으면 조용히 본 LOD 없이 간다
            refreshBoneLODMasks();
            return;
        }
        shared_ptr<const SkeletonBoneLOD> boneLOD = SharedAssetCache<SkeletonBoneLOD>::load( path ).snapshot();
        if ( boneLOD.get() == _boneLODMasks.findTable() )
            return;
        _boneLODMasks.setTable( std::move( boneLOD ) );
        refreshBoneLODMasks();
    }

    void SkeletalMeshComponent::resolveMirrorTable()
    {
        const string                          path  = findSidePath( &SkeletonMirrorTable::makePathForSkeleton );
        shared_ptr<const SkeletonMirrorTable> table = path.empty() ? nullptr : SharedAssetCache<SkeletonMirrorTable>::load( path ).snapshot(); // 못 읽으면 읽는 쪽이 오류를 남겼다
        if ( table.get() != _mirrorBoneMap.findTable() )
            _mirrorBoneMap.setTable( std::move( table ) );
    }

    void SkeletalMeshComponent::refreshBoneLODMasks()
    {
        SkeletonBoneLODMaskCache* pCache = _pAnimationSystem != nullptr ? &_pAnimationSystem->getBoneLODMaskCache() : nullptr;
        _boneLODMasks.refresh( *_skeleton, hasDataSkeleton(), _skinSourceMesh.get(), pCache, _skeletonPath );
    }

    const uint8* SkeletalMeshComponent::findBoneLODMask() const
    {
        return _boneLODMasks.findMask( _lodState._boneLODLevel, _skeleton->getBoneCount(), hasAnimationDependents() );
    }

    uint32 SkeletalMeshComponent::getEvaluatedBoneCount() const
    {
        return _boneLODMasks.getEvaluatedBoneCount( _lodState._boneLODLevel, _skeleton->getBoneCount(), hasAnimationDependents() );
    }

    bool SkeletalMeshComponent::validateBonesWhenNotRendered( string_view userName ) const
    {
        if ( shouldUpdateBonesWhenNotRendered() )
            return true;
        // 화면 밖에서 본을 갱신하지 않으면 판정이 마지막으로 보이던 포즈의 소켓 · 본으로 맞힌다(루트만 따라가고 팔다리는 얼어 있다). 조용히 올리지 않는다 — 비용이 드는 선택은 데이터에 보이게 둔다.
        SW_LOG_ERROR_ID( "SkeletalMeshComponent.HitDetectionNeedsBonesWhenNotRendered",
                         "'%#': '%#' reads bones for hit detection but the skeletal mesh's _visibilityBasedTickOption is AlwaysTickPose - set it to AlwaysTickPoseAndRefreshBones",
                         getOwnerName().c_str(), userName );
        return false;
    }

    void SkeletalMeshComponent::applyAnimationLOD( const AnimationLODState& state )
    {
        _lodState = state;
        setVisibleHint( state._bVisible == SW_TRUE );
    }

    uint32 SkeletalMeshComponent::getSkinSlot() const
    {
        const bool bHasSkin = getRawMesh() != nullptr && getRawMesh()->hasSkin();
        if ( _crowdMode == AnimationCrowdMode::VertexAnimation || bHasSkin == false )
            return AnimationSkinAllocation::kNone;
        const bool bShared = _crowdMode == AnimationCrowdMode::Shared && _pCrowdBucket != nullptr;
        return bShared ? _pCrowdBucket->getSkinSlot() : _skinSlot.get();
    }

    void SkeletalMeshComponent::onMeshAssigned()
    {
        MeshComponent::onMeshAssigned();
        const Mesh* const pAssigned     = getRawMesh();
        const Mesh* const pSourceBefore = _skinSourceMesh.get();
        resolveSkinInstanceMesh();
        // 원본이 바뀐 호출 한 번만 알린다. VAT · 군중 묶음 메시로 갈아 끼우는 것은 원본이 그대로라 알리지 않고,
        // 원본을 정하다 다시 들어온 `setMesh`(모프 → 강체 스킨 원본)는 안쪽 호출이 알렸으니 메시가 바뀐 바깥 호출은 넘긴다.
        const bool bSourceChanged = _skinSourceMesh.get() != pSourceBefore && getRawMesh() == pAssigned;
        if ( bSourceChanged )
            GameObjectEvents::broadcast( getOwner(), &GameObjectEvents::_skinnedMeshResolved, *this );
    }

    void SkeletalMeshComponent::resolveSkinInstanceMesh()
    {
        const shared_ptr<Mesh>& assigned             = getMesh();
        const bool              bVertexAnimationMesh = _crowdMode == AnimationCrowdMode::VertexAnimation && assigned != nullptr && assigned != _skinSourceMesh;
        const bool              bNoSkin              = assigned == nullptr || ( assigned->hasSkin() == false && assigned->getMorphTargetCount() == 0 );
        if ( bVertexAnimationMesh == false && bNoSkin )
        {
            // 원본을 놓는다. 남겨 두면 다음 군중 평가가 옛 원본을 setMesh 로 다시 걸어 읽던 로드를 지운다.
            if ( _skinSourceMesh != nullptr )
            {
                leaveCrowd();
                _skinSourceMesh = nullptr;
                _skinSourceContentID.reset();
                refreshDrawnSkinSlot();
            }
            return;
        }
        // 스킨 없는 모프 메시 — 본 하나의 스킨 원본으로 바꿔 GPU 스키닝 컴퓨트(모프 가중치를 거는 곳)에 들게 한다.
        if ( bVertexAnimationMesh == false && assigned->hasSkin() == false )
            setMesh( Mesh::getOrCreateRigidSkinSource( *assigned ) );
        // 사본을 두지 않는다 — 스킨 결과는 칸마다라(AnimationSkinAllocation) 원본 메시를 그대로 그린다(군중 묶음도 원본을 그린다).
        // 지금 메시가 원본이거나 VAT 메시이고 원본이 그대로면 둔다. 원본이 바뀌었으면(핫 리로드 · 다른 id) 군중을 놓고 새 원본을 그린다 — 다음 평가가 다시 묶는다.
        const shared_ptr<Mesh>& current      = getMesh();
        const bool              bSourceFresh = _skinSourceMesh != nullptr && _skinSourceMesh->getContentID() == _skinSourceContentID;
        const bool              bCrowdMesh   = _crowdMode == AnimationCrowdMode::VertexAnimation && current != _skinSourceMesh;
        const bool              bSourceInUse = current == _skinSourceMesh || bCrowdMesh;
        if ( bSourceFresh && bSourceInUse )
            return;
        shared_ptr<Mesh> source = bCrowdMesh ? _skinSourceMesh : current;
        leaveCrowd();
        _skinSourceMesh      = source;
        _skinSourceContentID = source->getContentID();
        refreshSkinnedBounds();
        if ( current != source )
            setMesh( std::move( source ) );
        refreshDrawnSkinSlot();
    }

    void SkeletalMeshComponent::refreshSkinnedBounds()
    {
        if ( _skinSourceMesh == nullptr )
            return;
        float32 radius = _skinSourceMesh->getBoundingRadius();
        if ( hasDataSkeleton() )
        {
            const float3 center = _skinSourceMesh->getLocalBoundsCenter();
            for ( const float4x4& bone : _skeleton->getReferenceModel() )
            {
                radius = MathUtil::max( radius, ( float3{ bone._41, bone._42, bone._43 } - center ).getLength() );
            }
        }
        setBoundsRadius( radius * MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._skinnedBoundsScale ); // 포즈가 레퍼런스 밖으로 정점을 옮겨도 컬링에 잘리지 않게
    }

    void SkeletalMeshComponent::refreshDrawnSkinSlot()
    {
        const uint32 skinSlot = getSkinSlot();
        if ( skinSlot == _drawnSkinSlot )
            return;
        _drawnSkinSlot = skinSlot;
        markRenderStateDirty();
        getOwner().forEachComponentOfType<MeshSectionComponent>( []( MeshSectionComponent* pSection )
        { pSection->markRenderStateDirty(); } );
    }

    void SkeletalMeshComponent::resetPoseBuffers()
    {
        _localPose.setToReference( *_skeleton );
        _localPose.computeModelSpace( _skeleton->getParentIndices(), _listModelSpace );
        ++_modelSpaceRevision;
        refreshSkinPalette();
        _leaderMapSkeletonID.reset();
        _bPoseDirty          = SW_TRUE;
        _bInterpolationReady = SW_FALSE;
        _boneLODMasks.invalidateSkeleton();
        refreshBoneLODMasks();
    }

    void SkeletalMeshComponent::refreshSkinPalette()
    {
        const shared_ptr<Mesh>& mesh = getMesh();
        if ( mesh == nullptr || mesh->hasSkin() == false )
            return;
        Pose::computeSkinPalette( mesh->getSkinBinding()._listInverseBind, _listModelSpace, _listSkinPalette );
#if defined( SW_DO_CHECKS )
        SkeletalMeshComponentInternal::reportNonFinitePalette( *this, _listSkinPalette );
#endif
    }

    void SkeletalMeshComponent::refreshSkinBinding()
    {
        const shared_ptr<Mesh>& mesh = getMesh();
        if ( mesh == nullptr || mesh->hasSkin() == false )
            return; // 군중 VAT 메시처럼 스킨이 없으면 팔레트를 쓰지 않는다 — 스킨 원본으로 돌아오면 지난 값 그대로다
        const bool bSameBinding = _skinBindingContentID == mesh->getContentID() && _skinBindingSkeletonID == _skeleton->getContentID();
        if ( bSameBinding )
            return;
        _skinBindingContentID  = mesh->getContentID();
        _skinBindingSkeletonID = _skeleton->getContentID();
        _bPoseDirty            = SW_TRUE;
        // 암묵 스켈레톤은 외형을 입기 전의 자리다 — 본이 하나뿐이라 비교할 것이 없다.
        if ( hasDataSkeleton() && _skeleton->canDrawSkinBinding( mesh->getSkinBinding() ) == false )
        {
            SW_LOG_ERROR_ID( "SkeletalMeshComponent.SkinnedMeshExpectsBones", "Skinned mesh '%#' (%# bones) does not fit skeleton '%#' (%# bones): a bone is missing or the bone layout differs - re-import the mesh against this skeleton",
                             getMeshID().c_str(), mesh->getSkinBoneCount(), _skeletonPath.c_str(), _skeleton->getBoneCount() );
        }
    }

    bool SkeletalMeshComponent::tryGetBoneModelTransform( const hashed_string& boneName, float4x4& outTransform ) const
    {
        const optional<uint32>  boneIndex      = _skeleton->findBoneIndex( boneName );
        const vector<float4x4>& listModelSpace = getModelSpaceTransforms();
        if ( boneIndex.has_value() == false || *boneIndex >= listModelSpace.size() )
            return false;
        outTransform = listModelSpace[*boneIndex];
        return true;
    }

    bool SkeletalMeshComponent::tryGetSkeletonSocketTransform( const hashed_string& socketName, float4x4& outTransform ) const
    {
        const SkeletonSocket* pSocket = _skeleton->findSocket( socketName );
        float4x4              bone;
        if ( pSocket == nullptr || tryGetBoneModelTransform( pSocket->_parentBone, bone ) == false )
            return false;
        outTransform = pSocket->_localTransform.toMatrix() * bone;
        return true;
    }

    void SkeletalMeshComponent::setLeaderPose( SkeletalMeshComponent* pLeader )
    {
        SkeletalMeshComponent* pOld = findLeaderPose();
        if ( pOld == pLeader )
            return;
        if ( pOld != nullptr )
            removeAnimationDependency( pOld );
        _leader = ( pLeader != nullptr && pLeader != this ) ? TComponentHandle<SkeletalMeshComponent>{ pLeader } : TComponentHandle<SkeletalMeshComponent>{};
        _leaderMapSkeletonID.reset();
        if ( pLeader != nullptr && pLeader != this )
            addAnimationDependency( pLeader );
        _bPoseDirty = SW_TRUE;
        notifyOrderChanged();
    }

    SkeletalMeshComponent* SkeletalMeshComponent::findLeaderPose() const
    {
        GameObjectManager* pManager = _leader.isValid() ? findMutableManager() : nullptr;
        return pManager != nullptr ? pManager->resolveComponent( _leader ) : nullptr;
    }

    void SkeletalMeshComponent::addAnimationDependency( SkeletalMeshComponent* pUpstream )
    {
        if ( pUpstream == nullptr || pUpstream == this )
            return;
        const TComponentHandle<SkeletalMeshComponent> handle{ pUpstream };
        if ( VectorUtil::addUnique( _listDependency, handle ) == false )
            return;
        notifyOrderChanged();
    }

    void SkeletalMeshComponent::removeAnimationDependency( SkeletalMeshComponent* pUpstream )
    {
        if ( pUpstream == nullptr )
            return;
        if ( VectorUtil::removeSingle( _listDependency, TComponentHandle<SkeletalMeshComponent>{ pUpstream } ) == 0 )
            return;
        notifyOrderChanged();
    }

    Subscription SkeletalMeshComponent::addAnimationPhaseTask( const AnimationPhaseTaskTable& table, void* pOwner )
    {
        // 등록 순서가 단계 안의 실행 순서라 vector 를 둔다. 구독 하나가 등록 하나다. 같은 작업을 두 번 올리면 두 번 돈다(쥔 쪽이 하나만 든다).
        SW_ASSERT( table._isActive.isBound() && table._poseAccess.isBound() ); // `make` 가 채우는 필수 칸
        const uint64 registrationID = _phaseTaskIDAllocator.allocate();
        _listTask.emplace_back( table, pOwner, registrationID );
        _bPoseDirty = SW_TRUE;
        return _phaseTaskSubscriptionTarget.makeSubscription( registrationID );
    }

    void SkeletalMeshComponent::unregisterAnimationPhaseTask( uint64 registrationID )
    {
        const optional<AnimationPhaseTask> task = VectorUtil::extractBy<&AnimationPhaseTask::getRegistrationID>( _listTask, registrationID );
        if ( task.has_value() == false )
            return;
        task->call<&AnimationPhaseTaskTable::_meshDetached>( *this );
        _bPoseDirty = SW_TRUE;
    }

    void SkeletalMeshComponent::setUpdateRateDivisor( uint32 divisor )
    {
        _updateRateDivisor = MathUtil::max( divisor, 1u );
    }

    void SkeletalMeshComponent::setShareCrowdPose( bool bShare )
    {
        const uint8 shareFlag    = bShare ? SW_TRUE : SW_FALSE;
        const bool  bModeMatches = bShare || _crowdMode == AnimationCrowdMode::Own;
        if ( _bShareCrowdPose == shareFlag && bModeMatches )
            return;
        _bShareCrowdPose = shareFlag;
        if ( bShare )
        {
            // 다음 평가가 묶음 · 혼자 · VAT 를 정한다.
            _bPoseDirty = SW_TRUE;
            return;
        }
        returnToOwnSkinSlot();
    }

    void SkeletalMeshComponent::returnToOwnSkinSlot()
    {
        leaveCrowd();
        if ( _skinSourceMesh != nullptr && getMesh() != _skinSourceMesh )
            setMesh( _skinSourceMesh );
        refreshDrawnSkinSlot();
        _bPoseDirty = SW_TRUE;
    }

    uint32 SkeletalMeshComponent::getMorphTargetCount() const
    {
        const Mesh* pMesh = getRawMesh();
        return ( pMesh != nullptr ) ? pMesh->getMorphTargetCount() : 0u;
    }

    optional<uint32> SkeletalMeshComponent::findMorphTargetIndex( const hashed_string& targetName ) const
    {
        const Mesh* pMesh = getRawMesh();
        if ( pMesh == nullptr )
            return nullopt;
        return pMesh->findMorphTargetIndex( targetName );
    }

    void SkeletalMeshComponent::addMorphWeight( uint32 targetIndex, float32 weight )
    {
        if ( targetIndex < _listMorphWeight.size() )
            _listMorphWeight[targetIndex] += weight;
    }

    bool SkeletalMeshComponent::hasActiveMorphWeights() const
    {
        return ContainerUtil::containsIf( _listMorphWeight, []( float32 weight )
        { return weight != 0.0f; } );
    }

    const AnimationPhaseTask* SkeletalMeshComponent::findSolePoseWriter() const
    {
        const AnimationPhaseTask* pWriter = nullptr;
        for ( const AnimationPhaseTask& task : _listTask )
        {
            if ( task.call<&AnimationPhaseTaskTable::_poseAccess>() != AnimationPoseAccess::Writes )
                continue;
            if ( pWriter != nullptr )
                return nullptr;
            pWriter = &task;
        }
        return pWriter;
    }

    bool SkeletalMeshComponent::hasPoseWriter() const
    {
        return ContainerUtil::containsIf( _listTask, []( const AnimationPhaseTask& task )
        { return task.call<&AnimationPhaseTaskTable::_poseAccess>() == AnimationPoseAccess::Writes; } );
    }

    bool SkeletalMeshComponent::describeSharedPose( AnimationSharedPoseRequest& outRequest ) const
    {
        // 리더를 따르거나 포즈를 쓰는 작업이 둘 이상(후처리 IK 등)이면 유닛마다 포즈가 다르다 — 나눌 수 없다. 모프 가중치(얼굴 · 커브)도 묶음이 나누지 않는다.
        // 읽기 작업(외형 소켓)은 세지 않는다 — 묶음을 나누면 묶음의 포즈를 읽는다(`getModelSpaceTransforms`).
        const bool bPoseNotShareable = _leader.isValid() || hasActiveMorphWeights();
        if ( bPoseNotShareable )
            return false;
        const AnimationPhaseTask* pWriter = findSolePoseWriter();
        return pWriter != nullptr && pWriter->call<&AnimationPhaseTaskTable::_describeSharedPose>( outRequest );
    }

    bool SkeletalMeshComponent::joinLeaderCrowdBucket( AnimationCrowd& crowd, bool bVisible )
    {
        // 리더를 따르는 부품은 리더가 묶음을 나눌 때만 나눈다 — 리더가 혼자 평가하면 그 포즈를 옮겨야 하므로 부품도 혼자다.
        // 자기 포즈를 쓰는 작업이 있거나 모프 가중치가 있으면 리더와 포즈가 달라 나눌 수 없다.
        const SkeletalMeshComponent* pLeader         = findLeaderPose();
        const bool                   bLeaderShared   = pLeader != nullptr && pLeader->_crowdMode == AnimationCrowdMode::Shared && pLeader->_pCrowdBucket != nullptr;
        const bool                   bOwnPoseDiffers = hasPoseWriter() || hasActiveMorphWeights();
        if ( bLeaderShared == false || bOwnPoseDiffers )
            return false;
        AnimationCrowdBucket* pBucket = crowd.joinFollowerBucket( _pCrowdBucket, *pLeader->_pCrowdBucket, _skeleton.snapshot(), _skinSourceMesh, _skinningMethod );
        if ( pBucket == nullptr )
            return false;
        enterCrowdBucket( *pBucket, bVisible );
        return true;
    }

    void SkeletalMeshComponent::enterCrowdBucket( AnimationCrowdBucket& bucket, bool bVisible )
    {
        // 묶음 메시는 원본이다 — VAT 에서 넘어왔을 때만 바뀐다. 묶음에 들기 전에 바꾼다(`onMeshAssigned` 가 원본을 다시 정하며 군중을 놓을 수 있다).
        if ( getMesh() != bucket.getMesh() )
            setMesh( bucket.getMesh() );
        if ( &bucket != _pCrowdBucket )
        {
            leaveCrowd();
            AnimationCrowd::addReference( &bucket );
            _pCrowdBucket = &bucket;
            ++_modelSpaceRevision; // 본의 출처가 바뀌었다(`getModelSpaceRevision`)
        }
        _crowdMode = AnimationCrowdMode::Shared;
        AnimationCrowd::countMember( bucket, bVisible );
        // 묶음이 포즈를 만든다 — 이 유닛은 포즈 단계를 돌지 않는다.
        _frameContext._bPoseNeeded = SW_FALSE;
        _bInterpolateFrame         = SW_FALSE;
    }

    void SkeletalMeshComponent::leaveCrowd()
    {
        // 묶음의 참조만 놓는다. 군중이 빌려준 메시는 없다(묶음 · 혼자 모두 원본을 그린다).
        if ( _pCrowdBucket != nullptr )
        {
            AnimationCrowd::releaseReference( _pCrowdBucket );
            _pCrowdBucket = nullptr;
            ++_modelSpaceRevision; // 본의 출처가 바뀌었다(`getModelSpaceRevision`)
        }
        _pVertexAnimationClip = nullptr;
        _crowdMode            = AnimationCrowdMode::Own;
    }

    void SkeletalMeshComponent::updateCrowdMembership( AnimationCrowd& crowd )
    {
        updateCrowdState( crowd );
        refreshDrawnSkinSlot();
    }

    void SkeletalMeshComponent::updateCrowdState( AnimationCrowd& crowd )
    {
        // 묶음 · VAT 는 세계 시계 하나로 흐른다 — 배속이 다른 유닛(슬로 · 정지 · 되감기)은 혼자 평가한다.
        const bool bOwnTime     = getOwner().computeTimeScale() != 1.0f;
        const bool bCannotShare = _bShareCrowdPose == SW_FALSE || _skinSourceMesh == nullptr;
        if ( bCannotShare || bOwnTime )
        {
            // 판정은 입력(공유 깃발)을 바꾸지 않는다 — 원본이 잠시 없어도 다시 오면 다음 평가가 묶는다.
            if ( _crowdMode != AnimationCrowdMode::Own )
                returnToOwnSkinSlot();
            return;
        }
        const bool bVisible = _bVisibleHint == SW_TRUE || shouldUpdateBonesWhenNotRendered();
        if ( _leader.isValid() && joinLeaderCrowdBucket( crowd, bVisible ) )
            return;
        AnimationSharedPoseRequest      request{};
        shared_ptr<const AnimationClip> clip;
        shared_ptr<const AnimationClip> nextClip;
        if ( describeSharedPose( request ) )
        {
            request._skinningMethod           = _skinningMethod; // 묶음은 같은 방식의 유닛끼리만 나눈다
            const AnimationPhaseTask* pWriter = findSolePoseWriter();
            clip                              = pWriter->call<&AnimationPhaseTaskTable::_findSharedPoseClip>( request._pClip );
            if ( request._pNextClip != nullptr )
                nextClip = pWriter->call<&AnimationPhaseTaskTable::_findSharedPoseClip>( request._pNextClip );
        }

        const bool bBlending = request._pNextClip != nullptr;
        if ( clip != nullptr && bBlending )
        {
            // 반복 클립 둘 사이의 페이드 — 같은 프레임에 같은 전이를 시작한 유닛과 섞기 묶음을 나눈다(VAT 로 가지 않는다).
            AnimationCrowdBucket* pBlendBucket = nextClip != nullptr ? crowd.joinBlendBucket( _pCrowdBucket, request, _skeleton.snapshot(), _skinSourceMesh, clip, nextClip ) : nullptr;
            if ( pBlendBucket != nullptr )
            {
                enterCrowdBucket( *pBlendBucket, bVisible );
                return;
            }
        }
        else if ( clip != nullptr )
        {
            // 아주 멀면 VAT — 따르는 유닛이 없고 재생 속도가 1 일 때(셰이더는 VAT 시계를 그대로 흘린다).
            // 듀얼 쿼터니언 유닛은 군중이 VAT 를 주지 않아 묶음으로 남는다(VAT 는 선형으로 굽는다).
            // 본을 판정에 쓰는 유닛(`AlwaysTickPoseAndRefreshBones`)은 VAT 로 가지 않는다 — VAT 는 본을 갱신하지 않아 히트 존 · 소켓이 굳는다(묶음은 모델 공간을 준다).
            const bool bUseVertexAnimation =
                _lodState._bVertexAnimation == SW_TRUE && _bHasDependents == SW_FALSE && shouldUpdateBonesWhenNotRendered() == false && request._playRate == 1.0f;
            if ( bUseVertexAnimation )
            {
                shared_ptr<Mesh> vertexMesh =
                    crowd.getOrCreateVertexAnimationMesh( _skinSourceMesh, _skeleton.snapshot(), clip, request._bAnchorRootMotion == SW_TRUE, _skinningMethod, getMeshID() );
                if ( vertexMesh != nullptr )
                {
                    const bool bEntering = _crowdMode != AnimationCrowdMode::VertexAnimation || _pVertexAnimationClip != clip.get();
                    leaveCrowd();
                    _crowdMode            = AnimationCrowdMode::VertexAnimation;
                    _pVertexAnimationClip = clip.get();
                    if ( getMesh() != vertexMesh )
                        setMesh( std::move( vertexMesh ) );
                    // 들어갈 때 한 번 — VAT 시계 + 오프셋 = 이 유닛의 클립 시각. 그 뒤로 둘이 같은 dt 로 흘러 다시 적지 않는다(인스턴스를 다시 올리지 않는다).
                    // 오프셋은 셰이더가 받는 접힌 시계로 잰다(감사 C-12) — 접지 않은 시계로 재면 오프셋이 실행 시간만큼 커져 float 정밀도를 잃는다.
                    if ( bEntering )
                    {
                        const float32 shaderClock = crowd.getShaderClock( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._shaderTimeRollover );
                        setVertexAnimationPhase( request._time - shaderClock );
                    }
                    _frameContext._bPoseNeeded = SW_FALSE;
                    _bInterpolateFrame         = SW_FALSE;
                    return;
                }
            }
            AnimationCrowdBucket* pBucket = crowd.joinBucket( _pCrowdBucket, request, _skeleton.snapshot(), _skinSourceMesh, clip );
            if ( pBucket != nullptr )
            {
                enterCrowdBucket( *pBucket, bVisible );
                return;
            }
        }

        // 혼자 — 원본을 자기 칸으로 평가한다. 묶음 · VAT 에서 막 넘어왔으면 이번 프레임 포즈를 만든다(가진 포즈가 없다).
        const bool bWasShared = _crowdMode != AnimationCrowdMode::Solo;
        if ( _pCrowdBucket != nullptr )
        {
            // 묶음의 마지막 포즈에서 이어 간다(섞기 시작이 튀지 않게).
            _localPose = _pCrowdBucket->getLocalPose();
            AnimationCrowd::releaseReference( _pCrowdBucket );
            _pCrowdBucket = nullptr;
            ++_modelSpaceRevision; // 본의 출처가 바뀌었다(`getModelSpaceRevision`)
        }
        _pVertexAnimationClip = nullptr;
        if ( getMesh() != _skinSourceMesh )
            setMesh( _skinSourceMesh );
        _crowdMode = AnimationCrowdMode::Solo;
        if ( bWasShared )
        {
            _frameContext._bPoseNeeded = SW_TRUE;
            _bInterpolationReady       = SW_FALSE;
        }
    }

    void SkeletalMeshComponent::notifyOrderChanged()
    {
        if ( _pAnimationSystem != nullptr )
            _pAnimationSystem->markOrderDirty();
    }

    bool SkeletalMeshComponent::beginAnimationFrame( float32 deltaSeconds, uint64 frameIndex, uint64 updateFrame )
    {
        // 계층에서 꺼진 오브젝트는 평가하지 않는다(언리얼도 꺼진 액터의 애님을 틱하지 않는다) — 풀에 쉬는 적이 일하는 유닛 · 군중 수에 남지 않게.
        const GameObject& owner = getOwner();
        if ( owner.isActiveInHierarchy() == false )
            return false;
        // 스켈레톤을 바꿨으면(다시 받은 스켈레톤 · `setSkeleton`) 본 수가 달라질 수 있다 — 포즈 버퍼를 다시 맞춘다.
        if ( _localPose.getBoneCount() != _skeleton->getBoneCount() )
            resetPoseBuffers();
        refreshSkinBinding();
        // 그리는 메시의 모프 타깃 수에 가중치 칸을 맞춘다(메시가 바뀌었을 수 있다 — 핫 리로드 · 군중 묶음 · 사본).
        const uint32 morphTargetCount = getMorphTargetCount();
        if ( _listMorphWeight.size() != morphTargetCount )
            _listMorphWeight.assign( morphTargetCount, 0.0f );
        // 본 LOD 표를 다시 받았거나(핫 리로드) 스킨 원본 · 핵심 본이 바뀌었으면 마스크를 다시 짓는다(열쇠가 같으면 비교만 한다).
        refreshBoneLODMasks();
        bool bActive = _bPoseDirty == SW_TRUE || _leader.isValid();
        for ( const AnimationPhaseTask& task : _listTask )
        {
            bActive = bActive || task.call<&AnimationPhaseTaskTable::_isActive>();
        }
        if ( bActive == false )
            return false;

        // 갱신 주기: 시간 단계는 매 프레임 돌고(알림 · 루트 모션이 늦지 않게), 포즈는 주기마다 만든다. 화면 밖이면 포즈를 건너뛴다.
        // 주기는 PROPERTY(하한)와 LOD 판정 중 큰 쪽이고, 위상을 더해 같은 주기의 유닛이 한 프레임에 몰리지 않게 한다.
        const uint32 previousDivisor = _effectiveDivisor;
        _effectiveDivisor            = MathUtil::max( _updateRateDivisor, MathUtil::max( _lodState._updateRateDivisor, 1u ) );
        // 시간이 멈춘 프레임은 주기를 세지 않는다. `updateFrame` 이 서 있어 차례가 되풀이되면 보간이 멈춘 프레임 수만큼 목표로 다가가, 로딩 길이에 따라 포즈(와 그것을 따르는 히트박스)가 갈린다.
        const bool bPeriodPaused = deltaSeconds <= 0.0f && _effectiveDivisor > 1;
        const bool bOnRate       = bPeriodPaused == false && TickSchedule::isOnFrame( updateFrame, _updatePhase, _effectiveDivisor );
        const bool bOnScreen     = _bVisibleHint == SW_TRUE || shouldUpdateBonesWhenNotRendered();
        const bool bPoseDirty    = _bPoseDirty == SW_TRUE;
        // 화면에 다시 들어왔거나 주기가 짧아진(컷 · 빠른 접근) 프레임은 차례를 기다리지 않는다 — 기다리면 옛 포즈로 보이다가 튄다.
        const bool bEnteredView     = bOnScreen && _frameContext._bOnScreen == SW_FALSE;
        const bool bRateRaised      = bOnScreen && _effectiveDivisor < previousDivisor;
        _frameContext._deltaSeconds = deltaSeconds;
        _frameContext._frameIndex   = frameIndex;
        _frameContext._bPoseNeeded  = ( bPoseDirty || bEnteredView || bRateRaised || ( bOnRate && bOnScreen ) ) ? SW_TRUE : SW_FALSE;
        _frameContext._bOnScreen    = bOnScreen ? SW_TRUE : SW_FALSE;
        // 건너뛰는 프레임 — 보이고 보간이 켜졌으면 직전 두 포즈 사이를 채운다(평가는 하지 않는다).
        const bool bInterpolationOn = _lodState._bInterpolate == SW_TRUE && _effectiveDivisor > 1 && bOnScreen;
        if ( bInterpolationOn == false )
            _bInterpolationReady = SW_FALSE;
        const bool bInterpolateFrame = _frameContext._bPoseNeeded == SW_FALSE && bInterpolationOn && _bInterpolationReady == SW_TRUE && bPeriodPaused == false;
        _bInterpolateFrame           = bInterpolateFrame ? SW_TRUE : SW_FALSE;
        return true;
    }

    void SkeletalMeshComponent::prepareAnimationTasks()
    {
        for ( const AnimationPhaseTask& task : _listTask )
        {
            task.call<&AnimationPhaseTaskTable::_prepare>( *this, _frameContext );
        }
    }

    bool SkeletalMeshComponent::hasSyncPlayer() const
    {
        return ContainerUtil::containsIf( _listTask, []( const AnimationPhaseTask& task )
        {
            hashed_string groupName{};
            float32       weight = 0.0f;
            return task.findSyncPlayer( groupName, weight ) != nullptr;
        } );
    }

    void SkeletalMeshComponent::applySkippedFrameInterpolation( bool bEvaluatedThisFrame )
    {
        // 언리얼 URO 보간과 같은 모양: 평가한 프레임에 "지금 보이던 포즈 → 새 포즈" 를 잡고, 주기 동안 그 사이를 1/주기씩 간다(한 주기 늦다).
        const bool bInterpolationOn = _lodState._bInterpolate == SW_TRUE && _effectiveDivisor > 1;
        if ( bEvaluatedThisFrame )
        {
            _framesSinceEvaluation = 0;
            if ( bInterpolationOn == false || _interpolationFrom.getBoneCount() != _localPose.getBoneCount() )
            {
                _bInterpolationReady = SW_FALSE;
                return;
            }
            _interpolationTarget          = _localPose;
            _listInterpolationTargetModel = _listModelSpace; // 포즈 단계가 방금 이 포즈로 구한 것이다(보간하지 않는 유닛은 이것으로 팔레트를 만든다)
            _bInterpolationReady          = SW_TRUE;
        }
        else
        {
            if ( _bInterpolateFrame == SW_FALSE )
                return;
            ++_framesSinceEvaluation;
        }
        // 주기의 마지막 건너뛴 프레임은 가중치가 1 이라 답이 평가한 포즈 그대로다 — 섞지도 본마다 행렬을 다시 짓지도 않고 평가 때 구한 것을 옮긴다.
        // 주기 2 는 건너뛴 프레임이 모두 여기다. 평가한 프레임은 주기가 2 이상이라 여기 오지 않는다.
        const bool bReachedTarget = _framesSinceEvaluation + 1 >= _effectiveDivisor;
        if ( bReachedTarget )
        {
            _localPose      = _interpolationTarget;
            _listModelSpace = _listInterpolationTargetModel;
            ++_modelSpaceRevision;
            return;
        }
        const float32 alpha = static_cast<float32>( _framesSinceEvaluation + 1 ) / static_cast<float32>( _effectiveDivisor );
        Pose::blend( _interpolationFrom, _interpolationTarget, alpha, _localPose );
        _localPose.computeModelSpace( _skeleton->getParentIndices(), _listModelSpace );
        ++_modelSpaceRevision;
    }

    void SkeletalMeshComponent::runTasks( AnimationPhase phase )
    {
        for ( const AnimationPhaseTask& task : _listTask )
        {
            if ( task.isBound<&AnimationPhaseTaskTable::_runPhase>() == false )
                continue;
#if defined( SW_DO_CHECKS )
            // 포즈 접근 선언은 군중 공유가 믿는 계약이다 — 읽기만 한다고 선언한 작업이 포즈나 모프 가중치를 쓰면 묶음의 포즈를 덮거나(공유 유닛은 이 단계를 돌지 않아
            // 쓰기가 사라지거나) 한다. 반대 방향(쓴다고 선언하고 안 쓴다)은 값이 같은 쓰기가 있을 수 있어 단언할 수 없으므로 작업마다 선언과 쓰기가 같은 판정을 쓰게 하고 테스트로 막는다.
            const bool   bDeclaredReadsOnly = task.call<&AnimationPhaseTaskTable::_poseAccess>() == AnimationPoseAccess::ReadsOnly;
            const uint64 before             = bDeclaredReadsOnly ? SkeletalMeshComponentInternal::computePoseDigest( _localPose, _listMorphWeight ) : 0ull;
#endif
            task.call<&AnimationPhaseTaskTable::_runPhase>( phase, *this, _frameContext );
#if defined( SW_DO_CHECKS )
            if ( bDeclaredReadsOnly )
            {
                SW_LOG_ASSERT( before == SkeletalMeshComponentInternal::computePoseDigest( _localPose, _listMorphWeight ),
                               "An animation phase task declared AnimationPoseAccess::ReadsOnly changed the pose or morph weights (phase %#)", static_cast<uint32>( phase ) );
            }
#endif
        }
    }

    void SkeletalMeshComponent::copyLeaderPose( const SkeletalMeshComponent& leader )
    {
        const Skeleton& leaderSkeleton = leader.getSkeleton();
        if ( _leaderMapSkeletonID != leaderSkeleton.getContentID() )
        {
            // 리더 스켈레톤이 바뀌었을 때만 이름 표를 다시 짓는다(본 수십 개의 이름 찾기).
            _listLeaderBone.resize( _skeleton->getBoneCount() );
            for ( uint32 boneIndex = 0; boneIndex < _skeleton->getBoneCount(); ++boneIndex )
            {
                _listLeaderBone[boneIndex] = leaderSkeleton.findBoneIndex( _skeleton->getBone( boneIndex )._name );
                // 변형이 뒤에 붙인 본(망토 · 머리카락)과 부품 스켈레톤만 리더에 없어도 된다 — 나머지는 레퍼런스에 얼어 있는 틀린 조합이다.
                const bool bMissing = _listLeaderBone[boneIndex].has_value() == false && _skeleton->isAddedBone( boneIndex ) == false && _skeleton->isPartial() == false && leaderSkeleton.isPartial() == false;
                if ( bMissing )
                {
                    SW_LOG_ERROR_ID( "SkeletalMeshComponent.LeaderLacksBone", "Skeleton '%#' follows a leader without bone '%#' - the bone stays at its reference pose; add it as a variant bone or declare the skeleton partial", _skeletonPath.c_str(),
                                     _skeleton->getBone( boneIndex )._name.c_str() );
                }
            }
            _leaderMapSkeletonID = leaderSkeleton.getContentID();
        }
        // 본마다 `vector` 를 다시 읽지 않는다 — 리더 포즈는 따르는 유닛들이 함께 읽는다(검사 빌드의 접근마다 원자 연산, `Pose.cpp` 머리 주석).
        const Pose&                   leaderPose         = leader.getLocalPose();
        const uint32                  leaderBoneCount    = leaderPose.getBoneCount();
        const float3* const           pLeaderTranslation = leaderPose.getTranslations().data();
        const quaternion* const       pLeaderRotation    = leaderPose.getRotations().data();
        const float3* const           pLeaderScale       = leaderPose.getScales().data();
        const vector<float3>&         listLeaderSegment  = leaderPose.getSegmentScales();
        const float3* const           pLeaderSegment     = listLeaderSegment.empty() ? nullptr : listLeaderSegment.data();
        const optional<uint32>* const pLeaderBone        = _listLeaderBone.data();
        const uint32                  boneCount          = MathUtil::min( static_cast<uint32>( _listLeaderBone.size() ), _localPose.getBoneCount() );
        float3* const                 pTranslation       = _localPose.getTranslationData();
        quaternion* const             pRotation          = _localPose.getRotationData();
        float3* const                 pScale             = _localPose.getScaleData();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const optional<uint32> leaderBone = pLeaderBone[boneIndex];
            if ( leaderBone.has_value() == false || *leaderBone >= leaderBoneCount )
                continue;
            pTranslation[boneIndex] = pLeaderTranslation[*leaderBone];
            pRotation[boneIndex]    = pLeaderRotation[*leaderBone];
            pScale[boneIndex]       = pLeaderScale[*leaderBone];
            if ( pLeaderSegment != nullptr )
                _localPose.setSegmentScale( boneIndex, pLeaderSegment[*leaderBone] );
        }
    }

    bool SkeletalMeshComponent::copyWholeLeaderPose( const SkeletalMeshComponent& leader )
    {
        // 내용 토큰이 같으면 본 · 부모 · 기준 포즈가 같다(`Skeleton::getContentID`). 리더가 스켈레톤을 막 바꿔 포즈 버퍼를 아직 맞추지 않았으면 본 수가 달라 받지 않는다.
        const Pose& leaderPose    = leader.getLocalPose();
        const bool  bSameSkeleton = leader.getSkeleton().getContentID() == _skeleton->getContentID() && leaderPose.getBoneCount() == _skeleton->getBoneCount();
        if ( bSameSkeleton == false )
            return false;
        _localPose = leaderPose;
        return true;
    }

    void SkeletalMeshComponent::runAnimationPhase( AnimationPhase phase )
    {
        const bool bPoseNeeded = _frameContext._bPoseNeeded == SW_TRUE;
        switch ( phase )
        {
            case AnimationPhase::Time:
            {
                runTasks( phase );
                break;
            }
            case AnimationPhase::BasePose:
            {
                if ( bPoseNeeded == false )
                    break;
                // 보간의 출발점 — 지금 보이던 포즈(직전 프레임의 결과)다.
                if ( _lodState._bInterpolate == SW_TRUE && _effectiveDivisor > 1 )
                    _interpolationFrom = _localPose;
                // 리더는 의존이라 이 유닛보다 먼저 모든 단계를 마쳤다(`AnimationSubsystem::DependencyEdge`) — 부착 · 후처리(체형 비율 · IK)까지 적용된 최종 로컬 포즈를 읽는다.
                const SkeletalMeshComponent* pLeader = findLeaderPose();
                // 리더와 스켈레톤이 같으면 모든 본을 리더에서 받으므로 레퍼런스로 먼저 채우지 않는다.
                const bool bWholeLeaderPose = pLeader != nullptr && copyWholeLeaderPose( *pLeader );
                // 포즈를 만드는 쪽(작업 · 리더)이 없으면 들고 있는 포즈(외부 · 되감기 · 잔상 고정 포즈)가 답이다 — 더러움은 모델 공간 · 팔레트를 다시 구하라는 뜻일 뿐
                // 레퍼런스로 덮으라는 뜻이 아니다(덮으면 잔상 사본이 바인드 포즈로 보였다). 리셋 직후의 포즈는 이미 레퍼런스다(resetPoseBuffers).
                if ( pLeader != nullptr || _listTask.empty() == false )
                {
                    if ( bWholeLeaderPose == false )
                        _localPose.setToReference( *_skeleton );
                    // 모프 가중치도 포즈와 같이 새로 만든다 — 일들(커브 · 얼굴)이 이 단계와 후처리 단계에서 더한다.
                    std::fill( _listMorphWeight.begin(), _listMorphWeight.end(), 0.0f );
                }
                if ( pLeader != nullptr && bWholeLeaderPose == false )
                    copyLeaderPose( *pLeader );
                _bModelSpaceStale = SW_FALSE; // 아래 작업이 포즈를 쓰기로 꺼냈는지 본다
                runTasks( phase );
#if defined( SW_DO_CHECKS )
                SkeletalMeshComponentInternal::reportNonFinitePose( *this, _localPose, "base pose" );
#endif
                // 받은 포즈를 아무 작업도 꺼내지 않았으면 모델 공간은 리더가 같은 포즈 · 같은 부모 표로 구한 것과 같다 — 본마다 행렬을 다시 짓지 않고 받는다.
                // 리더가 모델 공간을 구한 뒤 포즈를 다시 꺼냈으면(`_bModelSpaceStale`) 리더의 것은 그 포즈의 것이 아닐 수 있어 직접 구한다.
                const bool bLeaderModelSpace = bWholeLeaderPose && _bModelSpaceStale == SW_FALSE && pLeader->_bModelSpaceStale == SW_FALSE &&
                                               pLeader->getModelSpaceTransforms().size() == _localPose.getBoneCount();
                if ( bLeaderModelSpace )
                    _listModelSpace = pLeader->getModelSpaceTransforms();
                else
                    _localPose.computeModelSpace( _skeleton->getParentIndices(), _listModelSpace );
                ++_modelSpaceRevision;
                _bModelSpaceStale = SW_FALSE;
                break;
            }
            case AnimationPhase::Attachment:
            {
                if ( bPoseNeeded )
                    runTasks( phase );
                break;
            }
            case AnimationPhase::PostProcess:
            {
                if ( bPoseNeeded == false || _listTask.empty() )
                    break;
                runTasks( phase );
                // 부착 · 후처리에서 아무도 포즈를 쓰지 않았으면 `BasePose` 의 모델 공간이 그대로 답이다.
                if ( _bModelSpaceStale == SW_FALSE )
                    break;
#if defined( SW_DO_CHECKS )
                SkeletalMeshComponentInternal::reportNonFinitePose( *this, _localPose, "post-process pose" );
#endif
                _localPose.computeModelSpace( _skeleton->getParentIndices(), _listModelSpace );
                ++_modelSpaceRevision;
                _bModelSpaceStale = SW_FALSE; // 다시 구했다 — 이 유닛을 따르는 같은 스켈레톤의 유닛이 이 모델 공간을 받는다
                break;
            }
            case AnimationPhase::SkinPalette:
            {
                if ( bPoseNeeded == false && _bInterpolateFrame == SW_FALSE )
                    break;
                applySkippedFrameInterpolation( bPoseNeeded );
                refreshSkinPalette();
                if ( bPoseNeeded )
                    _bPoseDirty = SW_FALSE;
                break;
            }
            case AnimationPhase::Count:
            {
                break;
            }
        }
    }

    bool SkeletalMeshComponent::applyRewindPose( const Pose& pose )
    {
        if ( _pCrowdBucket != nullptr || pose.getBoneCount() != _skeleton->getBoneCount() )
            return false;
        _localPose = pose;
        _localPose.computeModelSpace( _skeleton->getParentIndices(), _listModelSpace );
        ++_modelSpaceRevision;
        refreshSkinPalette();
        return true;
    }

    void SkeletalMeshComponent::collectDebugState( AnimationDebugState& inoutState ) const
    {
        for ( const AnimationPhaseTask& task : _listTask )
        {
            task.call<&AnimationPhaseTaskTable::_debugState>( inoutState );
        }
    }

    void SkeletalMeshComponent::captureAnimationResult() const
    {
        for ( const AnimationPhaseTask& task : _listTask )
        {
            task.call<&AnimationPhaseTaskTable::_capture>( *this );
        }
    }

    bool SkeletalMeshComponent::isFinishNeeded() const
    {
        return ContainerUtil::containsIf( _listTask, [this]( const AnimationPhaseTask& task )
        { return task.isFinishNeeded( *this ); } );
    }

    void SkeletalMeshComponent::finishAnimationFrame()
    {
        for ( const AnimationPhaseTask& task : _listTask )
        {
            task.call<&AnimationPhaseTaskTable::_finish>( *this );
        }
    }

    void SkeletalMeshComponent::collectSyncPlayers( vector<AnimationPlayer*>& inoutListPlayer, vector<float32>& inoutListWeight, vector<hashed_string>& inoutListGroup )
    {
        for ( const AnimationPhaseTask& task : _listTask )
        {
            hashed_string    groupName{};
            float32          weight  = 0.0f;
            AnimationPlayer* pPlayer = task.findSyncPlayer( groupName, weight );
            if ( pPlayer == nullptr )
                continue;
            inoutListPlayer.push_back( pPlayer );
            inoutListWeight.push_back( weight );
            inoutListGroup.push_back( groupName );
        }
    }
} // namespace sw
