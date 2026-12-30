#include "pch.h"

#include "Engine/Gameplay/Time/RewindComponent.h"

#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Gameplay/Time/RewindFrameCodec.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    SW_COMPONENT_STATE_CODEC( RewindComponent )

    RewindComponent::RewindComponent( GameObject& owner )
        : Component{ owner }
        , _bUndoDestroy{ SW_FALSE }
        , _bUndoSpawn{ SW_FALSE }
        , _bRetired{ SW_FALSE }
        , _bRestored{ SW_FALSE }
    {
    }

    void RewindComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    bool RewindComponent::handleDestroy() const
    {
        if ( _bUndoDestroy == SW_FALSE || _pManager == nullptr )
            return false;
        // 틱이 돌지 않으면 요청을 받을 곳이 없어 파괴가 사라진다. 플레이를 끝내는 중의 파괴도 같다(매니저 깃발이 컴포넌트 `onEndPlay` 보다 먼저 내려간다)
        const bool bWillTick = _pManager->hasBegunPlay() && hasBegunPlay() && isActiveInHierarchy();
        if ( bWillTick == false )
            return false;
        // 권한이 없는 월드는 되감지 않으므로 평소대로 지운다
        if ( _pManager->getSubsystem<SceneNetContextSubsystem>().hasAuthority() == false )
            return false;
        _destroyHold.request();
        return true;
    }

    bool RewindComponent::isDestroyHeld() const
    {
        return _bRetired == SW_TRUE || _destroyHold.isRequested();
    }

    void RewindComponent::revive()
    {
        _bRetired = SW_FALSE;
        if ( _pManager != nullptr )
            _destroyHold.switchOn( getOwner(), *_pManager );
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
        if ( bRestored )
            _bRestored = SW_TRUE;
        if ( _bRetired == SW_FALSE )
            revive();   // 꺼 두기 전 상태로 제자리 복원했으면 껐던 것을 다시 켠다
        clearHistory(); // 저장 · 스트리밍에서 되살린 상태와 그 전 기록은 이어지지 않는다
    }

    optional<RewindMark> RewindComponent::markTransfer( const GameObject& object, bool bByProperty )
    {
        const RewindComponent* const pRewind    = object.getComponent<RewindComponent>();
        const bool                   bRecording = pRewind != nullptr && pRewind->_pManager != nullptr;
        if ( bRecording == false )
            return nullopt;
        if ( bByProperty && pRewind->_bUndoDestroy == SW_FALSE )
            return nullopt;
        return RewindMark{ pRewind->_newestSerial, static_cast<uint32>( pRewind->_restoredFrameCount ) };
    }

    bool RewindComponent::hasRevertedTransfer( const GameObject& object, const RewindMark& mark )
    {
        const RewindComponent* const pRewind = object.getComponent<RewindComponent>();
        if ( pRewind == nullptr )
            return false;
        // 표시 뒤에 되살린 적이 있고, 그 프레임이 표시보다 앞에 기록한 것이다. 최신 차례가 아니라 마지막으로 되살린 차례를 본다 — 되감기가 멎은 프레임에 새 기록이 얹혀도 답이 같다
        const bool bRestoredSince = static_cast<uint32>( pRewind->_restoredFrameCount ) > mark._restoreCount;
        return bRestoredSince && pRewind->_lastRestoredSerial <= mark._frameSerial;
    }

    DestroyUndoResult RewindComponent::undoDestroy()
    {
        const DestroyUndoResult result = _destroyHold.askUndo( *_pManager, ObjectRemovalKey{} );
        if ( result == DestroyUndoResult::NotYet )
            return result;
        if ( result == DestroyUndoResult::Refused )
        {
            _pManager->removeGameObject( &getOwner(), ObjectRemovalKey{} ); // 넘긴 것을 거둘 수 없어 파괴를 확정한다
            return result;
        }
        revive();
        RewindFrameCodec{ *this }.read( _history.getNewest() ); // 파괴를 부른 코드가 먼저 바꾼 상태(비운 아이템 등)를 되돌린다
        _sinceRecord = Duration::zero();
        return result;
    }

    void RewindComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _pManager == nullptr )
            return;
        const SceneTimeClocks& clocks  = static_cast<const GameObjectManager*>( _pManager )->getTimeClocks();
        const float32          delta   = context.getDeltaTime().count();
        const float32          rewound = clocks.getRewindDelta( getOwner().getTimeClock() ).count();
        const bool             bNoTime = delta <= 0.0f && rewound <= 0.0f;
        if ( bNoTime && _destroyHold.isRequested() == false ) // 멈춘 시간에도 파괴는 보인다
            return;
        _tickDelta   = Duration::fromSeconds( delta );
        _tickRewound = Duration::fromSeconds( rewound );
        context.deferPostTickOnComponent( *this, []( RewindComponent& self )
        { self.advance( self._tickDelta, self._tickRewound ); } );
    }

    void RewindComponent::advance( Duration delta, Duration rewound )
    {
        constexpr size_t kBytesPerKilobyte = 1024;
        const size_t     maxByteCount      = static_cast<size_t>( MathUtil::max( _maxKilobytes, 1 ) ) * kBytesPerKilobyte;
        _history.setLimits( _historyLength, maxByteCount );

        if ( _destroyHold.takeRequest() && _bRetired == SW_FALSE )
        {
            _bRetired = SW_TRUE;
            _destroyHold.switchOff( *this );
            return;
        }
        if ( _bRetired == SW_TRUE && advanceRetired( delta, rewound ) == false )
            return;
        if ( rewound > Duration::zero() )
            stepBackward( rewound );
        else
            recordForward( delta );
    }

    bool RewindComponent::advanceRetired( Duration delta, Duration& inoutRewound )
    {
        // 기록이 없으면(꺼 둔 채 저장해 다시 읽었다) 되돌릴 것이 없다
        if ( _history.getFrameCount() == 0 )
        {
            _pManager->removeGameObject( &getOwner(), ObjectRemovalKey{} );
            return false;
        }
        if ( inoutRewound > Duration::zero() )
        {
            if ( _pManager->getSubsystem<SceneNetContextSubsystem>().hasAuthority() == false )
                return false;
            // 파괴한 순간까지 왔으면 묻는다 — `NotYet` 이면 여기서 기다린다
            return _destroyHold.rewind( inoutRewound ) && undoDestroy() == DestroyUndoResult::Undone;
        }
        // `NotYet` 을 들은 채 되감기가 멎었다. 받는 쪽이 같은 프레임의 뒤 차례에 넘겨받기 전으로 돌아갔을 수 있어 한 번만 더 묻는다(안 물으면 내용이 어디에도 없다)
        const DestroyUndoResult asked = _destroyHold.isWaiting() ? undoDestroy() : DestroyUndoResult::NotYet;
        _destroyHold.stopWaiting();
        if ( asked == DestroyUndoResult::NotYet && _destroyHold.advance( delta ) >= _historyLength )
            _pManager->removeGameObject( &getOwner(), ObjectRemovalKey{} ); // 되감을 수 있는 시간이 지났다
        return asked == DestroyUndoResult::Undone;
    }

    void RewindComponent::recordForward( Duration delta )
    {
        _pendingRewind = Duration::zero();
        _spentBudget   = _spentBudget > delta ? _spentBudget - delta : Duration::zero();
        _sinceRecord += delta;
        if ( _history.getFrameCount() == 0 || _sinceRecord >= _recordInterval )
        {
            if ( RewindFrameCodec{ *this }.write( _bUndoDestroy == SW_TRUE, _captureBytes ) == false )
                return; // 까닭은 `captureObject` 가 남겼다
            _history.record( _captureBytes, _sinceRecord );
            ++_newestSerial;
            _sinceRecord = Duration::zero();
        }
        _recordedTime = _history.getLength() + _sinceRecord;
    }

    void RewindComponent::stepBackward( Duration rewound )
    {
        // 권한이 없는 월드(네트워크 클라이언트)는 서버가 되감은 결과를 복제로 받는다
        if ( _pManager->getSubsystem<SceneNetContextSubsystem>().hasAuthority() == false || _history.getFrameCount() == 0 )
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
            if ( _pendingRewind < _history.getNewestFrameInterval() )
                break;
            if ( bWait && _history.composeOlder( older ) )
                bBlocked = isBlocked( older );
            if ( bBlocked )
                break;
            _pendingRewind -= _history.getNewestFrameInterval();
            if ( _history.stepBack() == false )
                break;
            --_newestSerial;
            bRestore = true;
        }
        const bool bAtOldest = bAtRecord && _history.getFrameCount() == 1; // 기록이 끝났다 — 가장 오래된 자리에 머문다
        // 첫 기록을 버리지 않았고 저장에서 되살린 것도 아니면 첫 기록이 태어난 때다
        const bool bAtBirth     = bAtOldest && _history.hasDroppedFrames() == false;
        const bool bBornHere    = bRestore == false && _bRestored == SW_FALSE;
        const bool bBeforeSpawn = bAtBirth && bBornHere;
        const bool bMayDestroy  = _bUndoSpawn == SW_TRUE && rewound > Duration::zero(); // 예산이 바닥나면 지우지 않는다
        if ( bBeforeSpawn && bMayDestroy )
        {
            _pManager->removeGameObject( &getOwner(), ObjectRemovalKey{} );
            return;
        }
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
            RewindFrameCodec{ *this }.read( _history.getNewest() );
            ++_restoredFrameCount;
            _lastRestoredSerial = _newestSerial;
        }
        _recordedTime = _history.getLength() + _sinceRecord;
    }

    bool RewindComponent::isBlocked( const vector<uint8>& frame ) const
    {
        if ( _blockRule != RewindBlockRule::Wait )
            return false;
        const optional<float3> recorded = RewindFrameCodec::findRootPosition( frame );
        if ( recorded.has_value() == false )
            return false;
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
        const float3       target = position + ( *recorded - pRoot->getZeroOriginPosition() );
        PhysicsQueryFilter filter{ PhysicsLayerMask::makeAll() }; // 막는 것은 아래에서 바디 종류로 가른다
        filter._ignoreBody = pBody->getBodyHandle();
        vector<PhysicsBodyHandle> listBody;
        for ( const PhysicsShapeDesc3D& shape : pBody->getShapes() )
        {
            if ( shape.isTriangleSurface() )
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

    void RewindComponent::clearHistory()
    {
        _history.clear();
        _sinceRecord   = Duration::zero();
        _pendingRewind = Duration::zero();
        _recordedTime  = Duration::zero();
        _spentBudget   = Duration::zero();
        _destroyHold.clear();
    }
} // namespace sw
