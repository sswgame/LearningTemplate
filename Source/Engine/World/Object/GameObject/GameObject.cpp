#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/AABB.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/IDestroyHandler.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagComponent.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectRegistry.h"
#include "Engine/World/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"

#include "sw/config/ScriptReadMembers/GameObject.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        const TagContainer s_emptyTags{};

        struct GameObjectInternal
        {
            /** @brief 계층을 걷는 스택의 인라인 칸 수입니다. 보통 계층의 한 번 걷기는 힙을 건드리지 않는다. */
            static constexpr size_t kInlineHierarchyStack = 16;
        };

        /** @brief 이 스레드에서 진행 중인 컴포넌트 ID 복원입니다. `GameObject::ScopedComponentIDRestore` 가 채우고 되돌립니다. */
        struct ComponentIDRestoreState
        {
            const GameObject*     _pTarget{ nullptr };
            const ObjectIdentity* _pIdentity{ nullptr };
            size_t                _cursor{ 0 }; ///< 목록에서 다음에 볼 위치
        };
        thread_local ComponentIDRestoreState t_componentIDRestore{};

        /**
         * @brief @p pOwner 에 붙는 타입 정규 이름 @p typeFullyQualifiedName 컴포넌트가 복원할 원래 ID 를 가져갑니다. 복원 중이 아니거나 목록에 없으면 false 를 반환합니다.
         * @details 커서부터 앞으로 찾아 타입이 같은 첫 항목을 가져간다. 목록과 다른 컴포넌트가 끼어들어도(생성 중에 다른
         *          컴포넌트를 스스로 붙이는 타입 등) 그 하나만 새 ID 를 받고 나머지 순서는 어긋나지 않는다.
         *          정규 이름으로 맞춘다. 짧은 이름이면 이름이 같은 다른 타입이 id 를 가져가 타입 핸들이 다른 타입을 가리킨다. 빈 정규 이름은 맞추지 않는다.
         */
        bool takeRestoredComponentID( const GameObject* pOwner, const hashed_string& typeFullyQualifiedName, uint64& outComponentID )
        {
            ComponentIDRestoreState& state = t_componentIDRestore;
            if ( typeFullyQualifiedName.empty() )
                return false;
            if ( state._pIdentity == nullptr || state._pTarget != pOwner )
                return false;

            const vector<ObjectIdentity::ComponentEntry>& listEntry = state._pIdentity->_listComponent;
            for ( size_t entryIndex = state._cursor; entryIndex < listEntry.size(); ++entryIndex )
            {
                if ( listEntry[entryIndex]._typeFullyQualifiedName != typeFullyQualifiedName )
                    continue;
                state._cursor  = entryIndex + 1;
                outComponentID = listEntry[entryIndex]._componentID;
                return outComponentID != 0;
            }
            return false;
        }
    } // namespace

    // 오브젝트는 수천 개가 풀(16 B 단위 블록)에서 나온다. 필드 크기 합을 정렬로 올린 값을 넘으면 필드 사이에 패딩이 생긴 것이다(블록이 한 단계 커진다).
    static_assert( sizeof( GameObject ) <=
                       ( sizeof( uint64 ) + sizeof( hashed_string ) + sizeof( GameObjectManager* ) + sizeof( atomic<bool> ) * 4 + sizeof( uint32 ) +
                         sizeof( small_vector<Component*, 4> ) + sizeof( atomic<Component*> ) + sizeof( unique_ptr<GameObjectEvents> ) + sizeof( TickItemList ) +
                         sizeof( uint32 ) * TickRegistry::kGroupCount + sizeof( uint32 ) + sizeof( atomic<uint8> ) + sizeof( bool ) + sizeof( uint32 ) + sizeof( bool ) + sizeof( uint16 ) * 2 + alignof( GameObject ) - 1 ) /
                           alignof( GameObject ) * alignof( GameObject ),
                   "GameObject has padding between fields (or a field was added without adding its size here)" );

    GameObject::TickState::TickState()
        : _listItem{}
        , _arrEntryIndex{ TickRegistry::kNotInList, TickRegistry::kNotInList, TickRegistry::kNotInList, TickRegistry::kNotInList }
        , _prerequisiteCount{ 0 }
        , _bDirty{ SW_FALSE }
        , _clock{ SceneTimeClocks::kInheritClock }
    {
    }

    bool GameObject::TickState::hasItemInGroup( uint8 group ) const
    {
        return VectorUtil::findIf( _listItem, [group]( const TickItem& item )
        { return item._group == group; } ) != nullptr;
    }

    GameObject::GameObject()
        : GameObject( hashed_string( GameObject::kDefaultName ) )
    {
    }

    GameObject::GameObject( const hashed_string& name )
        : _objectID{ 0 }
        , _name{ name }
        , _pOwnerManager{ nullptr }
        , _bIsActiveInHierarchy{ true }
        , _bIsPendingDestroy{ false }
        , _bRenderHidden{ false }
        , _managerIndex{ constant::invalid_index::kUint32 }
        , _componentStore{}
        , _pEvents{}
        , _tickState{}
        , _bKeptWhenParentDestroyed{ SW_FALSE }
        , _bBeingDestroyed{ SW_FALSE }
        , _bTransient{ SW_FALSE }
        , _bAlwaysLoaded{ SW_FALSE }
        , _handleGeneration{ 0 }
    {
    }

    /**
     * @brief 게임 오브젝트 소멸자입니다. 부모 계층 연결을 해제하고 소유 컴포넌트를 파괴합니다.
     */
    GameObject::~GameObject()
    {
        // 지금부터 컴포넌트를 붙이지 않는다. 아래 해체 콜백이 붙이면 비운 목록에 남아 파괴되지 않는다(`allocateComponentStorage`).
        _bBeingDestroyed = true;
        // 자기를 부모에서 뗀다. 자식은 씬 컴포넌트가 파괴될 때 떨어지고 있던 자리에 남는다(`~SceneComponent`).
        detachFromParent();

        clearComponents();
        SW_ASSERT( _listComponent.empty() );

        // 검증 결과는 이 오브젝트가 출처다. 오브젝트와 함께 사라진다(파괴 · 씬 언로드 · 매니저 소멸이 모두 여기를 지난다). 배포에는 결과 표가 없다.
        ObjectValidation::removeGameObjectIssues( _pOwnerManager, _objectID );
    }

    GameObjectEvents& GameObject::getOrCreateEvents()
    {
        if ( _pEvents == nullptr )
            _pEvents = make_unique<GameObjectEvents>();
        return *_pEvents;
    }

    const TypeInfo* GameObject::getTypeInfo() const
    {
        return StaticType();
    }

    /**
     * @brief 게임플레이가 시작될 때 소유한 컴포넌트마다 onBeginPlay 를 한 번 부릅니다(이미 시작한 것과 삭제 대기 중인 것은 건너뜁니다).
     */
    void GameObject::beginPlay()
    {
        // 인덱스로 순회한다. onBeginPlay 가 컴포넌트를 붙이면(`addTag` 가 TagComponent 를) 목록이 자라고, 인라인 슬롯 네 개를 넘으면 힙으로
        // 옮겨 가 범위 for 의 반복자가 해제된 메모리를 읽는다. 크기는 매번 다시 읽는다. 새로 붙은 것도 순회한다. 활성 여부와 무관하다(짝은 비트가 맞춘다).
        // NOLINTNEXTLINE(modernize-loop-convert): 위 까닭으로 색인으로 돈다
        for ( size_t compIndex = 0; compIndex < _listComponent.size(); ++compIndex )
        {
            Component* pComp = _listComponent[compIndex];
            if ( pComp != nullptr )
                pComp->dispatchBeginPlay();
        }
    }

    /**
     * @brief 게임플레이가 끝날 때 시작했던 컴포넌트마다 onEndPlay 를 한 번 부릅니다.
     */
    void GameObject::endPlay()
    {
        // NOLINTNEXTLINE(modernize-loop-convert): `beginPlay` 와 같다 — onEndPlay 가 컴포넌트를 붙여 목록이 자라도 색인은 유효하다
        for ( size_t compIndex = 0; compIndex < _listComponent.size(); ++compIndex )
        {
            Component* pComp = _listComponent[compIndex];
            if ( pComp != nullptr )
                pComp->dispatchEndPlay();
        }
    }

    void GameObject::onPropertyChanged( PropertyName /*propertyName*/ )
    {
        // 인스펙터는 `_bActive` 를 세터가 아니라 멤버에 직접 쓴다. setActive 가 해 주던 계층 전파를
        // 여기서 해 줘야 자식들의 isActiveInHierarchy 가 따라온다. 렌더 더티도 그 안에서 표시된다.
        refreshActiveInHierarchy();
    }

    bool GameObject::isDestroyed() const
    {
        const IDestroyHandler* pHandler = findTickSafeInterface<IDestroyHandler>();
        return isPendingDestroy() || ( pHandler != nullptr && pHandler->isDestroyHeld() );
    }

    bool GameObject::tryMarkPendingDestroy()
    {
        // 컴포넌트를 먼저 표시한다(헤더 설명). 이미 표시된 것은 건너뛰는 `forEachComponent` 라 두 번째 호출은 아무것도 하지 않는다.
        forEachComponent( []( Component* pComp )
        { pComp->markPendingDestroy(); } );
        return _bIsPendingDestroy.exchange( true, std::memory_order_acq_rel ) == false;
    }

    /**
     * @brief 게임 오브젝트 이름을 바꾸고 GameObjectManager 의 이름 검색 인덱스를 갱신합니다.
     */
    void GameObject::setName( const hashed_string& name )
    {
        // 틱 중이면 틱 뒤로 미룬다. 다른 워커가 이 이름을 읽고(`getName`), 이름 테이블은 매니저의 것이기 때문이다. addTag, setActive 와 같다.
        // 지금 이름과 견주기 전에 미룬다 — 앞서 미룬 다른 이름(A → B → A)이 큐에 있으면 마지막 요청을 잃는다.
        if ( deferIfMutationFrozen( [name]( GameObject& self )
        { self.setName( name ); } ) )
            return;
        // 철자까지 같을 때만 할 일이 없다. `==` 는 대소문자를 무시하므로(FName) 그것으로 비교하면 `hero` → `Hero` 가 아무 일도 하지 않게 된다.
        if ( name.isEqual( _name, TextCase::Exact ) )
            return;

        const hashed_string oldName = _name;
        _name                       = name;
        if ( _pOwnerManager != nullptr )
            _pOwnerManager->notifyNameChanged( this, oldName, name );
    }

    /**
     * @brief 로컬 활성 상태를 바꾸고 계층 활성을 자손까지 다시 맞춥니다. 틱 중이면 틱 뒤로 미룹니다.
     */
    void GameObject::setActive( bool bActive )
    {
        // 틱 중(병렬 onTick 에서 시퀀서가 대상을 켜고 끄는 경우)이면 다른 오브젝트의 계층 상태를 워커가 쓰지 않게 틱 뒤로 미룬다. addTag 와 같다.
        if ( deferIfMutationFrozen( [bActive]( GameObject& self )
        { self.setActive( bActive ); } ) )
            return;

        // 컴포넌트의 자기 비트는 건드리지 않는다. 이 비트를 소유 컴포넌트마다 복사하면 꺼 둔 컴포넌트가 오브젝트를 껐다 켤 때
        // 다시 켜진다(로드, 되돌리기, 시퀀서 트랙, 에디터 계층 토글마다). `Component::isActiveInHierarchy` 가 이미 소유 오브젝트의 계층 활성을
        // 함께 본다. 유니티의 SetActive 와 enabled 를 나눈 것과 같다. 같은 값이어도 계층은 다시 맞춘다(로드가 그것에 기댄다).
        _bActive.store( bActive, std::memory_order_relaxed );
        onPropertyChanged( SW_PROPERTY_NAME( GameObject, _bActive ) );
    }

    bool GameObject::tryGetWorldBox( AABB& outBox ) const
    {
        bool bAny = false;
        for ( Component* pComp : _listComponent )
        {
            const bool bSkipInactiveComponent = pComp == nullptr || pComp->isPendingDestroy() || pComp->isSceneComponent() == false || pComp->isActiveSelf() == false;
            if ( bSkipInactiveComponent )
                continue;
            AABB componentBox{};
            if ( static_cast<const SceneComponent*>( pComp )->tryGetWorldBox( componentBox ) == false )
                continue;
            outBox = bAny ? outBox.unionWith( componentBox ) : componentBox;
            bAny   = true;
        }
        return bAny;
    }

    GameObjectManager* GameObject::getMutableManager() const
    {
        // 틱 본문은 쓰기 가능한 매니저를 꺼내지 않는다 — 읽기는 `TickContext::getManager`(const), 쓰기는 틱 뒤 작업 · const 매니저의 명령 버퍼.
        // 언리얼 Mass 가 처리기 실행 컨텍스트 밖의 쓰기 접근을 검사하는(FMassExecutionContext 의 접근 요구 검증) 자리다 — 형식(const)이 막지 못하는 우회(멤버에 둔 오브젝트 포인터)를 실행에서 잡는다.
        // 어긴 자리를 이름으로 남긴다 — 부른 쪽이 게임 모듈(그림자 복사본)이면 스택에 기호가 없다.
        const GameObject* const pTicking = StructuralChangeBuffer::getTickingObject();
        SW_LOG_ASSERT( pTicking == nullptr, "getMutableManager on '%#' while '%#' ticks - read through getManager() and defer writes (TickContext::deferPostTickOnComponent)",
                       getName().c_str(), pTicking != nullptr ? pTicking->getName().c_str() : "" );
        return _pOwnerManager;
    }

    void GameObject::assertParallelTickRead() const
    {
        // 표지는 틱 디스패치가 건다(`TickThreadState`). Main 모드(게임 스레드에서 차례로)는 같은 순간 쓰는 워커가 없어 걸지 않는다.
        const TickThreadState& threadState = StructuralChangeBuffer::getThreadState();
        const uint8            group       = threadState._parallelTickGroup;
        const bool             bOtherRead  = group != TickThreadState::kNoParallelTick && threadState._pTickingObject != nullptr && threadState._pTickingObject != this;
        if ( bOtherRead == false )
            return;
        // 그룹 사이는 장벽이다 — 이 오브젝트가 지금 그룹에서 틱하지 않으면 같은 순간 쓰는 워커가 없다(항목 목록은 틱 전에만 다시 짓는다).
        SW_LOG_ASSERT( _tickState.hasItemInGroup( group ) == false,
                       "'%#' looks up a component of '%#', which ticks in the same parallel tick group - read tick-safe types through TickContext::readOther, others in a post-tick task",
                       threadState._pTickingObject->getName().c_str(), getName().c_str() );
    }

    bool GameObject::attachToParent( GameObject* pParent, AttachRule rule )
    {
        if ( pParent == nullptr )
            return false;

        // 미루기 전에 거른다. 미룬 일은 자기 매니저로 부모를 다시 찾으므로 다른 매니저의 부모는 그때 조용히 사라지고, 순환은 그때야
        // 실패하는데 이 호출은 이미 true 를 반환한 뒤다. 붙이는 쪽의 나머지 규칙은 `SceneComponent::canAttachTo` 가 본다.
        // 틱 중에도 붙는다(계층 변경 큐) — 매니저는 멤버로 바로 잡는다(`getMutableManager` 의 틱 단언은 틱 본문용이다).
        GameObjectManager* pManager = _pOwnerManager;
        if ( pParent->_pOwnerManager != pManager || pParent->isDescendantOf( this ) )
        {
            SW_LOG_WARNING_ID( "GameObject.AttachToParentCannotBecomeParent", "attachToParent: '%#' cannot become the parent of '%#' (another scene, or its own descendant)", pParent->getName().c_str(),
                               getName().c_str() );
            return false;
        }
        if ( pManager != nullptr && pManager->isStructuralMutationFrozen() )
        {
            const uint64 childID  = _objectID;
            const uint64 parentID = pParent->getObjectID();
            pManager->deferHierarchyChange( [pManager, childID, parentID, rule]
            {
                GameObject* pChildObject  = pManager->findGameObjectByID( childID );
                GameObject* pParentObject = pManager->findGameObjectByID( parentID );
                // 미루기 전에 붙일 수 있는지 확인했다(`canAttachTo`). 그사이 부모가 죽어 가면 붙지 않는다.
                if ( pChildObject != nullptr && pParentObject != nullptr )
                    (void)pChildObject->attachToParent( pParentObject, rule ); // 거부는 미루기 전에 걸렀다. 남는 실패는 부모가 사라진 경우뿐이다
            } );
            return true;
        }
        // 이미 그 부모인지는 미룬 뒤에 본다 — 틱 중 떼기 → 다시 붙이기에서 아직 붙어 있다고 버리면 미룬 떼기만 남는다.
        if ( getParent() == pParent )
            return true;

        SceneComponent* pChildSc = getPrimarySceneComponent();
        if ( pChildSc == nullptr )
            return false;

        SceneComponent* pParentSc = pParent->getPrimarySceneComponent();
        if ( pParentSc == nullptr )
            return false;

        // 계층 활성은 `attachToComponent` 가 그 자리에서 맞춘다.
        return pChildSc->attachToComponent( pParentSc, rule );
    }

    void GameObject::detachFromParent( AttachRule rule )
    {
        GameObjectManager* pManager = _pOwnerManager; // 틱 중에도 뗀다(계층 변경 큐) — `attachToParent` 와 같이 `getMutableManager` 의 틱 단언을 지나지 않는다
        if ( pManager != nullptr && pManager->isStructuralMutationFrozen() )
        {
            const uint64 childID = _objectID;
            pManager->deferHierarchyChange( [pManager, childID, rule]
            {
                GameObject* pChildObject = pManager->findGameObjectByID( childID );
                if ( pChildObject != nullptr )
                    pChildObject->detachFromParent( rule );
            } );
            return;
        }

        // 계층 활성은 분리하는 함수(`detachFromParentImmediate`)가 맞춘다.
        SceneComponent* pChildSc = getPrimarySceneComponent();
        if ( pChildSc != nullptr )
            pChildSc->detachFromComponent( rule );
    }

    void GameObject::setSiblingOrder( uint32 siblingOrder )
    {
        if ( _siblingOrder == siblingOrder )
            return;
        _siblingOrder = siblingOrder;
        if ( _pOwnerManager != nullptr )
            _pOwnerManager->notifyStructureChanged();
    }

    GameObject* GameObject::getParent() const
    {
        SceneComponent* pSceneComp = getPrimarySceneComponent();
        if ( pSceneComp == nullptr )
            return nullptr;
        SceneComponent* pParentComp = pSceneComp->getParent();
        if ( pParentComp == nullptr )
            return nullptr;
        return &pParentComp->getOwner();
    }

    uint16 GameObject::getTimeClock() const
    {
        for ( const GameObject* pObject = this; pObject != nullptr; pObject = pObject->getParent() )
        {
            if ( pObject->_tickState._clock != SceneTimeClocks::kInheritClock )
                return pObject->_tickState._clock;
        }
        return SceneTimeClocks::kDefaultGroupClock;
    }

    float32 GameObject::computeTimeScale() const
    {
        if ( _pOwnerManager == nullptr )
            return 1.0f;
        const SceneTimeClocks& clocks = static_cast<const GameObjectManager*>( _pOwnerManager )->getTimeClocks();
        return clocks.getRelativeScale( getTimeClock() );
    }

    float32 GameObject::computePhysicsTimeScale() const
    {
        return MathUtil::min( computeTimeScale(), 1.0f );
    }

    bool GameObject::isSteppedOut() const
    {
        return _pOwnerManager != nullptr && static_cast<const GameObjectManager*>( _pOwnerManager )->getTimeClocks().isSteppedOut( getTimeClock() );
    }

    void GameObject::refreshActiveInHierarchy()
    {
        // 자손으로는 명시적 스택으로 내려간다. 재귀면 깊이가 계층 깊이라 깊은 계층에서 스택이 넘친다(`SceneComponent::markDescendantsDirty` 와 같다).
        small_vector<GameObject*, GameObjectInternal::kInlineHierarchyStack> listStack;
        listStack.push_back( this );
        while ( listStack.empty() == false )
        {
            GameObject* const pObject = listStack.back();
            listStack.pop_back();

            bool        bParentActive = true;
            GameObject* pParent       = pObject->getParent();
            if ( pParent != nullptr )
                bParentActive = pParent->isActiveInHierarchy();

            const bool bActiveInHierarchy = bParentActive && pObject->isActiveSelf();
            const bool bWasActive         = pObject->_bIsActiveInHierarchy.exchange( bActiveInHierarchy, std::memory_order_relaxed );

            // 값이 그대로면 그 아래로 내려가지 않는다. 자식의 값은 부모의 값과 자기 비트로만 정해지므로 자손도 그대로다. 항상 서브트리 전체를 걸으면
            // 병합, 파괴, 해체처럼 오브젝트마다 부르는 곳에서 깊은 계층이 O(N · 깊이)가 된다. 부모가 바뀌는 모든 곳이 그 자리에서
            // 이 함수를 부른다(`SceneComponent` 의 붙이기, 떼기, primary 교체).
            if ( bWasActive == bActiveInHierarchy )
                continue;

            // 틱 목록은 켜진 오브젝트만 가진다(`TickRegistry`. 언리얼과 유니티처럼 꺼진 것은 목록에서 뺀다). 다음 틱 전에 항목을 넣거나 뺀다.
            // 틱 항목이 없는 오브젝트는 목록에 항목이 없으니 알릴 것도 없다(깊은 계층을 켜고 끌 때 오브젝트마다 잠금을 잡지 않는다). 항목이 막
            // 생겨 아직 만들어지지 않았다면 그 오브젝트는 이미 표시되어 있고, 다시 만들 때 현재의 활성을 읽는다.
            if ( pObject->_tickState._listItem.empty() == false )
                pObject->markTickOrderDirty();

            // 이 값이 곧 렌더 스냅샷의 포함 여부다. 자기 컴포넌트에만 알린다. 메시가 자기 슬롯을 더티로 표시한다. 프리미티브 집합 세대를
            // 올리면 메시 하나 없는 오브젝트(라이트, 트리거)를 켜고 꺼도 GPUScene 이 전체를 다시 모은다.
            for ( Component* pComp : pObject->_listComponent )
            {
                if ( pComp != nullptr )
                    pComp->onOwnerActiveInHierarchyChanged();
            }

            // 자식 오브젝트는 primary 가 아닌 씬 컴포넌트(소켓)에도 붙는다. 자식의 부모는 "자기 primary 가 붙은 컴포넌트의 소유자"다. 그래서
            // primary 만이 아니라 자기 씬 컴포넌트 전부의 자식을 본다. primary 의 자식만 보면 소켓에 붙은 무기가 캐릭터를 꺼도
            // 켜진 채다(틱하고 그려진다). 이 걷기는 계층을 바꾸지 않으므로 자식 목록을 복사하지 않는다.
            const size_t firstChild = listStack.size();
            for ( Component* pOwnComp : pObject->_listComponent )
            {
                const bool bSkipNonSceneComponent = pOwnComp == nullptr || pOwnComp->isPendingDestroy() || pOwnComp->isSceneComponent() == false;
                if ( bSkipNonSceneComponent )
                    continue;
                for ( SceneComponent* pChildComp : static_cast<SceneComponent*>( pOwnComp )->getChildren() )
                {
                    GameObject* pChildObject = ( pChildComp != nullptr ) ? &pChildComp->getOwner() : nullptr;
                    if ( pChildObject != nullptr && pChildObject != pObject )
                        listStack.push_back( pChildObject );
                }
            }
            std::reverse( listStack.begin() + static_cast<ptrdiff_t>( firstChild ), listStack.end() ); // 형제는 붙은 순서대로 알린다(재귀일 때와 같은 차례)
        }
    }

    GameObject* GameObject::findChildObjectAttachedTo( const SceneComponent* pChildComp ) const
    {
        if ( pChildComp == nullptr )
            return nullptr;
        GameObject& owner = pChildComp->getOwner();
        // 같은 오브젝트 안의 부착은 자식 오브젝트가 아니다. 한 GameObject 의 SceneComponent 를
        // 다른 SceneComponent 에 붙이는 것은 정상적인 구성인데(`ObjectStateBatch::finish` 가
        // 복원까지 한다), 그러면 그 자식 컴포넌트의 owner 는 자기 자신이라 거르지 않으면 **자신이
        // 자기 자식으로** 나와 `refreshActiveInHierarchy` 가 무한 재귀해 스택을 넘긴다.
        if ( &owner == this )
            return nullptr;
        // 자식 오브젝트는 primary 가 우리에게 붙은 오브젝트다(`getParent` 의 정의). 다른 씬 컴포넌트만 붙인 오브젝트는 자식이 아니고,
        // 이렇게 가려야 한 오브젝트가 두 번 나오지 않는다.
        return ( owner.getPrimarySceneComponent() == pChildComp ) ? &owner : nullptr;
    }

    template <typename TVisitor>
    bool GameObject::visitChildObjects( TVisitor&& visitor ) const
    {
        // primary 만이 아니라 자기 씬 컴포넌트 전부의 자식을 본다. 소켓(primary 가 아닌 씬 컴포넌트)에 붙은 오브젝트도 자식이다
        // (`getParent` 와 `refreshActiveInHierarchy` 도 그렇게 본다). primary 의 자식만 보면 `destroyGameObject( 캐릭터 )` 가
        // 소켓에 붙은 무기를 남기고, 그 무기는 루트가 되어 계속 틱하고 그려진다. 파괴 대기 컴포넌트의 자식도 본다(활성 전파 `refreshActiveInHierarchy` 만 건너뛴다).
        for ( Component* pOwnComp : _listComponent )
        {
            if ( pOwnComp == nullptr || pOwnComp->isSceneComponent() == false )
                continue;
            for ( SceneComponent* pChildComp : static_cast<SceneComponent*>( pOwnComp )->getChildren() )
            {
                GameObject* pChildObject = findChildObjectAttachedTo( pChildComp );
                if ( pChildObject != nullptr && visitor( *pChildObject ) )
                    return true;
            }
        }
        return false;
    }

    void GameObject::setTimeClock( const uint16 clock )
    {
        const uint16 before = getTimeClock();
        _tickState._clock   = clock;
        if ( getTimeClock() != before )
            markTimeClockDirty(); // 풀 효과는 낼 때마다 같은 값을 다시 정한다 — 바뀔 때만 다시 짓는다
    }

    void GameObject::notifyParentChanged( const ParentChangeKey& /*key*/, const uint16 clockBefore )
    {
        refreshActiveInHierarchy();
        if ( getTimeClock() != clockBefore )
            markTimeClockDirty();
    }

    void GameObject::markTimeClockDirty()
    {
        small_vector<GameObject*, GameObjectInternal::kInlineHierarchyStack> listStack;
        listStack.push_back( this );
        while ( listStack.empty() == false )
        {
            GameObject* const pObject = listStack.back();
            listStack.pop_back();
            // 항목이 없는 오브젝트는 다시 지을 것이 없다(`refreshActiveInHierarchy` 와 같은 까닭).
            if ( pObject->_tickState._listItem.empty() == false )
                pObject->markTickOrderDirty();
            (void)pObject->visitChildObjects( [&listStack]( GameObject& child )
            {
                if ( child._tickState._clock == SceneTimeClocks::kInheritClock )
                    listStack.push_back( &child );
                return false;
            } );
        }
    }

    void GameObject::getChildren( vector<GameObject*>& outListChild ) const
    {
        outListChild.clear();
        (void)visitChildObjects( [&outListChild]( GameObject& child )
        {
            outListChild.push_back( &child );
            return false;
        } );
    }

    bool GameObject::hasChildren() const
    {
        return visitChildObjects( []( GameObject& )
        { return true; } );
    }

    bool GameObject::isDescendantOf( const GameObject* pAncestor ) const
    {
        if ( pAncestor == nullptr )
            return false;
        const GameObject* pCurrent = this;
        while ( pCurrent != nullptr )
        {
            if ( pCurrent == pAncestor )
                return true;
            pCurrent = pCurrent->getParent();
        }
        return false;
    }

    SceneComponent* GameObject::getPrimarySceneComponent() const
    {
        return _componentStore.findPrimaryScene( _listComponent );
    }

    optional<float3> GameObject::findWorldPosition() const
    {
        const SceneComponent* pScene = getPrimarySceneComponent();
        if ( pScene == nullptr )
            return nullopt;
        return pScene->getWorldPosition();
    }

    void GameObject::addTag( TagID tag )
    {
        if ( deferIfMutationFrozen( [tag]( GameObject& self )
        { self.addTag( tag ); } ) )
            return;

        TagComponent* pTagComp = getComponent<TagComponent>();
        if ( pTagComp == nullptr )
            pTagComp = addComponent<TagComponent>();
        if ( pTagComp != nullptr )
            pTagComp->addTag( tag );
    }

    void GameObject::removeTag( TagID tag )
    {
        if ( deferIfMutationFrozen( [tag]( GameObject& self )
        { self.removeTag( tag ); } ) )
            return;

        TagComponent* pTagComp = getComponent<TagComponent>();
        if ( pTagComp != nullptr )
            pTagComp->removeTag( tag );
    }

    const TagContainer& GameObject::getTags() const
    {
        // 태그 쓰기는 틱 중이면 틱 뒤로 미뤄지므로(`addTag`) 병렬 틱의 남 읽기도 된다 — 병렬 틱 검사 없는 찾기다.
        const TagComponent* pTagComp = findComponentOfType<TagComponent>();
        if ( pTagComp == nullptr )
            return s_emptyTags;
        return pTagComp->getTags();
    }

    size_t GameObject::getComponentCount() const
    {
        size_t count = 0;
        forEachComponent( [&count]( Component* )
        { ++count; } );
        return count;
    }

    Component* GameObject::findComponentByTypeName( const hashed_string& typeName ) const
    {
#if defined( SW_DO_CHECKS )
        assertParallelTickRead();
#endif
        if ( typeName.empty() )
            return nullptr;
        // 타입이 먼저다. 이름은 타입이 아니다. 같은 이름의 타입이 없을 때만 컴포넌트 이름을 본다.
        Component* const pTyped = ComponentStore::findFirstLive<Component>( _listComponent, [&typeName]( Component* pComp )
        {
            const TypeInfo* pTypeInfo = pComp->getTypeInfo();
            return pTypeInfo != nullptr && pTypeInfo->_name == typeName ? pComp : nullptr;
        } );
        if ( pTyped != nullptr )
            return pTyped;
        return ComponentStore::findFirstLive<Component>( _listComponent, [&typeName]( Component* pComp )
        { return pComp->getComponentName() == typeName ? pComp : nullptr; } );
    }

    bool GameObject::isComponentMutationFrozen() const
    {
        return _pOwnerManager != nullptr && _pOwnerManager->isStructuralMutationFrozen();
    }

    bool GameObject::isComponentDestroyDeferred() const
    {
        return _pOwnerManager != nullptr && _pOwnerManager->isComponentDestroyDeferred();
    }

    GameObject::ComponentStore::Slot GameObject::allocateComponentStorage( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment )
    {
        if ( _pOwnerManager == nullptr )
            return ComponentStore::Slot{};
        if ( _bBeingDestroyed )
        {
            SW_LOG_ERROR_ID( "GameObject.CannotAddComponentWhile", "Cannot add component '%#' to '%#' while it is being destroyed", pTypeInfo != nullptr ? pTypeInfo->_name.c_str() : "?", getName().c_str() );
            return ComponentStore::Slot{};
        }
        return ComponentStore::allocateSlot( *_pOwnerManager, pTypeInfo, typeSize, alignment );
    }

    void GameObject::attachCreatedComponent( Component* pComp, const ComponentStore::AttachParams& params )
    {
        _componentStore.attach( *this, *_pOwnerManager, _listComponent, pComp, params );
        // 틱에 참여하는 컴포넌트만 이 오브젝트의 틱 항목을 다시 만들게 한다. 메시와 태그 같은 것은 틱과 무관하다.
        if ( pComp->hasTickJobs() )
            markTickOrderDirty();
    }

    GameObject::ComponentStore::ComponentStore()
        : _pPrimaryScene{ nullptr }
    {
    }

    SceneComponent* GameObject::ComponentStore::findPrimaryScene( const ComponentList& listComponent ) const
    {
        Component* pCached = _pPrimaryScene.load( std::memory_order_relaxed );
        if ( pCached != nullptr && pCached->isPendingDestroy() == false )
            return static_cast<SceneComponent*>( pCached );

        // 캐시가 비었거나 죽었다. 살아 있는 첫 씬 컴포넌트를 목록에서 찾아 기록한다(리플렉션 캐스트 없이 플래그 비트로 찾는다).
        Component* const pFound = findFirstLive<Component>( listComponent, []( Component* pComp )
        { return pComp->isSceneComponent() ? pComp : nullptr; } );
        _pPrimaryScene.store( pFound, std::memory_order_relaxed );
        return static_cast<SceneComponent*>( pFound );
    }

    GameObject::ComponentStore::Slot GameObject::ComponentStore::allocateSlot( GameObjectManager& manager, const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment )
    {
        Slot slot{};
        // 타입마다 항목(풀과 버킷) 하나다. 파괴가 그 풀로 돌아간다(`Component::_pPoolEntry`). 항목을 만들 수 없는 타입(리플렉션 없음)은 힙에서 잡는다.
        if ( pTypeInfo != nullptr )
        {
            slot._pPoolEntry = manager.getOrCreateComponentPoolEntry( pTypeInfo, typeSize, alignment );
            if ( slot._pPoolEntry != nullptr )
                slot._pMemory = slot._pPoolEntry->_pool.allocate();
        }
        if ( slot._pMemory == nullptr )
        {
            // 힙 길도 정렬을 지킨다(`Memory::free` 하나로 푼다)
            slot._pPoolEntry = nullptr;
            slot._pMemory    = Memory::allocateAligned( typeSize, alignment );
        }
        return slot;
    }

    void GameObject::ComponentStore::attach( GameObject& owner, GameObjectManager& manager, ComponentList& inoutListComponent, Component* pComp, const AttachParams& params )
    {
        // id 는 매니저의 번호 공간(`ObjectIDAllocatorSubsystem` — 엔진의 씬들이 나눠 쓴다)이 준다. 상태를 되돌리는 로드 중이면 원래 ID 를 복원하고 공간을 그 뒤로 민다.
        // 다른 일(이름 · 등록)보다 먼저여야 그 안에서 잡는 핸들(서브틱 등)도 이 ID 로 잡힌다.
        uint64                      restoredComponentID    = 0;
        const TypeInfo* const       pTypeInfo              = params._pTypeInfo;
        const hashed_string         typeFullyQualifiedName = pTypeInfo != nullptr ? pTypeInfo->_fullyQualifiedName : hashed_string{};
        ObjectIDAllocatorSubsystem& idSpace                = manager.getObjectIDAllocator();
        pComp->_componentID                                = takeRestoredComponentID( &owner, typeFullyQualifiedName, restoredComponentID ) ? idSpace.reserveComponentID( restoredComponentID ) : idSpace.allocateComponentID();

        // 주 틱의 기본은 "onTick 을 오버라이드했는가"다(유니티의 Update). 오버라이드한 타입은 생성자의 값(기본은 켜짐, 끄면 꺼짐)을 그대로 둔다.
        if ( params._bOverridesTick == false )
            pComp->_bCanEverTick = SW_FALSE;
        pComp->_tickGroup    = params._tickGroup;
        pComp->_tickInterval = params._tickInterval;
        pComp->_pPoolEntry   = params._pPoolEntry;
        pComp->_pTypeInfo    = pTypeInfo; // 타입은 여기서 한 번 정해진다. 이름(아래)은 타입과 무관하다

        const hashed_string typeKey = pTypeInfo != nullptr ? pTypeInfo->_name : hashed_string{};
        pComp->setComponentName( typeKey );

        // 삭제 예정 오브젝트에 붙으면 삭제 예정으로 시작한다(목록 · 버킷에 넣기 전에). "삭제 예정 오브젝트의 컴포넌트는 삭제 예정" 이라
        // 순회가 컴포넌트만 본다(`isPendingDestroy` 설명). 오브젝트를 파괴할 때 함께 해체되므로 지연 파괴 목록에는 넣지 않는다.
        if ( owner.isPendingDestroy() )
            pComp->markPendingDestroy();
        inoutListComponent.push_back( pComp );
        // 오브젝트 목록에 넣는 바로 그 시점에 매니저의 타입별 목록(버킷)에도 넣는다. `onRegister` 안에서 씬을 찾는 코드가 둘 중 어느 순회로든 같은 답을 받는다.
        manager.registerTypedComponent( pComp );
        manager.notifyStructureChanged();
        if ( pComp->isSceneComponent() && _pPrimaryScene.load( std::memory_order_relaxed ) == nullptr )
            _pPrimaryScene.store( pComp, std::memory_order_relaxed );
        // 엔진 장부(트랜스폼 계층)는 지금 넣고, 어느 레지스트리에 들어갈지(`onRegister`)는 컴포넌트가 안다 — 씬을 짓는 배치 안이면 매니저가 배치 끝까지 미룬다.
        if ( pComp->isSceneComponent() )
            static_cast<SceneComponent*>( pComp )->linkToManager( manager );
        manager.registerComponent( *pComp );
        // 둘째 씬 컴포넌트부터는 primary 에 붙인다. 오브젝트의 루트는 하나다(언리얼의 RootComponent). 루트로 두면 월드 원점에 놓여
        // 오브젝트를 옮겨도 콜라이더와 메시가 따라오지 않는다.
        // 상태 읽기는 이 뒤에 저장된 부착(소켓, 다른 오브젝트)으로 다시 붙이고, 부착이 비어 있으면 이대로 둔다.
        Component* pPrimary            = _pPrimaryScene.load( std::memory_order_relaxed );
        const bool bAttachUnderPrimary = pComp->isSceneComponent() && pPrimary != nullptr && pPrimary != pComp;
        if ( bAttachUnderPrimary )
        {
            if ( static_cast<SceneComponent*>( pComp )->attachToComponent( static_cast<SceneComponent*>( pPrimary ) ) == false )
                SW_LOG_WARNING_ID( "GameObject.SecondSceneComponentCould", "'%#': a second scene component could not be put under the primary - it stays a root", owner.getName().c_str() );
        }
        // 월드가 플레이 중이면 다음 틱 단계에서 onBeginPlay 를 부른다. 여기서 부르지 않는다. 부르는 쪽(`addComponent` 뒤의 설정,
        // 이름으로 붙이는 역직렬화의 PROPERTY 채우기)이 아직 끝나지 않았다.
        if ( manager.hasBegunPlay() )
            manager.queueBeginPlay( pComp->getHandle() );
        if ( params._bFreezeLocalID )
            ComponentStableKey::freezeLocalID( pComp );
    }

    bool GameObject::ComponentStore::remove( ComponentList& inoutListComponent, const Component* pComp )
    {
        // 순서를 지키며 뺀다(swap-remove 금지). 목록 순서에는 의미가 있다. primary 는 "살아 있는 첫 SceneComponent", `getComponent<T>` 는
        // 첫 일치, id 를 적지 않은 컴포넌트의 지역 id(`ComponentStableKey`)는 같은 이름 안의 순번에서 정한다. 살아 있는 동안은 primary 캐시가 가려 주지만 저장했다 다시 읽으면
        // 바뀐 순서가 그대로 굳는다. 목록은 대개 네 개 이하다.
        if ( VectorUtil::removeSingle( inoutListComponent, pComp ) == 0 )
            return false;
        if ( _pPrimaryScene.load( std::memory_order_relaxed ) == pComp )
            _pPrimaryScene.store( nullptr, std::memory_order_relaxed );
        return true;
    }

    ComponentList GameObject::ComponentStore::takeAll( ComponentList& inoutListComponent )
    {
        // 인라인 슬롯 네 개를 그대로 복사한다. 힙을 쓰지 않는다(다섯 개 이상일 때만 쓴다).
        ComponentList listOwned( inoutListComponent.begin(), inoutListComponent.end() );
        inoutListComponent.clear();
        _pPrimaryScene.store( nullptr, std::memory_order_relaxed );
        return listOwned;
    }

    bool GameObject::ComponentStore::swapWithNeighbor( ComponentList& inoutListComponent, const Component* pComp, int32 direction ) const
    {
        const optional<size_t> found = VectorUtil::findIndex( inoutListComponent, pComp );
        if ( found.has_value() == false )
            return false;
        const size_t index        = *found;
        const size_t target       = direction < 0 ? index - 1 : index + 1;
        const bool   bBeforeFirst = direction < 0 && index == 0;
        if ( bBeforeFirst || target >= inoutListComponent.size() )
            return false;
        const Component* pPrimary = findPrimaryScene( inoutListComponent );
        if ( inoutListComponent[index] == pPrimary || inoutListComponent[target] == pPrimary )
            return false;
        std::swap( inoutListComponent[index], inoutListComponent[target] );
        return true;
    }

    void GameObject::ComponentStore::destroy( GameObjectManager* pManager, Component* pComp )
    {
        if ( pManager != nullptr )
        {
            pManager->destroyComponentInstance( pComp );
            return;
        }
        // 매니저 없이 만든 오브젝트다(레지스트리에 등록된 적이 없다). 해제 콜백만 부르고 힙으로 반환한다.
        pComp->onDestroy();
        Memory::destroy( pComp );
    }

    GameObject::ScopedComponentIDRestore::ScopedComponentIDRestore( const StateLoadKey& /*key*/, const GameObject* pTarget, const ObjectIdentity* pIdentity )
        : _pPreviousTarget{ t_componentIDRestore._pTarget }
        , _pPreviousIdentity{ t_componentIDRestore._pIdentity }
        , _previousCursor{ t_componentIDRestore._cursor }
    {
        t_componentIDRestore._pTarget   = ( pIdentity != nullptr ) ? pTarget : nullptr;
        t_componentIDRestore._pIdentity = pIdentity;
        t_componentIDRestore._cursor    = 0;
    }

    GameObject::ScopedComponentIDRestore::~ScopedComponentIDRestore()
    {
        t_componentIDRestore._pTarget   = _pPreviousTarget;
        t_componentIDRestore._pIdentity = _pPreviousIdentity;
        t_componentIDRestore._cursor    = _previousCursor;
    }

    void GameObject::deferOnSelfStructural( Delegate<void( GameObject& )> func )
    {
        if ( _pOwnerManager == nullptr || func.isBound() == false )
            return;
        _pOwnerManager->deferStructuralChange( _objectID, std::move( func ) );
    }

    void GameObject::countComponentLookup()
    {
        SW_PROFILE_COUNT( "GT.Object.getComponentLookups", 1 );
    }

    void GameObject::clearComponents()
    {
        // 동결 구간(틱 · 콜백)에서는 형제 함수(`removeComponent`)와 같이 미룬다. 다른 워커가 이 컴포넌트들을 틱하거나, 콜백을 부르는 쪽이 날 포인터로
        // 들고 있을 수 있다.
        if ( isComponentDestroyDeferred() )
        {
            for ( Component* pComp : _listComponent )
            {
                if ( pComp != nullptr && pComp->isPendingDestroy() == false )
                    _pOwnerManager->destroyComponent( pComp );
            }
            return;
        }

        const ComponentList listOwned = _componentStore.takeAll( _listComponent );
        // 파괴 뒤에는 물을 수 없으니 지금 확인한다. 틱에 참여하던 것이 하나라도 있었을 때만 틱 항목을 다시 만든다.
        bool bTickJobs = false;
        for ( Component* pComp : listOwned )
        {
            bTickJobs = bTickJobs || ( pComp != nullptr && pComp->hasTickJobs() );
        }
        // 모두 끝낸 뒤에 하나씩 소멸한다 — 형제의 onEndPlay 가 먼저 소멸한 형제를 만지지 않는다(언리얼 AActor::EndPlay 가 컴포넌트를 다 끝낸 뒤 파괴하는 순서).
        for ( Component* pComp : listOwned )
        {
            if ( pComp != nullptr )
                pComp->dispatchEndPlay();
        }
        for ( Component* pComp : listOwned )
        {
            if ( pComp != nullptr )
                ComponentStore::destroy( _pOwnerManager, pComp );
        }
        if ( _pOwnerManager != nullptr )
            _pOwnerManager->notifyStructureChanged();
        if ( bTickJobs )
            markTickOrderDirty();
        // primary 가 없어졌으니 부모도 없다(자식들은 부모 컴포넌트의 소멸자가 분리하며 스스로 맞췄다).
        if ( isPendingDestroy() == false )
        {
            refreshActiveInHierarchy();
            markTimeClockDirty();
        }
    }

    Component* GameObject::findComponentByID( uint64 componentID, bool bIncludePendingDestroy ) const
    {
        for ( Component* pComp : _listComponent )
        {
            if ( pComp == nullptr || pComp->getComponentID() != componentID )
                continue;
            if ( bIncludePendingDestroy == false && pComp->isPendingDestroy() )
                return nullptr;
            return pComp;
        }
        return nullptr;
    }

    bool GameObject::moveComponent( Component* pComp, int32 direction )
    {
        const bool bInvalidMoveRequest = pComp == nullptr || &pComp->getOwner() != this || direction == 0 || isComponentMutationFrozen();
        if ( bInvalidMoveRequest )
            return false;
        ComponentStableKey::freezeLocalIDs( *this ); // 순서가 바뀌면 순번이 바뀐다 — 지역 id 를 먼저 굳힌다
        return _componentStore.swapWithNeighbor( _listComponent, pComp, direction );
    }

    bool GameObject::removeComponent( Component* pComp )
    {
        if ( pComp == nullptr || &pComp->getOwner() != this )
            return false;
        // 파괴 뒤에는 물을 수 없으니 지금 본다.
        const bool bTickJobs = pComp->hasTickJobs();

        // 삭제 대기 오브젝트의 컴포넌트는 오브젝트의 지연 파괴가 함께 거둔다(표시는 오브젝트를 선점할 때 이미 했다 — `tryMarkPendingDestroy`). 여기서 바로 해체하면
        // 삭제 대기 오브젝트는 틱 레지스트리에 자기를 다시 알리지 않으므로(`markTickOrderDirty`) 틱 파도가 사라진 컴포넌트를 가리킨 채 지연 파괴까지 남았다.
        // 지연 파괴의 컴포넌트 처리도 이리로 오지만, 바로 뒤의 오브젝트 해체가 같은 컴포넌트를 거두므로 할 일이 없다.
        if ( isPendingDestroy() )
            return true;
        // 동결 구간(틱 · 콜백)에서는 지연 파괴로 보낸다. 고정 스텝 구간 · 물리 사건 사본 · 애니메이션 목록이 이 포인터를 아직 들고 있다.
        if ( isComponentDestroyDeferred() )
        {
            _pOwnerManager->destroyComponent( pComp );
            return true;
        }

        // 빠지면 뒤 형제의 순번이 당겨진다 — id 가 아직 없는 형제의 지역 id 를 먼저 굳힌다(감사 A-2). 틱 중(위)에는 표시만 하므로 목록이 그대로다.
        ComponentStableKey::freezeLocalIDs( *this );
        if ( _componentStore.remove( _listComponent, pComp ) == false )
        {
            SW_LOG_ERROR_ID( "GameObject.FailedRemoveComponentActor", "Failed to remove component '%#' from actor list.", pComp->getComponentName().c_str() );
            return false;
        }
        // 씬 컴포넌트면 primary 였을 수 있다. 캐시로 판단하지 않는다. 지연 제거(틱 중)는 컴포넌트를 삭제 대기로 남기고, 그 사이
        // `getPrimarySceneComponent` 가 캐시를 다음 씬 컴포넌트로 옮겨 둘 수 있다(그러면 캐시로는 primary 였는지 알 수 없다).
        const bool bWasScene = pComp->isSceneComponent();

        ComponentStore::destroy( _pOwnerManager, pComp );
        if ( _pOwnerManager != nullptr )
            _pOwnerManager->notifyStructureChanged();
        if ( bTickJobs )
            markTickOrderDirty();
        // primary 가 바뀌면 부모(primary 의 부모)도 바뀐다. 값이 그대로면 재계산은 O(1) 로 끝난다.
        // 틱 중에 표시만 된 컴포넌트는 primary 조회가 이미 건너뛰어 앞뒤 값을 견줄 수 없다 — 씬 컴포넌트를 빼면 늘 시계를 다시 담는다.
        if ( bWasScene && isPendingDestroy() == false )
        {
            refreshActiveInHierarchy();
            markTimeClockDirty();
        }
        return true;
    }

    void GameObject::markTickOrderDirty()
    {
        if ( _pOwnerManager != nullptr )
            _pOwnerManager->getTickRegistry().markObjectDirty( this );
    }
} // namespace sw
