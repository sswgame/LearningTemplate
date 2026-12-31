#include "pch.h"

#include "Engine/World/Character/Hit/RagdollComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/EngineThreadAccess.h"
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
        constexpr float32 kRagdollMinHorizontalSquared = 1.0e-8f;

        constexpr StateFormatDesc kRagdollStateFormat{ "RAGD" };

        /** @brief 기상 클립이 끝나 나갈 상태로 넘어가는 섞기 길이입니다. */
        constexpr Duration kGetUpExitBlendSeconds = Duration::fromMilliseconds( 200 );

        /** @brief XZ 평면 방향의 요(라디안)입니다. 길이가 거의 0 이면 false 입니다. */
        bool tryComputePlanarYaw( const float3& direction, float32& outYaw )
        {
            if ( direction._x * direction._x + direction._z * direction._z <= kRagdollMinHorizontalSquared )
                return false;
            outYaw = OrientationUtil::computeYaw( direction );
            return true;
        }
    } // namespace

    bool RagdollComponent::isAnimationActive() const
    {
        if ( _state != RagdollState::Animated || _flinchLayer.has_value() )
            return true;
        return ContainerUtil::containsIf( _listReactionTime, []( const Countdown& reactionTime )
        { return reactionTime.isActive(); } );
    }

    bool RagdollComponent::isHitZoneActive() const
    {
        const bool bAwake = isAnimationActive() || _bGettingUp || _listPendingImpulse.empty() == false;
        return bAwake || SignificanceComponent::isSimplifiedObject( getOwner() ) == false;
    }

    void RagdollComponent::runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& unit, const AnimationFrameContext& context )
    {
        if ( phase == AnimationPhase::Time )
            _lastDeltaSeconds = context._deltaSeconds;
        else if ( phase == AnimationPhase::PostProcess )
            blendPhysicsPose( unit );
    }

    void RagdollComponent::captureAnimationResult( const SkeletalMeshComponent& unit )
    {
        // 서 있고 상태가 그대로인 몸의 가중치는 이미 0 이다.
        if ( isAnimationActive() || _bWeightsDirty )
            updateWeights( unit, _lastDeltaSeconds );
    }

    void RagdollComponent::finishAnimationFrame( SkeletalMeshComponent& unit )
    {
        if ( _flinchLayer.has_value() == false && _bGettingUp == false )
            return;
        SkeletalAnimatorComponent* const pAnimator = unit.getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator == nullptr )
            return;
        // 움찔 레이어 가중치를 정한다.
        if ( _flinchLayer.has_value() )
        {
            _flinchElapsed += _lastDeltaSeconds;
            const float32 weight = _flinch > Duration::zero() ? MathUtil::saturate( 1.0f - _flinchElapsed / _flinch.toSecondsFloat32() ) : 0.0f;
            pAnimator->setLayerWeight( *_flinchLayer, weight );
        }
        // 기상 클립이 끝나면 다음 상태로.
        const bool bGetUpFinished = _bGettingUp && pAnimator->getGraphPlayer().getPlayer().hasFinished();
        if ( bGetUpFinished )
        {
            _bGettingUp = false;
            if ( _getUpExitState.empty() == false )
                (void)pAnimator->crossfade( _getUpExitState, LoopMode::Loop, kGetUpExitBlendSeconds );
        }
    }

    bool RagdollComponent::isFinishNeeded( const SkeletalMeshComponent& /*unit*/ ) const
    {
        if ( isAnimationActive() || _bGettingUp )
            return true;
        const auto isWeighted = []( float32 weight )
        { return weight > 0.0f; };
        const auto isDynamic = []( uint8 bDynamic )
        { return bDynamic != SW_FALSE; };
        return ContainerUtil::containsIf( _listBodyWeight, isWeighted ) || ContainerUtil::containsIf( _listBoneWeight, isWeighted ) || ContainerUtil::containsIf( _listBodyDynamic, isDynamic );
    }

    void RagdollComponent::onAnimationMeshDetached( SkeletalMeshComponent& unit )
    {
        _phaseTaskLink.onMeshDetached( unit );
    }

    RagdollComponent::RagdollComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Body }
        , _asset{}
        , _ragdoll{}
        , _listBoneName{}
        , _listBodyWeight{}
        , _listReactionTime{}
        , _listBodyDynamic{}
        , _listAppliedDynamic{}
        , _listPartialMask{}
        , _listBlendStartWeight{}
        , _listBoneWeight{}
        , _listPhysicsModel{}
        , _listAnimationModel{}
        , _listKinematicStartPosition{}
        , _listKinematicTargetPosition{}
        , _listKinematicStartRotation{}
        , _listKinematicTargetRotation{}
        , _listPendingImpulse{}
        , _listDetachedBone{}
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
        , _bWeightsDirty{ SW_FALSE }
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
        const size_t bodyCount = _ragdoll._listBody.size();
        _state                 = RagdollState::Animated;
        _listBodyWeight.assign( bodyCount, 0.0f );
        _listReactionTime.assign( bodyCount, Countdown{} );
        _listBodyDynamic.assign( bodyCount, SW_FALSE );
        _listBoneWeight.assign( _listBoneWeight.size(), 0.0f );
        _listPartialMask.clear();
        _listBlendStartWeight.clear();
        _listPendingImpulse.clear();
        _listDetachedBone.clear();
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
        markWeightsDirty();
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
        io.header( kRagdollStateFormat );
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
        vector<Countdown> listReactionTime = _listReactionTime;
        float32           sleepElapsed     = _sleepElapsed;
        uint8             bAsleep          = _bAsleep ? SW_TRUE : SW_FALSE;
        uint8             bGettingUp       = _bGettingUp ? SW_TRUE : SW_FALSE;
        float32           partialWeight    = _partialWeight;
        vector<uint8>     listPartialMask  = _listPartialMask;
        float32           blendBackElapsed = _blendBackElapsed;
        vector<float32>   listBlendStart   = _listBlendStartWeight;
        io.enumValue( state );
        io.flag( bHasFlinchLayer );
        io.value( flinchLayer );
        io.value( flinchElapsed );
        io.list( listReactionTime );
        io.value( sleepElapsed );
        io.flag( bAsleep );
        io.flag( bGettingUp );
        io.value( partialWeight );
        io.list( listPartialMask );
        io.value( blendBackElapsed );
        io.list( listBlendStart );
        if ( io.isWriting() )
            return;
        bool bValid = MathUtil::isFinite( flinchElapsed ) && MathUtil::isFinite( sleepElapsed ) && MathUtil::isFinite( blendBackElapsed ) && 0.0f <= partialWeight && partialWeight <= 1.0f;
        for ( const uint8 bInPartial : listPartialMask )
        {
            bValid = bValid && bInPartial <= SW_TRUE;
        }
        for ( const float32 blendStart : listBlendStart )
        {
            bValid = bValid && 0.0f <= blendStart && blendStart <= 1.0f; // NaN 도 여기서 진다
        }
        // 바디마다 한 칸이다. 바디가 아직 서지 않았으면 크기를 견줄 수 없다(프레임이 바디 수로 다시 맞춘다)
        const size_t bodyCount = _ragdoll._listBody.size();
        const bool   bTooMany  = bodyCount != 0 && ( listReactionTime.size() > bodyCount || listPartialMask.size() > bodyCount || listBlendStart.size() > bodyCount );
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
        _flinchElapsed        = flinchElapsed;
        _listReactionTime     = std::move( listReactionTime );
        _sleepElapsed         = sleepElapsed;
        _bAsleep              = bAsleep;
        _bGettingUp           = bGettingUp;
        _partialWeight        = partialWeight;
        _listPartialMask      = std::move( listPartialMask );
        _blendBackElapsed     = blendBackElapsed;
        _listBlendStartWeight = std::move( listBlendStart );
        markWeightsDirty();
    }

    void RagdollComponent::setPhysicsAssetPath( string_view path )
    {
        _physicsAssetPath = path;
        loadAsset();
    }

    void RagdollComponent::loadAsset()
    {
        _assetReload.markSeen();
        _asset = _physicsAssetPath.load();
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
        vector<hashed_string> listBone;
        for ( const PhysicsAssetBodyDef& body : _asset->_listBody )
        {
            listBone.push_back( body._bone );
        }
        _boneRequirement = _phaseTaskLink.findSkeletalMesh()->requireBones( std::move( listBone ) );
    }

    void RagdollComponent::linkToUnit()
    {
        SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pUnit != nullptr && pUnit == _phaseTaskLink.findSkeletalMesh() )
            return;
        unlinkFromUnit();
        static constexpr AnimationPhaseTaskTable kPhaseTask =
            AnimationPhaseTaskTable::make<&RagdollComponent::isAnimationActive, &RagdollComponent::getPoseAccess, &RagdollComponent::runAnimationPhase>()
                .with<&AnimationPhaseTaskTable::_capture, &RagdollComponent::captureAnimationResult>()
                .with<&AnimationPhaseTaskTable::_finish, &RagdollComponent::finishAnimationFrame>()
                .with<&AnimationPhaseTaskTable::_finishNeeded, &RagdollComponent::isFinishNeeded>()
                .with<&AnimationPhaseTaskTable::_meshDetached, &RagdollComponent::onAnimationMeshDetached>();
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

    bool RagdollComponent::refreshBoneNames( const Skeleton& skeleton )
    {
        if ( _boneNameSkeletonID == skeleton.getContentID() )
            return false;
        _boneNameSkeletonID = skeleton.getContentID();
        _listBoneName.resize( skeleton.getBoneCount() );
        for ( uint32 boneIndex = 0; boneIndex < skeleton.getBoneCount(); ++boneIndex )
        {
            _listBoneName[boneIndex] = skeleton.getBone( boneIndex )._name;
        }
        return true;
    }

    PhysicsSkeletonView RagdollComponent::makeSkeletonView( const SkeletalMeshComponent& unit ) const
    {
        return makeSkeletonView( unit, unit.getModelSpaceTransforms() );
    }

    PhysicsSkeletonView RagdollComponent::makeSkeletonView( const SkeletalMeshComponent& unit, const vector<float4x4>& listModel ) const
    {
        const vector<int32>& listParent = unit.getSkeleton().getParentIndices();
        PhysicsSkeletonView  view;
        view._listBoneName       = span<const hashed_string>{ _listBoneName.data(), _listBoneName.size() };
        view._listParentIndex    = span<const int32>{ listParent.data(), listParent.size() };
        view._listModelSpaceBone = span<const float4x4>{ listModel.data(), listModel.size() };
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
        return bodyIndex < _listBodyWeight.size() ? _listBodyWeight[bodyIndex] : 0.0f;
    }

    bool RagdollComponent::isBodyDynamic( uint32 bodyIndex ) const
    {
        return bodyIndex < _listAppliedDynamic.size() && _listAppliedDynamic[bodyIndex] == SW_TRUE;
    }

    void RagdollComponent::markSubtree( uint32 bodyIndex, vector<uint8>& inoutListMask ) const
    {
        const size_t bodyCount = _ragdoll._listBody.size();
        inoutListMask.resize( bodyCount, SW_FALSE );
        if ( bodyIndex >= bodyCount )
            return;
        // 부모가 뒤에 올 수도 있다(에셋 순서). 바뀌지 않을 때까지 내려간다.
        inoutListMask[bodyIndex] = SW_TRUE;
        bool bChanged            = true;
        while ( bChanged )
        {
            bChanged = false;
            for ( size_t body = 0; body < bodyCount; ++body )
            {
                const optional<uint32> parent                = _ragdoll._listParentBody[body];
                const bool             bPropagateToChildBody = inoutListMask[body] == SW_FALSE && parent.has_value() && inoutListMask[*parent] == SW_TRUE;
                if ( bPropagateToChildBody )
                {
                    inoutListMask[body] = SW_TRUE;
                    bChanged            = true;
                }
            }
        }
    }

    void RagdollComponent::detachBoneBodies( const vector<hashed_string>& listBone )
    {
        // 이름을 남긴다 — 바디를 다시 지으면(끄고 켜기 · 에셋 다시 읽기) 다시 떼어야 잘려 나간 영역의 보이지 않는 바디가 되살아나지 않는다.
        for ( const hashed_string& bone : listBone )
        {
            (void)VectorUtil::addUnique( _listDetachedBone, bone );
        }
        ScenePhysicsSubsystem* pPhysics = findScenePhysics();
        IPhysicsScene3D*       pScene   = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
        if ( pScene != nullptr )
            applyDetachedBones( *pScene );
    }

    void RagdollComponent::applyDetachedBones( IPhysicsScene3D& scene )
    {
        if ( _asset == nullptr || _listDetachedBone.empty() )
            return;
        IPhysicsScene3D* const pScene    = &scene;
        const size_t           bodyCount = _ragdoll._listBody.size();
        vector<uint8>          listDetached( bodyCount, SW_FALSE );
        for ( size_t body = 0; body < bodyCount && body < _asset->_listBody.size(); ++body )
        {
            if ( VectorUtil::contains( _listDetachedBone, _asset->_listBody[body]._bone ) )
                listDetached[body] = SW_TRUE;
        }
        // 관절을 먼저 지운다. 빠진 바디를 잇는 관절이 남으면 솔버가 넓은 단계 밖의 바디를 만진다.
        for ( size_t body = 0; body < bodyCount; ++body )
        {
            const optional<uint32> parent           = _ragdoll._listParentBody[body];
            const bool             bTouchesDetached = listDetached[body] == SW_TRUE || ( parent.has_value() && listDetached[*parent] == SW_TRUE );
            if ( bTouchesDetached && _ragdoll._listJoint[body].isValid() )
            {
                pScene->destroyJoint( _ragdoll._listJoint[body] );
                _ragdoll._listJoint[body] = PhysicsJointHandle{};
            }
        }
        for ( size_t body = 0; body < bodyCount; ++body )
        {
            if ( listDetached[body] == SW_TRUE )
                pScene->setBodyEnabled( _ragdoll._listBody[body], false );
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
        if ( _asset == nullptr || bodyIndex >= _asset->_listBody.size() )
            return nullptr;
        const PhysicsHitZoneDef& zone = _asset->_listBody[bodyIndex]._hitZone;
        return zone._name.empty() ? nullptr : &zone;
    }

    void RagdollComponent::markWeightsDirty()
    {
        _bWeightsDirty = SW_TRUE;
        if ( _phaseTaskLink.findSkeletalMesh() != nullptr )
            _phaseTaskLink.findSkeletalMesh()->markPoseDirty();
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
            _listPendingImpulse.push_back( PendingImpulse{ impulse, float3{}, *bodyIndex } );
        suspendController();
        markWeightsDirty();
    }

    void RagdollComponent::startPartialRagdoll( float32 weight )
    {
        const bool bHasBodies = _phaseTaskLink.findSkeletalMesh() != nullptr && _asset != nullptr;
        if ( _state == RagdollState::Ragdoll || bHasBodies == false )
            return;
        const hashed_string&   rootBone  = _asset->_partialRootBone; // 에셋 칸 — 바디가 있는 뼈다(PhysicsAsset::validate)
        const optional<uint32> boneIndex = _phaseTaskLink.findSkeletalMesh()->getSkeleton().findBoneIndex( rootBone );
        const optional<uint32> bodyIndex = ( boneIndex.has_value() && *boneIndex < _ragdoll._listBodyOfBone.size() ) ? _ragdoll._listBodyOfBone[*boneIndex] : nullopt;
        if ( bodyIndex.has_value() == false )
        {
            SW_LOG_WARNING_ID( "Ragdoll.PartialRagdollRootBone", "'%#': partial ragdoll root bone '%#' has no body", getOwnerName().c_str(),
                               rootBone.c_str() );
            return;
        }
        _listPartialMask.clear();
        markSubtree( *bodyIndex, _listPartialMask );
        _partialWeight = MathUtil::saturate( weight );
        _state         = RagdollState::Partial;
        markWeightsDirty();
    }

    void RagdollComponent::stopPartialRagdoll()
    {
        if ( _state != RagdollState::Partial )
            return;
        _listBlendStartWeight = _listBodyWeight;
        _blendBackElapsed     = 0.0f;
        _state                = RagdollState::BlendingBack;
        markWeightsDirty();
    }

    void RagdollComponent::applyHitReaction( uint32 bodyIndex, const float3& impulse, const float3& point )
    {
        // 바디 번호는 줄 때(`onPhysicsFrameBegin`) 다시 본다. 바디를 세우기 전에 온 충격도 쌓아 둔다.
        if ( impulse.getLengthSquared() > 0.0f )
            _listPendingImpulse.push_back( PendingImpulse{ impulse, point, bodyIndex } );
        if ( bodyIndex >= _ragdoll._listBody.size() || _state == RagdollState::Ragdoll )
            return;
        vector<uint8> listMask;
        markSubtree( bodyIndex, listMask );
        _listReactionTime.resize( _ragdoll._listBody.size() );
        for ( size_t body = 0; body < listMask.size(); ++body )
        {
            if ( listMask[body] == SW_TRUE )
                _listReactionTime[body].start( _hitReaction );
        }
        markWeightsDirty();
    }

    void RagdollComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&RagdollComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        registerFixedStepFunction( manager, FixedStepGroup::PreStep, &RagdollComponent::runPreStepBatch );
        registerFixedStepFunction( manager, FixedStepGroup::FrameEnd, &RagdollComponent::runFrameEndBatch );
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

    void RagdollComponent::updateWeights( const SkeletalMeshComponent& unit, float32 deltaSeconds )
    {
        const size_t bodyCount = _ragdoll._listBody.size();
        if ( bodyCount == 0 )
            return;
        _bWeightsDirty = SW_FALSE;
        _listReactionTime.resize( bodyCount );
        _listBodyWeight.resize( bodyCount, 0.0f );
        _listBodyDynamic.resize( bodyCount, SW_FALSE );
        _listPartialMask.resize( bodyCount, SW_FALSE );
        _listBlendStartWeight.resize( bodyCount, 1.0f );
        for ( Countdown& reactionTime : _listReactionTime )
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
                case RagdollState::Count:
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
                    const bool bInPartial = _listPartialMask[body] == SW_TRUE;
                    stateWeight           = bInPartial ? _partialWeight : 0.0f;
                    bDynamic              = bInPartial;
                    break;
                }
                case RagdollState::BlendingBack:
                {
                    stateWeight = _listBlendStartWeight[body] * blendFactor;
                    break;
                }
            }
            const float32 reactionWeight = ( _hitReaction > Duration::zero() && _listReactionTime[body].isActive() )
                                             ? _hitReactionWeight * _listReactionTime[body].getRemaining() / _hitReaction.toSecondsFloat32()
                                             : 0.0f;
            const bool    bReacting      = reactionWeight > 0.0f && _state != RagdollState::BlendingBack;
            _listBodyWeight[body]        = MathUtil::max( stateWeight, bReacting ? reactionWeight : 0.0f );
            _listBodyDynamic[body]       = ( bDynamic || bReacting ) ? SW_TRUE : SW_FALSE;
        }

        // 뼈 가중치: 바디가 있으면 그 바디의 값, 없으면 가장 가까운 조상의 값을 쓴다(손가락은 손을 따른다).
        const Skeleton&    skeleton  = unit.getSkeleton();
        const uint32       boneCount = skeleton.getBoneCount();
        const int32* const pParent   = skeleton.getParentIndices().data(); // 유닛들이 함께 읽는 표라 본마다 `vector` 를 다시 읽지 않는다(`Pose.cpp` 머리 주석)
        _listBoneWeight.assign( boneCount, 0.0f );
        for ( uint32 boneIndex = 0; boneIndex < boneCount && boneIndex < _ragdoll._listBodyOfBone.size(); ++boneIndex )
        {
            const optional<uint32> body   = _ragdoll._listBodyOfBone[boneIndex];
            const int32            parent = pParent[boneIndex];
            if ( body.has_value() )
                _listBoneWeight[boneIndex] = _listBodyWeight[*body];
            else if ( parent >= 0 )
                _listBoneWeight[boneIndex] = _listBoneWeight[static_cast<size_t>( parent )];
        }
    }

    void RagdollComponent::blendPhysicsPose( SkeletalMeshComponent& unit )
    {
        const Skeleton& skeleton             = unit.getSkeleton();
        const uint32    boneCount            = skeleton.getBoneCount();
        const bool      bPhysicsPoseUnusable = _bHasPhysicsPose == false || _listPhysicsModel.size() != boneCount || _listBoneWeight.size() != boneCount;
        if ( bPhysicsPoseUnusable )
            return;
        bool bAnyWeight = false;
        for ( const float32 weight : _listBoneWeight )
        {
            bAnyWeight = bAnyWeight || weight > 0.0f;
        }
        if ( bAnyWeight == false )
            return;
        const vector<int32>& listParent = skeleton.getParentIndices();
        Pose&                pose       = unit.getLocalPose();
        _physicsPose.resize( boneCount );
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            _physicsPose.setBoneTransform( boneIndex, pose.computeLocalTransform( boneIndex, listParent, _listPhysicsModel ) );
        }
        // 파워드 래그돌의 목표는 섞기 전의 애니메이션 포즈다. 섞은 뒤의 모델 공간 행렬은 물리 자세라, 그것을 쫓는 모터는 아무 일도 하지 않는다.
        if ( _poweredMaxTorque > 0.0f && _state == RagdollState::Ragdoll )
            pose.computeModelSpace( listParent, _listAnimationModel );
        Pose::blendMasked( pose, _physicsPose, 1.0f, _listBoneWeight.data(), pose );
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
        if ( _listPhysicsModel.size() != boneCount )
            return false;
        // 골반(부모 바디가 없는 바디의 뼈)과 위 몸(부분 래그돌 루트 뼈)으로 누운 방향을 측정한다.
        int32 pelvisBone = constant::InvalidIndex::kInt32;
        for ( size_t body = 0; body < _ragdoll._listParentBody.size() && pelvisBone < 0; ++body )
        {
            if ( _ragdoll._listParentBody[body].has_value() == false )
                pelvisBone = _ragdoll._listBoneIndex[body];
        }
        const optional<uint32> upperBone = _asset != nullptr ? skeleton.findBoneIndex( _asset->_partialRootBone ) : nullopt;
        if ( pelvisBone < 0 || upperBone.has_value() == false )
            return false;
        const float4x4      oldUnitWorld  = _phaseTaskLink.findSkeletalMesh()->getWorldMatrix();
        const float4x4      pelvisWorld   = _listPhysicsModel[static_cast<size_t>( pelvisBone )] * oldUnitWorld;
        const float4x4      upperWorld    = _listPhysicsModel[*upperBone] * oldUnitWorld;
        const float3        pelvisForward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pelvisWorld );
        const bool          bFaceUp       = pelvisForward._y >= 0.0f;
        const hashed_string clipName      = ( bFaceUp || _getUpClipFaceDown.empty() ) ? _getUpClipFaceUp : _getUpClipFaceDown;
        if ( clipName.empty() || pAnimator->preloadClip( clipName ) == false )
            return false;
        const AnimationClip* pClip = pAnimator->getClipTable().findClip( clipName );
        if ( pClip == nullptr )
            return false;

        // 기상 클립의 첫 자세(모델 공간)에 맞춘다. 그 골반에서 위 몸으로 가는 방향을 래그돌의 방향에 맞추도록 오브젝트를 돌리고 옮긴다.
        Pose startPose;
        startPose.setToReference( skeleton );
        Pose trackPose;
        if ( pClip->trySampleTracks( 0.0f, trackPose ) )
        {
            vector<optional<uint32>> listTrackToBone;
            (void)pClip->tryMakeTrackToBoneMap( skeleton, listTrackToBone ); // 오류는 함수가 남겼고 있는 본은 쓴다
            AnimationClip::copyTracksToPose( skeleton, trackPose, listTrackToBone, startPose );
        }
        vector<float4x4> listStartModel;
        startPose.computeModelSpace( skeleton.getParentIndices(), listStartModel );
        const float3 clipPelvis = listStartModel[static_cast<size_t>( pelvisBone )].getTranslation();
        float32      clipYaw    = 0.0f;
        float32      ragdollYaw = 0.0f;
        const bool   bClipDirection =
            tryComputePlanarYaw( listStartModel[*upperBone].getTranslation() - clipPelvis, clipYaw );
        const bool       bRagdollDirection = tryComputePlanarYaw( upperWorld.getTranslation() - pelvisWorld.getTranslation(), ragdollYaw );
        const float32    yaw               = ( bClipDirection && bRagdollDirection ) ? ragdollYaw - clipYaw : 0.0f;
        const quaternion rotation          = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, yaw );
        const float3     offset            = float3::transform( float3{ clipPelvis._x, 0.0f, clipPelvis._z }, rotation );
        const float3     pelvis            = pelvisWorld.getTranslation();
        const float3     rootPosition{ pelvis._x - offset._x, pRoot->getWorldPosition()._y, pelvis._z - offset._z };
        pRoot->setWorldPosition( rootPosition );
        pRoot->setLocalRotation( rotation.getEulerAngles() );

        // 래그돌 자세를 새 오브젝트 위치 기준으로 옮겨 둔다. 그 자세에서 클립으로 섞는다.
        const float4x4 newUnitInverse = _phaseTaskLink.findSkeletalMesh()->getWorldMatrix().inverse();
        for ( float4x4& model : _listPhysicsModel )
        {
            model = model * oldUnitWorld * newUnitInverse;
        }
        _listBlendStartWeight.assign( _ragdoll._listBody.size(), 1.0f );
        _blendBackElapsed = 0.0f;
        _state            = RagdollState::BlendingBack;
        _bGettingUp       = true;
        (void)pAnimator->crossfade( clipName, LoopMode::Once, Duration::zero() );
        _controllerSuspension.reset();
        markWeightsDirty();
        return true;
    }

    void RagdollComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            _listPendingImpulse.clear(); // 줄 바디가 생기지 않는다 — 쌓아 두면 계속 자란다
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
        if ( refreshBoneNames( _phaseTaskLink.findSkeletalMesh()->getSkeleton() ) )
            _bRebuild = true;
        if ( consumeRebuild() || _bRebuild )
        {
            releasePhysics( physics );
            _bRebuild = false;
        }
        // 외형을 입기 전(첫 조립은 프레임 예산을 나눠 쓴다) · 전용 서버의 유닛은 암묵 스켈레톤이라 견줄 뼈가 없다. 데이터 스켈레톤을 받은 프레임에 세운다.
        const bool bReadyToBuild = _asset != nullptr && _phaseTaskLink.findSkeletalMesh()->hasDataSkeleton();
        if ( _ragdoll.isEmpty() && bReadyToBuild )
        {
            PhysicsRagdoll::Params params;
            params._pSettings = physics.findSettings();
            params._userData  = getOwner().getObjectID();
            params._bodyType  = PhysicsBodyType::Kinematic;
            if ( PhysicsRagdoll::create( *pScene, *_asset, makeSkeletonView( *_phaseTaskLink.findSkeletalMesh() ), _phaseTaskLink.findSkeletalMesh()->getWorldMatrix(), params, _ragdoll ) == false )
            {
                _asset = nullptr; // 같은 오류를 프레임마다 내지 않는다. 에셋을 고치면 다시 읽는다.
                return;
            }
            const size_t bodyCount = _ragdoll._listBody.size();
            _listAppliedDynamic.assign( bodyCount, SW_FALSE );
            _listBodyDynamic.resize( bodyCount, SW_FALSE );
            _listBodyWeight.resize( bodyCount, 0.0f );
            _listKinematicStartPosition.resize( bodyCount );
            _listKinematicTargetPosition.resize( bodyCount );
            _listKinematicStartRotation.resize( bodyCount );
            _listKinematicTargetRotation.resize( bodyCount );
            (void)consumeTeleport();
            applyDetachedBones( *pScene );
        }
        if ( _ragdoll.isEmpty() )
        {
            _listPendingImpulse.clear(); // 세울 수 있었으면 위에서 섰다 — 바디가 없으면 충격은 버린다
            return;
        }

        // 이번 프레임의 캡처 뒤에 상태가 바뀌었거나(다른 유닛의 알림이 준 맞음) 바디가 방금 섰다. 그대로 두면 쌓인 충격이 키네마틱 바디에 가서 사라진다.
        if ( _bWeightsDirty )
            updateWeights( *_phaseTaskLink.findSkeletalMesh(), 0.0f );
        // 바디 종류는 가중치가 0 보다 크면 동적이다. 맞음 반응만으로 동적인 바디는 중력을 받지 않는다(축 처지지 않고 충격만 받는다).
        const bool bLimp = _state == RagdollState::Ragdoll || _state == RagdollState::Partial;
        for ( size_t body = 0; body < _ragdoll._listBody.size(); ++body )
        {
            const uint8 bWantDynamic = body < _listBodyDynamic.size() ? _listBodyDynamic[body] : SW_FALSE;
            // 꺼진 바디(잘려 나간 영역)는 시뮬레이션 밖이다. 종류를 바꾸지 않는다.
            if ( bWantDynamic == _listAppliedDynamic[body] || pScene->isBodyEnabled( _ragdoll._listBody[body] ) == false )
                continue;
            pScene->setBodyType( _ragdoll._listBody[body], bWantDynamic == SW_TRUE ? PhysicsBodyType::Dynamic : PhysicsBodyType::Kinematic );
            const bool bPartialBody = _state == RagdollState::Partial && body < _listPartialMask.size() && _listPartialMask[body] == SW_TRUE;
            pScene->setGravityFactor( _ragdoll._listBody[body], ( _state == RagdollState::Ragdoll || bPartialBody ) && bLimp ? 1.0f : 0.0f );
            _listAppliedDynamic[body] = bWantDynamic;
        }
        for ( const PendingImpulse& impulse : _listPendingImpulse )
        {
            if ( impulse._bodyIndex >= _ragdoll._listBody.size() )
                continue;
            const PhysicsBodyHandle body = _ragdoll._listBody[impulse._bodyIndex];
            if ( pScene->isBodyEnabled( body ) == false )
                continue;
            if ( impulse._point.getLengthSquared() > 0.0f )
                pScene->addImpulseAtPoint( body, impulse._impulse, impulse._point );
            else
                pScene->addImpulse( body, impulse._impulse );
        }
        _listPendingImpulse.clear();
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
        const bool   bHasTargetPose = _listAnimationModel.size() == boneCount && _listBoneName.size() == boneCount;
        const bool   bWantMotors    = _state == RagdollState::Ragdoll && _poweredMaxTorque > 0.0f && bHasTargetPose;
        if ( bWantMotors )
        {
            PhysicsRagdoll::driveToPoseWithMotors( scene, *_asset, _ragdoll, makeSkeletonView( *_phaseTaskLink.findSkeletalMesh(), _listAnimationModel ), _phaseTaskLink.findSkeletalMesh()->getWorldMatrix(), _poweredMaxTorque );
            _bMotorsDriven = true;
            return;
        }
        // 래그돌을 벗어나면(일어서기 · 돌아가기) 모터를 한 번 끈다. 켠 채로 두면 키네마틱으로 돌아간 바디끼리 관절이 계속 힘을 낸다.
        if ( _bMotorsDriven == false )
            return;
        _listAnimationModel.clear();
        PhysicsRagdoll::driveToPoseWithMotors( scene, *_asset, _ragdoll, makeSkeletonView( *_phaseTaskLink.findSkeletalMesh() ), _phaseTaskLink.findSkeletalMesh()->getWorldMatrix(), 0.0f );
        _bMotorsDriven = false;
    }

    template <auto TMethod>
    void RagdollComponent::runOnWorkers( const IPhysicsScene3D& scene, Component* const* ppComponent, uint32 count )
    {
        constexpr size_t                         kInlineRagdollCount = 256; // 물리 스텝마다 두 번 돈다. 이보다 많은 묶음만 힙을 쓴다
        small_vector<uint8, kInlineRagdollCount> listDone( count, SW_FALSE );
        EngineThreadAccess::parallelFor( span<uint8>( listDone ), ParallelSchedule::byCost(), [&scene, ppComponent]( uint32 index, uint8& outDone )
        {
            RagdollComponent&                  ragdoll = *static_cast<RagdollComponent*>( ppComponent[index] );
            const SkeletalMeshComponent* const pUnit   = ragdoll._phaseTaskLink.findSkeletalMesh();
            if ( pUnit != nullptr && pUnit->isTransformDirty() )
                return;
            ( ragdoll.*TMethod )( scene );
            outDone = SW_TRUE;
        } );
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( listDone[index] == SW_FALSE )
                ( static_cast<RagdollComponent*>( ppComponent[index] )->*TMethod )( scene );
        }
    }

    void RagdollComponent::runPreStepBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count )
    {
        IPhysicsScene3D* const pScene = context.getPhysics().findScene3D();
        if ( pScene == nullptr )
            return;
        if ( context.getStepIndex() == 0 )
            runOnWorkers<&RagdollComponent::gatherKinematicTargets>( *pScene, ppComponent, count );
        for ( uint32 index = 0; index < count; ++index )
        {
            static_cast<RagdollComponent*>( ppComponent[index] )->moveKinematicBodies( context, *pScene );
        }
    }

    void RagdollComponent::gatherKinematicTargets( const IPhysicsScene3D& scene )
    {
        const SkeletalMeshComponent* const pUnit = _phaseTaskLink.findSkeletalMesh();
        if ( _ragdoll.isEmpty() || pUnit == nullptr )
            return;
        // 이번 프레임의 포즈가 키네마틱 바디의 목표다. 현재 바디 위치에서 프레임의 스텝 수로 나눠 간다(밀린 동적 바디가 그 속도를 받는다).
        const vector<float4x4>& listModel = pUnit->getModelSpaceTransforms();
        const float4x4          unitWorld = pUnit->getWorldMatrix();
        for ( size_t body = 0; body < _ragdoll._listBody.size(); ++body )
        {
            const size_t boneIndex = static_cast<size_t>( _ragdoll._listBoneIndex[body] );
            if ( boneIndex >= listModel.size() )
                continue;
            const RigidTransform target        = RigidTransform::fromMatrix( listModel[boneIndex] * unitWorld );
            _listKinematicTargetPosition[body] = target._position;
            _listKinematicTargetRotation[body] = target._rotation;
            if ( scene.tryGetBodyTransform( _ragdoll._listBody[body], _listKinematicStartPosition[body], _listKinematicStartRotation[body] ) == false )
            {
                _listKinematicStartPosition[body] = _listKinematicTargetPosition[body];
                _listKinematicStartRotation[body] = _listKinematicTargetRotation[body];
            }
        }
    }

    void RagdollComponent::moveKinematicBodies( const FixedStepContext& context, IPhysicsScene3D& scene )
    {
        if ( _ragdoll.isEmpty() || _phaseTaskLink.findSkeletalMesh() == nullptr )
            return;
        const uint32  stepCount = context.getStepCount();
        const float32 fraction  = static_cast<float32>( context.getStepIndex() + 1 ) / static_cast<float32>( stepCount > 0 ? stepCount : 1 );
        for ( size_t body = 0; body < _ragdoll._listBody.size(); ++body )
        {
            if ( _listAppliedDynamic[body] == SW_TRUE || scene.isBodyEnabled( _ragdoll._listBody[body] ) == false )
                continue;
            const float3     position = float3::lerp( _listKinematicStartPosition[body], _listKinematicTargetPosition[body], fraction );
            const quaternion rotation = quaternion::slerp( _listKinematicStartRotation[body], _listKinematicTargetRotation[body], fraction );
            scene.moveKinematic( _ragdoll._listBody[body], position, rotation, context.getFixedDeltaTime().count() );
        }
    }

    void RagdollComponent::runFrameEndBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count )
    {
        const IPhysicsScene3D* const pScene = context.getPhysics().findScene3D();
        if ( pScene == nullptr )
            return;
        runOnWorkers<&RagdollComponent::readPhysicsPose>( *pScene, ppComponent, count );
        for ( uint32 index = 0; index < count; ++index )
        {
            RagdollComponent& ragdoll = *static_cast<RagdollComponent*>( ppComponent[index] );
            if ( ragdoll._bAsleep && ragdoll._bAutoGetUp )
                (void)ragdoll.startGetUp(); // 쓰러진 몸이 아니거나 읽은 자세가 없으면 스스로 물러난다
        }
    }

    void RagdollComponent::readPhysicsPose( const IPhysicsScene3D& scene )
    {
        const SkeletalMeshComponent* const pUnit = _phaseTaskLink.findSkeletalMesh();
        if ( _ragdoll.isEmpty() || pUnit == nullptr )
            return;
        // 돌아가는 동안은 시작할 때의 래그돌 자세를 그대로 둔다(바디는 이미 애니메이션을 따른다).
        if ( _state == RagdollState::BlendingBack )
            return;
        bool bAnyDynamic = false;
        for ( const uint8 bDynamic : _listAppliedDynamic )
        {
            bAnyDynamic = bAnyDynamic || bDynamic == SW_TRUE;
        }
        if ( bAnyDynamic == false )
        {
            _bHasPhysicsPose = false;
            return;
        }
        _listPhysicsModel.resize( pUnit->getSkeleton().getBoneCount() );
        PhysicsRagdoll::readBoneTransforms( scene, _ragdoll, makeSkeletonView( *pUnit ), pUnit->getWorldMatrix(), span<float4x4>{ _listPhysicsModel.data(), _listPhysicsModel.size() } );
        _bHasPhysicsPose = true;
        if ( _state != RagdollState::Ragdoll )
            return;
        float32 maxSpeed = 0.0f;
        for ( const PhysicsBodyHandle& body : _ragdoll._listBody )
        {
            maxSpeed = MathUtil::max( maxSpeed, scene.getLinearVelocity( body ).getLength() );
        }
        _sleepElapsed = maxSpeed < _sleepSpeed ? _sleepElapsed + _lastDeltaSeconds : 0.0f;
        _bAsleep      = _sleepElapsed >= _sleep.toSecondsFloat32();
    }

    void RagdollComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        IPhysicsScene3D* pScene = physics.findScene3D();
        if ( pScene != nullptr && _ragdoll.isEmpty() == false )
            PhysicsRagdoll::destroy( *pScene, _ragdoll );
        _ragdoll       = PhysicsRagdoll{};
        _bMotorsDriven = false; // 관절이 바디와 함께 사라졌다
        _listAnimationModel.clear();
        _listAppliedDynamic.clear();
        _bHasPhysicsPose = false;
    }

    SW_COMPONENT_STATE_CODEC( RagdollComponent )
} // namespace sw
