#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Character/Socket/SocketBindingComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatSystem.h"

namespace sw
{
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

            /** @brief 로컬 단위 축 @p localAxis 를 @p matrix 로 옮긴 월드 단위 축입니다(배율을 걷는다). */
            static float3 makeAxis( const float4x4& matrix, const float3& localAxis ) { return float3::transformVector( localAxis, matrix ).normalizeOr( float3{}, MathUtil::kEpsilon ); }
        };
    } // namespace
} // namespace sw

namespace sw
{
    float2 RideFeelSettings::computeLean( const float3& localAcceleration ) const
    {
        // 가속도를 거슬러 기운다: 앞 가속(+z)이면 뒤로(숙임 −), 오른쪽 가속(+x)이면 왼쪽(+).
        const float32 forward = MathUtil::clamp( -_leanPerAcceleration * localAcceleration._z, -_maxLean.radians(), _maxLean.radians() );
        const float32 side    = MathUtil::clamp( _leanPerAcceleration * localAcceleration._x, -_maxLean.radians(), _maxLean.radians() );
        return float2{ forward, side };
    }

    VehicleSeatComponent::VehicleSeatComponent()
        : _occupantController{}
        , _previousVehicleController{}
        , _unloadSubscription{}
        , _riderUnloadSubscription{}
        , _riderSuspension{}
        , _seatInVehicle{ float4x4::Identity }
        , _lastSeatPosition{}
        , _lastSeatVelocity{}
        , _rideAcceleration{}
        , _riderLean{}
        , _pendingFieldOfViewKick{ 0.0f }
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
        , _reservedRideFlags{ 0 }
    {
    }

    void VehicleSeatComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)VehicleSeatSystem::getOrCreate( manager );
        _indexSource = getOwner()->getHandle();
        (void)OccupantIndex::acquire( manager );
        _unloadSubscription = GameObjectEvents::listen<&VehicleSeatComponent::handleUnloading>( *this, &GameObjectEvents::_unloading );
    }

    void VehicleSeatComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bRestorePending = _occupant.isValid() ? SW_TRUE : SW_FALSE;
        // 복원 · 핫 리로드가 든 탑승자는 앉는 사건 없이 오므로 색인에 심는다(다시 앉히기 전에도 `findSeatOf` 가 찾는다).
        syncOccupantIndex( findMutableManager() );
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
        OccupantIndex::release( manager );
        VehicleSeatSystem::releaseIfUnused( manager );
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

    void VehicleSeatComponent::onWorldOriginShifted( const float3& delta )
    {
        _lastSeatPosition += delta;
    }

    void VehicleSeatComponent::applyPendingRide( GameObjectManager& manager )
    {
        if ( _bRidePending == 0 )
            return;
        _bRidePending = 0;
        applyRiderLean( manager );
        applyRideFeedback();
    }

    void VehicleSeatComponent::applyRiderLean( GameObjectManager& manager )
    {
        GameObject* pRider = manager.resolveGameObject( _occupant );
        if ( pRider == nullptr )
            return;
        // 기울임은 좌석 소켓 변환에 얹는 회전이다(행벡터 — 먼저 탑승자를 기울이고 소켓으로 옮긴다). 피치 +는 머리가 앞(+Z)으로, 롤 +는 머리가 왼쪽(−X)으로 간다.
        SocketBindingComponent* pBinding = pRider->getComponent<SocketBindingComponent>();
        if ( pBinding != nullptr && pBinding->getState() == SocketBindingState::Bound )
            pBinding->updateSocketTransform( float4x4::makeRotationZ( _riderLean._y ) * float4x4::makeRotationX( _riderLean._x ) * _seatInVehicle );
        SkeletalAnimatorComponent* pAnimator = pRider->getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator == nullptr || _rideFeel._maxLean <= Radians{} )
            return;
        if ( _rideFeel._leanForwardParameter.empty() == false )
            (void)pAnimator->getParameters().setNumberByName( _rideFeel._leanForwardParameter, _riderLean._x / _rideFeel._maxLean.radians() );
        if ( _rideFeel._leanSideParameter.empty() == false )
            (void)pAnimator->getParameters().setNumberByName( _rideFeel._leanSideParameter, -_riderLean._y / _rideFeel._maxLean.radians() );
    }

    void VehicleSeatComponent::applyRideFeedback()
    {
        using Internal                    = VehicleSeatComponentInternal;
        GameObject*              pVehicle = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        if ( _rideFeel._speedSoundParameter.empty() == false )
            GameSound::setObjectParameter( *pVehicle, _rideFeel._speedSoundParameter, _pendingFeedbackSpeed );
        if ( _rideFeel._slipSoundParameter.empty() == false )
            GameSound::setObjectParameter( *pVehicle, _rideFeel._slipSoundParameter, _pendingFeedbackSlip );
        if ( _pendingFieldOfViewKick == 0.0f && _pendingBumpShake <= 0.0f )
            return;

        // 탑승자나 탈것을 따라가는 카메라 디렉터에 건다(디렉터 목록 — 씬을 훑지 않는다).
        const GameObjectHandle vehicle = pVehicle->getHandle();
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
} // namespace sw
