#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Diagnostics/NanDiagnostic.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/Component/SceneTransformStorageSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "sw/config/ScriptReadMembers/SceneComponent.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct SceneComponentInternal
        {
            static constexpr uint32 kInlineChainDepth   = 16; ///< 이 깊이까지는 힙 없이 돈다
            static constexpr uint32 kInlineSubtreeStack = 32;

#if defined( SW_DO_CHECKS )
            /** @brief 로컬 값 칸(`SceneTransformPage::kLocal*`)의 이름입니다. */
            static const utf8* getLocalValueName( SceneTransformPage::LocalValueBit bit )
            {
                if ( bit == SceneTransformPage::LocalValueBit::Position )
                    return "position";
                return bit == SceneTransformPage::LocalValueBit::Rotation ? "rotation" : "scale";
            }
#endif

            /**
             * @brief 행렬에서 푼 배율 @p fromMatrix 의 크기를 정확한 값 @p exact 로 맞춥니다. 거울 부호는 행렬 쪽을 둔다.
             * @details 회전한 행렬의 축 길이는 몇 ulp 흔들린다(배율 1 이 0.99999994). 차이가 `kLooseEpsilon` 상대 허용치 안이면 반올림으로 보고 @p exact 를 쓰고,
             *          넘으면(기울임, 정말 바뀐 배율) 행렬 값을 둔다.
             */
            static float3 snapToExactScale( const float3& fromMatrix, const float3& exact )
            {
                const auto snap = []( float32 matrixValue, float32 exactValue )
                {
                    const float32 magnitude = MathUtil::abs( exactValue );
                    const bool    bRounding = MathUtil::abs( MathUtil::abs( matrixValue ) - magnitude ) <= MathUtil::kLooseEpsilon * MathUtil::max( 1.0f, magnitude );
                    if ( bRounding == false )
                        return matrixValue;
                    return matrixValue < 0.0f ? -magnitude : magnitude;
                };
                return float3{ snap( fromMatrix._x, exact._x ), snap( fromMatrix._y, exact._y ), snap( fromMatrix._z, exact._z ) };
            }
        };
    } // namespace

    SceneComponent::SceneComponent( GameObject& owner )
        : Component{ owner }
        , _pTransformPage{ nullptr }
        // 값(로컬 TRS · 월드 행렬 · LWC)은 저장소의 칸에 있다. 칸은 항등 로컬 · 항등 월드로 채워져 나온다. 할당이 앞에 선언한 `_pTransformPage` 도 채운다.
        , _transformSlot{ engine::EngineScopeUtil::getSubsystem<SceneTransformStorageSubsystem>().allocateSlot( this, _pTransformPage ) }
        , _dirtyRootIndex{ kNotInList }
        , _pManager{ nullptr }
        , _pParent{ nullptr }
        , _listChild{}
        , _unresolvedAttach{}
        , _bIsTransformDirty{ SW_TRUE }
        , _bHasDirtyDescendant{ SW_FALSE }
        , _bQueuedDirtyRoot{ SW_FALSE }
        , _teleportSerial{ 0 }
        , _motionResetSerial{ 0 }
        , _originShiftSerial{ 0 }
        , _childIndex{ kNotInList }
    {
        _bIsSceneComponent = SW_TRUE;
    }

    // SceneComponent 는 이동하지 않는다. 이 클래스는 부모 포인터 · 자식 목록 · 계층의 더티
    // 루트 목록에 자기 주소로 얽혀 있는 계층의 노드다. 옮기려면 자식들의 `_pParent`, 부모의
    // `_listChild` 항목, 더티 루트 목록이 들고 있는 포인터를 모두 새 주소로
    // 고쳐야 한다. 컴포넌트는 풀 안의 제자리에서 만들고 없애므로 실제로 옮겨지는 일이 없고,
    // 그래서 막는다. 파생 타입도 이동 연산을 선언하지 않는다.
    // 트랜스폼 칸도 같은 이유로 옮길 수 없다(칸의 소유자 포인터가 이 주소다).

    SceneComponent::~SceneComponent()
    {
        // 소멸할 때 자식 컴포넌트들을 떼어 낸다(힙 복사 없이 뒤에서부터).
        //
        // 미루는 쪽(`detachFromComponent`)을 쓰면 안 된다. 그쪽은 틱 중이면 일을 큐에 넣고
        // 그냥 돌아오므로 `_listChild` 가 줄지 않는다. 아래 루프가 끝나지 않고 미룬 일만 무한히
        // 쌓인다. 게다가 그 일이 나중에 실행될 때 핸들로 되찾을 자기 자신은 이미 없다. 파괴는
        // 지금 틱 창 밖에서만 일어나므로 실제로 닿지는 않지만, 닿았을 때의 모습이 "멈춘다" 인
        // 것을 남겨 둘 이유가 없다.
        while ( _listChild.empty() == false )
        {
            SceneComponent* pChild = _listChild.back();
            if ( pChild != nullptr )
            {
                // 남는 자식은 있던 자리에 남는다(로컬 값 그대로면 원점 쪽으로 튄다). 함께 사라지는 자식은 계산하지 않는다.
                const GameObject& owner     = pChild->getOwner();
                const bool        bSurvives = owner.isPendingDestroy() == false;
                const float4x4    world     = bSurvives ? pChild->getWorldMatrix() : float4x4{};
                pChild->detachFromParentImmediate();
                if ( bSurvives )
                    pChild->setWorldTransform( world );
            }
            else
            {
                _listChild.pop_back();
            }
        }
        detachFromParentImmediate();
        engine::EngineScopeUtil::getSubsystem<SceneTransformStorageSubsystem>().freeSlot( _transformSlot );
        _pTransformPage = nullptr;
        _transformSlot  = SceneTransformStorageSubsystem::Pool::kInvalidSlot;
    }

    void SceneComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        markTransformDirty();
    }

    void SceneComponent::linkToManager( GameObjectManager& manager )
    {
        _pManager = &manager;
        if ( getParent() == nullptr )
            manager.getTransformHierarchy().registerRoot( this );
    }

    void SceneComponent::unlinkFromManager( GameObjectManager& manager )
    {
        manager.getTransformHierarchy().unregisterRoot( this );
        _pManager = nullptr;
    }

    void SceneComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        // 로컬 TRS 는 값이 트랜스폼 페이지에 있어 접근자로 반사한다. 이 형식이 선언한 접근자 프로퍼티가 곧 로컬 TRS 라 이름을 적지 않는다.
        const PropertyInfo* pProperty = StaticType()->findProperty( propertyName.get(), TypeScope::Own );
        if ( pProperty != nullptr && pProperty->hasValueAccessor() )
            markTransformDirty();
    }

    bool SceneComponent::isInParallelTick() const
    {
        return _pManager != nullptr && _pManager->isStructuralMutationFrozen();
    }

    void SceneComponent::queueTickWrite( SceneTransformWrite& write )
    {
        // 병렬 틱 중이다. 자기 스레드 슬롯의 쓰기 큐에 올리고, 틱이 끝나면 배치로 적용된다(잠금도 할당도 없다).
        write._handle  = getHandle();
        write._pTarget = this;
        _pManager->queueTransformWrite( write );
    }

    void SceneComponent::writeTickTransform( SceneTransformPage::LocalValueBit bit, const float3& value )
    {
        // 자기 오브젝트를 틱하는 스레드면 칸에 바로 쓴다. 한 오브젝트의 항목은 한 워커가 돌므로 이 칸의 대기 자리를 쓰는 스레드는
        // 이 스레드 하나다. 틱 뒤 적용은 칸 번호 목록을 따라 배열만 읽는다.
        const GameObject&      owner       = getOwner();
        const TickThreadState& threadState = StructuralChangeBuffer::getThreadState();
        const bool             bOwnTick    = threadState._pTickingObject == &owner;
        if ( bOwnTick && _pTransformPage->tryWritePending( _transformSlot, bit, value, threadState._pListPendingSlot ) )
            return;

        // 다른 오브젝트의 컴포넌트에 쓰는 것은 두 스레드가 한 칸에 쓸 수 있으므로 쓰기 큐로 간다.
        SceneTransformWrite write{};
        write.setValue( bit, value );
        queueTickWrite( write );
    }

    void SceneComponent::setLocalValue( SceneTransformPage::LocalValueBit bit, const float3& value )
    {
        // NaN 은 자식 · 본 · 스키닝으로 번지므로 들어온 자리에서 이름과 함께 한 번 알린다(값은 그대로 쓴다. 고칠 곳은 값을 계산한 쪽이다).
        SW_DIAGNOSTIC_CHECK_NAN_ID( "SceneComponent.NonFiniteTransform", value, getOwnerName().view(),
                                    "'%#' got a non-finite local %# (%#, %#, %#) - it spreads to children, bones and skinning; fix the code that computed it",
                                    getOwnerName().c_str(), SceneComponentInternal::getLocalValueName( bit ), value._x, value._y, value._z );
        if ( isInParallelTick() )
        {
            writeTickTransform( bit, value );
            return;
        }
        // 같은 값이면 쓰지 않는다(규칙은 `SceneTransformPage::writeLocalValue` 한 곳).
        if ( _pTransformPage->writeLocalValue( getPageIndex(), bit, value ) )
            markTransformDirty();
    }

    void SceneComponent::setLocalPosition( const float3& newPosition )
    {
        setLocalValue( SceneTransformPage::LocalValueBit::Position, newPosition );
    }

    float3 SceneComponent::getLocalPosition() const
    {
        return _pTransformPage->_arrLocalPosition[getPageIndex()];
    }

    void SceneComponent::setLocalRotation( const float3& rot )
    {
        setLocalValue( SceneTransformPage::LocalValueBit::Rotation, rot );
    }

    float3 SceneComponent::getLocalRotation() const
    {
        return _pTransformPage->_arrLocalRotation[getPageIndex()];
    }

    void SceneComponent::setLocalScale( const float3& scale )
    {
        setLocalValue( SceneTransformPage::LocalValueBit::Scale, scale );
    }

    float3 SceneComponent::getLocalScale() const
    {
        return _pTransformPage->_arrLocalScale[getPageIndex()];
    }

    void SceneComponent::hashCombineState( Hasher& inoutBuilder ) const
    {
        Component::hashCombineState( inoutBuilder ); // 상태 칸(리플렉션) 뒤에 칸이 아닌 트랜스폼 페이지 값을 더한다
        inoutBuilder.add( getWorldPosition() );
        inoutBuilder.add( getLocalRotation() );
        inoutBuilder.add( getLocalScale() );
    }

    float3 SceneComponent::getWorldPosition() const
    {
        // float32 월드 위치는 LWC 를 내린 값이다. 따로 들지 않는다.
        ensureWorldCache();
        return _pTransformPage->_arrWorldPositionLWC[getPageIndex()].toFloat3();
    }

    void SceneComponent::setWorldPosition( const float3& worldPosition )
    {
        if ( _pParent == nullptr )
        {
            setLocalPosition( worldPosition );
            return;
        }
        // 로컬 → 월드는 `로컬 TRS × 부모 월드`(행 벡터)다. 점 하나를 거꾸로 옮긴다.
        setLocalPosition( float3::transform( worldPosition, _pParent->getWorldMatrix().inverseAffine() ) );
    }

    float3 SceneComponent::getZeroOriginPosition() const
    {
        const GameObjectManager* const pManager = _pParent == nullptr ? findManager() : nullptr;
        return pManager != nullptr ? pManager->getWorldOrigin().toAbsolute( getLocalPosition() ) : getLocalPosition();
    }

    void SceneComponent::setZeroOriginPosition( const float3& position )
    {
        const GameObjectManager* const pManager = _pParent == nullptr ? findManager() : nullptr;
        setLocalPosition( pManager != nullptr ? pManager->getWorldOrigin().toLocal( position ) : position );
    }

    SceneTransformSlotRef::SceneTransformSlotRef()
        : _pPage{ nullptr }
        , _pOwner{ nullptr }
        , _pWorldOrigin{ nullptr }
        , _slot{ 0 }
        , _generation{ 0 }
    {
    }

    void SceneTransformSlotRef::link( SceneComponent& target )
    {
        const GameObjectManager* const pManager = target.findManager();
        _pPage                                  = target._pTransformPage;
        _pOwner                                 = &target.getOwner();
        _pWorldOrigin                           = pManager != nullptr ? &pManager->getWorldOrigin() : nullptr;
        _slot                                   = target._transformSlot;
        _generation                             = _pPage->_arrGeneration[target.getPageIndex()];
    }

    bool SceneTransformSlotRef::tryLink( SceneComponent* pTarget )
    {
        if ( pTarget == nullptr )
            return false;
        link( *pTarget );
        return true;
    }

    void SceneTransformSlotRef::setLocalPosition( const float3& position ) const
    {
        write( SceneTransformPage::LocalValueBit::Position, position );
    }

    void SceneTransformSlotRef::setLocalRotation( const float3& rotation ) const
    {
        write( SceneTransformPage::LocalValueBit::Rotation, rotation );
    }

    void SceneTransformSlotRef::setLocalScale( const float3& scale ) const
    {
        write( SceneTransformPage::LocalValueBit::Scale, scale );
    }

    void SceneTransformSlotRef::setZeroOriginPosition( const float3& position ) const
    {
        if ( isTargetAlive() == false )
            return;
        const bool bRoot = EnumUtil::hasAnyFlag( _pPage->_arrFlag[_slot & SceneTransformPage::kSlotMask], SceneTransformPage::SlotFlag::HasParent ) == false;
        setLocalPosition( bRoot && _pWorldOrigin != nullptr ? _pWorldOrigin->toLocal( position ) : position );
    }

    bool SceneTransformSlotRef::isTargetAlive() const
    {
        return _pPage != nullptr && _pPage->_arrGeneration[_slot & SceneTransformPage::kSlotMask] == _generation;
    }

    void SceneTransformSlotRef::write( SceneTransformPage::LocalValueBit bit, const float3& value ) const
    {
        if ( isTargetAlive() == false )
            return;
        const TickThreadState& threadState = StructuralChangeBuffer::getThreadState();
        // 유한하지 않은 값은 세터로 보내 NaN 진단을 한 곳에 둔다.
        const bool bOwnTick = threadState._pTickingObject == _pOwner && value.isFinite();
        if ( bOwnTick && _pPage->tryWritePending( _slot, bit, value, threadState._pListPendingSlot ) )
            return;
        _pPage->_arrOwner[_slot & SceneTransformPage::kSlotMask]->setLocalValue( bit, value );
    }

    void SceneComponent::teleportTo( const float3& worldPosition, TeleportType type )
    {
        setWorldPosition( worldPosition );
        if ( isInParallelTick() == false )
        {
            markTeleported( type );
            return;
        }
        // 틱 중의 자리는 단계 경계에서야 보인다. 번호만 먼저 서면 같은 틱에 뒤이어 읽는 쪽이 커서를 옛 자리에서 먹고, 자리가 뛰는 프레임에는 걸어간 것으로 본다.
        if ( _pManager->getTransformHierarchy().queueTeleportParallel( *this, type ) )
            return;
        // 스크래치 슬롯을 받지 못한 드문 스레드다. 쓰기(`GameObjectManager::queueTransformWrite`)와 같은 지연 경로로 간다.
        _pManager->deferHierarchyChange( getHandle(), [type]( Component& self )
        { static_cast<SceneComponent&>( self ).markTeleported( type ); } );
    }

    void SceneComponent::markTeleported( TeleportType type )
    {
        // 이 아래에 붙은 모두가 함께 옮겨졌다 — 재귀 없이 스택으로 돈다(깊은 계층에서도 스택이 자라지 않는다).
        small_vector<SceneComponent*, SceneComponentInternal::kInlineChainDepth> listPending;
        listPending.push_back( this );
        while ( listPending.empty() == false )
        {
            SceneComponent* pNode = listPending.back();
            listPending.pop_back();
            ( type == TeleportType::WorldOriginShift ? pNode->_originShiftSerial : pNode->_teleportSerial ).fetch_add( 1, std::memory_order_relaxed );
            if ( type == TeleportType::ResetPhysics )
                pNode->_motionResetSerial.fetch_add( 1, std::memory_order_relaxed );
            pNode->onTeleported( type );
            for ( SceneComponent* pChild : pNode->_listChild )
            {
                if ( pChild != nullptr )
                    listPending.push_back( pChild );
            }
        }
    }

    SceneTeleportCursor::SceneTeleportCursor()
        : _teleportSerial{ 0 }
        , _motionResetSerial{ 0 }
    {
    }

    optional<TeleportType> SceneTeleportCursor::consume( const SceneComponent& component )
    {
        const uint16 teleportSerial    = component.getTeleportSerial();
        const uint16 motionResetSerial = component.getMotionResetSerial();
        const bool   bTeleported       = teleportSerial != _teleportSerial;
        const bool   bMotionReset      = motionResetSerial != _motionResetSerial;
        _teleportSerial                = teleportSerial;
        _motionResetSerial             = motionResetSerial;
        if ( bTeleported == false && bMotionReset == false )
            return nullopt;
        return bMotionReset ? TeleportType::ResetPhysics : TeleportType::TeleportPhysics;
    }

    void SceneComponent::setWorldTransform( const float4x4& worldMatrix )
    {
        const float4x4 localMatrix = ( _pParent != nullptr ) ? worldMatrix * _pParent->getWorldMatrix().inverseAffine() : worldMatrix;
        float3         scale{};
        quaternion     rotation{};
        float3         translation{};
        localMatrix.decomposeLossy( scale, rotation, translation );
        setLocalPosition( translation );
        setLocalRotation( rotation.getEulerAngles() );
        // 배율을 바꾸지 않는 쓰기(카메라 lookAt, 부모 아래 물리 자세)가 반올림 차이만큼 로컬 배율을 끌고 가 상태 해시를 바꾸지 않게 한다.
        setLocalScale( SceneComponentInternal::snapToExactScale( scale, getLocalScale() ) );
    }

    float3 SceneComponent::getWorldScale() const
    {
        float3 composed = getLocalScale();
        for ( const SceneComponent* pParent = _pParent; pParent != nullptr; pParent = pParent->_pParent )
        {
            composed = float3::multiply( composed, pParent->getLocalScale() );
        }
        return composed;
    }

    bool SceneComponent::decomposeWorldMatrix( float3& outPosition, quaternion& outRotation, float3& outScale ) const
    {
        float3 scale{};
        if ( getWorldMatrix().decomposeLossy( scale, outRotation, outPosition ) == false )
        {
            outScale = scale;
            return false;
        }
        outScale = SceneComponentInternal::snapToExactScale( scale, getWorldScale() );
        return true;
    }

    double3 SceneComponent::getWorldPositionLWC() const
    {
        ensureWorldCache();
        return _pTransformPage->_arrWorldPositionLWC[getPageIndex()];
    }

    float4x4 SceneComponent::getWorldMatrix() const
    {
        ensureWorldCache();
        return _pTransformPage->_arrWorldMatrix[getPageIndex()];
    }

    uint32 SceneComponent::getWorldTransformVersion() const
    {
        ensureWorldCache();
        return _pTransformPage->_arrWorldVersion[getPageIndex()];
    }

    void SceneComponent::ensureWorldCache() const
    {
        // 병렬 틱 중에는 캐시만 읽는다(워커가 계층을 고쳐 쓰면 안 된다).
        if ( _bIsTransformDirty.load( std::memory_order_relaxed ) == SW_FALSE || isInParallelTick() )
            return;

        // 합성은 `updateWorldTransformFromParent` 한 곳에서만 한다. 주의: 여기서 따로 합성 · 해제하면 갱신 훅(`onWorldTransformUpdated`)이
        // 빠진다. 여기서 깨끗해진 노드는 플러시가 건너뛰므로(더티가 아니다) 훅이 영영 안 불린다 — 인스펙터에서 메시 위치를 끌면 세터 직후
        // 월드 위치를 읽어, 화면의 메시가 제자리에 멈춰 있게 된다.
        //
        // 더티인 조상 사슬을 위에서부터 합성한다. 깨끗한 노드의 조상은 모두 깨끗하다(더티는 자손 전부에 세우고, 해제는 위에서 아래로).
        // 재귀하지 않는다 — 깊은 계층에서도 스택이 자라지 않는다.
        small_vector<SceneComponent*, SceneComponentInternal::kInlineChainDepth> listChain;
        for ( SceneComponent* pNode = const_cast<SceneComponent*>( this ); pNode != nullptr && pNode->_bIsTransformDirty.load( std::memory_order_relaxed ) == SW_TRUE;
              pNode                 = pNode->_pParent )
        {
            listChain.push_back( pNode );
        }
        for ( auto it = listChain.rbegin(); it != listChain.rend(); ++it )
        {
            ( *it )->updateWorldTransformFromParent();
        }
    }

    float4x4 SceneComponent::getCameraRelativeWorldMatrix( const double3& cameraWorldPosition ) const
    {
        ensureWorldCache();
        const uint32  pageIndex          = getPageIndex();
        const double3 relativePosition64 = _pTransformPage->_arrWorldPositionLWC[pageIndex] - cameraWorldPosition;
        float4x4      cameraRel          = _pTransformPage->_arrWorldMatrix[pageIndex];
        cameraRel.setTranslation( relativePosition64.toFloat3() );
        return cameraRel;
    }

    void SceneComponent::updateWorldTransformFromParent()
    {
        if ( _pParent != nullptr )
        {
            const SceneTransformPage& parentPage      = *_pParent->_pTransformPage;
            const uint32              parentPageIndex = _pParent->getPageIndex();
            SceneTransformStorageSubsystem::composeWorld( *_pTransformPage, getPageIndex(), &parentPage._arrWorldMatrix[parentPageIndex],
                                                          &parentPage._arrWorldPositionLWC[parentPageIndex] );
        }
        else
        {
            SceneTransformStorageSubsystem::composeWorld( *_pTransformPage, getPageIndex(), nullptr, nullptr );
        }
        _bIsTransformDirty.store( SW_FALSE, std::memory_order_relaxed );
        notifyWorldTransformUpdated();
    }

    void SceneComponent::notifyWorldTransformUpdated()
    {
        // 칸의 합성(틱 뒤 적용)과 같은 알림 한 곳을 쓴다 — 프리미티브는 칸의 번호로, 그 밖의 파생은 알림 비트로 훅을 받는다.
        SceneTransformHierarchy::notifyWorldUpdated( *_pTransformPage, getPageIndex(), _pManager != nullptr ? &_pManager->getPrimitiveRegistry() : nullptr );
    }

    void SceneComponent::setWorldTransformNotify( bool bNotify )
    {
        setTransformFlag( SceneTransformPage::SlotFlag::NotifyOwner, bNotify );
    }

    void SceneComponent::setTransformPrimitiveIndex( uint32 primitiveIndex )
    {
        _pTransformPage->_arrPrimitiveIndex[getPageIndex()] = primitiveIndex;
    }

    void SceneComponent::setTransformFlag( SceneTransformPage::SlotFlag flag, bool bOn )
    {
        SceneTransformPage::SlotFlag& slotFlag = _pTransformPage->_arrFlag[getPageIndex()];
        slotFlag                               = bOn ? EnumUtil::setFlag( slotFlag, flag ) : EnumUtil::clearFlag( slotFlag, flag );
    }

    void SceneComponent::deferSelfCall( void ( SceneComponent::*pMethod )() )
    {
        // 대상은 큐 항목이 들고 다시 찾는다 — 매니저 · 핸들 · 멤버 함수 포인터를 함께 캡처하면 인라인 버퍼(40 B)를 넘는다.
        _pManager->deferStructuralChange( getHandle(), [pMethod]( Component& self )
        { ( static_cast<SceneComponent&>( self ).*pMethod )(); } );
    }

    bool SceneComponent::tryGetWorldBounds( float3& /*outCenter*/, float32& /*outRadius*/ ) const
    {
        return false;
    }

    bool SceneComponent::tryGetWorldBox( AABB& /*outBox*/ ) const
    {
        return false;
    }

    bool SceneComponent::canAttachTo( const SceneComponent* pParent ) const
    {
        if ( pParent == nullptr || pParent == this )
            return false;

        // 다른 매니저의 부모는 거절한다. 붙이면 부모 쪽 루트가 자기 매니저의 더티 루트 목록에 오르는데, 부모 매니저가 그 루트를 파괴해도
        // 이쪽 목록은 모르니 다음 플러시가 해제된 컴포넌트를 읽는다.
        if ( pParent->_pManager != _pManager )
        {
            SW_LOG_WARNING_ID( "SceneComponent.AttachToComponentParentBelongsAnother", "attachToComponent: the parent belongs to another object manager (scene) - a hierarchy cannot span two scenes" );
            return false;
        }
        // 부모 오브젝트의 삭제 대기는 다시 보지 않는다. 그 오브젝트의 컴포넌트는 항상 삭제 대기다(`GameObject::isPendingDestroy`).
        if ( pParent->isPendingDestroy() )
            return false;

        // 컴포넌트 사슬의 순환.
        for ( const SceneComponent* pAncestor = pParent; pAncestor != nullptr; pAncestor = pAncestor->_pParent )
        {
            if ( pAncestor == this )
                return false;
        }

        // 오브젝트 사슬의 순환. 오브젝트의 부모는 "primary 가 붙은 컴포넌트의 소유자" 라, 붙는 것이 소유자의 primary 일 때만 오브젝트의
        // 부모가 바뀐다. 소켓을 거치면 위의 컴포넌트 검사는 통과한다(A 의 primary → B 의 소켓, B 의 primary → A 의 소켓).
        const GameObject& owner             = getOwner();
        const GameObject& ownerObject       = pParent->getOwner();
        const bool        bWouldCreateCycle = &ownerObject != &owner && owner.getPrimarySceneComponent() == this &&
                                              ownerObject.isDescendantOf( &owner );
        if ( bWouldCreateCycle )
        {
            SW_LOG_WARNING_ID( "SceneComponent.AttachToComponentWouldBecomeDescendant", "attachToComponent: '%#' would become a descendant of its own child '%#' - rejected", owner.getName().c_str(),
                               ownerObject.getName().c_str() );
            return false;
        }
        return true;
    }

    bool SceneComponent::attachToComponent( SceneComponent* pParent, AttachRule rule )
    {
        // 붙일 수 있는지는 틱 중이든 아니든 여기서 거른다 — 미룬 붙이기가 그때 실패하면 부른 쪽은 모른다.
        if ( canAttachTo( pParent ) == false )
            return false;

        if ( isInParallelTick() )
        {
            // 자기는 큐 항목이 들고 다시 찾는다 — 매니저와 두 핸들을 함께 캡처하면 인라인 버퍼(40 B)를 넘는다.
            const TComponentHandle<SceneComponent> parentHandle{ pParent };
            _pManager->deferHierarchyChange( getHandle(), [parentHandle, rule]( Component& self )
            {
                SceneComponent& sceneSelf       = static_cast<SceneComponent&>( self );
                SceneComponent* pResolvedParent = parentHandle.isValid() ? sceneSelf._pManager->resolveComponent( parentHandle ) : nullptr;
                // 미루기 전에 붙일 수 있는지 봤다(`canAttachTo`). 그사이 부모가 죽어 가면 붙지 않는다.
                (void)sceneSelf.attachToComponent( pResolvedParent, rule ); // 거부는 미루기 전에 걸렀다 — 남는 실패는 부모가 사라진 경우뿐이다
            } );
            return true;
        }
        // 이미 그 부모면 할 일이 없다(성공). 미룬 뒤에 본다 — 틱 중 떼기 → 다시 붙이기에서 아직 붙어 있다고 버리면 미룬 떼기만 남는다.
        if ( _pParent == pParent )
            return true;

        // 월드를 지키려면 붙이기 전의 월드를 찍어 두고, 붙인 뒤 새 부모 기준으로 다시 적는다(`setWorldTransform` 이 분해한다).
        const bool     bKeepWorld  = ( rule == AttachRule::KeepWorld );
        const float4x4 worldBefore = bKeepWorld ? getWorldMatrix() : float4x4{};
        detachFromComponent();

        _unresolvedAttach.reset(); // 부모가 정해졌다 — 남겨 둔 참조는 이제 뜻이 없다
        const uint16 clockBefore = getOwner().getTimeClock();
        _pParent                 = pParent;
        _childIndex              = static_cast<uint32>( pParent->_listChild.size() );
        pParent->_listChild.push_back( this );
        // 칸의 계층 비트는 틱 뒤 적용이 컴포넌트를 거치지 않고 "잎 루트인가" 를 묻는 데 쓴다.
        setTransformFlag( SceneTransformPage::SlotFlag::HasParent, true );
        pParent->setTransformFlag( SceneTransformPage::SlotFlag::HasChildren, true );

        if ( _pManager != nullptr )
            _pManager->getTransformHierarchy().unregisterRoot( this );

        markTransformDirty();
        refreshOwnerActiveInHierarchy( clockBefore );
        if ( bKeepWorld )
            setWorldTransform( worldBefore );
        return true;
    }

    void SceneComponent::detachFromComponent( AttachRule rule )
    {
        if ( isInParallelTick() )
        {
            _pManager->deferHierarchyChange( getHandle(), [rule]( Component& self )
            { static_cast<SceneComponent&>( self ).detachFromComponent( rule ); } );
            return;
        }

        const bool     bKeepWorld  = ( rule == AttachRule::KeepWorld && _pParent != nullptr );
        const float4x4 worldBefore = bKeepWorld ? getWorldMatrix() : float4x4{};
        // 일부러 뗐다 — 찾지 못해 남겨 둔 참조도 버린다(그대로 두면 다음 로드가 그 부모에 다시 붙인다).
        _unresolvedAttach.reset();
        detachFromParentImmediate();
        if ( bKeepWorld )
            setWorldTransform( worldBefore );
    }

    void SceneComponent::detachFromParentImmediate()
    {
        if ( _pParent == nullptr )
            return;

        vector<SceneComponent*>& listSibling = _pParent->_listChild;
        SW_ASSERT( _childIndex < listSibling.size() && listSibling[_childIndex] == this && "자식 자리가 부모 목록과 어긋났다" );
        VectorUtil::removeAtSwapTracked( listSibling, *this, &SceneComponent::_childIndex, kNotInList );
        if ( listSibling.empty() )
            _pParent->setTransformFlag( SceneTransformPage::SlotFlag::HasChildren, false );
        setTransformFlag( SceneTransformPage::SlotFlag::HasParent, false );
        // 부모가 죽는 중이면 그쪽 사슬을 읽지 않고 "바뀌었다" 로 친다(`getTimeClock` 은 `kInheritClock` 을 돌려주지 않는다).
        const bool   bReadClock  = getOwner().isPendingDestroy() == false && _pParent->getOwner().isPendingDestroy() == false;
        const uint16 clockBefore = bReadClock ? getOwner().getTimeClock() : SceneTimeClocks::kInheritClock;
        _pParent                 = nullptr;

        if ( _pManager != nullptr )
            _pManager->getTransformHierarchy().registerRoot( this );

        markTransformDirty();
        refreshOwnerActiveInHierarchy( clockBefore );
    }

    void SceneComponent::refreshOwnerActiveInHierarchy( const uint16 clockBefore )
    {
        // 부모가 바뀌는 곳은 모두 여기(붙이기 · 떼기)를 지난다 — 컴포넌트를 직접 붙이기 · 상태를 되돌리는 로드 · 부모 컴포넌트의 소멸자가
        // 자식을 떼기까지. 그래서 계층 활성은 값이 그대로면 멈출 수 있다. primary 가 아닌 컴포넌트면 오브젝트의 부모가 그대로라 O(1) 로 끝난다.
        GameObject& owner = getOwner();
        if ( owner.isPendingDestroy() == false )
        {
            owner.refreshActiveInHierarchy();
            if ( owner.getTimeClock() != clockBefore )
                owner.markTimeClockDirty();
        }
        // 부모가 바뀌는 길이 모두 여기를 지나므로 구조 세대도 여기 한 곳에서 올린다(`GameObjectManager::getStructureGeneration`).
        if ( _pManager != nullptr )
            _pManager->notifyStructureChanged();
    }

    void SceneComponent::markHierarchyDirtyParallel()
    {
        // 루트를 올리고 플러시가 내려간다. 표시는 `markTransformDirty` 와 같은 두 함수다(세대 올리기와 지연 경로만 없다). 모두 같은
        // 값을 쓰는 바이트 저장이라 워커 여럿이 겹쳐 써도 무해하다. 루트는 워커 스크래치에 올린다 — 같은 루트를 두 워커가 올리려 해도
        // 원자 플래그가 한 번만 통과시킨다.
        SceneComponent* pRoot = markSelfAndAncestorsDirty();
        if ( pRoot != nullptr && _pManager != nullptr )
            _pManager->getTransformHierarchy().queueDirtyRootParallel( pRoot );
        markDescendantsDirty();
    }

    SceneComponent* SceneComponent::markSelfAndAncestorsDirty()
    {
        _bIsTransformDirty.store( SW_TRUE, std::memory_order_relaxed );

        // 부모 사슬을 올라가며 "자손 더티" 를 세우고, 루트에 닿으면 그것을 돌려준다. 이미 서 있는 조상을 만나면 그 루트는 이미 올라
        // 있다(불변식) — 거기서 멈추고 nullptr. 내가 루트면 나다.
        SceneComponent* pRoot = ( _pParent == nullptr ) ? this : nullptr;
        for ( SceneComponent* pParentComp = _pParent; pParentComp != nullptr; pParentComp = pParentComp->_pParent )
        {
            if ( pParentComp->_bHasDirtyDescendant.load( std::memory_order_relaxed ) == SW_TRUE )
                break;
            pParentComp->_bHasDirtyDescendant.store( SW_TRUE, std::memory_order_relaxed );
            if ( pParentComp->_pParent == nullptr )
                pRoot = pParentComp;
        }
        return pRoot;
    }

    void SceneComponent::markDescendantsDirty()
    {
        // 자손 전부를 더티로, 자식이 있는 노드는 "자손 더티" 도 세운다. 둘째가 필요한 이유: 플러시 전에 누가 자손 하나의 월드 위치를
        // 읽으면(`ensureWorldCache`) 그 사슬은 깨끗해진다. 플러시는 깨끗한 노드 아래로 "자손 더티" 가 있을 때만 내려가므로, 그게 없으면
        // 사슬 옆의 형제가 갱신되지 않는다.
        //
        // 이미 더티인 자식은 그 아래도 이미 더티다 — 건너뛴다(부모와 자식을 같이 움직이면 제곱으로 느는 것을 막는다).
        // 재귀하지 않고, 자손마다 `markTransformDirty` 를 다시 부르지 않는다(지연 검사 · 세대 올리기(공유 원자) · 부모 걷기가 자손 수만큼 돈다).
        small_vector<SceneComponent*, SceneComponentInternal::kInlineSubtreeStack> listStack;
        listStack.push_back( this );
        while ( listStack.empty() == false )
        {
            SceneComponent* pNode = listStack.back();
            listStack.pop_back();
            if ( pNode->_listChild.empty() )
                continue;
            pNode->_bHasDirtyDescendant.store( SW_TRUE, std::memory_order_relaxed );
            for ( SceneComponent* pChild : pNode->_listChild )
            {
                if ( pChild == nullptr || pChild->_bIsTransformDirty.load( std::memory_order_relaxed ) == SW_TRUE )
                    continue;
                pChild->_bIsTransformDirty.store( SW_TRUE, std::memory_order_relaxed );
                listStack.push_back( pChild );
            }
        }
    }

    void SceneComponent::markTransformDirty()
    {
        if ( isInParallelTick() )
        {
            deferSelfCall( &SceneComponent::markTransformDirty );
            return;
        }

        if ( _pManager != nullptr )
            _pManager->getTransformHierarchy().notifyDirty();

        SceneComponent* pRoot = markSelfAndAncestorsDirty();
        if ( pRoot != nullptr && _pManager != nullptr )
            _pManager->getTransformHierarchy().queueDirtyRoot( pRoot );
        markDescendantsDirty();
    }

    void SceneComponent::syncAttachSerializeProperties( const ObjectSaveParams& params ) const
    {
        _attachOwner     = {};
        _attachOwnerID   = 0;
        _attachComponent = {};
        // 찾지 못한 참조는 지우지 않는다 — 여기서 비우면 부모가 아직 없는(쿠커는 씬 오브젝트를 하나씩 읽는다) · 프리팹이 없는 부모의
        // 자식이 저장할 때마다 연결을 잃는다. 다른 공간으로 옮겨 적을 때는 id 가 엉뚱한 오브젝트를 가리킬 수 있으니 이름만 남긴다.
        // 지금 부모가 있어도 남긴 참조가 먼저다. 둘째 씬 컴포넌트는 만들 때 primary 아래에 붙으므로(`GameObject::attachCreatedComponent`) 부모의 지역 id 가 바뀌어 풀지 못한
        // 부착은 primary 에 붙은 채 남는다 — 그 부모를 적으면 저장 한 번에 원래 부착 키가 사라진다. 붙이기 · 떼기가 남긴 참조를 지우므로 남아 있으면 그 뒤로 부모를 정한 적이 없다.
        if ( _unresolvedAttach != nullptr || _pParent == nullptr )
        {
            if ( _unresolvedAttach == nullptr )
                return;
            const SceneAttachReference& kept           = *_unresolvedAttach;
            const ObjectIDSpace         writtenIDSpace = ( params._pMapSavedID != nullptr ) ? ObjectIDSpace::Saved : ObjectIDSpace::Live;
            const bool                  bExternal      = kept._ownerName.empty() == false || kept._ownerID != 0;
            if ( bExternal && params._bOmitExternalParent )
                return;
            _attachOwner     = kept._ownerName;
            _attachOwnerID   = ( kept._idSpace == writtenIDSpace ) ? kept._ownerID : 0;
            _attachComponent = kept._componentKey;
            return;
        }

        GameObject& owner = _pParent->getOwner();

        const string parentKey = ComponentStableKey::makeKey( _pParent );
        if ( parentKey.empty() )
            return;

        // 같은 오브젝트 안의 부착은 소유자 칸을 비운다(= 자기). 자기 이름을 적으면 읽을 때 이름이 유일하게 바뀐(`Rig` → `Rig_2`)
        // 복제본 · 두 번째 프리팹 인스턴스가 이름으로 원본을 찾아 그 컴포넌트에 붙는다.
        if ( &owner == &getOwner() )
        {
            _attachComponent = hashed_string( parentKey.c_str() );
            return;
        }
        const bool bOmittedOwner = params._omitAttachToObjectID != 0 && owner.getObjectID() == params._omitAttachToObjectID;
        if ( params._bOmitExternalParent || bOmittedOwner )
            return;

        // 부모 id 를 저장할 id 로 옮긴다 — 핸들 PROPERTY 와 같은 규칙 하나(`ObjectSaveParams::getSavedObjectID`).
        _attachOwner = owner.getName();
        if ( params._attachOwnerNamePrefix.empty() == false )
        {
            const string_view ownerName = _attachOwner.view();
            if ( ownerName.substr( 0, params._attachOwnerNamePrefix.size() ) == params._attachOwnerNamePrefix )
            {
                const string_view inner = ownerName.substr( params._attachOwnerNamePrefix.size() );
                _attachOwner            = hashed_string( inner.data(), static_cast<uint32>( inner.size() ) );
            }
        }
        _attachOwnerID   = params.getSavedObjectID( owner.getObjectID() );
        _attachComponent = hashed_string( parentKey.c_str() );
    }

    SceneAttachReference SceneComponent::getLoadedAttachReference() const
    {
        SceneAttachReference reference{};
        reference._ownerName    = _attachOwner;
        reference._ownerID      = _attachOwnerID;
        reference._componentKey = _attachComponent;
        return reference;
    }

    void SceneComponent::keepUnresolvedAttach( const SceneAttachReference& reference )
    {
        _unresolvedAttach = make_unique<SceneAttachReference>( reference );
    }

} // namespace sw
