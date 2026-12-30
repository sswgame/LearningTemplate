#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterViewComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Animation/Skeletal/LocomotionSpeedUtil.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterAnimationParameter.h"
#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterViewComponentInternal
        {
            static constexpr float32 kMaxStepTime   = 0.1f; ///< 긴 프레임을 자른다
            static constexpr float32 kShootPoseHold = 0.2f; ///< 쏜 뒤 이만큼은 조준 자세를 지킨다(초)

            /** @brief 프레임마다 쓰는 이름을 한 번에 intern 해 두는 표입니다(`hashed_string` 만들기는 전역 표 조회이고 constexpr 이 못 된다. 초기화 가드는 `get` 하나). */
            struct Names
            {
                hashed_string _strideScale{ RigStrideWarpingParams::kStrideScaleControl };
                hashed_string _directionX{ RigStrideWarpingParams::kDirectionXControl };
                hashed_string _directionZ{ RigStrideWarpingParams::kDirectionZControl };

                static const Names& get()
                {
                    static const Names s_names{};
                    return s_names;
                }
            };

            /** @brief 이동 방향 · 앞 속도를 그래프의 `Move` 코드로 바꿉니다(앞은 빠르면 달리기). */
            static float32 computeMoveCode( LocomotionDirection direction, float32 forwardSpeed, float32 runThreshold )
            {
                switch ( direction )
                {
                    case LocomotionDirection::Idle:
                        return ShooterAnimationParameter::kMoveIdle;
                    case LocomotionDirection::Forward:
                        return forwardSpeed >= runThreshold ? ShooterAnimationParameter::kMoveRun : ShooterAnimationParameter::kMoveWalk;
                    case LocomotionDirection::Backward:
                        return ShooterAnimationParameter::kMoveBackward;
                    case LocomotionDirection::Left:
                        return ShooterAnimationParameter::kMoveLeft;
                    case LocomotionDirection::Right:
                        return ShooterAnimationParameter::kMoveRight;
                    case LocomotionDirection::Airborne:
                        return ShooterAnimationParameter::kMoveAir;
                }
                return ShooterAnimationParameter::kMoveIdle;
            }
        };
    } // namespace

    ShooterViewComponent::ShooterViewComponent( GameObject& owner )
        : Component{ owner }
        , _hitPause{ Duration::fromMilliseconds( 450 ) }
        , _aimWeight{ 0.0f }
        , _locomotion{ Duration::fromSeconds( 0.25 ) }
        , _mapClipFootSpeed{}
        , _shootWeight{ 0.0f }
        , _hitTimer{}
        , _bodyYaw{ 0.0f }
        , _lastStrideScale{ 1.0f }
        , _lastHitReaction{ 0 }
        , _gunPrevious{ 0.0f, 0.0f, 0.0f }
        , _gunBeforePrevious{ 0.0f, 0.0f, 0.0f }
        , _gunSampleCount{ 0 }
        , _gunRest{ 0.0f, 0.0f, 0.0f }
        , _appliedGunKick{ 0.0f }
        , _remoteNetObjectID{}
        , _bYawReady{ SW_FALSE }
        , _bStrideErrorShown{ SW_FALSE }
        , _bFirstPerson{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ShooterViewComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _mapClipFootSpeed.clear(); // 클립을 다시 읽었을 수 있다(핫 리로드)
        // 정하지 않은 슬롯의 가중치는 1 이다 — 플레이어가 이어지기 전(틱이 값을 넣기 전)의 몸이 다 밀린 손으로 서지 않게 한다.
        PoseModifierComponent* const pRig = getOwner().getComponent<PoseModifierComponent>();
        if ( pRig != nullptr )
            pRig->setSlotWeight( _gunKickSlot, 0.0f );
    }

    void ShooterViewComponent::placeAtFeet( const AbsolutePosition& feet )
    {
        SceneComponent* const pScene = findOwnerScene();
        if ( pScene != nullptr )
            pScene->setZeroOriginPosition( feet._value );
    }

    void ShooterViewComponent::setPlayer( GameObject* pPlayer )
    {
        _player = pPlayer != nullptr ? pPlayer->getHandle() : GameObjectHandle{};
        linkLookSource( pPlayer );
    }

    void ShooterViewComponent::setRemoteSource( const GameObject& netPawnObject, uint32 netObjectID )
    {
        _player            = netPawnObject.getHandle();
        _remoteNetObjectID = netObjectID;
        linkLookSource( &getOwner() ); // 남의 카메라는 이 화면에 없다 — 몸 자신의 앞이 보는 곳이다
        setFirstPerson( false );
    }

    void ShooterViewComponent::linkLookSource( GameObject* pObject )
    {
        PoseModifierComponent* pRig = getOwner().getComponent<PoseModifierComponent>();
        if ( pRig != nullptr && _lookSourceObject.empty() == false )
            pRig->linkObject( _lookSourceObject, pObject );
    }

    bool ShooterViewComponent::tryReadPose( const GameObject& source, ShooterAvatarPose& outPose ) const
    {
        if ( _remoteNetObjectID.has_value() )
        {
            const ShooterNetPawnComponent* const pNetPawn = source.getComponent<ShooterNetPawnComponent>();
            return pNetPawn != nullptr && pNetPawn->tryComputeRemotePose( *_remoteNetObjectID, outPose );
        }
        const ShooterPlayerComponent* const pPlayer = source.getComponent<ShooterPlayerComponent>();
        if ( pPlayer == nullptr )
            return false;
        outPose._feet             = pPlayer->getDisplayFeetPosition();
        outPose._velocity         = pPlayer->getMoveVelocity();
        outPose._yaw              = pPlayer->getLookYaw();
        outPose._timeSinceShot    = pPlayer->getTimeSinceShot();
        outPose._hitReactionCount = pPlayer->getHitReactionCount();
        outPose._bAlive           = pPlayer->isAlive() ? SW_TRUE : SW_FALSE;
        outPose._bOnGround        = pPlayer->isOnGround() ? SW_TRUE : SW_FALSE;
        outPose._bTwoHanded       = pPlayer->getWeapon( pPlayer->getWeaponIndex() ).getDef()._bTwoHanded;
        outPose._gunKick          = pPlayer->computeGunKick();
        return true;
    }

    void ShooterViewComponent::setFirstPerson( bool bFirstPerson )
    {
        GameObject&            owner = getOwner();
        PoseModifierComponent* pRig  = owner.getComponent<PoseModifierComponent>();
        if ( pRig == nullptr || _firstPersonHeadSlot.empty() )
        {
            SW_LOG_ERROR_ID( "ShooterAvatar.BodyNeedsPoseModifierComponentFirstPersonHeadSlot", "[Shooter] body '%#' needs a PoseModifierComponent and _firstPersonHeadSlot to hide the head in first person", owner.getName().c_str() );
        }
        else
        {
            // 묶인 리그에 그 슬롯을 쓰는 노드가 없으면 데이터 오류다 — 슬롯 가중치는 아무 노드에도 닿지 않고 머리가 보이거나 두 손 무기를 권총 자세로 든다.
            const RigInstance& instance = pRig->getRigInstance();
            for ( const hashed_string& slot : { _firstPersonHeadSlot, _twoHandHoldSlot, _gunKickSlot } )
            {
                bool bFound = instance.isInitialized() == false;
                for ( uint32 nodeIndex = 0; bFound == false && nodeIndex < instance.getNodeCount(); ++nodeIndex )
                {
                    bFound = instance.getNode( nodeIndex ).getWeightSlot() == slot;
                }
                if ( bFound == false )
                {
                    SW_LOG_ERROR_ID( "ShooterAvatar.RigNoNodeWeight", "[Shooter] rig '%#' has no node with weight_slot '%#' - first person head or two-handed hold does not work", pRig->getRigPath().c_str(),
                                     slot.c_str() );
                }
            }
            // 슬롯 가중치 1 = ScaleBone 이 머리를 0 으로 모은다, 0 = 그대로.
            pRig->setSlotWeight( _firstPersonHeadSlot, bFirstPerson ? 1.0f : 0.0f );
            pRig->setSlotWeight( _firstPersonHandsSlot, bFirstPerson ? 1.0f : 0.0f );
            pRig->setSlotWeight( _thirdPersonHandsSlot, bFirstPerson ? 0.0f : 1.0f );
        }
        CharacterAppearanceComponent* pAppearance = owner.getComponent<CharacterAppearanceComponent>();
        if ( pAppearance != nullptr )
            pAppearance->setPartsVisible( true );
        // 구간 태그의 머리 · 외형의 머리 칸 부품은 주 화면에서만 빠진다(그림자는 남는다). 렌더 상태라 틱 안이면 틱 뒤에 알린다.
        GameObjectManager* pManager = findMutableManager();
        _bFirstPerson               = bFirstPerson ? SW_TRUE : SW_FALSE;
        if ( pManager != nullptr )
        {
            pManager->executeOrDeferPostTickOnComponent( *this,
                                                         []( ShooterViewComponent& avatar, GameObjectManager& /*manager*/ )
            { MeshComponent::setFirstPersonViewOnObject( avatar.getOwner(), avatar._bFirstPerson == SW_TRUE ); } );
        }
    }

    optional<float32> ShooterViewComponent::findArmLengthRatio() const
    {
        const CharacterAppearanceComponent* const pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        const SkeletalMeshComponent* const        pUnit       = getOwner().getComponent<SkeletalMeshComponent>();
        // 조립 전의 포즈에는 체형이 없다 — 되살린 값을 1 로 덮지 않는다.
        const bool bNoBody = pAppearance == nullptr || pUnit == nullptr;
        if ( bNoBody || pAppearance->getAssembleCount() == 0 )
            return nullopt;
        const Pose& pose = pUnit->getLocalPose();
        // 체형이 있는데 아직 포즈에 실리기 전(비율 작업이 돌기 전 프레임)이다.
        if ( pAppearance->bodyShape().getProportion().getEntries().empty() == false && pose.getSegmentScales().empty() )
            return nullopt;
        const Skeleton&     skeleton = pUnit->getSkeleton();
        optional<float32>   smallest;
        const hashed_string arrHand[] = { _leftHandBone, _rightHandBone };
        for ( const hashed_string& handName : arrHand )
        {
            const optional<uint32>  hand  = skeleton.findBoneIndex( handName );
            const optional<float32> ratio = hand.has_value() ? pose.findLimbLengthRatio( skeleton.getParentIndices(), pUnit->getModelSpaceTransforms(), *hand ) : nullopt;
            if ( ratio.has_value() )
                smallest = smallest.has_value() ? MathUtil::min( *smallest, *ratio ) : *ratio;
        }
        return smallest;
    }

    void ShooterViewComponent::setWeaponItem( const hashed_string& itemID )
    {
        CharacterAppearanceComponent* const pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        if ( pAppearance != nullptr )
            pAppearance->setSlotItem( _weaponSlot, itemID );
    }

    const GameObject* ShooterViewComponent::findWeaponObject() const
    {
        const GameObjectManager* const            pManager    = findManager();
        const CharacterAppearanceComponent* const pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        if ( pManager == nullptr || pAppearance == nullptr )
            return nullptr;
        return pManager->resolveGameObject( pAppearance->findSlotPartObject( _weaponSlot ) );
    }

    float32 ShooterViewComponent::getOrCreateLocomotionFootSpeed( const SkeletalAnimatorComponent& animator, LocomotionDirection direction )
    {
        const bool bLocomotion = direction != LocomotionDirection::Idle && direction != LocomotionDirection::Airborne;
        if ( bLocomotion == false )
            return 0.0f;
        const AnimationClip*         pClip = animator.getClipTable().findClip( animator.getCurrentStateName() );
        const SkeletalMeshComponent* pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pClip == nullptr || pUnit == nullptr )
            return 0.0f;
        auto found = _mapClipFootSpeed.find( pClip );
        if ( found == _mapClipFootSpeed.end() )
        {
            // 클립마다 한 번만 측정한다(표본 수만큼 디코드한다). 상태가 처음 바뀌는 프레임에만 든다.
            const float32 footSpeed = LocomotionSpeedUtil::computeFootSpeed( *pClip, pUnit->getSkeleton(), _leftFootBone, _rightFootBone,
                                                                             LocomotionSpeedUtil::kDefaultSampleCount );
            found                   = _mapClipFootSpeed.emplace( pClip, footSpeed ).first;
        }
        if ( found->second < _minLocomotionFootSpeed )
            return 0.0f;
        // 캐시는 본 비율 없는 몸(클립의 뼈 길이)의 발 속도다 — 체형(LegLength)이 다리를 늘이면 같은 클립의 보폭도 그만큼 길다. 지금 포즈의 다리 길이 비를 곱한다(클립을 다시 재지 않는다).
        return found->second * LocomotionSpeedUtil::computeLegLengthRatio( pUnit->getSkeleton(), pUnit->getLocalPose(), pUnit->getModelSpaceTransforms(), _leftFootBone, _rightFootBone );
    }

    void ShooterViewComponent::applyStrideWarping( float32 strideScale, const float2& localVelocity )
    {
        PoseModifierComponent* pModifier = getOwner().getComponent<PoseModifierComponent>();
        // 리그는 메시(외형)가 묶인 뒤에 준비된다 — 그 전 프레임은 넣을 곳이 없다.
        if ( pModifier == nullptr || pModifier->isRigReady() == false )
            return;
        // 프레임마다 부르므로 이름은 한 번만 intern 한다(`hashed_string` 만들기는 전역 표 조회다).
        const ShooterViewComponentInternal::Names& names      = ShooterViewComponentInternal::Names::get();
        const bool                                 bScale     = pModifier->setNodeControl( _strideNode, names._strideScale, strideScale );
        const bool                                 bDirection = pModifier->setNodeControl( _strideNode, names._directionX, localVelocity._y ) && pModifier->setNodeControl( _strideNode, names._directionZ, localVelocity._x );
        const bool                                 bMissing   = bScale == false || bDirection == false;
        _lastStrideScale                                      = strideScale;
        ++_strideAppliedCount;
        if ( bMissing && _bStrideErrorShown == SW_FALSE )
        {
            _bStrideErrorShown = SW_TRUE;
            SW_LOG_ERROR_ID( "ShooterAvatar.PoseModifierRigNo", "[Shooter] pose modifier rig '%#' has no StrideWarping node '%#' - foot sliding beyond the play rate range stays", pModifier->getRigPath(), _strideNode.c_str() );
        }
    }

    optional<float3> ShooterViewComponent::findGunInBody() const
    {
        const SceneComponent* pScene    = findOwnerScene();
        const GameObject*     pGun      = findWeaponObject();
        const SceneComponent* pGunScene = pGun != nullptr ? pGun->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr || pGunScene == nullptr )
            return nullopt;
        return float3::transform( pGunScene->getWorldPosition(), pScene->getWorldMatrix().inverse() );
    }

    void ShooterViewComponent::sampleGunJerk( const optional<float3>& gun, bool bMoving )
    {
        if ( bMoving == false || gun.has_value() == false )
        {
            _gunSampleCount = 0;
            _gunJerkMax     = 0.0f;
            return;
        }
        if ( _gunSampleCount >= 2 )
            _gunJerkMax = MathUtil::max( _gunJerkMax, ( *gun - _gunPrevious * 2.0f + _gunBeforePrevious ).getLength() );
        _gunBeforePrevious = _gunPrevious;
        _gunPrevious       = *gun;
        ++_gunSampleCount;
    }

    void ShooterViewComponent::sampleGunKickTravel( const optional<float3>& gun )
    {
        if ( gun.has_value() == false || _appliedGunKick <= 0.0f )
        {
            _gunKickTravel = 0.0f;
            if ( gun.has_value() )
                _gunRest = *gun;
            return;
        }
        _gunKickTravel = ( *gun - _gunRest ).getLength();
    }

    void ShooterViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameObject*          pSource   = context.getManager().resolveGameObject( _player );
        SkeletalAnimatorComponent* pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        SceneComponent*            pScene    = findOwnerScene();
        // 자기 몸도 남의 몸도 이 틱에서 이번 프레임의 자세를 읽는다 — 남의 몸의 표본은 프레임 처음(망 폴링)에 정해져 틱 안에서 바뀌지 않는다(`ReplicationClient::findBracket`).
        ShooterAvatarPose pose;
        const bool        bPosed = pSource != nullptr && pScene != nullptr && context.getDeltaTime().count() > 0.0f && tryReadPose( *pSource, pose );
        if ( bPosed == false )
            return;
        const GameSeconds      stepTime{ MathUtil::min( context.getDeltaTime().count(), ShooterViewComponentInternal::kMaxStepTime ) }; // 긴 프레임을 자른 게임 시간
        const float32          step = stepTime.count();
        const optional<float3> gun  = findGunInBody();
        sampleGunJerk( gun, _locomotion.getDirection() != LocomotionDirection::Idle );
        sampleGunKickTravel( gun );

        // 몸은 발 자리에 서서 보는 쪽을 본다(KayKit 은 +Z 가 앞).
        // 시점이 한 프레임에 크게 돌아도(마우스 휙 · 표적 바꾸기) 몸은 각속도 상한으로 따라간다.
        // 처음 자세를 읽은 몸은 지금의 맞은 수에서 시작한다 — 남의 몸은 수가 0 이 아닌 채로 보이기 시작해, 그대로 두면 나타나자마자 움찔한다.
        if ( _bYawReady == SW_FALSE )
            _lastHitReaction = pose._hitReactionCount;
        _bodyYaw   = _bYawReady == SW_TRUE ? OrientationUtil::turnTowardAngle( _bodyYaw, pose._yaw, _turnRate * step ) : pose._yaw;
        _bYawReady = SW_TRUE;
        pScene->setZeroOriginPosition( pose._feet._value );
        pScene->setLocalRotation( float3{ 0.0f, _bodyYaw, 0.0f } );
        if ( pAnimator == nullptr )
            return;

        const bool bAlive = pose._bAlive == SW_TRUE;
        if ( pose._hitReactionCount != _lastHitReaction )
        {
            _lastHitReaction = pose._hitReactionCount;
            if ( bAlive )
            {
                _hitTimer.start( _hitPause );
                pAnimator->getParameters().fire( ShooterAnimationParameter::kHit );
            }
        }
        (void)_hitTimer.update( stepTime );
        AnimationParameterSet& parameters = pAnimator->getParameters();
        // 대각선 · 임계값 근처에서 상태가 오가면 클립이 매번 처음부터 다시 돈다 — 히스테리시스로 고르고 바뀐 것은 잠깐 이어져야 받아들인다.
        const LocomotionDirection candidate     = LocomotionMath::classifyFrom( _locomotion.getDirection(), pose._velocity, _bodyYaw,
                                                                                pose._bOnGround == SW_TRUE, _walkThreshold );
        const LocomotionDirection direction     = _locomotion.update( candidate, step );
        const float2              localVelocity = LocomotionMath::computeLocalVelocity( pose._velocity, _bodyYaw );
        parameters.set( ShooterAnimationParameter::kMove, ShooterViewComponentInternal::computeMoveCode( direction, localVelocity._x, _runThreshold ) );
        parameters.set( ShooterAnimationParameter::kDead, bAlive == false );
        // 발 미끄러짐 — 이동 클립의 발 속도에 실제 수평 속도를 맞추고(언리얼 재생 속도 매칭), 범위에 막힌 몫은 보폭 워핑이 맡는다. 쓰러지면 클립 그대로.
        const float3& velocity    = pose._velocity;
        const float32 moveSpeed   = velocity.getHorizontal().getLength();
        const float32 footSpeed   = bAlive ? getOrCreateLocomotionFootSpeed( *pAnimator, direction ) : 0.0f;
        const float32 playRate    = LocomotionSpeedUtil::computePlayRate( moveSpeed, footSpeed, _minPlayRate, _maxPlayRate );
        const float32 strideScale = LocomotionSpeedUtil::computeStrideScale( moveSpeed, footSpeed, playRate );
        pAnimator->setPlayRate( playRate );
        applyStrideWarping( strideScale, localVelocity );

        // 상체 — 겨눈 자세는 늘, 쏘는 동작은 막 쏜 동안. 맞음 · 쓰러짐 동안은 비켜선다.
        const bool    bUpperBodyFree = bAlive && _hitTimer.isActive() == false;
        const float32 aimTarget      = bUpperBodyFree ? 1.0f : 0.0f;
        const float32 shootTarget    = bUpperBodyFree && pose._timeSinceShot < ShooterViewComponentInternal::kShootPoseHold ? 1.0f : 0.0f;
        _aimWeight                   = MathUtil::moveToward( _aimWeight, aimTarget, _layerBlendRate * step );
        _shootWeight                 = MathUtil::moveToward( _shootWeight, shootTarget, _layerBlendRate * 2.0f * step );
        // 레이어(클립 · 상체 마스크)는 그래프 데이터("layers" · "bone_masks")가 갖는다 — 코드는 가중치 파라미터만 쓴다.
        parameters.set( ShooterAnimationParameter::kAimWeight, _aimWeight );
        parameters.set( ShooterAnimationParameter::kShootWeight, _shootWeight );
        // 두 손 무기는 리그가 몸을 돌리고 오른손을 견착 자리에 IK 로 둔다(왼손은 총의 SupportHand). 상체 층(rifle_aim · rifle_shoot)은 손가락 쥠 · 왼손 받침 · 반동을 맡고
        // 권총도 같은 층을 쓴다. 언리얼 ALS · 유니티 Animation Rigging 의 두 손 무기 IK 와 같은 자리다.
        const bool             bTwoHanded = pose._bTwoHanded == SW_TRUE;
        PoseModifierComponent* pRig       = getOwner().getComponent<PoseModifierComponent>();
        // 반동은 총을 쥔 손에 건다 — 총은 그 손의 소켓에 붙어 따라가고, 리그의 뒤 노드가 받치는 손을 총에 다시 붙인다. 1인칭은 시점 총이 밀리고(플레이어가 카메라에 넣는다) 두 손이 그 소켓을 따라간다.
        _appliedGunKick = bUpperBodyFree ? MathUtil::clamp( pose._gunKick, 0.0f, 1.0f ) : 0.0f;
        if ( pRig != nullptr )
        {
            pRig->setSlotWeight( _twoHandHoldSlot, bTwoHanded ? _aimWeight : 0.0f );
            pRig->setSlotWeight( _gunKickSlot, _appliedGunKick );
        }
    }
} // namespace sw
