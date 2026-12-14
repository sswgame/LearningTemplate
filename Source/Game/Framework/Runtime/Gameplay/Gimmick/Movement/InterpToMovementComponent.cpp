#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/InterpToMovementComponent.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#include "Foundation/Network/Replication/NetClock.h"

namespace sw
{
    namespace
    {
        struct InterpToMovementInternal
        {
            /** @brief 2^53 입니다. 몫이 이보다 크면 float64 에 한 주기 안의 자리가 남지 않는다. */
            static constexpr float64 kMaxWholeCycles = 9007199254740992.0;

            /**
             * @brief @p value 에서 @p cycle 의 정수 배(0 쪽으로 자른 몫)를 뺀 값입니다. 유한하지 않거나 몫이 2^53 을 넘으면 0 입니다.
             * @details 몫을 그대로 int64 로 바꾸면 큰 회전 빠르기(데이터) · 짧은 구간에서 넘쳐 정의되지 않은 동작이었다. 범위 안의 값은 예전 식과 같은 비트를 낸다.
             */
            static float64 removeWholeCycles( float64 value, float64 cycle )
            {
                const float64 cycles         = value / cycle;
                const bool    bRepresentable = MathUtil::isFinite( cycles ) && -kMaxWholeCycles < cycles && cycles < kMaxWholeCycles;
                if ( bRepresentable == false )
                    return 0.0;
                return value - cycle * static_cast<float64>( static_cast<int64>( cycles ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    InterpToMovementComponent::InterpToMovementComponent()
        : _boundTickSource{}
        , _bWarnedNoTick{ SW_FALSE }
        , _bStarted{ SW_FALSE }
    {
    }

    void InterpToMovementComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const GameObject*     pOwner = getOwner();
        const SceneComponent* pScene = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        if ( pScene != nullptr && _bStarted == false )
        {
            _startPosition = pOwner->getManager()->getWorldOrigin().toAbsolute( pScene->getWorldPosition() );
            _startRotation = pScene->getLocalRotation();
            _bStarted      = true;
        }
        registerSubTick( TickGroup::DuringPhysics, kApplySubTickID );
    }

    void InterpToMovementComponent::onEndPlay()
    {
        _bStarted    = false;
        _lastApplied = Duration::fromSeconds( -1.0 );
        Component::onEndPlay();
    }

    void InterpToMovementComponent::onSubTick( uint32 subTickID, TickContext& context )
    {
        Component::onSubTick( subTickID, context );
        if ( subTickID != kApplySubTickID )
            return;
        const GameObject*    pOwner   = getOwner();
        const ControlSystem* pControl = ControlSystem::find( context.getManager() );
        if ( pControl == nullptr )
        {
            if ( _bWarnedNoTick == false )
                SW_LOG_ERROR_ID( "InterpToMovement.InterpToMovementButSceneNo", "'%#' has a InterpToMovement but its scene has no ControlSystem tick - it does not move", pOwner != nullptr ? pOwner->getName().c_str() : "?" );
            _bWarnedNoTick = true;
            return;
        }
        // 서버 틱을 알리는 틱 뒤에 돈다(같은 프레임의 값). 바뀐 걸기는 틱 뒤에 들어 다음 프레임부터 순서가 맞는다.
        const SubTickHandle& source = pControl->getServerTickSource();
        if ( source != _boundTickSource )
        {
            if ( _boundTickSource.isValid() )
                (void)removeSubTickPrerequisite( kApplySubTickID, _boundTickSource ); // 앞 걸기가 졌으면 없다 — 빼기만 하면 된다
            const bool bBindRejected = source.isValid() && addSubTickPrerequisite( kApplySubTickID, source, TickPrerequisiteKind::ReadsWrites ) == false;
            if ( bBindRejected ) // 같은 원천은 다시 걸지 않으니(아래 기록) 원천이 바뀔 때마다 한 번만 남는다
                SW_LOG_ERROR_ID( "InterpToMovement.ServerTickPrerequisiteRejected", "'%#' 의 InterpToMovement 가 서버 틱 뒤에 걸리지 못했다 - 같은 프레임의 서버 시각을 못 볼 수 있다", pOwner != nullptr ? pOwner->getName().c_str() : "?" );
            _boundTickSource = source;
        }
        const optional<float64> seconds = findCurrentSeconds( context.getManager() );
        if ( seconds.has_value() )
            applySeconds( *seconds );
    }

    optional<float64> InterpToMovementComponent::findCurrentSeconds( const GameObjectManager& manager ) const
    {
        const SceneNetLinkSubsystem& link = manager.getSubsystem<SceneNetLinkSubsystem>();
        if ( link.isBound() && link.get()._role == NetPeerRole::Server )
            return static_cast<float64>( link.getServerClock().getWholeTick() ) * static_cast<float64>( NetClock::kTickStep ); // 서버의 바닥은 월드의 서버 시계다
        const ControlSystem* pControl = ControlSystem::find( manager );
        if ( pControl == nullptr )
            return nullopt;
        return static_cast<float64>( pControl->getServerTick() ) * _tick.toSeconds();
    }

    void InterpToMovementComponent::setPath( const vector<float3>& listWaypoint, Duration segment, LoopMode loopMode )
    {
        _listWaypoint = listWaypoint;
        _segment      = segment;
        _loopMode     = loopMode;
    }

    bool InterpToMovementComponent::computePose( float64 seconds, float3& outPosition, quaternion& outRotation ) const
    {
        const GameObject* pOwner = getOwner();
        if ( pOwner == nullptr || _bStarted == false )
            return false;
        outPosition = pOwner->getManager()->getWorldOrigin().toLocal( _startPosition ) + computeOffset( _listWaypoint, _segment, _loopMode, seconds );
        outRotation = quaternion::makeFromYawPitchRoll( _startRotation._y + computeTurn( _turnRate, seconds ), _startRotation._x, _startRotation._z );
        return true;
    }

    float32 InterpToMovementComponent::computeTurn( Radians turnRate, float64 seconds )
    {
        // 큰 틱에서도 각을 잃지 않게 한 바퀴로 먼저 줄인다.
        const float64 turn = static_cast<float64>( turnRate.radians() ) * seconds;
        return static_cast<float32>( InterpToMovementInternal::removeWholeCycles( turn, static_cast<float64>( MathUtil::kTwoPi ) ) );
    }

    void InterpToMovementComponent::applySeconds( float64 seconds )
    {
        GameObject*     pOwner = getOwner();
        SceneComponent* pScene = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr || _bStarted == false )
            return;
        const float3 position = pOwner->getManager()->getWorldOrigin().toLocal( _startPosition ) + computeOffset( _listWaypoint, _segment, _loopMode, seconds );
        // 시각이 이어지지 않으면(첫 자리 · 이어 하기 · 늦게 든 서버 · 다시 오른 셀) 그 자리로 순간이동한다 — 걸어간 것으로 두면 키네마틱 바디가 한 프레임에 그 거리를 쓸어 위에 선 것을 날린다.
        const float64 maxStep     = 2.0 * MathUtil::max( _tick.toSeconds(), static_cast<float64>( NetClock::kTickStep ) );
        const float64 lastSeconds = _lastApplied.toSeconds();
        const bool    bContinuous = lastSeconds >= 0.0 && seconds >= lastSeconds && seconds - lastSeconds <= maxStep;
        if ( bContinuous )
            pScene->setWorldPosition( position );
        else
            pScene->teleportTo( position );
        _lastApplied = Duration::fromSeconds( seconds );
        if ( _turnRate.radians() != 0.0f )
            pScene->setLocalRotation( float3{ _startRotation._x, _startRotation._y + computeTurn( _turnRate, seconds ), _startRotation._z } );
    }

    float3 InterpToMovementComponent::computeOffset( const vector<float3>& listWaypoint, Duration segmentSeconds, LoopMode loopMode, float64 seconds )
    {
        if ( listWaypoint.empty() || segmentSeconds <= Duration::zero() )
            return float3{};
        // 점 열: 시작(0) → 경유점들. Once 는 마지막 경유점에서 멈추고, Loop 는 끝에서 시작으로 한 구간 더, PingPong 은 끝에서 되돌아온다.
        const size_t  pointCount   = listWaypoint.size() + 1;
        const size_t  segmentCount = loopMode == LoopMode::PingPong ? ( pointCount - 1 ) * 2 : ( loopMode == LoopMode::Loop ? pointCount : pointCount - 1 );
        const float64 cycle        = static_cast<float64>( segmentCount ) * segmentSeconds.toSeconds();
        float64       phase        = 0.0;
        if ( loopMode == LoopMode::Once )
        {
            phase = MathUtil::clamp( seconds, 0.0, cycle );
        }
        else
        {
            phase = InterpToMovementInternal::removeWholeCycles( seconds, cycle );
            if ( phase < 0.0 )
                phase += cycle;
        }
        if ( MathUtil::isFinite( phase ) == false )
            return float3{}; // Once 의 clamp 는 NaN 을 그대로 넘긴다. 아래 size_t 변환이 정의되지 않는다
        const float64 segmentPosition = phase / segmentSeconds.toSeconds();
        size_t        segmentIndex    = static_cast<size_t>( segmentPosition );
        if ( segmentIndex >= segmentCount )
            segmentIndex = segmentCount - 1;
        const float32 alpha = static_cast<float32>( segmentPosition - static_cast<float64>( segmentIndex ) );

        size_t fromIndex = segmentIndex;
        size_t toIndex   = segmentIndex + 1;
        if ( loopMode == LoopMode::PingPong && segmentIndex >= pointCount - 1 )
        {
            // 되돌아가는 쪽: 끝에서 시작으로
            const size_t backIndex = segmentIndex - ( pointCount - 1 );
            fromIndex              = ( pointCount - 1 ) - backIndex;
            toIndex                = fromIndex - 1;
        }
        if ( loopMode == LoopMode::Loop && toIndex == pointCount )
            toIndex = 0;
        const float3 from = fromIndex == 0 ? float3{} : listWaypoint[fromIndex - 1];
        const float3 to   = toIndex == 0 ? float3{} : listWaypoint[toIndex - 1];
        return float3::lerp( from, to, alpha );
    }
} // namespace sw
