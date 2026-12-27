#include "pch.h"

#include "Engine/World/Character/Hit/RagdollComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

namespace sw
{
    namespace
    {
        struct RagdollComponentInternal
        {
            static constexpr float32 kMinHorizontalSquared = 1.0e-8f;

            static constexpr StateFormatDesc kStateFormat{ "RAGD" };
            /** @brief 기상 클립이 끝나 나갈 상태로 넘어가는 섞기 길이입니다. */
            static constexpr Duration kGetUpExitBlendSeconds = Duration::fromMilliseconds( 200 );

            /** @brief XZ 평면 방향의 요(라디안)입니다. 길이가 거의 0 이면 false 입니다. */
            static bool tryComputePlanarYaw( const float3& direction, float32& outYaw )
            {
                if ( direction._x * direction._x + direction._z * direction._z <= kMinHorizontalSquared )
                    return false;
                outYaw = OrientationUtil::computeYaw( direction );
                return true;
            }
        };
    } // namespace

    bool RagdollComponent::isAnimationActive() const
    {
        if ( _state != RagdollState::Animated || _flinchLayer.has_value() )
            return true;
        return ContainerUtil::containsIf( _reactionTimes, []( const Countdown& reactionTime )
        { return reactionTime.isActive(); } );
    }

    bool RagdollComponent::isHitZoneActive() const
    {
        const bool bAwake = isAnimationActive() || _bGettingUp || _pendingImpulses.empty() == false;
        return bAwake || SignificanceComponent::isSimplifiedObject( getOwner() ) == false;
    }

