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
        _pendingRewind += rewound;
        bool bRestore = false;
        if ( _sinceRecord > Duration::zero() && _pendingRewind >= _sinceRecord )
        {
            _pendingRewind -= _sinceRecord; // 마지막 기록까지
            _sinceRecord = Duration::zero();
            bRestore     = true;
        }
        while ( _sinceRecord <= Duration::zero() && _history.getFrameCount() > 1 )
        {
            if ( _pendingRewind < _history.getNewestGap() )
                break;
            _pendingRewind -= _history.getNewestGap();
            if ( _history.stepBack() == false )
                break;
            bRestore = true;
        }
        if ( _history.getFrameCount() == 1 && _sinceRecord <= Duration::zero() )
            _pendingRewind = Duration::zero(); // 기록이 끝났다 — 가장 오래된 자리에 머문다
        if ( bRestore )
        {
            applyFrame( _history.getNewest() );
            ++_restoredFrameCount;
        }
        _recordedTime = _history.getLength() + _sinceRecord;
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
    }
} // namespace sw
