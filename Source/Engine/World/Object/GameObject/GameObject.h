/**
 * @file GameObject.h
 * @brief 엔진 월드 액터의 기반 클래스 GameObject 입니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/Tick/TickItem.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AABB;
    struct float3;
    struct GameObjectEvents;
    struct ObjectIdentity;
    struct TagID;

    class GameObjectManager;
    class ObjectStateSerializer;
    class PoolAllocator;
    class SceneComponent;
    class TagContainer;
    class TickContext;
    class TickRegistry;

    /**
     * @brief 오브젝트의 컴포넌트 목록입니다(인라인 슬롯 4개). 보통의 오브젝트(씬 컴포넌트, 메시, 로직 한두 개)는 힙을 쓰지 않습니다.
     * @details 총알처럼 스폰이 잦은 게임에서 스폰마다 할당이 하나씩 붙지 않게 한다. 다섯 번째 컴포넌트부터 힙을 쓴다.
     */
    using ComponentList = small_vector<Component*, 4>;

    /**
     * @class GameObject
     * @brief 수명 주기(beginPlay), 태그, 컴포넌트 목록을 가진 월드 액터입니다.
     * @details 이 헤더는 `GameObjectManager` 를 include 하지 않는다. include 하면 GameObject 를 아는 모든 TU 가 매니저(물리 월드,
     *          레지스트리 세 개, 풀)까지 알게 되기 때문이다. 매니저가 필요한 동작(동결 확인, 저장소, 붙이기, 미루기)은 템플릿이 아닌 멤버 함수 네 개이고,
     *          템플릿은 `T` 만 다룬다.
     */
    REFLECT()
    class SW_API GameObject final // 동작은 컴포넌트로 더한다 — 파생이 없어 가상 함수(가상 표 포인터 8 B)를 두지 않는다
    {
        friend class GameObjectRegistry; ///< 오브젝트를 만들고 지우는 저장소다. id · 매니저 · 목록 인덱스 · 유일한 이름을 적고 시작 · 끝 · 삭제 표시를 부른다. 나머지는 아래 열쇠로 함수 하나씩만 연다

    public:
        REFLECT_BODY();

        using TickStateKey    = OwnerKey<TickRegistry>;          ///< 틱 장부를 고친다(`getTickState`)
        using StateLoadKey    = OwnerKey<ObjectStateSerializer>; ///< 상태를 되돌리는 로드가 컴포넌트를 비우고 원래 id 로 다시 붙인다
        using ParentChangeKey = OwnerKey<SceneComponent>;        ///< primary 를 붙이고 뗀 뒤 계층 값을 다시 맞춘다(`notifyParentChanged`)

        /** @class UncheckedManagerKey @brief 틱 단언을 지나지 않고 쓰기 가능한 매니저를 꺼내는 열쇠입니다. 틱 중에도 매니저의 큐에 거는 두 형식만 만든다. */
        class UncheckedManagerKey final : public PassKey
        {
            friend class Component;   ///< 구조 변경 미루기(`Component::deferIfStructureFrozen`)
            friend class TickContext; ///< 틱 디스패치가 컨텍스트를 세울 때
            explicit UncheckedManagerKey() = default;
        };

        /**
         * @struct TickState
         * @brief 오브젝트 하나의 틱 장부입니다. `TickRegistry` 가 `getTickState` 로 받아 만들고 지웁니다. 시계 번호만 오브젝트(`setTimeClock`)가 정합니다.
         * @details 저장하지 않는다. 시계 번호가 여기 있는 것은 더티 표시 뒤의 빈 자리를 쓰기 때문이다(밖에 두면 오브젝트가 8 B 커진다).
         */
        struct TickState
        {
            TickItemList  _listItem;                                               ///< 그룹과 순서 키 순의 틱 항목이다. 틱할 것이 없는 오브젝트는 비어 있다
            uint32        _arrEntryIndex[static_cast<uint32>( TickGroup::Count )]; ///< 레지스트리의 그룹 목록에서 자기가 있는 인덱스다. 없으면 `TickRegistry::kNotInList`
            uint32        _prerequisiteCount;                                      ///< 이 오브젝트의 틱에 등록된 선행 조건 수다. 레지스트리가 총수를 유지하는 데 쓴다
            atomic<uint8> _bDirty;                                                 ///< 레지스트리의 더티 목록에 올라 있는지 나타낸다. 워커에서 표시하므로 원자값이다
            uint16        _clock;                                                  ///< 자기 시계다(`setTimeClock`). 시계를 만든 컴포넌트(`TimeClockComponent`)가 다시 정한다

            TickState();

            /** @brief 그룹 @p group 에서 틱하는 항목이 있으면 true 입니다. */
            bool hasItemInGroup( uint8 group ) const;
        };

        /**
         * @class ScopedComponentIDRestore
         * @brief 이 구간 동안 대상 오브젝트에 새로 붙는 컴포넌트가 `ObjectIdentity` 에 적힌 원래 ID 를 받게 합니다.
         * @details `ObjectStateSerializer` 가 상태를 되돌리는 로드를 이 클래스로 감싼다. 로드는 컴포넌트를 모두 지우고 팩토리로
         *          다시 만들기 때문에, 감싸지 않으면 속성 하나를 되돌려도 컴포넌트마다 새 ID 가 나가 `ComponentHandle` 이 끊긴다.
         *          ID 는 등록(`onRegister`)보다 먼저 들어가므로 서브틱 등록도 원래 ID 로 이뤄진다. 스레드 로컬이라 다른
         *          스레드의 생성과 섞이지 않고, 대상이 아닌 오브젝트에 붙는 컴포넌트는 건드리지 않는다.
         *          ID 목록과 타입이 맞는 것만 차례로 가져간다. 목록에 없는 컴포넌트는 새 ID 를 받는다.
         */
        class ScopedComponentIDRestore
        {
        public:
            /** @brief @p pIdentity 가 nullptr 이면 아무것도 하지 않습니다(새 ID 를 발급합니다). */
            ScopedComponentIDRestore( const StateLoadKey& key, const GameObject* pTarget, const ObjectIdentity* pIdentity );
            /** @brief 구간에 들어오기 전 상태로 되돌립니다. */
            ~ScopedComponentIDRestore();

            ScopedComponentIDRestore( const ScopedComponentIDRestore& )            = delete;
            ScopedComponentIDRestore& operator=( const ScopedComponentIDRestore& ) = delete;

        private:
            const GameObject*     _pPreviousTarget;   ///< 바깥 구간의 대상(보통 nullptr)
            const ObjectIdentity* _pPreviousIdentity; ///< 바깥 구간의 ID 목록
            size_t                _previousCursor;    ///< 바깥 구간이 어디까지 가져갔는지
        };

        /** @brief 이름 없이 만든 게임 오브젝트의 이름입니다. 생성, 에디터의 "새 오브젝트", 상태 복원이 같은 이름을 씁니다. */
        static constexpr string_view kDefaultName = "GameObject";

        /** @brief 기본 게임 오브젝트를 만듭니다. */
        GameObject();
        /** @brief 이름을 지정해 만듭니다. */
        explicit GameObject( const hashed_string& name );

        /** @brief 복사를 금지합니다. */
        GameObject( const GameObject& ) = delete;
        /** @brief 대입을 금지합니다. */
        GameObject& operator=( const GameObject& ) = delete;

        /** @brief 런타임 TypeInfo 를 반환합니다. */
        const TypeInfo* getTypeInfo() const;

        /** @brief 에디터 · 직렬화가 프로퍼티를 바꿀 때 불리는 콜백입니다. */
        void onPropertyChanged( PropertyName propertyName );

        /** @brief 이름을 설정하고 매니저 이름 맵도 갱신합니다. */
        void setName( const hashed_string& name );

        /** @brief 게임 오브젝트 이름을 반환합니다. */
        hashed_string getName() const { return _name; }

        /** @brief 고유 오브젝트 ID(UID)를 반환합니다. */
        uint64 getObjectID() const { return _objectID; }

        /** @brief 이 오브젝트를 가리키는 핸들을 반환합니다. 프레임을 넘겨 보관할 때는 포인터 대신 이것을 씁니다. */
        GameObjectHandle getHandle() const { return GameObjectHandle::make( _objectID, _handleGeneration ); }
        /** @brief 이 오브젝트의 틱 · 물리 · 애니메이션 · 소리가 읽는 시계입니다(`SceneTimeClocks`). 자기 것이 없으면 가장 가까운 부모의 것, 그것도 없으면 기본 묶음입니다. */
        uint16 getTimeClock() const;
        /** @brief 자기 시계를 정합니다(`SceneTimeClocks::kInheritClock` 이면 물려받습니다). 게임 스레드, 틱 밖에서 부릅니다. */
        void setTimeClock( uint16 clock );
        /** @brief `setTimeClock` 으로 정한 자기 시계입니다(정하지 않았으면 `kInheritClock`) — 남의 것을 덮지 않으려는 쪽이 본다. */
        uint16 getOwnTimeClock() const { return _tickState._clock; }
        /** @brief 세계 시계에 대한 이 오브젝트의 배속입니다(멈춘 · 되감는 시계면 0). */
        float32 computeTimeScale() const;
        /** @brief 고정 스텝 하나에 곱할 배속(0 ~ 1)입니다. 느린 것은 속도를 줄이고, 1 을 넘는 배속은 그 오브젝트의 스텝 수가 냅니다(`ScenePhysicsSubsystem`). */
        float32 computePhysicsTimeScale() const;
        /** @brief 지금 씬 걸음에 이 오브젝트의 시계가 들지 않는가입니다. 물리 프레임마다 쌓는 입력은 이때 거절합니다 — 다음 자기 스텝에 겹쳐 쌓이지 않게. */
        bool isSteppedOut() const;
        /**
         * @brief 지금까지 받은 핸들이 이 오브젝트를 더는 가리키지 않게 합니다 — 풀이 돌려받을 때(앞 생이 끝날 때) 부릅니다. 파괴한 것처럼 앞 핸들은 nullptr 로 풀립니다.
         * @details 이 오브젝트의 `GameObjectHandle` 만 끊는다. 자식 오브젝트의 핸들과 `ComponentHandle` 은 프리팹 안의 참조(자식 · 형제 컴포넌트)라 생을 넘어 이어져야 하므로 그대로다.
         *          틱 밖 게임 스레드에서 부른다.
         * @return 세대가 끝(`GameObjectHandle::kMaxGeneration`)이라 올리지 못했으면 false 입니다. 이때 부르는 쪽(풀)은 이 오브젝트를 다시 내주지 말고 지운다.
         */
        [[nodiscard]] bool invalidateHandles()
        {
            if ( _handleGeneration == GameObjectHandle::kMaxGeneration )
                return false;
            ++_handleGeneration;
            return true;
        }

        /**
         * @brief 소유 매니저를 읽기 전용으로 반환합니다 — 틱 안에서 꺼내도 씬을 바꾸는 호출이 컴파일되지 않습니다(`TickContext.h`).
         * @details 언리얼 `GetWorld()` 는 늘 쓰기 가능하고 Mass 프로세서만 실행 컨텍스트로 막으며, 유니티 Jobs 는 `[ReadOnly]` 로 연다. 여기서는 컴포넌트 틱이
         *          잡이므로 기본 길을 읽기로 두고, 쓰기는 이름이 다른 `getMutableManager` 로 가른다.
         */
        const GameObjectManager* getManager() const { return _pOwnerManager; }
        /**
         * @brief 소유 매니저를 쓰기 가능하게 반환합니다. 틱 밖(시작 · 끝 · 이벤트 · 틱 뒤 작업)에서만 씁니다 — 틱 본문은 `TickContext` 로 미룹니다.
         * @details 틱 디스패치가 항목을 도는 동안(이 스레드의 틱 표지 — `StructuralChangeBuffer::getTickingObject`) 부르면 Debug 단언으로 멈춘다. 틱 뒤 큐를 비우는 동안 · 틱 밖은 표지가 비어 허용된다.
         *          틱에서 일을 거는 길은 const 매니저의 명령 버퍼(`GameObjectManager::executeOrDeferPostTickOnComponent`)와 `TickContext` 다.
         */
        GameObjectManager* getMutableManager() const;
        /** @brief 틱 단언 없이 소유 매니저를 쓰기 가능하게 반환합니다. 매니저의 큐에 거는 형식만 부릅니다(`UncheckedManagerKey`). */
        GameObjectManager* getMutableManager( const UncheckedManagerKey& /*key*/ ) const { return _pOwnerManager; }

        /** @brief 틱 레지스트리가 만든 이 오브젝트의 틱 항목입니다. 그룹과 순서 키 순이며, 틱할 것이 없으면 비어 있습니다. */
        const TickItemList& getTickItems() const { return _tickState._listItem; }
        /** @brief 이 오브젝트의 틱 장부입니다. 틱 레지스트리만 부릅니다. */
        TickState& getTickState( const TickStateKey& /*key*/ ) { return _tickState; }
        /**
         * @brief 병렬 틱 안에서 남의 오브젝트(이 스레드가 틱하는 오브젝트가 아닌 이 오브젝트)의 컴포넌트를 찾으면 단언으로 멈춥니다.
         * @details 찾기(`getComponent` · `findComponentByTypeName` · `GameObjectManager::resolveComponent`)가 검사 구성(SW_DO_CHECKS)에서만 부른다 — 배포본은 0 비용이다.
         *          그 컴포넌트는 다른 워커가 같은 순간 틱하며 쓰고 있을 수 있다. 남 읽기는 틱 중에 바뀌지 않는 형식(`Component::kTickReadSafe`)만 받는
         *          `getTickSafeComponent` · `TickContext::readOther` 로 하고, 그 밖은 틱 뒤 작업(`TickContext::deferPostTickOnComponent`)에서 읽는다.
         *          유니티 잡 안전 시스템 · 언리얼 Mass 의 접근 요구 검증처럼 형식(const)이 막지 못하는 읽기를 실행에서 잡는다. Main 모드(게임 스레드에서 차례로)는 남 읽기를 허용한다.
         */
        void assertParallelTickRead() const;

        /**
         * @brief 이 오브젝트의 사건 델리게이트(`GameObjectEvents`)입니다. 아무도 구독하지 않았으면 nullptr 입니다 — 사건을 내는 쪽은 `GameObjectEvents::broadcast` 를 씁니다.
         * @details 묶음 안 델리게이트는 부르는 쪽의 상태라 const 오브젝트에서도 낼 수 있다(알림 처리기는 오브젝트를 const 로 받는다).
         */
        GameObjectEvents* findEvents() const { return _pEvents.get(); }
        /** @brief 사건 델리게이트 묶음을 돌려줍니다. 없으면 만듭니다(첫 구독). 게임 스레드에서만 부릅니다 — 구독은 `GameObjectEvents::listen` 으로 겁니다. */
        GameObjectEvents& getOrCreateEvents();

        /**
         * @brief 삭제 예정인지 확인합니다.
         * @details 삭제 예정 오브젝트의 컴포넌트는 항상 삭제 예정이다(불변식). 표시는 `tryMarkPendingDestroy` 하나뿐이고 그 함수가 컴포넌트를 먼저
         *          표시하며, 삭제 예정 오브젝트에 새로 붙는 컴포넌트는 삭제 예정으로 시작한다(`attachCreatedComponent`). 그래서 컴포넌트 목록을 도는 곳은
         *          `pComp->isPendingDestroy()` 하나만 보면 되고, 소유 오브젝트(다른 메모리)를 다시 읽지 않는다.
         */
        bool isPendingDestroy() const { return _bIsPendingDestroy.load( std::memory_order_acquire ); }
        /**
         * @brief 게임플레이가 이미 파괴했으면 true 입니다. 삭제 대기이거나 `IDestroyHandler` 가 맡아 꺼 둔 채다 — 두 번 소비하면 안 되는 규칙이 본다.
         * @details 답은 병렬 틱 동안 바뀌지 않는다(파괴는 순서가 정해진 자리에서만 한다 — `GameObjectManager::destroyGameObject`). 그래서 "보고 지운다" 는 틱 뒤 작업 · 게임 스레드 서브틱에서 하면 먼저 온 쪽 하나만 지운다.
         */
        bool isDestroyed() const;

        /**
         * @brief 부모가 파괴될 때 함께 파괴되지 않고 루트로 남을지 정합니다.
         * @details 씬 계층의 자식은 기본으로 부모와 함께 사라진다. 잠시 올라탄 탑승자처럼 부모의 일부가 아닌 오브젝트만 켠다(언리얼은 붙어 있는 액터를 지우지 않고 떼어 낸다).
         */
        void setKeptWhenParentDestroyed( bool bKept ) { _bKeptWhenParentDestroyed = bKept; }
        bool isKeptWhenParentDestroyed() const { return _bKeptWhenParentDestroyed; }

        /**
         * @brief 켜거나 끕니다.
         * @details 자기 활성 플래그를 갱신하고 소유 컴포넌트에 그 값을 전파한 뒤, `isActiveInHierarchy` 를 부모 계층에
         *          맞게 다시 계산한다(자손까지 한 번).
         */
        void setActive( bool bActive );

        /**
         * @brief 자기 활성 비트를 반환합니다(유니티 `activeSelf`). 부모가 꺼져 있어도 true 일 수 있습니다.
         * @details 계층까지 본 값은 `isActiveInHierarchy` 다. 컴포넌트도 같은 두 이름을 쓴다(`Component::isActiveSelf` · `isActiveInHierarchy`).
         */
        bool isActiveSelf() const { return _bActive.load( std::memory_order_relaxed ); }

        /**
         * @brief 렌더에서만 뺍니다(언리얼 `SetActorHiddenInGame` — 활성 · 틱 · 충돌은 그대로). 저장되지 않는 실행 상태입니다.
         * @details 렌더러의 프리미티브 수집이 이 비트를 본다. 바꾼 쪽이 그 오브젝트의 메시 렌더 상태를 더티로 표시해야 한다. 편집기의 씬 가시성 · 게임의 사진 모드가 쓴다
         *          (편집기 기능은 `EditorSceneCommands::setHiddenInEditor`).
         */
        void setRenderHidden( bool bHidden ) { _bRenderHidden.store( bHidden, std::memory_order_relaxed ); }
        /** @brief 렌더에서 뺐으면 true 입니다. */
        bool isRenderHidden() const { return _bRenderHidden.load( std::memory_order_relaxed ); }

        /**
         * @brief 월드 스트리밍이 이 오브젝트를 셀에 넣지 않고 늘 올려 둘지 정합니다(언리얼 `bIsSpatiallyLoaded` 를 끈 것과 같다).
         * @details 씬 파일에 저장됩니다. 스트리밍하는 씬을 쿠킹할 때 쿠커가 읽어 이 오브젝트를 기본 묶음에 넣고, 다른 셀의 오브젝트가 이것을 가리킬 수
         *          있게 합니다(`StreamingCellGrid::findCrossCellReferences`). 스트리밍하지 않는 씬에서는 아무 일도 하지 않습니다.
         */
        void setAlwaysLoaded( bool bAlwaysLoaded ) { _bAlwaysLoaded = bAlwaysLoaded; }
        /** @brief 월드 스트리밍이 늘 올려 두는 오브젝트면 true 입니다. */
        bool isAlwaysLoaded() const { return _bAlwaysLoaded; }

        /**
         * @brief 다른 컴포넌트가 실행 중에 상태에서 세운 파생 오브젝트로 표시합니다(유니티 `HideFlags.DontSave` · 언리얼 `RF_Transient`). 저장되지 않는 실행 상태입니다.
         * @details 상태 스냅샷(세이브 · 핫 리로드)과 씬 상태 해시(`GameObjectHash`)가 건너뛴다 — 세운 쪽이 상태에서 다시 세우므로 상태가 아니다. 외형 조립의 부품이 쓴다:
         *          조립은 워커에서 끝나 부품이 붙는 프레임이 실행마다 달라, 해시에 넣으면 같은 세이브를 두 번 불러온 직후의 해시가 달랐다(game.shooter_3d.shooter_3d_slice).
         */
        void setTransient( bool bTransient ) { _bTransient = bTransient; }
        /** @brief 실행 중에 세운 파생 오브젝트면 true 입니다(`setTransient`). */
        bool isTransient() const { return _bTransient; }

        /**
         * @brief 계층까지 반영한 최종 활성 여부를 반환합니다.
         * @details `_bActive && _bIsActiveInHierarchy`. 부모 GameObject 가 비활성이면 자식도 false 입니다.
         */
        bool isActiveInHierarchy() const { return _bActive.load( std::memory_order_relaxed ) && _bIsActiveInHierarchy.load( std::memory_order_relaxed ); }

        /**
         * @brief 부모 GameObject 에 붙입니다(순환은 막습니다).
         * @details primary SceneComponent 계층을 공유합니다. 병렬 트랜스폼 구간에서는 미룹니다.
         * @return 성공하면 true 입니다. 미룬 경우에도 true 입니다.
         */
        [[nodiscard]] bool attachToParent( GameObject* pParent, AttachRule rule = AttachRule::KeepRelative );

        /** @brief 부모에서 분리합니다. */
        void detachFromParent( AttachRule rule = AttachRule::KeepRelative );
        /**
         * @brief primary SceneComponent 의 부모가 바뀐 뒤 계층 활성과 시계를 다시 맞춥니다. `SceneComponent` 의 붙이기 · 떼기만 부릅니다.
         * @param clockBefore 부모가 바뀌기 전의 시계(`getTimeClock`)입니다. 달라졌으면 틱 항목을 다시 짓는다.
         */
        void notifyParentChanged( const ParentChangeKey& key, uint16 clockBefore );

        /** @brief 부모 GameObject 입니다. primary SceneComponent 의 부모를 소유한 오브젝트를 반환합니다. */
        GameObject* getParent() const;
        /**
         * @brief 같은 부모 아래(부모가 없으면 씬의 루트들 사이) 형제 사이의 정렬 키입니다. 작을수록 앞이고 같으면 오브젝트 id 순입니다.
         * @details 씬 파일에 저장되고 에디터의 계층 창이 그 순서로 그립니다. 틱 · 렌더 순서에는 쓰지 않는다. 값은 자리가 아니라 사이에 틈을 둔 분수 색인 키다
         *          (`editor::SiblingOrderKey` — 한 줄 옮기기는 옮긴 오브젝트의 키 하나만 바꾼다, 설계 E-6). 옛 씬의 0 부터 센 자리도 그대로 유효한 키다.
         */
        uint32 getSiblingOrder() const { return _siblingOrder; }
        /** @brief 형제 사이의 정렬 키를 정하고, 바뀌었으면 매니저의 구조 세대를 올립니다. 되돌리기 기록은 부르는 쪽(`EditorSiblingOrder`)이 합니다. */
        void setSiblingOrder( uint32 siblingOrder );
        /**
         * @brief 이 오브젝트(자식 오브젝트는 제외)의 켜진 씬 컴포넌트들이 그리거나 부딪히는 것을 덮는 월드 상자입니다. 크기가 있는 것이 없으면 false 를 반환합니다.
         * @details 에디터의 바닥과 표면 붙이기, 프레이밍이 크기를 이 함수 하나로 측정한다(`SceneComponent::tryGetWorldBox`).
         */
        bool tryGetWorldBox( AABB& outBox ) const;

        /**
         * @brief 자식 GameObject 를 `outListChild` 에 채웁니다(비우고 채웁니다). 이 오브젝트의 씬 컴포넌트(소켓 포함)에 primary 가 붙은 오브젝트들입니다.
         * @details 부르는 쪽의 벡터를 재사용하려고 값으로 반환하지 않는다. 있는지만 볼 때는 `hasChildren` 을 쓴다.
         */
        void getChildren( vector<GameObject*>& outListChild ) const;
        /** @brief 자식 GameObject 가 하나라도 있으면 true 입니다. 목록을 만들지 않습니다. */
        bool hasChildren() const;

        /**
         * @brief 이 오브젝트가 pAncestor 와 같거나 그 자식 계층에 있으면 true 입니다.
         * @details Unity Transform.IsChildOf 처럼 자기 자신도 true 입니다. pAncestor 가 nullptr 이면 false 입니다.
         */
        bool isDescendantOf( const GameObject* pAncestor ) const;

        /**
         * @brief 트랜스폼 계층의 primary SceneComponent 입니다(목록에서 살아 있는 첫 SceneComponent 파생 타입).
         * @details 없으면 nullptr 이다. 부모, 자식, 부착, 에디터 계층 패널이 모두 이 함수를 거치므로 결과를 캐시한다(부를 때마다 목록을
         *          캐스트로 훑지 않는다). 캐시는 첫 씬 컴포넌트가 붙을 때 기록하고, 그것이 빠지거나 죽으면
         *          다음 호출이 목록에서 다시 찾는다.
         */
        SceneComponent* getPrimarySceneComponent() const;

        /** @brief primary SceneComponent 의 월드 위치입니다. 씬 컴포넌트가 없으면 비어 있습니다. */
        [[nodiscard]] optional<float3> findWorldPosition() const;

        /** @brief 태그를 추가합니다. TagComponent 가 없으면 만듭니다. */
        void addTag( TagID tag );
        /** @brief 태그를 제거합니다. TagComponent 가 없으면 아무것도 하지 않습니다. */
        void removeTag( TagID tag );
        /**
         * @brief TagComponent 의 태그 컨테이너입니다. 없으면 빈 컨테이너입니다. 읽기 전용이며, 쓰기는 `addTag`, `removeTag`, `clearTags` 로만 합니다.
         * @details 질의는 이 컨테이너 하나에 한다(`getTags().hasTag( tag, match )` · `query.matches( getTags() )`). 오브젝트에 같은 뜻의 질의 함수를 따로 두지 않는다.
         *          태그 쓰기는 틱 중이면 틱 뒤로 미뤄지므로 병렬 틱에서 남의 오브젝트를 읽어도 된다.
         *          컨테이너를 쓰기용으로 내주지 않는다. 내주면 미루기 규칙을 거치지 않고 살아 있는 컨테이너에 쓰게 된다.
         */
        const TagContainer& getTags() const;

        /**
         * @brief 타입 T 컴포넌트를 추가합니다.
         * @details 지역 id 는 붙일 때 이름 · 순번(`ComponentStableKey::resolveLocalIDs`)에서 정해 적는다. 같은 차례로 다시 세운 오브젝트(되살린 조종자 · 파생 오브젝트)가
         *          같은 id 를 받아, 지역 id 로 짝을 찾는 상태(`ComponentStateCodec` · 세이브 핸들)가 이어진다. 언리얼이 실행 중 만든 컴포넌트를 이름으로 찾는 것
         *          (`bNetAddressable` 은 양쪽이 같은 이름을 줘야 한다) · Godot 노드 경로와 같은 규칙이다. 난수 id 는 다시 세우면 짝을 잃었다(6b930d5ea3).
         * @return 만든 컴포넌트입니다. 구조 변경이 막혀 있으면(틱 중) 지연 큐에 넣고 nullptr 를 반환합니다.
         */
        template <typename T, typename... Args>
        T* addComponent( Args&&... args )
        {
            return addComponentWithLocalID<T>( true, std::forward<Args>( args )... );
        }

        /** @brief 소유한 Component 개수입니다. 삭제 예정(pending-destroy)은 제외합니다. */
        size_t getComponentCount() const;

        /**
         * @brief 소유 Component 목록을 그대로 반환합니다. 빈 슬롯(nullptr)과 삭제 예정 컴포넌트가 섞여 있을 수 있습니다.
         * @details 걸러서 보려면 `forEachComponent` 나 `forEachComponentOfType`(할당 없음)을 쓴다.
         */
        const ComponentList& getComponents() const { return _listComponent; }

        /** @brief 힙 할당 없이 유효한 모든 컴포넌트를 방문합니다. */
        template <typename Func>
        void forEachComponent( Func&& func ) const
        {
            ComponentStore::forEachLive( _listComponent, std::forward<Func>( func ) );
        }

        /** @brief 힙 할당 없이 타입 TComponent 와 그 파생 컴포넌트를 방문합니다. */
        template <typename TComponent, typename Func>
        void forEachComponentOfType( Func&& func ) const
        {
            forEachComponentOfType<TComponent>( TypeCastUtil::findStaticType<TComponent>(), std::forward<Func>( func ) );
        }

        /**
         * @brief 위와 같되 TComponent 의 TypeInfo 를 밖에서 받습니다. 씬 전체를 도는 매니저가 한 번만 구해 넘깁니다.
         * @details `TypeCastUtil::castTo<T>( pComp )` 는 컴포넌트마다 `T::StaticType()`(캐시 조회)을 다시 묻는다. 목록을
         *          도는 곳은 그것을 루프 밖에서 한 번만 구한다.
         */
        template <typename TComponent, typename Func>
        void forEachComponentOfType( const TypeInfo* pToType, Func&& func ) const
        {
            ComponentStore::forEachLive( _listComponent, [pToType, &func]( Component* pComp )
            {
                TComponent* pTyped = TypeCastUtil::castTo<TComponent>( pComp, pToType );
                if ( pTyped != nullptr )
                    func( pTyped );
            } );
        }

        /**
         * @brief 타입 T 의 첫 컴포넌트를 찾습니다. 파생 타입도 포함합니다.
         * @details 병렬 틱 안에서 남의 오브젝트에 부르면 검사 구성에서 멈춘다(`assertParallelTickRead`) — 남 읽기는 `getTickSafeComponent` 다.
         * @return 없거나 삭제 예정이면 nullptr 입니다.
         */
        template <typename T>
        T* getComponent() const
        {
#if defined( SW_DO_CHECKS )
            assertParallelTickRead();
#endif
            return findComponentOfType<T>();
        }

        /**
         * @brief 컴포넌트 이름이 @p componentName 인 타입 T(파생 포함)의 첫 컴포넌트를 찾습니다. 같은 형식이 여럿 붙은 오브젝트(총 메시 · 물 메시)가 이름으로 고른다.
         * @details `getComponent` 와 같이 병렬 틱 안의 남 읽기를 검사 구성에서 멈춘다.
         * @return 없거나 삭제 예정이면 nullptr 입니다.
         */
        template <typename T>
        T* findComponentByName( const hashed_string& componentName ) const
        {
#if defined( SW_DO_CHECKS )
            assertParallelTickRead();
#endif
            T* pFound = nullptr;
            forEachComponentOfType<T>( [&componentName, &pFound]( T* pComponent )
            {
                if ( pFound == nullptr && pComponent->getComponentName() == componentName )
                    pFound = pComponent;
            } );
            return pFound;
        }

        /**
         * @brief 틱 중에 바뀌지 않는 형식(`T::kTickReadSafe`) T 의 첫 컴포넌트를 찾습니다 — 병렬 틱 안의 남 읽기 길입니다(틱 본문은 `TickContext::readOther`).
         * @details 형식이 안전함을 컴파일 시간에 보므로 병렬 틱 검사를 하지 않는다. 결과는 const 다 — 남의 컴포넌트에 쓰는 것은 틱 뒤 작업이다.
         * @return 없거나 삭제 예정이면 nullptr 입니다.
         */
        template <typename T>
        const T* getTickSafeComponent() const
        {
            static_assert( T::kTickReadSafe, "T is written during ticks - read it in a post-tick task, or publish a tick-safe type (Component::kTickReadSafe)" );
            return findComponentOfType<T>();
        }

        /**
         * @brief 리플렉션 인터페이스 I(`REFLECT( Interface )`)를 내보내는 첫 컴포넌트의 포트입니다(`PROPERTY( Interface = I )`). 유니티 `GetComponent<IFoo>()` · 언리얼
         *        `FindComponentByInterface` 와 같은 자리다.
         * @details 컴포넌트마다 합친 인터페이스 표 몇 칸을 견준다(`Component::findInterfacePort`). 병렬 틱 규칙은 `getComponent` 와 같다(검사 구성에서 남 읽기를 멈춘다).
         *          받은 쪽은 계약만 쓴다 — 포트에서 주인 컴포넌트로 되돌아가는 길은 두지 않는다.
         * @return 없으면 nullptr 입니다. 삭제 예정인 컴포넌트는 건너뜁니다.
         */
        template <typename I>
        I* findInterface() const
        {
#if defined( SW_DO_CHECKS )
            assertParallelTickRead();
#endif
            return findInterfacePortOf<I>();
        }

        /**
         * @brief 틱 중에 바뀌지 않는다고 계약이 약속한 인터페이스(`I::kTickReadSafe`)의 첫 포트입니다 — `getTickSafeComponent` 의 인터페이스 판이다.
         * @details 계약이 안전함을 컴파일 시간에 보므로 병렬 틱 검사를 하지 않는다. 결과는 const 다.
         * @return 없으면 nullptr 입니다. 삭제 예정인 컴포넌트는 건너뜁니다.
         */
        template <typename I>
        const I* findTickSafeInterface() const
        {
            static_assert( I::kTickReadSafe, "I is written during ticks - read it in a post-tick task, or promise a tick-safe contract (I::kTickReadSafe)" );
            return findInterfacePortOf<I>();
        }

        /**
         * @brief 리플렉션 인터페이스 I 를 내보내는 모든 컴포넌트의 포트를 컴포넌트 차례로 @p outListInterface 뒤에 더합니다. @p outListInterface 는 `push_back( I* )` 이 되는 목록입니다
         *        (힙 없이 모으려면 `small_vector<I*, N>`).
         */
        template <typename I, typename TList>
        void findInterfaces( TList& outListInterface ) const
        {
#if defined( SW_DO_CHECKS )
            assertParallelTickRead();
#endif
            static_assert( HasStaticType_v<I>, "I must be a REFLECT( Interface ) type with REFLECT_BODY()" );
            const TypeInfo* pInterface = TypeCastUtil::findStaticType<I>();
            ComponentStore::forEachLive( _listComponent, [pInterface, &outListInterface]( Component* pComp )
            {
                if ( void* pPort = pComp->findInterfacePort( pInterface ) )
                    outListInterface.push_back( static_cast<I*>( pPort ) );
            } );
        }

    private:
        /** @brief `findInterface` · `findTickSafeInterface` 의 공통 찾기입니다(병렬 틱 검사 없음). */
        template <typename I>
        I* findInterfacePortOf() const
        {
            static_assert( HasStaticType_v<I>, "I must be a REFLECT( Interface ) type with REFLECT_BODY()" );
            const TypeInfo* pInterface = TypeCastUtil::findStaticType<I>();
            return ComponentStore::findFirstLive<I>( _listComponent, [pInterface]( Component* pComp )
            { return static_cast<I*>( pComp->findInterfacePort( pInterface ) ); } );
        }

        /** @brief `getComponent` · `getTickSafeComponent` 의 공통 찾기입니다(병렬 틱 검사 없음). */
        template <typename T>
        T* findComponentOfType() const
        {
            static_assert( std::is_base_of_v<Component, T>, "T must derive from sw::Component" );
            static_assert( HasOwnReflectBody_v<T>,
                           "T must declare its own REFLECT_BODY() (cannot slice to a base class StaticType)" );

            if constexpr ( build::kVerboseProfileCounters )
                countComponentLookup();
            // T 의 TypeInfo 는 루프 밖에서 한 번 구한다. 컴포넌트마다 캐시 조회를 치르지 않는다.
            const TypeInfo* pToType = TypeCastUtil::findStaticType<T>();
            return ComponentStore::findFirstLive<T>( _listComponent, [pToType]( Component* pComp )
            { return TypeCastUtil::castTo<T>( pComp, pToType ); } );
        }

    public:
        /**
         * @brief TypeInfo 이름 또는 컴포넌트 이름으로 첫 컴포넌트를 찾습니다.
         * @return 없거나 삭제 예정이면 nullptr 입니다.
         */
        Component* findComponentByTypeName( const hashed_string& typeName ) const;

        /** @brief 컴포넌트 인스턴스 하나를 제거합니다. 이 오브젝트의 것이 아니면 false 이고, 틱 중이면 지연 제거로 넘기고 true 를 반환합니다. */
        [[nodiscard]] bool removeComponent( Component* pComp );
        /**
         * @brief 컴포넌트를 목록에서 이웃과 위치를 바꿉니다. @p direction 이 음수면 앞으로, 양수면 뒤로 옮기며 인스펙터의 Move Up/Down 이 씁니다.
         * @return 바꿨으면 true 입니다. 목록의 끝이거나, 틱 중(구조가 막혀 있음)이거나, 둘 중 하나가 주 씬 컴포넌트면 false 입니다.
         *         주 씬 컴포넌트는 오브젝트의 루트 트랜스폼이라 위치를 옮기지 않습니다(유니티의 Transform 이 늘 첫 컴포넌트인 것과 같습니다).
         */
        [[nodiscard]] bool moveComponent( Component* pComp, int32 direction );

        /** @brief componentID 로 소유 컴포넌트를 찾습니다. */
        Component* findComponentByID( uint64 componentID, bool bIncludePendingDestroy = false ) const;
        /** @brief 상태를 되돌리는 로드가 컴포넌트를 모두 해제합니다. 컴포넌트 틱 중이면 `removeComponent` 처럼 틱 뒤로 미룹니다. */
        void clearComponents( const StateLoadKey& /*key*/ ) { clearComponents(); }

        /** @brief 게임 오브젝트를 해제합니다. */
        ~GameObject();

    private:
        /**
         * @class ComponentStore
         * @brief 컴포넌트 목록을 훑고 바꾸는 곳입니다. primary 캐시를 들고 슬롯 잡기 · 붙이기 · 빼기 · 해체를 맡습니다.
         * @details 목록은 부르는 쪽이 넘긴다. 목록이 GameObject 의 PROPERTY 로 남은 까닭은 저장 바이트다: 바이너리 스트림과 배치 해시가 칸의 형식 이름을 담아(`BinarySerializer` ·
         *          `TypeInfo::getSchemaLayoutHash`) 목록을 이 형식의 칸으로 옮기면 XML 은 같아도 세이브 · 쿠킹본이 달라진다.
         *          주인의 비공개 멤버는 보지 않는다. 미루기, 활성 전파, 틱 표시처럼 주인의 다른 상태와 맞추는 차례는 GameObject 가 정한다.
         */
        class ComponentStore
        {
        public:
            /** @brief 컴포넌트 하나를 지을 자리입니다. 타입 항목 풀의 블록이거나(항목 포인터 있음) 힙입니다. */
            struct Slot
            {
                void*               _pMemory{ nullptr };
                ComponentPoolEntry* _pPoolEntry{ nullptr };
            };

            /** @brief 붙일 컴포넌트의 형식이 컴파일 시간에 정한 값과 그 자리입니다. */
            struct AttachParams
            {
                const TypeInfo*     _pTypeInfo{ nullptr };
                ComponentPoolEntry* _pPoolEntry{ nullptr };
                TickGroup           _tickGroup{};             ///< 주 틱의 그룹(`T::kTickGroup`)
                Duration            _tickInterval{};          ///< 주 틱의 주기(`T::kTickInterval`)
                bool                _bOverridesTick{ false }; ///< `onTick` 을 오버라이드했는지(`HasOnTickOverride_v`). 아니면 실행할 것이 없으므로 주 틱을 끈다
                bool                _bFreezeLocalID{ false }; ///< 붙인 뒤 이름 · 순번에서 정한 지역 id 를 적는지(`addComponentWithLocalID`)
            };

            ComponentStore();

            /** @brief 목록의 살아 있는 컴포넌트마다 @p func 를 부릅니다. */
            template <typename TFunc>
            static void forEachLive( const ComponentList& listComponent, TFunc&& func )
            {
                for ( Component* pComp : listComponent )
                {
                    if ( pComp != nullptr && pComp->isPendingDestroy() == false )
                        func( pComp );
                }
            }

            /** @brief 살아 있는 컴포넌트를 차례로 @p convert 에 넘겨 처음 받은 유효한 `T*` 를 반환합니다. 없으면 nullptr 입니다. */
            template <typename T, typename TConvert>
            static T* findFirstLive( const ComponentList& listComponent, TConvert&& convert )
            {
                for ( Component* pComp : listComponent )
                {
                    if ( pComp == nullptr || pComp->isPendingDestroy() )
                        continue;
                    T* pFound = convert( pComp );
                    if ( pFound != nullptr )
                        return pFound;
                }
                return nullptr;
            }

            /** @brief 살아 있는 첫 씬 컴포넌트입니다. 캐시가 비었거나 죽었으면 목록에서 다시 찾아 기록합니다(`getPrimarySceneComponent`). */
            SceneComponent* findPrimaryScene( const ComponentList& listComponent ) const;

            /** @brief 타입 `pTypeInfo` 의 풀(없으면 만듭니다)에서, 풀을 만들 수 없으면 힙에서 @p typeSize 바이트를 잡습니다. 풀과 힙 모두 @p alignment 를 지킨다. */
            static Slot allocateSlot( GameObjectManager& manager, const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment );
            /**
             * @brief 막 만든 컴포넌트를 @p owner 에 붙입니다. id, 풀, 이름, 기본값, 목록, primary 캐시, 등록을 처리합니다. 틱 표시는 부르는 쪽이 합니다.
             * @details @p owner 가 삭제 예정이면 컴포넌트를 삭제 예정으로 시작한다(목록과 버킷에 넣기 전에). 오브젝트와 함께 파괴되며, 순회에 보이지 않는다
             *          (유니티에서 `Destroy` 를 부른 같은 프레임의 `AddComponent` 와 같다). `isPendingDestroy` 의 불변식이 이것으로 성립한다.
             */
            void attach( GameObject& owner, GameObjectManager& manager, ComponentList& inoutListComponent, Component* pComp, const AttachParams& params );
            /** @brief 목록에서 순서를 지키며 빼고 primary 캐시를 맞춥니다. 목록에 없으면 false 입니다. 해체는 하지 않습니다. */
            [[nodiscard]] bool remove( ComponentList& inoutListComponent, const Component* pComp );
            /** @brief 목록을 비우고 있던 것을 반환합니다. 해체는 하지 않습니다. */
            [[nodiscard]] ComponentList takeAll( ComponentList& inoutListComponent );
            /** @brief 이웃과 자리를 바꿉니다(`moveComponent`). 목록에 없거나 끝이거나 둘 중 하나가 primary 면 false 입니다. */
            [[nodiscard]] bool swapWithNeighbor( ComponentList& inoutListComponent, const Component* pComp, int32 direction ) const;
            /**
             * @brief 목록에서 이미 뺀 컴포넌트를 해체합니다. 매니저가 있으면 `GameObjectManager::destroyComponentInstance` 가 모두 처리합니다.
             * @details 해제 콜백은 여기서 부르지 않는다. 매니저가 `onUnregister` 를 정확히 한 번 부른다.
             */
            static void destroy( GameObjectManager* pManager, Component* pComp );

        private:
            /**
             * @brief primary SceneComponent 캐시입니다. 없거나 모르면 nullptr 이고, 다음 호출이 목록에서 찾아 기록합니다.
             * @details 원자값으로 둔 이유는, 틱 중 워커들이 읽고 죽은 것을 발견한 워커가 다시 찾아 기록하기 때문이다(같은 값을 겹쳐 쓴다).
             *          `Component*` 로 보관하는 이유는, 이 헤더가 SceneComponent 를 모르기 때문이다. 씬 컴포넌트인지는 플래그 비트로 안다.
             */
            mutable atomic<Component*> _pPrimaryScene;
        };

    private:
        // 아래는 저장소와 이 클래스가 부르는 장부 · 단계다. 게임 코드는 `addComponent` · `removeComponent` 로만 바꾸고 지우기는 매니저가 한다(`GameObjectManager::destroyGameObject`)
        // (언리얼 `AActor::DispatchBeginPlay` 는 public 이지만 `UWorld` 만 부르는 약속이라, 약속 대신 접근 제어로 막는다).
        /** @brief 게임플레이가 시작될 때 한 번 초기화합니다. 저장소(`GameObjectRegistry::beginPlay`)가 부른다. */
        void beginPlay();
        /** @brief 게임플레이가 끝날 때 정리합니다(스냅샷 복원 전). 저장소(`GameObjectRegistry::endPlay`)가 부른다. */
        FUNCTION( TestCallable )
        void endPlay();
        /** @brief 소유 컴포넌트를 모두 해제합니다(직렬화 복원용). 컴포넌트 틱 중이면 `removeComponent` 처럼 틱 뒤로 미룹니다. */
        void clearComponents();
        /**
         * @brief `getComponent<>` 한 번을 Debug 카운터 `GT.Object.getComponentLookups` 에 셉니다(5-3 측정 기반 — 틱이 프레임마다 찾는 수, 이 헤더가 프로파일러를 끌어오지 않게 .cpp 에 둔다).
         * @details 정의는 모든 구성에서 컴파일된다. 부르는 자리(`getComponent`)는 `build::kVerboseProfileCounters`(BuildConfig.h, 리플렉션 파서도 읽는다)로 가르고, 다른 구성은 함수 호출도 없다.
         */
        static void countComponentLookup();
        /** @brief 이 오브젝트의 틱 멤버십이 바뀌었다고 레지스트리에 알립니다. 다음 틱 전에 항목을 다시 만듭니다. */
        void markTickOrderDirty();
        /**
         * @brief 삭제 예정 표시를 이 호출이 처음으로 했는지 반환합니다. 표시하기 전에 모든 컴포넌트를 삭제 예정으로 표시합니다.
         * @details `isPendingDestroy()` 로 확인한 뒤 표시하는 두 단계는 원자적이지 않다. 두 스레드가 그 사이를 동시에 통과하면 파괴 목록에 같은
         *          포인터가 두 번 들어가고, 풀이 같은 블록을 두 번 반납한다. `onTick` 은 병렬로 실행되므로(총알 둘이 같은 적을 같은 프레임에
         *          맞히는 경우처럼) 흔히 일어난다. 없애는 쪽은 반드시 이 함수가 `true` 를 반환한 스레드 하나만 진행해야 한다.
         *
         *          컴포넌트가 먼저다. 컴포넌트 표시(release)가 오브젝트 표시보다 먼저라, 오브젝트가 삭제 예정인 것을 본(acquire) 스레드는 그
         *          컴포넌트들이 삭제 예정인 것도 본다. 반대 순서면 그 사이에 다른 스레드의 순회(`GameObjectRegistry::visitComponentsOfType`)가
         *          "오브젝트는 삭제 예정, 컴포넌트는 아님" 을 보게 되어 소유 오브젝트를 다시 읽어야 했다. 컴포넌트 표시는 몇 번 해도 같으므로
         *          선점에 진 스레드가 먼저 표시해도 해가 없다. 저장소(`GameObjectRegistry::destroyGameObject`)만 부른다. 표시만 하고 파괴 목록에 넣지 않으면
         *          오브젝트가 사라지지 않으므로 공개하지 않는다.
         */
        [[nodiscard]] bool tryMarkPendingDestroy();
        /** @brief 매니저가 구조 변경을 막고 있으면(병렬 틱 중) true 를 반환합니다. 매니저가 없으면 false 입니다. */
        bool isComponentMutationFrozen() const;
        /** @brief 동결 구간(틱 · 콜백) 안이라 컴포넌트를 바로 해체할 수 없으면 true 를 반환합니다(`GameObjectManager::isComponentDestroyDeferred`). */
        bool isComponentDestroyDeferred() const;
        /**
         * @brief 새 컴포넌트를 지을 자리를 잡습니다(`ComponentStore::allocateSlot`). 실패하면 빈 자리를 반환합니다.
         * @details 해체 중인 오브젝트(소멸자 안)에는 잡지 않는다. 오류를 남기고 빈 자리를 돌려 `addComponent` 가 nullptr 를 반환한다. 해체가 부르는
         *          `onEndPlay` · `onUnregister` · `onDestroy` 에서 붙인 컴포넌트는 이미 비운 목록에 남아 파괴되지 않고, 버킷에 해제된 소유자를 가리킨 채
         *          남는다(유니티 "game object is being destroyed" 와 같은 거절). 모든 붙이기(`addComponent`, 이름으로 붙이는 `addComponentForReflection`)가 생성 전에
         *          이 함수를 지나므로 여기 하나에서 막는다.
         */
        ComponentStore::Slot allocateComponentStorage( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment );
        /** @brief 막 만든 컴포넌트를 이 오브젝트에 붙이고(`ComponentStore::attach`) 틱에 참여하면 틱 항목을 다시 만들게 합니다. */
        void attachCreatedComponent( Component* pComp, const ComponentStore::AttachParams& params );
        /**
         * @brief `addComponent` 의 본체입니다. @p bFreezeLocalID 면 붙인 뒤 이름 · 순번에서 정한 지역 id 를 적는다(게임 코드가 붙인 컴포넌트, 세이브가 그 id 로 가리킨다).
         * @details 이름으로 만드는 길(`addComponentForReflection`: 직렬화 · 에디터)은 적지 않는다. 곧 읽을 상태의 id 가 맞고, 로드 중에 굳히면 뒤 형제의 적힌 id 와 겹칠 수 있다.
         *          적지 않아도 같은 규칙이라 그 순간의 값은 같다.
         */
        template <typename T, typename... Args>
        T* addComponentWithLocalID( bool bFreezeLocalID, Args&&... args );
        /**
         * @brief @p pOwner(`GameObject*`)에 T 를 기본 생성해 붙이고 그 `Component*` 를 돌려줍니다. @p pOwner 가 nullptr 이면 nullptr 입니다.
         * @details 리플렉션 표의 생성 칸(`TypeInfo::_addComponent`, 불투명 형식)이 가리키는 함수라 코드젠의 서술자 공급자(`generated::DescProvider`, `REFLECT_BODY()` 의 friend)만 부른다.
         *          게임 코드는 `addComponent<T>`, 이름으로 붙이는 쪽은 `GameObjectManager::addComponentByName` 을 쓴다(언리얼 `UClass` 의 생성 칸도 엔진만 부른다).
         *          이름으로 만드는 길(직렬화 · 에디터)은 지역 id 를 주지 않는다. 읽을 상태가 id 를 적고, 없으면 이름과 순번에서 정한다(`ComponentStableKey`).
         */
        template <typename T>
        static void* addComponentForReflection( void* pOwner )
        {
            if ( pOwner == nullptr )
                return nullptr;
            return static_cast<Component*>( static_cast<GameObject*>( pOwner )->addComponentWithLocalID<T>( false ) );
        }
        /**
         * @brief 틱이 끝난 뒤 이 오브젝트에 @p func 를 실행합니다(그때까지 살아 있으면). id 로 다시 찾습니다.
         * @details 구조 변경 큐(`GameObjectManager::deferStructuralChange`)에 들어간다. 붙이기와 떼기와 같은 큐라 부른 순서대로 적용된다.
         */
        void deferOnSelfStructural( Delegate<void( GameObject& )> func );
        /** @brief 틱 중(`isComponentMutationFrozen`)이면 @p func 를 틱 뒤로 미루고 true 입니다. 아니면 아무것도 하지 않고 false 라 부른 쪽이 바로 한다. */
        template <typename TFunc>
        [[nodiscard]] bool deferIfMutationFrozen( TFunc&& func )
        {
            if ( isComponentMutationFrozen() == false )
                return false;
            deferOnSelfStructural( Delegate<void( GameObject& )>( std::forward<TFunc>( func ) ) );
            return true;
        }
        /** @brief 이 오브젝트의 씬 컴포넌트에 붙은 @p pChildComp 가 자식 오브젝트의 primary 이면 그 오브젝트를, 아니면(같은 오브젝트 안의 부착이거나 다른 컴포넌트) nullptr 를 반환합니다. */
        GameObject* findChildObjectAttachedTo( const SceneComponent* pChildComp ) const;
        /** @brief 자식 오브젝트(`findChildObjectAttachedTo`)마다 @p visitor 를 부릅니다. @p visitor 가 true 를 돌려주면 멈추고 true 입니다. 정의는 GameObject.cpp 에만 있다. */
        template <typename TVisitor>
        bool visitChildObjects( TVisitor&& visitor ) const;
        /**
         * @brief 부모 활성 상태를 반영해 `_bIsActiveInHierarchy` 를 다시 계산하고, 바뀌었을 때만 자기 컴포넌트에 알리고 자식에 전파합니다.
         * @details 자식의 값은 부모의 값과 자기 비트로만 정해지므로, 값이 그대로면 자손도 그대로다. 부모가 바뀌는 모든 곳
         *          (`SceneComponent` 의 붙이기, 떼기, primary 교체)이 그 자리에서 이 함수를 부르는 것이 전제다.
         */
        void refreshActiveInHierarchy();
        /**
         * @brief 이 오브젝트와 시계를 물려받는 자손의 틱 항목을 다시 짓게 합니다. 틱 항목은 시계를 담아 두므로(`TickBatchElement::_clock`) 읽는 시계가 바뀌는 곳이
         *        모두 부른다: `setTimeClock`, primary 의 붙이기 · 떼기, 씬 컴포넌트 제거. 틱 중(Main 모드)에 바뀌면 다음 틱 단계부터 반영된다.
         */
        void markTimeClockDirty();

    private:
        uint64 _objectID; ///< 오브젝트 고유 일련번호다. 매니저가 만들 때 발급하며, 매니저 없이 만든 임시 오브젝트는 0(무효 핸들)이다
        PROPERTY()
        hashed_string      _name;          ///< 오브젝트 이름
        GameObjectManager* _pOwnerManager; ///< 소유 매니저(`GameObjectManager::createGameObject` 가 설정합니다)
        PROPERTY()
        reflected_atomic<bool> _bActive{ SW_TRUE };   ///< 자기 활성 비트(리플렉션 칸이라 복사되는 원자 값)
        atomic<bool>           _bIsActiveInHierarchy; ///< 계층을 반영한 활성 비트
        atomic<bool>           _bIsPendingDestroy;    ///< 삭제 예정(묘비) 표시
        atomic<bool>           _bRenderHidden;        ///< `setRenderHidden` — 저장하지 않는다
        uint32                 _managerIndex;         ///< 저장소(`GameObjectRegistry`)의 `_listGameObject` 안 인덱스다. 플래그 뒤의 패딩 공간을 쓰며, 끝에 두면 객체 크기가 8 B 늘어난다
        /// @brief 이 액터가 소유한 컴포넌트입니다(= `ComponentList`, 인라인 슬롯 4개). 별칭으로 적으면 리플렉션 파서가 컨테이너로 인식하지 못합니다. 바꾸기는 `_componentStore` 로만 합니다.
        PROPERTY()
        small_vector<Component*, 4> _listComponent{};
        /** @brief `_listComponent` 를 훑고 바꾸는 곳과 그 primary 캐시입니다. */
        ComponentStore _componentStore;
        /** @brief 사건 델리게이트 묶음입니다(`findEvents`). 첫 구독 때 만든다 — 듣는 쪽이 없는 오브젝트는 포인터 하나만 든다. */
        unique_ptr<GameObjectEvents> _pEvents;
        /** @brief 틱 레지스트리가 쓰는 장부와 이 오브젝트의 시계입니다. */
        TickState _tickState;
        /**
         * @brief 형제 사이의 정렬 키입니다(`getSiblingOrder`). 클래스 끝에 두어 꼬리 패딩을 먼저 쓴다 — `uint16` 자리에서 넓혀 크기가 늘 수 있다(설계 E-6 이 8 바이트까지 받아들였다).
         */
        PROPERTY( Inspector = Hidden )
        uint32 _siblingOrder{ 0 };
        uint8  _bKeptWhenParentDestroyed : 1; ///< 부모가 파괴돼도 루트로 남는다(`setKeptWhenParentDestroyed`)
        uint8  _bBeingDestroyed          : 1; ///< 소멸자 안이다. 컴포넌트를 새로 붙이지 않는다(`allocateComponentStorage`). 소유 스레드만 읽고 쓴다
        uint8  _bTransient               : 1; ///< 실행 중에 세운 파생 오브젝트다 — 스냅샷 · 상태 해시가 건너뛴다(`setTransient`)
        /** @brief 월드 스트리밍이 셀에 넣지 않고 늘 올려 둔다(`setAlwaysLoaded`). 쿠커만 읽는다 — 틱 · 렌더는 보지 않는다. */
        PROPERTY( Tooltip = "World streaming keeps this object loaded instead of placing it in a cell" )
        uint8 _bAlwaysLoaded : 1;
        /** @brief 핸들 세대입니다(`invalidateHandles`, 감긴다). 이 값을 담은 핸들만 이 오브젝트로 풀린다. 꼬리 패딩 자리다. */
        uint16 _handleGeneration;

    public:
        /// @brief 저작 글(씬 · 프리팹 XML)을 직접 쓰고 읽는 곳(씬 쿠킹 · 프리팹 덮어쓰기 · 모델 임포트)이 쓰는 칸 이름입니다. 멤버에서 나오므로 멤버 이름을 바꾸면 함께 따라온다.
        static constexpr const utf8* kNameKey          = SW_PROPERTY_NAME_TEXT( GameObject, _name );
        static constexpr const utf8* kActiveKey        = SW_PROPERTY_NAME_TEXT( GameObject, _bActive );
        static constexpr const utf8* kAlwaysLoadedKey  = SW_PROPERTY_NAME_TEXT( GameObject, _bAlwaysLoaded );
        static constexpr const utf8* kComponentListKey = SW_PROPERTY_NAME_TEXT( GameObject, _listComponent );
    };

    template <typename T, typename... Args>
    T* GameObject::addComponentWithLocalID( bool bFreezeLocalID, Args&&... args )
    {
        static_assert( std::is_base_of_v<Component, T>, "T must derive from sw::Component" );
        // 멤버가 없는 파생 타입도 예외가 아니다. REFLECT_BODY 가 없는 파생 타입은 부모의 TypeInfo 를 물려받는다.
        // 그러면 모듈을 언로드할 때 `destroyComponentsOfModule` 이 TypeInfo 의 모듈 이름으로 대상을 고르므로 그 인스턴스를 놓친다.
        // 그 인스턴스의 vtable 은 언로드된 이미지를 가리킨 채 씬에 남는다(언리얼도 모든 UObject 클래스는 리플렉션을 갖는다).
        static_assert( HasOwnReflectBody_v<T>, "T must declare its own REFLECT_BODY()." );
        static_assert( Component::isValidTickGroup( T::kTickGroup ), "T::kTickGroup is not a tick group" );
        static_assert( T::kTickInterval >= Duration::zero(), "T::kTickInterval is 0 (every frame) or longer" );

        if ( _pOwnerManager == nullptr )
        {
            SW_LOG_ERROR_ID( "GameObject.CannotAddComponentWithout", "Cannot add component without an owner GameObjectManager!" );
            return nullptr;
        }

        if ( isComponentMutationFrozen() )
        {
            // 틱 중이다. 인자를 값으로 복사해 두었다가 틱 뒤에 자기 자신에게 다시 호출한다. 그 사이에 파괴되었으면 아무 일도 하지 않는다.
            // 인자를 람다로 옮기는 일은 틱 중일 때만 해야 해서 `deferIfMutationFrozen` 을 쓰지 않는다(람다를 먼저 만들면 바로 붙일 때 인자를 잃는다).
            // 인자 묶음의 크기는 호출자마다 달라 델리게이트 인라인 버퍼(40 B)를 넘을 수 있다 — 공유 상태로 붙잡는다. 미룬 호출은 한 번만 돌아 묶음을 옮겨 넘긴다.
            using PackedArgs = std::tuple<std::decay_t<Args>...>;
            deferOnSelfStructural( Delegate<void( GameObject& )>( [bFreezeLocalID, pPackedArgs = make_shared<PackedArgs>( std::decay_t<Args>( std::forward<Args>( args ) )... )]( GameObject& self )
            {
                std::apply( [&self, bFreezeLocalID]( auto&&... forwarded )
                { self.addComponentWithLocalID<T>( bFreezeLocalID, std::forward<decltype( forwarded )>( forwarded )... ); },
                            std::move( *pPackedArgs ) );
            } ) );
            return nullptr;
        }

        const TypeInfo* pTypeInfo = nullptr;
        if constexpr ( HasStaticType_v<T> )
            pTypeInfo = T::StaticType();

        const ComponentStore::Slot slot = allocateComponentStorage( pTypeInfo, sizeof( T ), alignof( T ) );
        if ( slot._pMemory == nullptr )
            return nullptr;

        T* pComp = sw_placement_new( slot._pMemory ) T( *this, std::forward<Args>( args )... );
        // 반사 호출 · 칸 캐스트는 `Component*` 를 그대로 `void*` 로 넘긴다 — 기반이 객체 맨 앞이어야 맞다(`SubsystemCollection::add` 와 같은 검사, RTTI 가 없다)
        if ( static_cast<const void*>( static_cast<Component*>( pComp ) ) != static_cast<const void*>( pComp ) )
            ::sw::internal::LowLevelReportUtil::reportFatal( "GameObject::addComponent: the Component base is not at the start of the object (multiple inheritance) - keep one base chain" );
        attachCreatedComponent( pComp, ComponentStore::AttachParams{ pTypeInfo, slot._pPoolEntry, T::kTickGroup, T::kTickInterval, HasOnTickOverride_v<T>, bFreezeLocalID } );
        return pComp;
    }
} // namespace sw
