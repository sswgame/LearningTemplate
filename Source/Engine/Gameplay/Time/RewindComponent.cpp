#include "pch.h"

#include "Engine/Gameplay/Time/RewindComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/SerializeReadParams.h"
#include "Engine/Gameplay/Time/TimeClockComponent.h"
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

            /** @brief 프레임 속 컴포넌트 하나의 머리입니다. 뒤에 PROPERTY 바이트가 `_byteCount` 만큼 옵니다. */
            struct PropertyEntry
            {
                uint64 _componentID{ 0 };
                uint64 _byteCount{ 0 }; ///< 64 비트라 머리에 채움 바이트가 없다
            };

            /** @brief @p component 의 저장하는 PROPERTY(`Snapshot` 목적)를 @p outBytes 에 새로 씁니다. */
            [[nodiscard]] static bool writeProperties( const Component& component, vector<uint8>& outBytes )
            {
                const TypeInfo* const pTypeInfo = component.getTypeInfo();
                outBytes.clear();
                return pTypeInfo != nullptr &&
                       BinarySerializer::serialize( &component, *pTypeInfo, outBytes, SerializeWriteParams{}, SerializeContext::getDefault( SerializePurpose::Snapshot ) );
            }

            /** @brief 저장하는 PROPERTY 하나의 이름과 바이트입니다. 되살리기 앞뒤를 견줘 달라진 칸만 알립니다. */
            struct PropertyBytes
            {
                hashed_string _name{};
                vector<uint8> _bytes{};
            };

            static void writeEachProperty( const Component& component, vector<PropertyBytes>& outListProperty )
            {
                const TypeInfo&         typeInfo = *component.getTypeInfo();
                const SerializeContext& context  = SerializeContext::getDefault( SerializePurpose::Snapshot );
                outListProperty.clear();
                typeInfo.forEachProperty( [&]( const PropertyInfo& prop )
                {
                    if ( PropertySerializer::shouldSerializeProperty( typeInfo, prop, context ) == false )
                        return;
                    PropertyBytes property{ prop._name, {} };
                    // 못 쓰는 칸은 `writeProperties` 가 먼저 거른다
                    if ( PropertySerializer::writePropertyBinary( prop, ObjectAddress{ &component }, property._bytes, context ) )
                        outListProperty.push_back( std::move( property ) );
                } );
            }
        };
    } // namespace

    SW_COMPONENT_STATE_CODEC( RewindComponent )

    RewindComponent::RewindComponent( GameObject& owner )
        : Component{ owner }
        , _bUndoDestroy{ SW_FALSE }
        , _bUndoSpawn{ SW_FALSE }
        , _bRetired{ SW_FALSE }
        , _bRestored{ SW_FALSE }
        , _bUndoWaiting{ SW_FALSE }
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
        _bDestroyRequested.store( true, std::memory_order_release );
        return true;
    }

    bool RewindComponent::isDestroyHeld() const
    {
        return _bRetired == SW_TRUE || _bDestroyRequested.load( std::memory_order_acquire );
    }

    void RewindComponent::retire()
    {
        _bRetired    = SW_TRUE;
        _retiredTime = Duration::zero();
        _listRetiredComponent.clear();
        _listRetiredChild.clear();
        GameObject& owner = getOwner();
        owner.forEachComponent( [this]( Component* pComponent )
        {
            // 시계가 꺼지면 되감을 배속을 잃는다
            const bool bKeepsRunning = pComponent == this || TypeCastUtil::castTo<TimeClockComponent>( pComponent ) != nullptr;
            if ( bKeepsRunning == false && pComponent->isActiveSelf() )
            {
                _listRetiredComponent.push_back( pComponent->getComponentID() );
                pComponent->setActive( false );
            }
        } );
        vector<GameObject*> listChild;
        owner.getChildren( listChild );
        for ( GameObject* pChild : listChild )
        {
            if ( pChild->isKeptWhenParentDestroyed() || pChild->isActiveSelf() == false )
                continue;
            _listRetiredChild.push_back( pChild->getObjectID() );
            pChild->setActive( false );
        }
    }

    void RewindComponent::revive()
    {
        _bRetired = SW_FALSE;
        getOwner().forEachComponent( [this]( Component* pComponent )
        {
            if ( VectorUtil::contains( _listRetiredComponent, pComponent->getComponentID() ) )
                pComponent->setActive( true );
        } );
        for ( const uint64 childID : _listRetiredChild )
        {
            GameObject* pChild = _pManager->findGameObjectByID( childID );
            if ( pChild != nullptr )
                pChild->setActive( true );
        }
        _listRetiredComponent.clear();
        _listRetiredChild.clear();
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
        const DestroyUndo       undo   = _undoDestroy; // 부르는 동안 기록이 비워져도(`clearHistory`) 사본을 부른다
        const DestroyUndoResult result = undo.isBound() ? undo( *_pManager, ObjectRemovalKey{} ) : DestroyUndoResult::Undone;
        if ( result == DestroyUndoResult::NotYet )
        {
            _bUndoWaiting = SW_TRUE;
            return result;
        }
        _undoDestroy  = DestroyUndo{};
        _bUndoWaiting = SW_FALSE;
        if ( result == DestroyUndoResult::Refused )
        {
            _pManager->removeGameObject( &getOwner(), ObjectRemovalKey{} ); // 넘긴 것을 거둘 수 없어 파괴를 확정한다
            return result;
        }
        revive();
        applyFrame( _history.getNewest() ); // 파괴를 부른 코드가 먼저 바꾼 상태(비운 아이템 등)를 되돌린다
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
        if ( bNoTime && _bDestroyRequested.load( std::memory_order_acquire ) == false ) // 멈춘 시간에도 파괴는 보인다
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

        if ( _bDestroyRequested.exchange( false, std::memory_order_acq_rel ) && _bRetired == SW_FALSE )
        {
            retire();
            return;
        }
        if ( _bRetired == SW_TRUE )
        {
            // 기록이 없으면(꺼 둔 채 저장해 다시 읽었다) 되돌릴 것이 없다
            if ( _history.getFrameCount() == 0 )
            {
                _pManager->removeGameObject( &getOwner(), ObjectRemovalKey{} );
                return;
            }
            if ( rewound <= Duration::zero() )
            {
                // `NotYet` 을 들은 채 되감기가 멎었다. 받는 쪽이 같은 프레임의 뒤 차례에 넘겨받기 전으로 돌아갔을 수 있어 한 번만 더 묻는다(안 물으면 내용이 어디에도 없다)
                const DestroyUndoResult asked = _bUndoWaiting == SW_TRUE ? undoDestroy() : DestroyUndoResult::NotYet;
                _bUndoWaiting                 = SW_FALSE;
                if ( asked == DestroyUndoResult::Refused )
                    return;
                if ( asked == DestroyUndoResult::NotYet )
                {
                    _retiredTime += delta;
                    if ( _retiredTime >= _historyLength )
                        _pManager->removeGameObject( &getOwner(), ObjectRemovalKey{} ); // 되감을 수 있는 시간이 지났다
                    return;
                }
            }
            else
            {
                if ( _pManager->getSubsystem<SceneNetContextSubsystem>().hasAuthority() == false )
                    return;
                if ( rewound < _retiredTime )
                {
                    _retiredTime -= rewound;
                    return;
                }
                rewound -= _retiredTime;
                _retiredTime = Duration::zero(); // 파괴한 순간까지 왔다 — `NotYet` 이면 여기서 기다린다
                if ( undoDestroy() != DestroyUndoResult::Undone )
                    return;
            }
        }

        if ( rewound <= Duration::zero() )
        {
            _pendingRewind = Duration::zero();
            _spentBudget   = _spentBudget > delta ? _spentBudget - delta : Duration::zero();
            _sinceRecord += delta;
            if ( _history.getFrameCount() == 0 || _sinceRecord >= _recordInterval )
            {
                if ( captureFrame( _captureBytes ) == false )
                    return; // 까닭은 `captureObject` 가 남겼다
                _history.record( _captureBytes, _sinceRecord );
                ++_newestSerial;
                _sinceRecord = Duration::zero();
            }
            _recordedTime = _history.getLength() + _sinceRecord;
            return;
        }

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
            applyFrame( _history.getNewest() );
            ++_restoredFrameCount;
            _lastRestoredSerial = _newestSerial;
        }
        _recordedTime = _history.getLength() + _sinceRecord;
    }

    bool RewindComponent::isBlocked( const vector<uint8>& frame ) const
    {
        RewindComponentInternal::RootPose pose{};
        if ( _blockRule != RewindBlockRule::Wait || frame.size() < sizeof( pose ) )
            return false;
        Memory::copy( &pose, frame.data(), sizeof( pose ) );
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
        // 배치: 루트 트랜스폼, PROPERTY 덩이 크기, PROPERTY 덩이, 상태 코덱 덩이
        constexpr size_t kHeaderByteCount = sizeof( pose ) + sizeof( uint32 );
        outFrame.resize( kHeaderByteCount );
        if ( _bUndoDestroy == SW_TRUE && captureProperties( outFrame ) == false )
            return false;
        const uint32 propertyByteCount = static_cast<uint32>( outFrame.size() - kHeaderByteCount );
        Memory::copy( outFrame.data(), &pose, sizeof( pose ) );
        Memory::copy( outFrame.data() + sizeof( pose ), &propertyByteCount, sizeof( propertyByteCount ) );
        vector<uint8> state;
        if ( ComponentStateCodec::captureObject( getOwner(), state, nullptr ) == false )
            return false;
        outFrame.insert( outFrame.end(), state.begin(), state.end() );
        return true;
    }

    bool RewindComponent::captureProperties( vector<uint8>& outBytes ) const
    {
        vector<uint8> bytes;
        for ( Component* const pComponent : getOwner().getComponents() )
        {
            // 시계를 되돌리면 되감기가 멈추고, 자신의 상태는 코덱이 싣는다. 파생 컴포넌트는 붙인 쪽이 다시 세운다
            const bool bSkipped = pComponent == nullptr || pComponent == this || pComponent->isPendingDestroy() || pComponent->isTransient() ||
                                  TypeCastUtil::castTo<TimeClockComponent>( pComponent ) != nullptr;
            if ( bSkipped )
                continue;
            if ( RewindComponentInternal::writeProperties( *pComponent, bytes ) == false )
                return false; // 까닭은 직렬화기가 남겼다
            const RewindComponentInternal::PropertyEntry entry{ pComponent->getComponentID(), bytes.size() };
            const uint8* const                           pEntry = reinterpret_cast<const uint8*>( &entry );
            outBytes.insert( outBytes.end(), pEntry, pEntry + sizeof( entry ) );
            outBytes.insert( outBytes.end(), bytes.begin(), bytes.end() );
        }
        return true;
    }

    void RewindComponent::applyProperties( const uint8* pData, size_t size )
    {
        vector<uint8>                                  current;
        vector<RewindComponentInternal::PropertyBytes> listBefore;
        vector<RewindComponentInternal::PropertyBytes> listAfter;
        size_t                                         offset = 0;
        while ( offset + sizeof( RewindComponentInternal::PropertyEntry ) <= size )
        {
            RewindComponentInternal::PropertyEntry entry{};
            Memory::copy( &entry, pData + offset, sizeof( entry ) );
            offset += sizeof( entry );
            const uint8* const pBytes    = pData + offset;
            const size_t       byteCount = static_cast<size_t>( entry._byteCount );
            offset += byteCount;
            Component* pTarget = nullptr;
            getOwner().forEachComponent( [&]( Component* pComponent )
            {
                if ( pComponent->getComponentID() == entry._componentID )
                    pTarget = pComponent;
            } );
            if ( pTarget == nullptr || RewindComponentInternal::writeProperties( *pTarget, current ) == false )
                continue;
            if ( current.size() == byteCount && Memory::compare( current.data(), pBytes, byteCount ) == 0 )
                continue;
            const bool bWasActive = pTarget->isActiveSelf();
            RewindComponentInternal::writeEachProperty( *pTarget, listBefore );
            if ( BinarySerializer::deserialize( pTarget, *pTarget->getTypeInfo(), pBytes, byteCount, SerializeReadParams{},
                                                SerializeContext::getDefault( SerializePurpose::Snapshot ) )
                     .isRead() == false )
                continue; // 까닭은 직렬화기가 남겼다
            const bool bActive = pTarget->isActiveSelf();
            if ( bActive != bWasActive )
            {
                pTarget->setActive( bWasActive ); // 값만 쓰면 켜고 끄는 알림이 빠진다
                pTarget->setActive( bActive );
            }
            // 되감기 걸음마다 지나는 길이라 `notifyStateWritten`(모든 칸 + `onPostLoad`)을 부르지 않는다
            RewindComponentInternal::writeEachProperty( *pTarget, listAfter );
            for ( size_t index = 0; index < listAfter.size() && index < listBefore.size(); ++index )
            {
                if ( listAfter[index]._bytes != listBefore[index]._bytes )
                    pTarget->onPropertyChanged( PropertyName::fromData( listAfter[index]._name ) );
            }
        }
    }

    void RewindComponent::applyFrame( const vector<uint8>& frame )
    {
        RewindComponentInternal::RootPose pose{};
        uint32                            propertyByteCount = 0;
        if ( frame.size() < sizeof( pose ) + sizeof( propertyByteCount ) )
            return;
        Memory::copy( &pose, frame.data(), sizeof( pose ) );
        Memory::copy( &propertyByteCount, frame.data() + sizeof( pose ), sizeof( propertyByteCount ) );
        const size_t propertyOffset = sizeof( pose ) + sizeof( propertyByteCount );
        GameObject&  owner          = getOwner();
        // 코덱 상태보다 먼저 쓴다 — 코덱을 읽은 뒤의 `onStateApplied` 가 되돌린 설정 위에서 다시 세운다
        applyProperties( frame.data() + propertyOffset, propertyByteCount );
        const vector<uint8> state( frame.begin() + static_cast<ptrdiff_t>( propertyOffset + propertyByteCount ), frame.end() );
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
        _retiredTime   = Duration::zero();
        _undoDestroy   = DestroyUndo{};
        _bUndoWaiting  = SW_FALSE;
        _bDestroyRequested.store( false, std::memory_order_release );
    }
} // namespace sw
