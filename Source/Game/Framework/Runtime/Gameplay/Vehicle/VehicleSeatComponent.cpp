#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Character/Socket/SocketAttachmentComponent.h"
#include "Engine/World/Character/Socket/SocketSetComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/DismountOnDeathComponent.h"

namespace sw
{
    /**
     * @class VehicleSeatSystem
     * @brief 매니저 하나에 하나씩 붙는 좌석 탑승 반응(탑승자 기울임 · 카메라 킥 · 소리 파라미터)의 프레임 일입니다(`VehicleSeatComponent::applyPendingRide`).
     * @details 탑승자 오브젝트는 다른 워커에서 틱할 수 있어 틱은 자기 칸(가속도 · 기울임 · 걸 값)만 쓰고 깃발을 세우며, 이 시스템이 다음 프레임 `ApplyPrePhysics` 의
     *          틱 뒤 큐 맨 앞에서 등록 순서로 건다(`CharacterWetnessSystem` 과 같은 모양).
     *
     *          - 자리: 좌석은 `PostPhysics` 에서 잰다. 다음 프레임 `ApplyPrePhysics` 맨 앞은 그 프레임 카메라 계산(`ApplyPostPhysics`)보다 앞이라 킥이 그 계산에 들고,
     *            붙인 순서에 기대지 않는다. 기울임은 한 프레임 늦게 든다(다음 프레임 탑승자 틱이 읽는다) — 경합을 없애는 값이다.
     *          - 왜 씬 서브시스템이 아닌가: 씬 서브시스템 표(`SW_SCENE_SUBSYSTEM`)는 Engine 이미지 안에서만 채운다. 첫 좌석의 `onRegister` 가 붙이고 마지막의 `onUnregister` 가 뗀다.
     */
    class VehicleSeatSystem final : public ComponentFrameSystem<VehicleSeatSystem, VehicleSeatComponent, &VehicleSeatComponent::applyPendingRide>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "VehicleSeatSystem";
    };

    namespace
    {
        struct VehicleSeatComponentInternal
        {
            /** @brief 시야각 킥의 모양입니다(오르기 · 버티기 · 내리기). 크기는 좌석 반응 데이터가 정한다. */
            static constexpr Duration kKickAttackSeconds  = Duration::fromSeconds( 0.08 );
            static constexpr Duration kKickHoldSeconds    = Duration::fromSeconds( 0.15 );
            static constexpr Duration kKickReleaseSeconds = Duration::fromSeconds( 0.5 );
            /** @brief 충격 흔들림의 길이 · 진동수 · 감쇠 · 회전 비율입니다. */
            static constexpr Duration kBumpSeconds       = Duration::fromSeconds( 0.35 );
            static constexpr float32  kBumpFrequency     = 35.0f;
            static constexpr Duration kBumpDecaySeconds  = Duration::fromSeconds( 0.12 );
            static constexpr float32  kBumpRotationScale = 0.6f;
            /** @brief 연막에 내는 구멍 사이의 거리와 구멍 반지름(차체 폭의 절반)입니다. */
            static constexpr float32 kWakeSpacing = 1.5f;
            static constexpr float32 kWakeRadius  = 1.5f;

            /** @brief 로컬 단위 축 @p localAxis 를 @p matrix 로 옮긴 월드 단위 축입니다(배율을 걷는다). */
            static float3 makeAxis( const float4x4& matrix, const float3& localAxis ) { return float3::transformVector( localAxis, matrix ).normalizedOr( float3{}, MathUtil::kEpsilon ); }

            /** @brief 하차 위치가 막혔을 때 둘러보는 방향 수입니다. 45° 간격입니다. */
            static constexpr int32 kExitProbeCount = 8;

            /** @brief 탑승 자세 파라미터를 켜거나 끕니다. 애니메이터가 없거나 이름이 비어 있으면 아무것도 하지 않습니다. */
            static void setRiderPose( GameObject& rider, const hashed_string& parameter, bool bSeated )
            {
                if ( parameter.empty() )
                    return;
                SkeletalAnimatorComponent* pAnimator = rider.getComponent<SkeletalAnimatorComponent>();
                if ( pAnimator != nullptr )
                    (void)pAnimator->getParameters().setNumberByName( parameter, bSeated ? 1.0f : 0.0f );
            }

            /** @brief 탑승자의 걷기를 멈추는 구독입니다. 쥔 동안 물리 캡슐이 사라져서 탈것과 부딪치지 않습니다. 컨트롤러가 없으면 빈 구독입니다. */
            [[nodiscard]] static Subscription suspendRider( GameObject& rider )
            {
                CharacterControllerComponent* pController = rider.getComponent<CharacterControllerComponent>();
                return pController != nullptr ? pController->suspend() : Subscription{};
            }

            /** @brief 탑승자 캡슐을 @p feet 에 두어도 겹치지 않는지 봅니다. 컨트롤러가 없으면 비어 있는 것으로 봅니다. */
            static bool isSpotFree( const GameObject& rider, const float3& feet )
            {
                const CharacterControllerComponent* pController = rider.getComponent<CharacterControllerComponent>();
                return pController == nullptr || pController->isSpotFree( feet );
            }

            /** @brief 내릴 위치를 구합니다. 좌석의 하차 위치를 쓰고, 막혀 있으면 탈것 둘레 여덟 방향(같은 거리) 중 처음 빈 곳을 쓰고, 다 막혀 있으면 하차 위치를 그대로 씁니다. */
            static float3 findExitSpot( const GameObject& rider, const VehicleSeatComponent& seat, const SceneComponent& vehicleRoot )
            {
                const float4x4 vehicleWorld = vehicleRoot.getWorldMatrix();
                const float3   preferred    = float3::transform( seat.getExitOffset(), vehicleWorld );
                if ( isSpotFree( rider, preferred ) )
                    return preferred;
                const float3  offset   = seat.getExitOffset();
                const float32 distance = offset.getHorizontal().getLength();
                const float32 baseYaw  = OrientationUtil::computeYaw( offset );
                for ( int32 probeIndex = 1; probeIndex < kExitProbeCount; ++probeIndex )
                {
                    const float32 yaw   = baseYaw + MathUtil::kTwoPi * static_cast<float32>( probeIndex ) / static_cast<float32>( kExitProbeCount );
                    const float3  probe = OrientationUtil::computeForward( yaw ) * distance + float3{ 0.0f, offset._y, 0.0f };
                    const float3  spot  = float3::transform( probe, vehicleWorld );
                    if ( isSpotFree( rider, spot ) )
                        return spot;
                }
                return preferred;
            }
        };
    } // namespace

    float2 RideFeelSettings::computeLean( const float3& localAcceleration ) const
    {
        // 가속도를 거슬러 기운다: 앞 가속(+z)이면 뒤로(숙임 −), 오른쪽 가속(+x)이면 왼쪽(+).
        const float32 forward = MathUtil::clamp( -_leanPerAcceleration * localAcceleration._z, -_maxLean.radians(), _maxLean.radians() );
        const float32 side    = MathUtil::clamp( _leanPerAcceleration * localAcceleration._x, -_maxLean.radians(), _maxLean.radians() );
        return float2{ forward, side };
    }

    VehicleSeatComponent::VehicleSeatComponent( GameObject& owner )
        : Component{ owner }
        , _pendingFieldOfViewKick{ 0.0f }
        , _occupantController{}
        , _previousVehicleController{}
        , _unloadSubscription{}
        , _riderUnloadSubscription{}
        , _riderSuspension{}
        , _seatInVehicle{ float4x4::Identity }
        , _lastSeatPosition{}
        , _lastSeatVelocity{}
        , _lastWakePosition{}
        , _rideAcceleration{}
        , _riderLean{}
        , _pendingBumpShake{ 0.0f }
        , _pendingFeedbackSpeed{ 0.0f }
        , _pendingFeedbackSlip{ 0.0f }
        , _teleport{}
        , _rideSampleCount{ 0 }
        , _bFieldOfViewKickArmed{ 1 }
        , _bBumpArmed{ 1 }
        , _bRidePending{ 0 }
        , _bRestorePending{ 0 }
        , _bDriverSeat{ SW_TRUE }
        , _bPoseSeat{ SW_FALSE }
        , _reservedRideFlags{ 0 }
    {
    }

    void VehicleSeatComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<VehicleSeatSystem>();
        _indexSource = getOwner().getHandle();
        manager.acquireFrameSystem<OccupantIndex>();
        _unloadSubscription = GameObjectEvents::listen<&VehicleSeatComponent::handleUnloading>( *this, &GameObjectEvents::_unloading );
    }

    void VehicleSeatComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bRestorePending = _occupant.isValid() ? SW_TRUE : SW_FALSE;
        // 복원 · 핫 리로드가 든 탑승자는 앉는 사건 없이 오므로 색인에 심는다(다시 앉히기 전에도 `findSeatOf` 가 찾는다).
        syncOccupantIndex( findMutableManager() );
        if ( _exitButton.empty() == false )
            (void)registerSubTick( TickGroup::PrePhysics, kExitSubTickID ); // 핸들은 쓰지 않는다 — id 로 다룬다
    }

    void VehicleSeatComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        // 시작 뒤 복원(`dispatchPendingBeginPlay`)과 틱 중 제자리 복원은 `onBeginPlay` 의 판정 뒤에 탑승자 칸을 덮으므로 여기서 다시 앉힐 것으로 적는다.
        if ( bRestored && _occupant.isValid() )
            _bRestorePending = SW_TRUE;
        syncOccupantIndex( findMutableManager() ); // 등록 전이면 매니저가 없어 건너뛴다 — 시작이 심는다
    }

    void VehicleSeatComponent::onUnregister( GameObjectManager& manager )
    {
        // 탈것이 사라지므로 앉은 쪽은 지금 위치에서 내린다. 조종 시스템이 없으면 씬을 비우는 중이다. 시스템이 먼저 사라지기 때문이다. 이때는 탑승자도 사라지므로 핸들만 버린다.
        const bool     bClearing = ControlSystem::find( manager ) == nullptr;
        GameObject*    pOccupant = _occupant.isValid() && bClearing == false ? manager.resolveGameObject( _occupant ) : nullptr;
        PawnComponent* pRider    = pOccupant != nullptr ? pOccupant->getComponent<PawnComponent>() : nullptr;
        if ( pRider != nullptr )
            (void)releaseRider( *pRider, true ); // 레지스트리에서는 이미 내렸다(`Component::dispatchUnregister`) — 좌석을 찾지 않는다
        _riderSuspension.reset();
        _riderUnloadSubscription.reset();
        setOccupant( &manager, GameObjectHandle{} );
        _occupantController        = TComponentHandle<ControllerComponent>{};
        _previousVehicleController = TComponentHandle<ControllerComponent>{};
        manager.releaseFrameSystem<OccupantIndex>();
        manager.releaseFrameSystem<VehicleSeatSystem>();
        Component::onUnregister( manager );
    }

    void VehicleSeatComponent::onTick( TickContext& context )
    {
        using Internal = VehicleSeatComponentInternal;
        Component::onTick( context );
        if ( _bRestorePending == SW_TRUE )
        {
            context.deferPostTickOnComponent( *this, []( VehicleSeatComponent& seat )
            { seat.restoreRider(); } );
            return;
        }
        if ( isFree() == false && isVehicleDestroyed() )
        {
            context.deferPostTickOnComponent( *this, []( VehicleSeatComponent& seat )
            { seat.ejectRider(); } );
            return;
        }
        const SceneComponent* pRoot    = findOwnerScene();
        const bool            bNoRider = isFree() || pRoot == nullptr;
        if ( bNoRider || context.getDeltaTime().count() <= 0.0f )
        {
            _rideSampleCount  = 0;
            _rideAcceleration = float3{};
            _riderLean        = float2{};
            _bRidePending     = 0;
            return;
        }

        // 순간이동(리스폰 · 문)은 움직인 것이 아니다 — 새 자리에서 다시 잰다.
        if ( _teleport.consume( *pRoot ).has_value() )
            _rideSampleCount = 0;
        // 좌석 월드 위치의 2 차 차분 — 탈것이 바디로 움직이든(바퀴 차 · 배) 직접 옮기든(바디 없는 탈것 · 말) 같은 값이다.
        const float4x4 world    = pRoot->getWorldMatrix();
        const float3   position = float3::transform( _seatInVehicle.getTranslation(), world );
        const float3   velocity = _rideSampleCount >= 1 ? ( position - _lastSeatPosition ) * ( 1.0f / context.getDeltaTime().count() ) : float3{};
        float3         rawLocal{};
        if ( _rideSampleCount >= 2 )
        {
            const float3 acceleration = ( velocity - _lastSeatVelocity ) * ( 1.0f / context.getDeltaTime().count() );
            rawLocal                  = float3{ acceleration.dot( Internal::makeAxis( world, float3{ 1.0f, 0.0f, 0.0f } ) ), acceleration.dot( Internal::makeAxis( world, float3{ 0.0f, 1.0f, 0.0f } ) ),
                                                acceleration.dot( Internal::makeAxis( world, float3{ 0.0f, 0.0f, 1.0f } ) ) };
            const float32 blend       = _rideFeel._smoothingTime > Duration::zero() ? context.getDeltaTime().count() / ( _rideFeel._smoothingTime.toSecondsFloat32() + context.getDeltaTime().count() ) : 1.0f;
            _rideAcceleration         = _rideAcceleration + ( rawLocal - _rideAcceleration ) * blend;
        }
        // 달리는 탈것은 지나간 자리의 연막을 밀어낸다. 프레임마다 내면 구멍 상한을 다 쓰므로 일정 거리마다 낸다.
        if ( _rideSampleCount == 0 )
            _lastWakePosition = position;
        const GameObjectManager* pManager  = findManager();
        const bool               bMovedFar = float3::getDistanceSquared( position, _lastWakePosition ) >= Internal::kWakeSpacing * Internal::kWakeSpacing;
        const bool               bDriving  = _bDriverSeat && pManager != nullptr;
        if ( bDriving && bMovedFar )
        {
            SmokeHoleQueueSubsystem::addHole( *pManager, SmokeHole::makeWake( _lastWakePosition, position, Internal::kWakeRadius ) );
            _lastWakePosition = position;
        }
        _lastSeatPosition = position;
        _lastSeatVelocity = velocity;
        _rideSampleCount  = MathUtil::min( _rideSampleCount + 1, 2 );

        _riderLean = _rideFeel.computeLean( _rideAcceleration );

        // 카메라는 문턱을 넘는 순간 한 번씩(다시 내려가야 다음) — 매끄럽게 한 앞 가속(부스트 · 급가속)과 날것의 수직 가속(착지 · 턱).
        const bool bKick = _rideFeel._fieldOfViewKickAcceleration > 0.0f && _rideAcceleration._z >= _rideFeel._fieldOfViewKickAcceleration;
        if ( bKick && _bFieldOfViewKickArmed )
            _pendingFieldOfViewKick = _rideFeel._fieldOfViewKickAmount;
        _bFieldOfViewKickArmed = bKick ? 0 : 1;
        const float32 vertical = MathUtil::abs( rawLocal._y );
        const bool    bBump    = _rideFeel._bumpAcceleration > 0.0f && vertical >= _rideFeel._bumpAcceleration;
        if ( bBump && _bBumpArmed )
            _pendingBumpShake = ( vertical - _rideFeel._bumpAcceleration ) * _rideFeel._bumpShakePerAcceleration;
        _bBumpArmed = bBump ? 0 : 1;

        _pendingFeedbackSpeed = MathUtil::sqrt( velocity.dot( velocity ) );
        _pendingFeedbackSlip  = MathUtil::abs( _rideAcceleration._x );
        // 탑승자 기울임 · 카메라 · 소리는 남의 오브젝트 · 게임 스레드 일이다 — 틱은 깃발만 세우고 `VehicleSeatSystem` 이 다음 `ApplyPrePhysics` 맨 앞에서 건다.
        _bRidePending = 1;
    }

    void VehicleSeatComponent::onSubTick( uint32 subTickID, TickContext& context )
    {
        Component::onSubTick( subTickID, context );
        const bool bDriven = subTickID == kExitSubTickID && _bDriverSeat && isFree() == false;
        if ( bDriven == false )
            return;
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasNamedButtonTriggered( _exitButton ) == false )
            return;
        context.deferPostTickOnComponent( *this, []( VehicleSeatComponent& seat )
        { seat.exitDriver(); } );
    }

    void VehicleSeatComponent::onWorldOriginShifted( const float3& delta )
    {
        _lastSeatPosition += delta;
        _lastWakePosition += delta;
    }

    void VehicleSeatComponent::applyPendingRide( GameObjectManager& manager )
    {
        if ( _bRidePending == 0 )
            return;
        _bRidePending = 0;
        applyRiderLean( manager );
        applyRiderLimbContacts( manager );
        applyRideFeedback();
        refreshCameraView( manager ); // 타는 사이에 따라가는 카메라가 바뀔 수 있어 앉은 동안 프레임마다 맞춘다
    }

    void VehicleSeatComponent::refreshCameraView( const GameObjectManager& manager )
    {
        if ( _cameraView.empty() )
            return;
        const GameObjectHandle vehicle = getOwner().getHandle();
        for ( CameraDirectorComponent* const pDirector : manager.getComponentRegistry().getAll<CameraDirectorComponent>() )
        {
            const bool bFollowed = isFree() == false && ( pDirector->isFollowing( _occupant ) || pDirector->isFollowing( vehicle ) );
            if ( bFollowed && pDirector->isViewDirector( manager ) )
                pDirector->holdContext( getHandle(), hashed_string{}, _cameraView );
            else
                pDirector->releaseContext( getHandle() );
        }
    }

    void VehicleSeatComponent::setLimbPoints( const float3& handPoint, float32 handSpread, const float3& footPoint, float32 footSpread )
    {
        _handGripPoint  = handPoint;
        _handGripSpread = handSpread;
        _footRestPoint  = footPoint;
        _footRestSpread = footSpread;
    }

    TraversalContacts VehicleSeatComponent::computeLimbContacts( const float4x4& vehicleWorld ) const
    {
        const float3      right = VehicleSeatComponentInternal::makeAxis( vehicleWorld, float3{ 1.0f, 0.0f, 0.0f } );
        const float3      hands = float3::transform( _handGripPoint, vehicleWorld );
        const float3      feet  = float3::transform( _footRestPoint, vehicleWorld );
        TraversalContacts contacts;
        contacts._leftHand  = hands - right * _handGripSpread;
        contacts._rightHand = hands + right * _handGripSpread;
        contacts._bHands    = _handGripSpread > 0.0f;
        contacts._leftFoot  = feet - right * _footRestSpread;
        contacts._rightFoot = feet + right * _footRestSpread;
        contacts._bFeet     = _footRestSpread > 0.0f;
        return contacts;
    }

    void VehicleSeatComponent::applyRiderLimbContacts( GameObjectManager& manager )
    {
        GameObject*           pRider = manager.resolveGameObject( _occupant );
        const SceneComponent* pRoot  = findOwnerScene();
        if ( pRider == nullptr || pRoot == nullptr )
            return;
        PoseModifierComponent* pModifier = pRider->getComponent<PoseModifierComponent>();
        if ( pModifier != nullptr )
            computeLimbContacts( pRoot->getWorldMatrix() ).applyTo( *pModifier );
    }

    void VehicleSeatComponent::applyRiderLean( GameObjectManager& manager )
    {
        GameObject* pRider = manager.resolveGameObject( _occupant );
        if ( pRider == nullptr )
            return;
        // 뼈를 따르는 좌석(말 안장)은 지금 포즈의 자리로 간다. 가속감은 탈 때의 자리(`_seatInVehicle`)로 재서 걸음새의 오르내림이 기울임 · 충격에 섞이지 않는다
        float4x4 seatInVehicle = _seatInVehicle;
        if ( _bPoseSeat == SW_TRUE )
            (void)tryComputePoseSeat( seatInVehicle ); // 못 풀면 탈 때의 자리다
        // 기울임은 좌석 소켓 변환에 얹는 회전이다(행벡터 — 먼저 탑승자를 기울이고 소켓으로 옮긴다). 피치 +는 머리가 앞(+Z)으로, 롤 +는 머리가 왼쪽(−X)으로 간다.
        SocketAttachmentComponent* pBinding = pRider->getComponent<SocketAttachmentComponent>();
        if ( pBinding != nullptr && pBinding->getState() == SocketBindingState::Attached )
            pBinding->updateSocketTransform( float4x4::makeRotationZ( _riderLean._y ) * float4x4::makeRotationX( _riderLean._x ) * seatInVehicle );
        SkeletalAnimatorComponent* pAnimator = pRider->getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator == nullptr || _rideFeel._maxLean <= Radians{} )
            return;
        if ( _rideFeel._leanForwardParameter.empty() == false )
            (void)pAnimator->getParameters().setNumberByName( _rideFeel._leanForwardParameter, _riderLean._x / _rideFeel._maxLean.radians() );
        if ( _rideFeel._leanSideParameter.empty() == false )
            (void)pAnimator->getParameters().setNumberByName( _rideFeel._leanSideParameter, -_riderLean._y / _rideFeel._maxLean.radians() );
    }

    bool VehicleSeatComponent::tryComputePoseSeat( float4x4& outSeatInVehicle ) const
    {
        const SceneComponent* const pRoot = findOwnerScene();
        float4x4                    socketWorld;
        if ( pRoot == nullptr || SocketSetComponent::tryGetSocketWorldTransform( getOwner(), _socketName, socketWorld ) == false )
            return false;
        const RigidTransform seatPose = RigidTransform::fromMatrix( socketWorld * pRoot->getWorldMatrix().inverse() ); // 뼈의 배율(임포트한 스켈레톤의 루트 100 배)을 탑승자에게 물려주지 않는다
        outSeatInVehicle              = float4x4::makeFromQuaternion( seatPose._rotation ) * float4x4::makeTranslation( seatPose._position );
        return true;
    }

    void VehicleSeatComponent::applyRideFeedback()
    {
        using Internal                    = VehicleSeatComponentInternal;
        GameObject&              owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        if ( _rideFeel._speedSoundParameter.empty() == false )
            GameSound::setObjectParameter( owner, _rideFeel._speedSoundParameter, _pendingFeedbackSpeed );
        if ( _rideFeel._slipSoundParameter.empty() == false )
            GameSound::setObjectParameter( owner, _rideFeel._slipSoundParameter, _pendingFeedbackSlip );
        if ( _pendingFieldOfViewKick == 0.0f && _pendingBumpShake <= 0.0f )
            return;

        // 탑승자나 탈것을 따라가는 카메라 디렉터에 건다(디렉터 목록 — 씬을 훑지 않는다).
        const GameObjectHandle vehicle = owner.getHandle();
        for ( CameraDirectorComponent* pDirector : pManager->getComponentRegistry().getAll<CameraDirectorComponent>() )
        {
            const GameObjectHandle& target = pDirector->getTarget();
            if ( target != vehicle && target != _occupant )
                continue;
            if ( _pendingFieldOfViewKick != 0.0f )
            {
                CameraFieldOfViewKickDef kick;
                kick._amount   = _pendingFieldOfViewKick;
                kick._attack   = Internal::kKickAttackSeconds;
                kick._holdTime = Internal::kKickHoldSeconds;
                kick._release  = Internal::kKickReleaseSeconds;
                pDirector->addFieldOfViewKick( kick );
            }
            if ( _pendingBumpShake > 0.0f )
            {
                CameraImpulseDef impulse;
                impulse._amplitude     = _pendingBumpShake;
                impulse._duration      = Internal::kBumpSeconds;
                impulse._frequency     = Internal::kBumpFrequency;
                impulse._decay         = Internal::kBumpDecaySeconds;
                impulse._rotationScale = Internal::kBumpRotationScale;
                pDirector->addImpulse( impulse, _lastSeatPosition );
            }
        }
        _pendingFieldOfViewKick = 0.0f;
        _pendingBumpShake       = 0.0f;
    }

    MountResult VehicleSeatComponent::mount( PawnComponent& riderPawn, VehicleSeatComponent& seat )
    {
        using Internal                   = VehicleSeatComponentInternal;
        GameObject&        owner         = riderPawn.getOwner();
        GameObject&        ownerObject   = seat.getOwner();
        GameObjectManager* pManager      = riderPawn.findMutableManager();
        SceneComponent*    pRiderRoot    = riderPawn.findOwnerScene();
        SceneComponent*    pVehicleRoot  = seat.findOwnerScene();
        const bool         bHasAllPieces = pManager != nullptr && pRiderRoot != nullptr && pVehicleRoot != nullptr && &ownerObject != &owner;
        if ( bHasAllPieces == false )
            return MountResult::NoSocket;
        if ( seat.isFree() == false || findSeatOf( riderPawn ) != nullptr )
            return MountResult::SeatTaken;
        if ( seat.allowsRider( owner.getHandle() ) == false )
            return MountResult::NotAllowed;
        if ( seat.isVehicleDestroyed() )
            return MountResult::Destroyed;
        const float3 riderPosition   = pRiderRoot->getWorldPosition();
        const float3 vehiclePosition = pVehicleRoot->getWorldPosition();
        if ( float3::getHorizontalDistance( riderPosition, vehiclePosition ) > seat.getEnterDistance() )
            return MountResult::TooFar;

        // 운전석은 빙의를 넘긴다. 넘길 조종자와 받을 폰이 있어야 한다.
        const bool           bDriverSeat  = seat.isDriverSeat();
        PawnComponent*       pVehiclePawn = bDriverSeat ? ownerObject.getComponent<PawnComponent>() : nullptr;
        ControllerComponent* pController  = pManager->resolveComponent( riderPawn.getController() );
        if ( bDriverSeat && pVehiclePawn == nullptr )
            return MountResult::NoVehiclePawn;
        if ( bDriverSeat && pController == nullptr )
            return MountResult::NotPossessed;

        // 소켓 변환은 탈것 외형의 소켓을 쓴다. 이름이 비어 있으면 좌석 오프셋(탈것 루트 기준)을 쓴다.
        float4x4 socketInVehicle = float4x4::makeTranslation( seat.getSeatOffset() );
        bool     bPoseSeat       = false;
        if ( seat.getSocketName().empty() == false )
        {
            const CharacterAppearanceComponent* pAppearance = ownerObject.getComponent<CharacterAppearanceComponent>();
            const SkeletalMeshComponent*        pUnit       = ownerObject.getComponent<SkeletalMeshComponent>();
            if ( pAppearance != nullptr )
            {
                if ( pAppearance->tryGetBindSocketTransform( seat.getSocketName(), socketInVehicle ) == false )
                    return MountResult::NoSocket;
            }
            else if ( pUnit == nullptr )
            {
                return MountResult::NoSocket; // 소켓을 가질 외형도 스킨 메시도 없다
            }
            else if ( pUnit->hasDataSkeleton() )
            {
                // 외형이 없는 탈것(스킨 메시 하나인 말)은 소켓 표 · 뼈에서 지금 포즈의 자리를 받고, 탄 동안 그 자리를 따라간다. 스켈레톤이 있는데 소켓이 없으면 데이터가 틀린 것이다.
                bPoseSeat = true;
                if ( seat.tryComputePoseSeat( socketInVehicle ) == false )
                {
                    SW_LOG_ERROR_ID( "VehicleSeat.SocketMissing", "'%#': 좌석 소켓 '%#' 가 탈것의 소켓 표와 스켈레톤에 없다", ownerObject.getName().c_str(), seat.getSocketName().c_str() );
                    return MountResult::NoSocket;
                }
            }
            // 데이터 스켈레톤을 받지 않은 월드(전용 서버)는 포즈가 없어 좌석 오프셋에 앉는다
        }
        SocketAttachmentComponent* pBinding = owner.getComponent<SocketAttachmentComponent>();
        if ( pBinding == nullptr )
            pBinding = owner.addComponent<SocketAttachmentComponent>();
        Subscription suspension = Internal::suspendRider( owner );
        if ( pBinding == nullptr || pBinding->attachToSocket( &ownerObject, seat.getSocketName(), socketInVehicle ) == false )
            return MountResult::NoSocket;
        seat._riderSuspension             = std::move( suspension );
        VehicleSeatComponent* const pSeat = &seat;
        seat._riderUnloadSubscription     = owner.getOrCreateEvents()._unloading.add( [pSeat]( const GameObjectUnloadInfo& info )
        { pSeat->handleUnloading( info ); } );
        Internal::setRiderPose( owner, seat.getRiderPoseParameter(), true );
        // 탑승자가 쓰러지면 강제로 하차시킨다. 규칙이므로 타는 순간 붙인다.
        if ( owner.getComponent<DismountOnDeathComponent>() == nullptr )
            (void)owner.addComponent<DismountOnDeathComponent>();

        owner.setKeptWhenParentDestroyed( true ); // 소켓으로 붙어도 탈것의 일부가 아니다 — 탈것이 사라지면 내린다
        seat.setOccupant( pManager, owner.getHandle() );
        seat._seatInVehicle   = socketInVehicle; // 탑승 가속감의 기울임이 이 위에 얹힌다
        seat._bPoseSeat       = bPoseSeat ? SW_TRUE : SW_FALSE;
        seat._rideSampleCount = 0;
        if ( bDriverSeat )
        {
            seat._occupantController        = TComponentHandle<ControllerComponent>{ pController };
            seat._previousVehicleController = pVehiclePawn->getController();
            riderPawn.setRidingController( seat._occupantController ); // 빙의는 탈것으로 가도 탑승자의 플레이어(가방 · 일지)는 그대로다
            pController->possess( *pVehiclePawn );
        }
        return MountResult::Mounted;
    }

    bool VehicleSeatComponent::dismount( PawnComponent& riderPawn, bool bForced )
    {
        VehicleSeatComponent* pSeat = findSeatOf( riderPawn );
        return pSeat != nullptr && pSeat->releaseRider( riderPawn, bForced );
    }

    bool VehicleSeatComponent::isVehicleDestroyed() const
    {
        const ExplosiveBarrelComponent* const pBarrel = getOwner().getComponent<ExplosiveBarrelComponent>();
        return pBarrel != nullptr && pBarrel->hasExploded();
    }

    void VehicleSeatComponent::ejectRider()
    {
        PawnComponent* const pPawn = findOccupantPawn();
        if ( pPawn != nullptr )
            (void)releaseRider( *pPawn, true );
    }

    void VehicleSeatComponent::exitDriver()
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager ) == false )
            return; // 접속한 클라이언트에서는 서버의 탈것이 내린다
        PawnComponent* const pPawn = findOccupantPawn();
        if ( pPawn != nullptr )
            (void)releaseRider( *pPawn, false );
    }

    PawnComponent* VehicleSeatComponent::findOccupantPawn() const
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pRider   = pManager != nullptr && _occupant.isValid() ? pManager->resolveGameObject( _occupant ) : nullptr;
        return pRider != nullptr ? pRider->getComponent<PawnComponent>() : nullptr;
    }

    bool VehicleSeatComponent::releaseRider( PawnComponent& riderPawn, bool bForced )
    {
        using Internal                        = VehicleSeatComponentInternal;
        GameObject&        owner              = riderPawn.getOwner();
        GameObjectManager* pManager           = riderPawn.findMutableManager();
        const bool         bMissingMountParts = pManager == nullptr;
        if ( bMissingMountParts )
            return false;
        GameObject&     ownerObject  = getOwner();
        SceneComponent* pVehicleRoot = findOwnerScene();
        SceneComponent* pRiderRoot   = owner.getPrimarySceneComponent();

        // 소켓에서 분리한다. 지금 월드 위치를 유지한다. 강제(쓰러짐)이고 물리 바디(래그돌)가 있으면 물리로 떨어지고 걷기를 켜지 않는다.
        // 강제가 아니면 하차 위치로 옮긴다.
        SocketAttachmentComponent* pBinding           = owner.getComponent<SocketAttachmentComponent>();
        const bool                 bReleasedToPhysics = bForced && pBinding != nullptr && pBinding->release( SocketReleaseMode::Physics );
        if ( pBinding != nullptr && bReleasedToPhysics == false )
            (void)pBinding->release( SocketReleaseMode::Animated );
        const bool bPlaceRiderAtExit = bForced == false && pVehicleRoot != nullptr && pRiderRoot != nullptr;
        if ( bPlaceRiderAtExit )
        {
            const float3 exitSpot = Internal::findExitSpot( owner, *this, *pVehicleRoot );
            pRiderRoot->teleportTo( exitSpot );
            float3 rotation = pRiderRoot->getLocalRotation();
            rotation._x     = 0.0f;
            rotation._z     = 0.0f;
            pRiderRoot->setLocalRotation( rotation );
        }
        Internal::setRiderPose( owner, getRiderPoseParameter(), false );
        // 물리로 떨어진 몸은 걷지 않는다 — 부활(체력 다시 채움)까지 탑승자 쪽이 멈춤을 쥔다. 좌석이 쥐고 있으면 다음 탑승자가 앉을 때 풀린다.
        DismountOnDeathComponent* const pDown = bReleasedToPhysics ? owner.getComponent<DismountOnDeathComponent>() : nullptr;
        if ( pDown != nullptr )
            pDown->holdFall( std::move( _riderSuspension ) );

        // 운전석이면 탔을 때의 조종자가 탑승자를 다시 쥔다. 탈것 폰은 놓여서 의도가 0 이 되므로 멈춰 선다. 탈 때 탈것을 쥐고 있던 조종자(말 AI)는 탈것을 다시 쥔다.
        ControllerComponent* pController                = _occupantController.isValid() ? pManager->resolveComponent( _occupantController ) : nullptr;
        ControllerComponent* pPreviousVehicleController = _previousVehicleController.isValid() ? pManager->resolveComponent( _previousVehicleController ) : nullptr;
        owner.setKeptWhenParentDestroyed( false );
        riderPawn.setRidingController( TComponentHandle<ControllerComponent>{} );
        clearOccupancy( pManager );
        if ( pController != nullptr )
            pController->possess( riderPawn );
        PawnComponent* pVehiclePawn            = ownerObject.getComponent<PawnComponent>();
        const bool     bReturnControlToVehicle = pPreviousVehicleController != nullptr && pVehiclePawn != nullptr && pVehiclePawn->isPossessed() == false;
        if ( bReturnControlToVehicle )
            pPreviousVehicleController->possess( *pVehiclePawn );
        return true;
    }

    void VehicleSeatComponent::restoreRider()
    {
        using Internal                = VehicleSeatComponentInternal;
        _bRestorePending              = SW_FALSE;
        GameObjectManager* pManager   = findMutableManager();
        GameObject*        pRider     = pManager != nullptr ? pManager->resolveGameObject( _occupant ) : nullptr;
        PawnComponent*     pRiderPawn = pRider != nullptr ? pRider->getComponent<PawnComponent>() : nullptr;
        setOccupant( pManager, GameObjectHandle{} );
        if ( pRiderPawn == nullptr )
            return; // 탑승자는 이 씬에 되살아나지 않았다(다른 씬으로 옮겼다) — 빈 좌석이다
        const MountResult result = mount( *pRiderPawn, *this );
        if ( result == MountResult::Mounted )
            return;
        SW_LOG_ERROR_ID( "VehicleSeat.RiderNotRestored", "'%#' could not be seated on '%#' again (result %#) - it stands next to the vehicle", pRider->getName().c_str(), getOwner().getName().c_str(),
                         static_cast<int32>( result ) );
        SceneComponent* pRiderRoot   = pRider->getPrimarySceneComponent();
        SceneComponent* pVehicleRoot = getOwner().getPrimarySceneComponent();
        if ( pRiderRoot != nullptr && pVehicleRoot != nullptr )
        {
            if ( pRiderRoot->getParent() == pVehicleRoot )
                pRiderRoot->detachFromComponent( AttachRule::KeepWorld );
            pRiderRoot->teleportTo( Internal::findExitSpot( *pRider, *this, *pVehicleRoot ) );
        }
        Internal::setRiderPose( *pRider, getRiderPoseParameter(), false );
    }

    void VehicleSeatComponent::handleUnloading( const GameObjectUnloadInfo& info )
    {
        GameObjectManager* const pManager   = findMutableManager();
        GameObject* const        pRider     = pManager != nullptr && _occupant.isValid() ? pManager->resolveGameObject( _occupant ) : nullptr;
        PawnComponent* const     pRiderPawn = pRider != nullptr ? pRider->getComponent<PawnComponent>() : nullptr;
        // 한쪽만 내려가면 지금 내린다 — 떠 둔 상태에 내린 것이 실려 다시 오른 좌석이 되잡지 않는다.
        if ( pRiderPawn == nullptr || info.isPairSplit( pRider->getObjectID(), getOwner().getObjectID() ) == false )
            return;
        if ( _bRestorePending == SW_FALSE )
        {
            (void)releaseRider( *pRiderPawn, false );
            return;
        }
        setOccupant( pManager, GameObjectHandle{} ); // 되살아났지만 아직 앉지 않았다 — 내려놓을 것 없이 기록만 지운다
        _bRestorePending = SW_FALSE;
    }

    void VehicleSeatComponent::setOccupant( GameObjectManager* pManager, GameObjectHandle rider )
    {
        _occupant = rider;
        syncOccupantIndex( pManager );
        if ( pManager != nullptr )
            refreshCameraView( *pManager );
    }

    void VehicleSeatComponent::syncOccupantIndex( GameObjectManager* pManager )
    {
        OccupantIndex* pIndex = pManager != nullptr ? OccupantIndex::find( *pManager ) : nullptr;
        if ( pIndex == nullptr )
            return;
        if ( _indexedOccupant.isValid() )
            pIndex->remove( OccupantRelation::Seat, _indexedOccupant, _indexSource );
        _indexedOccupant = _occupant;
        if ( _indexedOccupant.isValid() )
            pIndex->add( OccupantRelation::Seat, _indexedOccupant, _indexSource );
    }

    void VehicleSeatComponent::clearOccupancy( GameObjectManager* pManager )
    {
        _riderSuspension.reset();
        _riderUnloadSubscription.reset();
        setOccupant( pManager, GameObjectHandle{} );
        _occupantController        = TComponentHandle<ControllerComponent>{};
        _previousVehicleController = TComponentHandle<ControllerComponent>{};
    }

    void VehicleSeatComponent::releaseGoneOccupant( GameObjectManager& manager, const GameObjectHandle& rider )
    {
        VehicleSeatComponent* const pSeat = findSeatOf( manager, rider );
        if ( pSeat == nullptr )
            return;
        ControllerComponent* pController         = pSeat->_occupantController.isValid() ? manager.resolveComponent( pSeat->_occupantController ) : nullptr;
        ControllerComponent* pPreviousController = pSeat->_previousVehicleController.isValid() ? manager.resolveComponent( pSeat->_previousVehicleController ) : nullptr;
        pSeat->clearOccupancy( &manager );
        // 사라진 탑승자의 조종자가 탈것을 쥔 채 남지 않는다. 내릴 때처럼 탈 때 쥐고 있던 조종자가 되찾는다.
        PawnComponent* pVehiclePawn   = pSeat->getOwner().getComponent<PawnComponent>();
        const bool     bHasController = pController != nullptr && pVehiclePawn != nullptr;
        if ( bHasController && pController->findPawn() == pVehiclePawn )
            pController->unpossess();
        const bool bHasPrevious = pPreviousController != nullptr && pVehiclePawn != nullptr;
        if ( bHasPrevious && pVehiclePawn->isPossessed() == false )
            pPreviousController->possess( *pVehiclePawn );
    }

    VehicleSeatComponent* VehicleSeatComponent::findSeatOf( const PawnComponent& riderPawn )
    {
        const GameObjectManager* pManager = riderPawn.findManager();
        return pManager != nullptr ? findSeatOf( *pManager, riderPawn.getOwner().getHandle() ) : nullptr;
    }

    VehicleSeatComponent* VehicleSeatComponent::findSeatOf( const GameObjectManager& manager, const GameObjectHandle& rider )
    {
        // 탑승자 쪽 역색인에서 탈것만 받는다 — 좌석 수만큼 칸을 견주지 않는다.
        const OccupantIndex*            pIndex       = OccupantIndex::find( manager );
        const vector<GameObjectHandle>* pListVehicle = pIndex != nullptr ? pIndex->findSources( OccupantRelation::Seat, rider ) : nullptr;
        if ( pListVehicle == nullptr )
            return nullptr;
        VehicleSeatComponent* pFound = nullptr;
        for ( const GameObjectHandle& vehicle : *pListVehicle )
        {
            const GameObject* pVehicle = manager.resolveGameObject( vehicle );
            if ( pVehicle == nullptr )
                continue;
            pVehicle->forEachComponentOfType<VehicleSeatComponent>(
                [&pFound, &rider]( VehicleSeatComponent* pSeat )
            {
                if ( pFound == nullptr && pSeat->getOccupant() == rider )
                    pFound = pSeat;
            } );
            if ( pFound != nullptr )
                return pFound;
        }
        return nullptr;
    }

    VehicleSeatComponent* VehicleSeatComponent::findDriverSeat( const GameObject* pVehicle )
    {
        VehicleSeatComponent* pFound = nullptr;
        if ( pVehicle == nullptr )
            return nullptr;
        pVehicle->forEachComponentOfType<VehicleSeatComponent>(
            [&pFound]( VehicleSeatComponent* pSeat )
        {
            if ( pFound == nullptr && pSeat->isDriverSeat() )
                pFound = pSeat;
        } );
        return pFound;
    }

    VehicleSeatComponent* VehicleSeatComponent::findNearestFreeSeat( const PawnComponent& riderPawn )
    {
        const GameObject&        owner      = riderPawn.getOwner();
        const GameObjectManager* pManager   = riderPawn.findManager();
        const SceneComponent*    pRiderRoot = riderPawn.findOwnerScene();
        if ( pManager == nullptr || pRiderRoot == nullptr )
            return nullptr;
        const float3          riderPosition = pRiderRoot->getWorldPosition();
        VehicleSeatComponent* pBest         = nullptr;
        float32               bestDistance  = MathUtil::kMaxFloat;
        bool                  bBestIsDriver = false;
        for ( VehicleSeatComponent* pSeat : pManager->getComponentRegistry().getAll<VehicleSeatComponent>() )
        {
            const GameObject*     pVehicle         = pSeat != nullptr ? &pSeat->getOwner() : nullptr;
            const SceneComponent* pVehicleRoot     = pVehicle != nullptr && pVehicle != &owner ? pVehicle->getPrimarySceneComponent() : nullptr;
            const bool            bSeatUnavailable = pVehicleRoot == nullptr || pSeat->isFree() == false || pSeat->isActiveInHierarchy() == false;
            if ( bSeatUnavailable || pSeat->allowsRider( owner.getHandle() ) == false )
                continue;
            const float3  vehiclePosition = pVehicleRoot->getWorldPosition();
            const float32 distance        = float3::getHorizontalDistance( riderPosition, vehiclePosition );
            if ( distance > pSeat->getEnterDistance() )
                continue;
            // 운전석을 먼저 보고, 같은 종류끼리는 가까운 것을 먼저 본다.
            const bool bBetter = ( pSeat->isDriverSeat() && bBestIsDriver == false ) || ( pSeat->isDriverSeat() == bBestIsDriver && distance < bestDistance );
            if ( pBest == nullptr || bBetter )
            {
                pBest         = pSeat;
                bestDistance  = distance;
                bBestIsDriver = pSeat->isDriverSeat();
            }
        }
        return pBest;
    }
} // namespace sw