    void RagdollComponent::runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& unit, const AnimationFrameContext& context )
    {
        if ( phase == AnimationPhase::Time )
            _lastDeltaSeconds = context._deltaSeconds;
        else if ( phase == AnimationPhase::PostProcess )
            blendPhysicsPose( unit );
    }

    void RagdollComponent::finishAnimationFrame( SkeletalMeshComponent& unit )
    {
        updateWeights( unit, _lastDeltaSeconds );
    }

    void RagdollComponent::onAnimationMeshDetached( SkeletalMeshComponent& unit )
    {
        _phaseTaskLink.onMeshDetached( unit );
    }

    RagdollComponent::RagdollComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Body }
        , _asset{}
        , _ragdoll{}
        , _boneNames{}
        , _bodyWeights{}
        , _reactionTimes{}
        , _bodyDynamicList{}
        , _appliedDynamicList{}
        , _partialMasks{}
        , _blendStartWeights{}
        , _boneWeights{}
        , _physicsModels{}
        , _animationModels{}
        , _kinematicStartPositions{}
        , _kinematicTargetPositions{}
        , _kinematicStartRotations{}
        , _kinematicTargetRotations{}
        , _pendingImpulses{}
        , _detachedBones{}
        , _physicsPose{}
        , _boneNameSkeletonID{}
        , _phaseTaskLink{}
        , _assetReload{}
        , _flinchLayer{}
        , _partialWeight{ 1.0f }
        , _sleepElapsed{ 0.0f }
        , _blendBackElapsed{ 0.0f }
        , _flinchElapsed{ 0.0f }
        , _lastDeltaSeconds{ 0.0f }
        , _bHasPhysicsPose{ SW_FALSE }
        , _bAsleep{ SW_FALSE }
        , _bRebuild{ SW_FALSE }
        , _bGettingUp{ SW_FALSE }
        , _bRagdollOnFatalHit{ SW_TRUE }
        , _bAutoGetUp{ SW_FALSE }
        , _bMotorsDriven{ SW_FALSE }
    {
    }

    RagdollComponent::~RagdollComponent()
    {
        unlinkFromUnit();
    }

    void RagdollComponent::onBeginPlay()
    {
        PhysicsComponent::onBeginPlay();
        loadAsset();
        linkToUnit();
    }

    void RagdollComponent::onEndPlay()
    {
        _controllerSuspension.reset();
        unlinkFromUnit();
        PhysicsComponent::onEndPlay();
    }

    void RagdollComponent::onPropertyChanged( PropertyName propertyName )
    {
        PhysicsComponent::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( RagdollComponent, _physicsAssetPath ) )
            loadAsset();
    }

    SpawnStateReset RagdollComponent::resetToSpawnState()
    {
        _controllerSuspension.reset(); // `startRagdoll` 이 세운 것이다(기상은 스스로 놓는다)
        const size_t bodyCount = _ragdoll._bodyList.size();
        _state                 = RagdollState::Animated;
        _bodyWeights.assign( bodyCount, 0.0f );
        _reactionTimes.assign( bodyCount, Countdown{} );
        _bodyDynamicList.assign( bodyCount, SW_FALSE );
        _boneWeights.assign( _boneWeights.size(), 0.0f );
        _partialMasks.clear();
        _blendStartWeights.clear();
        _pendingImpulses.clear();
        _detachedBones.clear();
        _flinchLayer.reset(); // 애니메이터의 코드 레이어는 애니메이터 되돌리기가 걷는다 — 다음 맞음이 다시 단다
        _partialWeight    = 1.0f;
        _sleepElapsed     = 0.0f;
        _blendBackElapsed = 0.0f;
        _flinchElapsed    = 0.0f;
        _bHasPhysicsPose  = false;
        _bAsleep          = false;
        _bGettingUp       = false;
        // 떼어 낸 바디(절단)는 되돌릴 길이 없다 — 물리 에셋을 다시 읽고 다음 물리 프레임이 바디를 키네마틱으로 다시 세운다(`onPhysicsFrameBegin` 의 다시 짓기).
        if ( _ragdoll.isEmpty() == false )
            loadAsset();
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
        return SpawnStateReset::Reset;
    }

    void RagdollComponent::serializeState( StateIO& io )
    {
        if ( io.isWriting() )
        {
            const bool bResting = isAnimationActive() == false && _bGettingUp == false;
            if ( bResting )
                return; // 서 있고 맞은 적도 없는 몸은 실을 것이 없다
        }
        io.header( RagdollComponentInternal::kStateFormat );
        serializeSimulationState( io );
        if ( io.isReading() )
            io.end();
    }

    void RagdollComponent::serializeSimulationState( StateIO& io )
    {
        RagdollState      state            = _state;
        uint8             bHasFlinchLayer  = _flinchLayer.has_value() ? SW_TRUE : SW_FALSE;
        uint32            flinchLayer      = _flinchLayer.value_or( 0 );
        float32           flinchElapsed    = _flinchElapsed;
        vector<Countdown> reactionTimes    = _reactionTimes;
        float32           sleepElapsed     = _sleepElapsed;
        uint8             bAsleep          = _bAsleep ? SW_TRUE : SW_FALSE;
        uint8             bGettingUp       = _bGettingUp ? SW_TRUE : SW_FALSE;
        float32           partialWeight    = _partialWeight;
        vector<uint8>     partialMasks     = _partialMasks;
        float32           blendBackElapsed = _blendBackElapsed;
        vector<float32>   blendStarts      = _blendStartWeights;
        io.enumValue( state, RagdollState::BlendingBack );
        io.flag( bHasFlinchLayer );
        io.value( flinchLayer );
        io.value( flinchElapsed );
        io.list( reactionTimes );
        io.value( sleepElapsed );
        io.flag( bAsleep );
        io.flag( bGettingUp );
        io.value( partialWeight );
        io.list( partialMasks );
        io.value( blendBackElapsed );
        io.list( blendStarts );
        if ( io.isWriting() )
            return;
        bool bValid = MathUtil::isFinite( flinchElapsed ) && MathUtil::isFinite( sleepElapsed ) && MathUtil::isFinite( blendBackElapsed ) && 0.0f <= partialWeight && partialWeight <= 1.0f;
        for ( const uint8 bInPartial : partialMasks )
        {
            bValid = bValid && bInPartial <= SW_TRUE;
        }
        for ( const float32 blendStart : blendStarts )
        {
            bValid = bValid && 0.0f <= blendStart && blendStart <= 1.0f; // NaN 도 여기서 진다
        }
        // 바디마다 한 칸이다. 바디가 아직 서지 않았으면 크기를 견줄 수 없다(프레임이 바디 수로 다시 맞춘다)
        const size_t bodyCount = _ragdoll._bodyList.size();
        const bool   bTooMany  = bodyCount != 0 && ( reactionTimes.size() > bodyCount || partialMasks.size() > bodyCount || blendStarts.size() > bodyCount );
        bValid                 = bValid && bTooMany == false;
        if ( io.validate( bValid ) == false )
            return;
        // 쓰러진 몸은 래그돌 들머리(캐릭터 컨트롤러 멈춤)를 다시 지난 뒤 가라앉음 경과를 되돌린다. 일어선 몸이면 멈춤을 놓는다(`startGetUp` 과 같다).
        if ( state == RagdollState::Ragdoll && _state != RagdollState::Ragdoll )
            startRagdoll( float3{}, nullopt );
        else if ( state != RagdollState::Ragdoll )
            _controllerSuspension.reset();
        _state = state;
        _flinchLayer.reset();
        if ( bHasFlinchLayer == SW_TRUE )
            _flinchLayer = flinchLayer;
        _flinchElapsed     = flinchElapsed;
        _reactionTimes     = std::move( reactionTimes );
        _sleepElapsed      = sleepElapsed;
        _bAsleep           = bAsleep;
        _bGettingUp        = bGettingUp;
        _partialWeight     = partialWeight;
        _partialMasks      = std::move( partialMasks );
        _blendBackElapsed  = blendBackElapsed;
        _blendStartWeights = std::move( blendStarts );
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void RagdollComponent::setPhysicsAssetPath( string_view path )
    {
        _physicsAssetPath = path;
        loadAsset();
    }

    void RagdollComponent::loadAsset()
    {
        _assetReload.markSeen();
        _asset = _physicsAssetPath.acquire();
        if ( _physicsAssetPath.empty() == false && _asset == nullptr )
            SW_LOG_ERROR_ID( "Ragdoll.PhysicsAssetCouldNot", "'%#': physics asset '%#' could not be loaded", getOwnerName().c_str(), _physicsAssetPath.c_str() );
        _bRebuild = true;
        requirePhysicsBones();
    }

    void RagdollComponent::requirePhysicsBones()
    {
        _boneRequirement.reset();
        if ( _phaseTaskLink.findSkeletalMesh() == nullptr || _asset == nullptr )
            return;
        vector<hashed_string> bones;
        for ( const PhysicsAssetBodyDef& body : _asset->_bodyList )
        {
            bones.push_back( body._bone );
        }
        _boneRequirement = _phaseTaskLink.findSkeletalMesh()->requireBones( std::move( bones ) );
    }

    void RagdollComponent::linkToUnit()
    {
        SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pUnit != nullptr && pUnit == _phaseTaskLink.findSkeletalMesh() )
            return;
        unlinkFromUnit();
        static constexpr AnimationPhaseTaskTable kPhaseTask =
            AnimationPhaseTaskTable::make<&RagdollComponent::isAnimationActive, &RagdollComponent::getPoseAccess, &RagdollComponent::runAnimationPhase>()
                .withFinish<&RagdollComponent::finishAnimationFrame>()
                .withMeshDetached<&RagdollComponent::onAnimationMeshDetached>();
        _phaseTaskLink.link( pUnit, kPhaseTask, *this );
        if ( pUnit != nullptr )
        {
            // 키네마틱 바디가 히트 존이다(맞은 영역 · 머리 맞힘) — 화면 밖에서 낡은 포즈를 따르면 맞음 판정이 틀린다.
            (void)pUnit->validateBonesWhenNotRendered( "RagdollComponent" );
        }
        else
        {
            SW_LOG_WARNING_ID( "Ragdoll.RagdollNoSkeletalMeshComponentObject", "'%#': ragdoll has no SkeletalMeshComponent on its object", getOwnerName().c_str() );
        }
        requirePhysicsBones();
    }

    void RagdollComponent::unlinkFromUnit()
    {
        _phaseTaskLink.unlink();
        _boneRequirement.reset();
    }

    void RagdollComponent::refreshBoneNames( const Skeleton& skeleton )
    {
        if ( _boneNameSkeletonID == skeleton.getContentID() )
            return;
        _boneNameSkeletonID = skeleton.getContentID();
        _boneNames.resize( skeleton.getBoneCount() );
        for ( uint32 boneIndex = 0; boneIndex < skeleton.getBoneCount(); ++boneIndex )
        {
            _boneNames[boneIndex] = skeleton.getBone( boneIndex )._name;
        }
    }

    PhysicsSkeletonView RagdollComponent::makeSkeletonView( const SkeletalMeshComponent& unit ) const
    {
        return makeSkeletonView( unit, unit.getModelSpaceTransforms() );
    }

    PhysicsSkeletonView RagdollComponent::makeSkeletonView( const SkeletalMeshComponent& unit, const vector<float4x4>& models ) const
    {
        const vector<int32>& parents = unit.getSkeleton().getParentIndices();
        PhysicsSkeletonView  view;
        view._boneNames       = span<const hashed_string>{ _boneNames.data(), _boneNames.size() };
        view._parentIndices   = span<const int32>{ parents.data(), parents.size() };
        view._modelSpaceBones = span<const float4x4>{ models.data(), models.size() };
        return view;
    }

    void RagdollComponent::setGetUpClips( const hashed_string& faceUpClip, const hashed_string& faceDownClip, const hashed_string& exitState )
    {
        _getUpClipFaceUp   = faceUpClip;
        _getUpClipFaceDown = faceDownClip;
        _getUpExitState    = exitState;
    }

    float32 RagdollComponent::getBodyWeight( uint32 bodyIndex ) const
    {
        return bodyIndex < _bodyWeights.size() ? _bodyWeights[bodyIndex] : 0.0f;
    }

    bool RagdollComponent::isBodyDynamic( uint32 bodyIndex ) const
    {
        return bodyIndex < _appliedDynamicList.size() && _appliedDynamicList[bodyIndex] == SW_TRUE;
    }

    void RagdollComponent::markSubtree( uint32 bodyIndex, vector<uint8>& inoutMasks ) const
    {
        const size_t bodyCount = _ragdoll._bodyList.size();
        inoutMasks.resize( bodyCount, SW_FALSE );
        if ( bodyIndex >= bodyCount )
            return;
        // 부모가 뒤에 올 수도 있다(에셋 순서). 바뀌지 않을 때까지 내려간다.
        inoutMasks[bodyIndex] = SW_TRUE;
        bool bChanged         = true;
        while ( bChanged )
        {
            bChanged = false;
            for ( size_t body = 0; body < bodyCount; ++body )
            {
                const optional<uint32>& parent                = _ragdoll._parentBodies[body];
                const bool              bPropagateToChildBody = inoutMasks[body] == SW_FALSE && parent.has_value() && inoutMasks[*parent] == SW_TRUE;
                if ( bPropagateToChildBody )
                {
                    inoutMasks[body] = SW_TRUE;
                    bChanged         = true;
                }
            }
        }
    }

    void RagdollComponent::detachBoneBodies( const vector<hashed_string>& bones )
    {
        // 이름을 남긴다 — 바디를 다시 지으면(끄고 켜기 · 에셋 다시 읽기) 다시 떼어야 잘려 나간 영역의 보이지 않는 바디가 되살아나지 않는다.
        for ( const hashed_string& bone : bones )
        {
            (void)VectorUtil::addUnique( _detachedBones, bone );
        }
        ScenePhysicsSubsystem* pPhysics = findScenePhysics();
        IPhysicsScene3D*       pScene   = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
        if ( pScene != nullptr )
            applyDetachedBones( *pScene );
    }

    void RagdollComponent::applyDetachedBones( IPhysicsScene3D& scene )
    {
        if ( _asset == nullptr || _detachedBones.empty() )
            return;
        IPhysicsScene3D* const pScene    = &scene;
        const size_t           bodyCount = _ragdoll._bodyList.size();
        vector<uint8>          detachedList( bodyCount, SW_FALSE );
        for ( size_t body = 0; body < bodyCount && body < _asset->_bodyList.size(); ++body )
        {
            if ( VectorUtil::contains( _detachedBones, _asset->_bodyList[body]._bone ) )
                detachedList[body] = SW_TRUE;
        }
        // 관절을 먼저 지운다. 빠진 바디를 잇는 관절이 남으면 솔버가 넓은 단계 밖의 바디를 만진다.
        for ( size_t body = 0; body < bodyCount; ++body )
        {
            const optional<uint32>& parent           = _ragdoll._parentBodies[body];
            const bool              bTouchesDetached = detachedList[body] == SW_TRUE || ( parent.has_value() && detachedList[*parent] == SW_TRUE );
            if ( bTouchesDetached && _ragdoll._jointList[body].isValid() )
            {
                pScene->destroyJoint( _ragdoll._jointList[body] );
                _ragdoll._jointList[body] = PhysicsJointHandle{};
            }
        }
        for ( size_t body = 0; body < bodyCount; ++body )
        {
            if ( detachedList[body] == SW_TRUE )
                pScene->setBodyEnabled( _ragdoll._bodyList[body], false );
        }
    }

    optional<uint32> RagdollComponent::findHitBodyIndex( const HitInfo& hit ) const
    {
        if ( hit._bodyIndex.has_value() )
            return hit._bodyIndex;
        return _ragdoll.findBodyIndex( hit._body );
    }

    const PhysicsHitZoneDef* RagdollComponent::findHitZone( uint32 bodyIndex ) const
    {
        if ( _asset == nullptr || bodyIndex >= _asset->_bodyList.size() )
            return nullptr;
        const PhysicsHitZoneDef& zone = _asset->_bodyList[bodyIndex]._hitZone;
        return zone._name.empty() ? nullptr : &zone;
    }

    void RagdollComponent::suspendController()
    {
        CharacterControllerComponent* pController = getOwner().getComponent<CharacterControllerComponent>();
        if ( pController != nullptr && _controllerSuspension.isActive() == false )
            _controllerSuspension = pController->suspend();
    }

    void RagdollComponent::startRagdoll( const float3& impulse, optional<uint32> bodyIndex )
    {
        _state        = RagdollState::Ragdoll;
        _sleepElapsed = 0.0f;
        _bAsleep      = false;
        _bGettingUp   = false;
        if ( bodyIndex.has_value() && impulse.getLengthSquared() > 0.0f )
            _pendingImpulses.push_back( PendingImpulse{ impulse, float3{}, *bodyIndex } );
        suspendController();
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void RagdollComponent::startPartialRagdoll( float32 weight )
    {
        const bool bHasBodies = _phaseTaskLink.findSkeletalMesh() != nullptr && _asset != nullptr;
        if ( _state == RagdollState::Ragdoll || bHasBodies == false )
            return;
        const hashed_string&   rootBone  = _asset->_partialRootBone; // 에셋 칸 — 바디가 있는 뼈다(PhysicsAsset::validate)
        const optional<uint32> boneIndex = _phaseTaskLink.findSkeletalMesh()->getSkeleton().findBoneIndex( rootBone );
        const optional<uint32> bodyIndex = ( boneIndex.has_value() && *boneIndex < _ragdoll._bodiesOfBone.size() ) ? _ragdoll._bodiesOfBone[*boneIndex] : nullopt;
        if ( bodyIndex.has_value() == false )
        {
            SW_LOG_WARNING_ID( "Ragdoll.PartialRagdollRootBone", "'%#': partial ragdoll root bone '%#' has no body", getOwnerName().c_str(),
                               rootBone.c_str() );
            return;
        }
        _partialMasks.clear();
        markSubtree( *bodyIndex, _partialMasks );
        _partialWeight = MathUtil::saturate( weight );
        _state         = RagdollState::Partial;
        _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void RagdollComponent::stopPartialRagdoll()
    {
        if ( _state != RagdollState::Partial )
            return;
        _blendStartWeights = _bodyWeights;
        _blendBackElapsed  = 0.0f;
        _state             = RagdollState::BlendingBack;
    }

    void RagdollComponent::applyHitReaction( uint32 bodyIndex, const float3& impulse, const float3& point )
    {
        // 바디 번호는 줄 때(`onPhysicsFrameBegin`) 다시 본다. 바디를 세우기 전에 온 충격도 쌓아 둔다.
        if ( impulse.getLengthSquared() > 0.0f )
            _pendingImpulses.push_back( PendingImpulse{ impulse, point, bodyIndex } );
        if ( bodyIndex >= _ragdoll._bodyList.size() || _state == RagdollState::Ragdoll )
            return;
        vector<uint8> masks;
        markSubtree( bodyIndex, masks );
        _reactionTimes.resize( _ragdoll._bodyList.size() );
        for ( size_t body = 0; body < masks.size(); ++body )
        {
            if ( masks[body] == SW_TRUE )
                _reactionTimes[body].start( _hitReaction );
        }
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
    }

    void RagdollComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&RagdollComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        registerFixedStep<&RagdollComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
        registerFixedStep<&RagdollComponent::onPhysicsFrameEnd>( manager, FixedStepGroup::FrameEnd );
        _hitSubscription      = GameObjectEvents::listen<&RagdollComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );
        _fatalHitSubscription = GameObjectEvents::listen<&RagdollComponent::handleFatalHit>( *this, &GameObjectEvents::_fatalHitReceived );
    }

    void RagdollComponent::handleFatalHit( const HitInfo& /*hit*/ )
    {
        // 충격은 맞음 사건(`handleHit`)이 한 번 준다. 죽인 맞음은 두 사건으로 오고, 차례는 체력 원천이 피해를 틱 뒤로 미루는지에 따라 바뀐다.
        if ( _bRagdollOnFatalHit )
            startRagdoll( float3{}, nullopt );
    }

    void RagdollComponent::handleHit( const HitInfo& hit )
    {
        // 맞은 바디를 모르면 부분 반응은 하지 않는다(움찔은 한다).
        const optional<uint32> hitBody = findHitBodyIndex( hit );
        const float3           impulse = hit._direction * hit._impulse;
        if ( hitBody.has_value() )
            applyHitReaction( *hitBody, impulse, hit._point );
        // 가산 움찔: 한 번 도는 레이어를 처음부터 다시 시작하고, 가중치는 `_flinch` 동안 1 에서 0 으로 줄인다.
        SkeletalAnimatorComponent* pAnimator     = getOwner().getComponent<SkeletalAnimatorComponent>();
        const bool                 bCannotFlinch = _flinchClip.empty() || pAnimator == nullptr || _state == RagdollState::Ragdoll;
        if ( bCannotFlinch )
            return;
        if ( _flinchLayer.has_value() == false )
        {
            const expected<uint32> layer = pAnimator->addLayer( AnimationLayerDef{ _flinchClip, hashed_string{}, 1.0f, AnimationLayerBlend::Additive, LoopMode::Once } );
            if ( layer.has_value() == false )
                return; // addLayer 가 오류를 남겼다 — 다음 맞음에서 다시 해 본다
            _flinchLayer = *layer;
        }
        pAnimator->restartLayer( *_flinchLayer );
        pAnimator->setLayerWeight( *_flinchLayer, 1.0f );
        _flinchElapsed = 0.0f;
    }

    void RagdollComponent::updateWeights( SkeletalMeshComponent& unit, float32 deltaSeconds )
    {
        // 움찔 레이어 가중치를 정한다.
        SkeletalAnimatorComponent* pAnimator = unit.getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( _flinchLayer.has_value() && pAnimator != nullptr )
        {
            _flinchElapsed += deltaSeconds;
            const float32 weight = _flinch > Duration::zero() ? MathUtil::saturate( 1.0f - _flinchElapsed / _flinch.toSecondsFloat32() ) : 0.0f;
            pAnimator->setLayerWeight( *_flinchLayer, weight );
        }
        // 기상 클립이 끝나면 다음 상태로.
        const bool bGetUpFinished = _bGettingUp && pAnimator != nullptr && pAnimator->getGraphPlayer().getPlayer().hasFinished();
        if ( bGetUpFinished )
        {
            _bGettingUp = false;
            if ( _getUpExitState.empty() == false )
                (void)pAnimator->crossfade( _getUpExitState, LoopMode::Loop, RagdollComponentInternal::kGetUpExitBlendSeconds );
        }

        const size_t bodyCount = _ragdoll._bodyList.size();
        if ( bodyCount == 0 )
            return;
        _reactionTimes.resize( bodyCount );
        _bodyWeights.resize( bodyCount, 0.0f );
        _bodyDynamicList.resize( bodyCount, SW_FALSE );
        _partialMasks.resize( bodyCount, SW_FALSE );
        _blendStartWeights.resize( bodyCount, 1.0f );
        for ( Countdown& reactionTime : _reactionTimes )
        {
            (void)reactionTime.update( GameSeconds{ deltaSeconds } ); // 남았는지는 아래 가중치가 본다
        }
        float32 blendFactor = 0.0f;
        if ( _state == RagdollState::BlendingBack )
        {
            _blendBackElapsed += deltaSeconds;
            blendFactor = _blendBack > Duration::zero() ? MathUtil::saturate( 1.0f - _blendBackElapsed / _blendBack.toSecondsFloat32() ) : 0.0f;
            if ( blendFactor <= 0.0f )
            {
                _state           = RagdollState::Animated;
                _bHasPhysicsPose = false;
            }
        }

        for ( size_t body = 0; body < bodyCount; ++body )
        {
            float32 stateWeight = 0.0f;
            bool    bDynamic    = false;
            switch ( _state )
            {
                case RagdollState::Animated:
                {
                    break;
                }
                case RagdollState::Ragdoll:
                {
                    stateWeight = 1.0f;
                    bDynamic    = true;
                    break;
                }
                case RagdollState::Partial:
                {
                    const bool bInPartial = _partialMasks[body] == SW_TRUE;
                    stateWeight           = bInPartial ? _partialWeight : 0.0f;
                    bDynamic              = bInPartial;
                    break;
                }
                case RagdollState::BlendingBack:
                {
                    stateWeight = _blendStartWeights[body] * blendFactor;
                    break;
                }
            }
            const float32 reactionWeight = ( _hitReaction > Duration::zero() && _reactionTimes[body].isActive() )
                                             ? _hitReactionWeight * _reactionTimes[body].getRemaining() / _hitReaction.toSecondsFloat32()
                                             : 0.0f;
            const bool    bReacting      = reactionWeight > 0.0f && _state != RagdollState::BlendingBack;
            _bodyWeights[body]           = MathUtil::max( stateWeight, bReacting ? reactionWeight : 0.0f );
            _bodyDynamicList[body]       = ( bDynamic || bReacting ) ? SW_TRUE : SW_FALSE;
        }

        // 뼈 가중치: 바디가 있으면 그 바디의 값, 없으면 가장 가까운 조상의 값을 쓴다(손가락은 손을 따른다).
        const Skeleton&      skeleton = unit.getSkeleton();
        const vector<int32>& parents  = skeleton.getParentIndices();
        _boneWeights.assign( skeleton.getBoneCount(), 0.0f );
        for ( uint32 boneIndex = 0; boneIndex < skeleton.getBoneCount() && boneIndex < _ragdoll._bodiesOfBone.size(); ++boneIndex )
        {
            const optional<uint32>& body   = _ragdoll._bodiesOfBone[boneIndex];
            const int32             parent = parents[boneIndex];
            if ( body.has_value() )
                _boneWeights[boneIndex] = _bodyWeights[*body];
            else if ( parent >= 0 )
                _boneWeights[boneIndex] = _boneWeights[static_cast<size_t>( parent )];
        }
    }

    void RagdollComponent::blendPhysicsPose( SkeletalMeshComponent& unit )
    {
        const Skeleton& skeleton             = unit.getSkeleton();
        const uint32    boneCount            = skeleton.getBoneCount();
        const bool      bPhysicsPoseUnusable = _bHasPhysicsPose == false || _physicsModels.size() != boneCount || _boneWeights.size() != boneCount;
        if ( bPhysicsPoseUnusable )
            return;
        bool bAnyWeight = false;
        for ( const float32 weight : _boneWeights )
        {
            bAnyWeight = bAnyWeight || weight > 0.0f;
        }
        if ( bAnyWeight == false )
            return;
        const vector<int32>& parents = skeleton.getParentIndices();
        _physicsPose.resize( boneCount );
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const int32    parent = parents[boneIndex];
            const float4x4 local  = parent < 0 ? _physicsModels[boneIndex] : _physicsModels[boneIndex] * _physicsModels[static_cast<size_t>( parent )].inverse();
            _physicsPose.setBoneTransform( boneIndex, BoneTransform::makeFromMatrix( local ) );
        }
        Pose& pose = unit.getLocalPose();
        // 파워드 래그돌의 목표는 섞기 전의 애니메이션 포즈다. 섞은 뒤의 모델 공간 행렬은 물리 자세라, 그것을 쫓는 모터는 아무 일도 하지 않는다.
        if ( _poweredMaxTorque > 0.0f && _state == RagdollState::Ragdoll )
            pose.computeModelSpace( parents, _animationModels );
        Pose::blendMasked( pose, _physicsPose, 1.0f, _boneWeights.data(), pose );
    }

    bool RagdollComponent::startGetUp()
    {
        SceneComponent*            pRoot                   = findOwnerScene();
        SkeletalAnimatorComponent* pAnimator               = getOwner().getComponent<SkeletalAnimatorComponent>();
        const bool                 bCannotApplyPhysicsPose = _state != RagdollState::Ragdoll || _bHasPhysicsPose == false || _phaseTaskLink.findSkeletalMesh() == nullptr || pRoot == nullptr || pAnimator == nullptr;
        if ( bCannotApplyPhysicsPose )
            return false;
        const Skeleton& skeleton  = _phaseTaskLink.findSkeletalMesh()->getSkeleton();
        const uint32    boneCount = skeleton.getBoneCount();
        if ( _physicsModels.size() != boneCount )
            return false;
        // 골반(부모 바디가 없는 바디의 뼈)과 위 몸(부분 래그돌 루트 뼈)으로 누운 방향을 측정한다.
        int32 pelvisBone = constant::invalid_index::kInt32;
        for ( size_t body = 0; body < _ragdoll._parentBodies.size() && pelvisBone < 0; ++body )
        {
            if ( _ragdoll._parentBodies[body].has_value() == false )
                pelvisBone = _ragdoll._boneIndices[body];
        }
        const optional<uint32> upperBone = _asset != nullptr ? skeleton.findBoneIndex( _asset->_partialRootBone ) : nullopt;
        if ( pelvisBone < 0 || upperBone.has_value() == false )
            return false;
        const float4x4      oldUnitWorld  = _phaseTaskLink.findSkeletalMesh()->getWorldMatrix();
        const float4x4      pelvisWorld   = _physicsModels[static_cast<size_t>( pelvisBone )] * oldUnitWorld;
        const float4x4      upperWorld    = _physicsModels[*upperBone] * oldUnitWorld;
        const float3        pelvisForward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pelvisWorld );
        const bool          bFaceUp       = pelvisForward._y >= 0.0f;
        const hashed_string clipName      = ( bFaceUp || _getUpClipFaceDown.empty() ) ? _getUpClipFaceUp : _getUpClipFaceDown;
        if ( clipName.empty() || pAnimator->preloadClip( clipName ) == false )
            return false;
        const AnimationClip* pClip = pAnimator->findClip( clipName );
        if ( pClip == nullptr )
            return false;

        // 기상 클립의 첫 자세(모델 공간)에 맞춘다. 그 골반에서 위 몸으로 가는 방향을 래그돌의 방향에 맞추도록 오브젝트를 돌리고 옮긴다.
        Pose startPose;
        startPose.setToReference( skeleton );
        Pose trackPose;
        if ( pClip->sampleTracks( 0.0f, trackPose ) )
        {
            vector<optional<uint32>> trackToBone;
            (void)pClip->makeTrackToBoneMap( skeleton, trackToBone ); // 오류는 함수가 남겼고 있는 본은 쓴다
            AnimationClip::copyTracksToPose( skeleton, trackPose, trackToBone, startPose );
        }
        vector<float4x4> startModels;
        startPose.computeModelSpace( skeleton.getParentIndices(), startModels );
        const float3 clipPelvis = startModels[static_cast<size_t>( pelvisBone )].getTranslation();
        float32      clipYaw    = 0.0f;
        float32      ragdollYaw = 0.0f;
        const bool   bClipDirection =
            RagdollComponentInternal::tryComputePlanarYaw( startModels[*upperBone].getTranslation() - clipPelvis, clipYaw );
        const bool       bRagdollDirection = RagdollComponentInternal::tryComputePlanarYaw( upperWorld.getTranslation() - pelvisWorld.getTranslation(), ragdollYaw );
        const float32    yaw               = ( bClipDirection && bRagdollDirection ) ? ragdollYaw - clipYaw : 0.0f;
        const quaternion rotation          = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, yaw );
        const float3     offset            = float3::transform( float3{ clipPelvis._x, 0.0f, clipPelvis._z }, rotation );
        const float3     pelvis            = pelvisWorld.getTranslation();
        const float3     rootPosition{ pelvis._x - offset._x, pRoot->getWorldPosition()._y, pelvis._z - offset._z };
        pRoot->setWorldPosition( rootPosition );
        pRoot->setLocalRotation( rotation.getEulerAngles() );

        // 래그돌 자세를 새 오브젝트 위치 기준으로 옮겨 둔다. 그 자세에서 클립으로 섞는다.
        const float4x4 newUnitInverse = _phaseTaskLink.findSkeletalMesh()->getWorldMatrix().inverse();
        for ( float4x4& model : _physicsModels )
        {
            model = model * oldUnitWorld * newUnitInverse;
        }
        _blendStartWeights.assign( _ragdoll._bodyList.size(), 1.0f );
        _blendBackElapsed = 0.0f;
        _state            = RagdollState::BlendingBack;
        _bGettingUp       = true;
        (void)pAnimator->crossfade( clipName, LoopMode::Once, Duration::zero() );
        _controllerSuspension.reset();
        _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
        return true;
    }

    void RagdollComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            _pendingImpulses.clear(); // 줄 바디가 생기지 않는다 — 쌓아 두면 계속 자란다
            return;
        }
        // 쉬는 먼 몸은 히트 존을 쥐지 않는다. 다시 지으라는 표시 · 낡은 에셋은 그대로 남아 깨어나는 프레임이 처리한다.
        if ( isHitZoneActive() == false )
        {
            if ( _ragdoll.isEmpty() == false )
                releasePhysics( physics );
            return;
        }
        IPhysicsScene3D* pScene = physics.getScene3D();
        if ( pScene == nullptr || _phaseTaskLink.findSkeletalMesh() == nullptr )
            return;
        if ( _assetReload.isStale() )
            loadAsset(); // 물리 에셋 파일을 고쳤다. 바디를 다시 만든다.
        if ( consumeRebuild() || _bRebuild )
        {
            releasePhysics( physics );
            _bRebuild = false;
        }
        if ( _ragdoll.isEmpty() && _asset != nullptr )
        {
            refreshBoneNames( _phaseTaskLink.findSkeletalMesh()->getSkeleton() );
            PhysicsRagdollParams params;
            params._pSettings = physics.findSettings();
            params._userData  = getOwner().getObjectID();
            params._bodyType  = PhysicsBodyType::Kinematic;
            if ( PhysicsRagdoll::create( *pScene, *_asset, makeSkeletonView( *_phaseTaskLink.findSkeletalMesh() ), _phaseTaskLink.findSkeletalMesh()->getWorldMatrix(), params, _ragdoll ) == false )
            {
                _asset = nullptr; // 같은 오류를 프레임마다 내지 않는다. 에셋을 고치면 다시 읽는다.
                return;
            }
            const size_t bodyCount = _ragdoll._bodyList.size();
            _appliedDynamicList.assign( bodyCount, SW_FALSE );
            _bodyDynamicList.resize( bodyCount, SW_FALSE );
            _bodyWeights.resize( bodyCount, 0.0f );
            _kinematicStartPositions.resize( bodyCount );
            _kinematicTargetPositions.resize( bodyCount );
            _kinematicStartRotations.resize( bodyCount );
            _kinematicTargetRotations.resize( bodyCount );
            (void)consumeTeleport();
            applyDetachedBones( *pScene );
        }
        if ( _ragdoll.isEmpty() )
        {
            _pendingImpulses.clear(); // 세울 수 있었으면 위에서 섰다 — 바디가 없으면 충격은 버린다
            return;
        }

        // 바디 종류는 가중치가 0 보다 크면 동적이다. 맞음 반응만으로 동적인 바디는 중력을 받지 않는다(축 처지지 않고 충격만 받는다).
        const bool bLimp = _state == RagdollState::Ragdoll || _state == RagdollState::Partial;
        for ( size_t body = 0; body < _ragdoll._bodyList.size(); ++body )
        {
            const uint8 bWantDynamic = body < _bodyDynamicList.size() ? _bodyDynamicList[body] : SW_FALSE;
            // 꺼진 바디(잘려 나간 영역)는 시뮬레이션 밖이다. 종류를 바꾸지 않는다.
            if ( bWantDynamic == _appliedDynamicList[body] || pScene->isBodyEnabled( _ragdoll._bodyList[body] ) == false )
                continue;
            pScene->setBodyType( _ragdoll._bodyList[body], bWantDynamic == SW_TRUE ? PhysicsBodyType::Dynamic : PhysicsBodyType::Kinematic );
            const bool bPartialBody = _state == RagdollState::Partial && body < _partialMasks.size() && _partialMasks[body] == SW_TRUE;
            pScene->setGravityFactor( _ragdoll._bodyList[body], ( _state == RagdollState::Ragdoll || bPartialBody ) && bLimp ? 1.0f : 0.0f );
            _appliedDynamicList[body] = bWantDynamic;
        }
        for ( const PendingImpulse& impulse : _pendingImpulses )
        {
            if ( impulse._bodyIndex >= _ragdoll._bodyList.size() )
                continue;
            const PhysicsBodyHandle body = _ragdoll._bodyList[impulse._bodyIndex];
            if ( pScene->isBodyEnabled( body ) == false )
                continue;
            if ( impulse._point.getLengthSquared() > 0.0f )
                pScene->addImpulseAtPoint( body, impulse._impulse, impulse._point );
            else
                pScene->addImpulse( body, impulse._impulse );
        }
        _pendingImpulses.clear();
        // 코드가 오브젝트를 순간이동시켰다. 키네마틱 바디도 그 위치로 바로 옮긴다.
        if ( consumeTeleport() )
            PhysicsRagdoll::driveToPose( *pScene, _ragdoll, makeSkeletonView( *_phaseTaskLink.findSkeletalMesh() ), _phaseTaskLink.findSkeletalMesh()->getWorldMatrix(), 0.0f );
        drivePoweredMotors( *pScene );
    }

    void RagdollComponent::drivePoweredMotors( IPhysicsScene3D& scene )
    {
        if ( _asset == nullptr )
            return; // 에셋을 읽지 못한 래그돌은 관절 설정(모터를 걸 Cone 관절)을 모른다
        const size_t boneCount      = _phaseTaskLink.findSkeletalMesh()->getSkeleton().getBoneCount();
        const bool   bHasTargetPose = _animationModels.size() == boneCount && _boneNames.size() == boneCount;
        const bool   bWantMotors    = _state == RagdollState::Ragdoll && _poweredMaxTorque > 0.0f && bHasTargetPose;
        if ( bWantMotors )
        {
            PhysicsRagdoll::driveToPoseWithMotors( scene, *_asset, _ragdoll, makeSkeletonView( *_phaseTaskLink.findSkeletalMesh(), _animationModels ), _phaseTaskLink.findSkeletalMesh()->getWorldMatrix(), _poweredMaxTorque );
            _bMotorsDriven = true;
            return;
        }
        // 래그돌을 벗어나면(일어서기 · 돌아가기) 모터를 한 번 끈다. 켠 채로 두면 키네마틱으로 돌아간 바디끼리 관절이 계속 힘을 낸다.
        if ( _bMotorsDriven == false )
            return;
        _animationModels.clear();
        PhysicsRagdoll::driveToPoseWithMotors( scene, *_asset, _ragdoll, makeSkeletonView( *_phaseTaskLink.findSkeletalMesh() ), _phaseTaskLink.findSkeletalMesh()->getWorldMatrix(), 0.0f );
        _bMotorsDriven = false;
    }

    void RagdollComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics          = context.getPhysics();
        const float32          fixedDeltaTime   = context.getFixedDeltaTime().count();
        const uint32           stepIndex        = context.getStepIndex();
        const uint32           stepCount        = context.getStepCount();
        IPhysicsScene3D*       pScene           = physics.findScene3D();
        const bool             bNoRagdollBodies = pScene == nullptr || _ragdoll.isEmpty() || _phaseTaskLink.findSkeletalMesh() == nullptr;
        if ( bNoRagdollBodies )
            return;
        const size_t            bodyCount = _ragdoll._bodyList.size();
        const vector<float4x4>& models    = _phaseTaskLink.findSkeletalMesh()->getModelSpaceTransforms();
        if ( stepIndex == 0 )
        {
            // 이번 프레임의 포즈가 키네마틱 바디의 목표다. 현재 바디 위치에서 프레임의 스텝 수로 나눠 간다(밀린 동적 바디가 그 속도를 받는다).
            const float4x4 unitWorld = _phaseTaskLink.findSkeletalMesh()->getWorldMatrix();
            for ( size_t body = 0; body < bodyCount; ++body )
            {
                const size_t boneIndex = static_cast<size_t>( _ragdoll._boneIndices[body] );
                if ( boneIndex >= models.size() )
                    continue;
                const RigidTransform target     = RigidTransform::fromMatrix( models[boneIndex] * unitWorld );
                _kinematicTargetPositions[body] = target._position;
                _kinematicTargetRotations[body] = target._rotation;
                if ( pScene->getBodyTransform( _ragdoll._bodyList[body], _kinematicStartPositions[body], _kinematicStartRotations[body] ) == false )
                {
                    _kinematicStartPositions[body] = _kinematicTargetPositions[body];
                    _kinematicStartRotations[body] = _kinematicTargetRotations[body];
                }
            }
        }
        const float32 fraction = static_cast<float32>( stepIndex + 1 ) / static_cast<float32>( stepCount > 0 ? stepCount : 1 );
        for ( size_t body = 0; body < bodyCount; ++body )
        {
            if ( _appliedDynamicList[body] == SW_TRUE || pScene->isBodyEnabled( _ragdoll._bodyList[body] ) == false )
                continue;
            const float3     position = float3::lerp( _kinematicStartPositions[body], _kinematicTargetPositions[body], fraction );
            const quaternion rotation = quaternion::slerp( _kinematicStartRotations[body], _kinematicTargetRotations[body], fraction );
            pScene->moveKinematic( _ragdoll._bodyList[body], position, rotation, fixedDeltaTime );
        }
    }

    void RagdollComponent::onPhysicsFrameEnd( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics                 = context.getPhysics();
        IPhysicsScene3D*       pScene                  = physics.findScene3D();
        const bool             bNoRagdollBodiesToBlend = pScene == nullptr || _ragdoll.isEmpty() || _phaseTaskLink.findSkeletalMesh() == nullptr;
        if ( bNoRagdollBodiesToBlend )
            return;
        // 돌아가는 동안은 시작할 때의 래그돌 자세를 그대로 둔다(바디는 이미 애니메이션을 따른다).
        if ( _state == RagdollState::BlendingBack )
            return;
        bool bAnyDynamic = false;
        for ( const uint8 bDynamic : _appliedDynamicList )
        {
            bAnyDynamic = bAnyDynamic || bDynamic == SW_TRUE;
        }
        if ( bAnyDynamic == false )
        {
            _bHasPhysicsPose = false;
            return;
        }
        _physicsModels.resize( _phaseTaskLink.findSkeletalMesh()->getSkeleton().getBoneCount() );
        PhysicsRagdoll::readBoneTransforms( *pScene, _ragdoll, makeSkeletonView( *_phaseTaskLink.findSkeletalMesh() ), _phaseTaskLink.findSkeletalMesh()->getWorldMatrix(),
                                            span<float4x4>{ _physicsModels.data(), _physicsModels.size() } );
        _bHasPhysicsPose = true;
        if ( _state != RagdollState::Ragdoll )
            return;
        float32 maxSpeed = 0.0f;
        for ( const PhysicsBodyHandle& body : _ragdoll._bodyList )
        {
            maxSpeed = MathUtil::max( maxSpeed, pScene->getLinearVelocity( body ).getLength() );
        }
        _sleepElapsed = maxSpeed < _sleepSpeed ? _sleepElapsed + _lastDeltaSeconds : 0.0f;
        _bAsleep      = _sleepElapsed >= _sleep.toSecondsFloat32();
        if ( _bAsleep && _bAutoGetUp )
            (void)startGetUp();
    }

    void RagdollComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        IPhysicsScene3D* pScene = physics.findScene3D();
        if ( pScene != nullptr && _ragdoll.isEmpty() == false )
            PhysicsRagdoll::destroy( *pScene, _ragdoll );
        _ragdoll       = PhysicsRagdoll{};
        _bMotorsDriven = false; // 관절이 바디와 함께 사라졌다
        _animationModels.clear();
        _appliedDynamicList.clear();
        _bHasPhysicsPose = false;
    }

    SW_COMPONENT_STATE_CODEC( RagdollComponent )
} // namespace sw
