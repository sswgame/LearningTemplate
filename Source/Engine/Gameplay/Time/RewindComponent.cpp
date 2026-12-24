#include "pch.h"

#include "Engine/Gameplay/Time/RewindComponent.h"

#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include <cstring>

namespace sw
{
    namespace
    {
        struct RewindComponentInternal
        {
            /** @brief 프레임 앞머리의 루트 트랜스폼입니다. 위치는 원점 0 기준이라 월드 원점이 옮겨져도 같은 자리입니다. */
            struct RootPose
            {
                float3 _position{};
                float3 _rotation{};
                float3 _scale{};
            };

            static constexpr size_t kBytesPerKilobyte = 1024;
        };
    } // namespace

    RewindComponent::RewindComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void RewindComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _pManager = &manager;
    }

    void RewindComponent::onUnregister( GameObjectManager& manager )
    {
        clearHistory();
        _pManager = nullptr;
        Component::onUnregister( manager );
    }

    void RewindComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        clearHistory();
        _restoredFrameCount = 0;
        _blockedCount       = 0;
    }

    void RewindComponent::onEndPlay()
    {
        clearHistory();
        Component::onEndPlay();
    }

    void RewindComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        clearHistory(); // 저장 · 스트리밍에서 되살린 상태와 그 전 기록은 이어지지 않는다
    }

    void RewindComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _pManager == nullptr )
            return;
        const SceneTimeClocks& clocks  = static_cast<const GameObjectManager*>( _pManager )->getTimeClocks();
        const float32          delta   = context.getDeltaTime().count();
        const float32          rewound = clocks.getRewindDelta( getOwner().getTimeClock() ).count();
        if ( delta <= 0.0f && rewound <= 0.0f )
            return;
        _tickDelta   = Duration::fromSeconds( delta );
        _tickRewound = Duration::fromSeconds( rewound );
        context.deferPostTickOnComponent( *this, []( RewindComponent& self )
        { self.advance( self._tickDelta, self._tickRewound ); } );
    }

    void RewindComponent::advance( Duration delta, Duration rewound )
    {
        const size_t maxByteCount = static_cast<size_t>( MathUtil::max( _maxKilobytes, 1 ) ) * RewindComponentInternal::kBytesPerKilobyte;
        _history.setLimits( _historyLength, maxByteCount );

        if ( rewound <= Duration::zero() )
        {
            _pendingRewind = Duration::zero();
            _spentBudget   = _spentBudget > delta ? _spentBudget - delta : Duration::zero();
            _sinceRecord += delta;
            if ( _history.getFrameCount() == 0 || _sinceRecord >= _recordInterval )
            {
                vector<uint8> frame;
                if ( captureFrame( frame ) == false )
                    return; // 까닭은 `captureObject` 가 남겼다
                _history.record( std::move( frame ), _sinceRecord );
                _sinceRecord = Duration::zero();
            }
            _recordedTime = _history.getLength() + _sinceRecord;
            return;
        }

        // 권한이 없는 월드(네트워크 클라이언트)는 서버가 되감은 결과를 복제로 받는다
        if ( _pManager->getSubsystem<SceneNetLinkSubsystem>().hasAuthority() == false || _history.getFrameCount() == 0 )
            return;
        if ( _rewindBudget > Duration::zero() )
        {
            const Duration left = _rewindBudget > _spentBudget ? _rewindBudget - _spentBudget : Duration::zero();
            rewound             = rewound < left ? rewound : left;
            _spentBudget += rewound;
        }
        _pendingRewind += rewound;
        bool bRestore = false;
        bool bBlocked = false;
        if ( _sinceRecord > Duration::zero() && _pendingRewind >= _sinceRecord )
        {
            bBlocked = isBlocked( _history.getNewest() );
            if ( bBlocked == false )
            {
                _pendingRewind -= _sinceRecord; // 마지막 기록까지
                _sinceRecord = Duration::zero();
                bRestore     = true;
            }
        }
        vector<uint8> older;
        const bool    bAtRecord = _sinceRecord <= Duration::zero();
        const bool    bWait     = _blockRule == RewindBlockRule::Wait;
        const bool    bCanStep  = bBlocked == false && bAtRecord;
        while ( bCanStep && _history.getFrameCount() > 1 )
        {
            if ( _pendingRewind < _history.getNewestGap() )
                break;
            if ( bWait && _history.composeOlder( older ) )
                bBlocked = isBlocked( older );
            if ( bBlocked )
                break;
            _pendingRewind -= _history.getNewestGap();
            if ( _history.stepBack() == false )
                break;
            bRestore = true;
        }
        const bool bAtOldest = bAtRecord && _history.getFrameCount() == 1; // 기록이 끝났다 — 가장 오래된 자리에 머문다
        if ( bBlocked )
            ++_blockedCount;
        if ( bBlocked || bAtOldest )
        {
            _pendingRewind = Duration::zero(); // 쌓아 두면 비켜난 순간 건너뛴다
            if ( bRestore == false && _rewindBudget > Duration::zero() )
                _spentBudget -= rewound; // 움직이지 않은 몫은 예산을 쓰지 않는다
        }
        if ( bRestore )
        {
            applyFrame( _history.getNewest() );
            ++_restoredFrameCount;
        }
        _recordedTime = _history.getLength() + _sinceRecord;
    }

    bool RewindComponent::isBlocked( const vector<uint8>& frame ) const
    {
        RewindComponentInternal::RootPose pose{};
        if ( _blockRule != RewindBlockRule::Wait || frame.size() < sizeof( pose ) )
            return false;
        std::memcpy( &pose, frame.data(), sizeof( pose ) );
        // shortcut: 3D 강체만 보고 회전 · 부모 배율은 지금 것을 쓴다. 2D 강체 · 캐릭터를 되감게 되면 넓힌다.
        const RigidBodyComponent* pBody = getOwner().getComponent<RigidBodyComponent>();
        const SceneComponent*     pRoot = getOwner().getPrimarySceneComponent();
        if ( pBody == nullptr || pRoot == nullptr )
            return false;
        const IPhysicsScene3D* pScene = pBody->findScene();
        float3                 position{};
        quaternion             rotation{};
        float3                 scale{};
        if ( pScene == nullptr || PhysicsComponent::readWorldPose( *pBody, position, rotation, scale ) == false )
            return false;
        const float3       target = position + ( pose._position - pRoot->getZeroOriginPosition() );
        PhysicsQueryFilter filter{};
        filter._ignoreBody = pBody->getBodyHandle();
        vector<PhysicsBodyHandle> listBody;
        for ( const PhysicsShapeDesc3D& shape : pBody->getShapes() )
        {
            if ( shape._type == PhysicsShapeType3D::TriangleMesh )
                continue;
            (void)pScene->overlapShape( PhysicsComponent::makeScaledShape( shape, scale ), target, rotation, filter, listBody );
        }
        for ( const PhysicsBodyHandle body : listBody )
        {
            // 정적 바디는 기록할 때도 거기 있었다. 되감는 물체끼리는 서로의 기록을 따라 비킨다.
            if ( pScene->getBodyType( body ) == PhysicsBodyType::Static )
                continue;
            const GameObject* pOther = _pManager->findGameObjectByID( pScene->getBodyUserData( body ) );
            if ( pOther != nullptr && pOther->getComponent<RewindComponent>() == nullptr )
                return true;
        }
        return false;
    }

    bool RewindComponent::captureFrame( vector<uint8>& outFrame ) const
    {
        RewindComponentInternal::RootPose pose{};
        const SceneComponent* const       pRoot = getOwner().getPrimarySceneComponent();
        if ( pRoot != nullptr )
        {
            pose._position = pRoot->getZeroOriginPosition();
            pose._rotation = pRoot->getLocalRotation();
            pose._scale    = pRoot->getLocalScale();
        }
        vector<uint8> state;
        if ( ComponentStateCodec::captureObject( getOwner(), state, nullptr ) == false )
            return false;
        outFrame.resize( sizeof( pose ) + state.size() );
        std::memcpy( outFrame.data(), &pose, sizeof( pose ) );
        if ( state.empty() == false )
            std::memcpy( outFrame.data() + sizeof( pose ), state.data(), state.size() );
        return true;
    }

    void RewindComponent::applyFrame( const vector<uint8>& frame )
    {
        RewindComponentInternal::RootPose pose{};
        if ( frame.size() < sizeof( pose ) )
            return;
        std::memcpy( &pose, frame.data(), sizeof( pose ) );
        GameObject&         owner = getOwner();
        const vector<uint8> state( frame.begin() + static_cast<ptrdiff_t>( sizeof( pose ) ), frame.end() );
        vector<uint8>       current;
        if ( state.empty() == false && ComponentStateCodec::captureObject( owner, current, nullptr ) )
            ComponentStateCodec::restoreChangedEntries( owner, state, current, nullptr );
        SceneComponent* const pRoot = owner.getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return;
        pRoot->setZeroOriginPosition( pose._position );
        pRoot->setLocalRotation( pose._rotation );
        pRoot->setLocalScale( pose._scale );
    }

    void RewindComponent::clearHistory()
    {
        _history.clear();
        _sinceRecord   = Duration::zero();
        _pendingRewind = Duration::zero();
        _recordedTime  = Duration::zero();
        _spentBudget   = Duration::zero();
    }
} // namespace sw
