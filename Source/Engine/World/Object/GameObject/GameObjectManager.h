/**
 * @file GameObjectManager.h
 * @brief 씬 하나의 오브젝트 수명(생성 · 파괴 · 플레이 시작)을 관리합니다. 오브젝트 저장소 · 틱 디스패치 · 틱 중 규칙 · 레지스트리 · 물리를 소유하고, 게임이 부르는 API 를 전달합니다.
 * @details 템플릿의 몸체는 순회가 `GameObjectManager.inl`, 타입 핸들 찾기 · 틱 뒤 컴포넌트 작업이 `GameObjectManagerResolve.inl` 에 있고 부르는 파일만 포함합니다. `getSubsystem<T>` 만은 여기 둔다 —
 *          몸체가 보는 형식이 서비스 범위(`SubsystemCollection.h`, pch 밖 셋) 하나이고 .inl 을 포함하던 TU 의 절반 가까이가 이것만 불렀다(헤더 팬인 점수로 정했다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/SceneFrameStep.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SceneIterationKey;
    struct SceneLinkTransform;
    struct WorldOrigin;

    class AssetManager;
    class CameraRegistry;
    class Component;
    class ComponentRegistry;
    class SpawnedChildKey; ///< 정의는 `SpawnedChildKey.h`(파생 장부 형식 셋)
    class FixedStepContext;
    class FixedStepTickList;
    class FrameCountLimit;
    class FrameTimeBudget;
    class GameObject;
    class GameObjectManager;
    class ObjectRemovalKey;
    class ISceneFrameSystem;
    class ISceneParticleSink;
    class ObjectIDAllocatorSubsystem;
    class PrimitiveRegistry;
    class SceneComponent;
    class SceneMoveQueue;
    class SceneTickScheduler;
    class SceneTimeClocks;
    class SceneTransformHierarchy;
    class SceneViewSet;
    class SpawnedChildRegistry;
    class TagIndex;
    class TickRegistry;
    struct ComponentPoolEntry;
    struct SpawnedChildState;
    struct GPULight;
    struct ScenePreviewPolicy;
    struct SubsystemSimulationRestoreContext;
    struct SceneTransformWrite;
    struct TypeInfo;
    enum class DestroyUndoResult : uint8; ///< 정의는 `Component/IDestroyHandler.h`
    /** @brief `IDestroyHandler.h` 의 `DestroyUndo` 와 같은 선언입니다(헤더 include 를 늘리지 않는 앞 선언 — 어긋나면 컴파일이 안 됩니다). */
    using DestroyUndo = Delegate<DestroyUndoResult( GameObjectManager&, const ObjectRemovalKey& key )>;
    enum class FixedStepGroup : uint8; ///< 정의는 `Tick/FixedStepContext.h`

    /** @brief 메모리 · 오브젝트 풀 하나의 사용량입니다(디버그 통계). */
    struct ObjectPoolUsage
    {
        string _name;
        uint64 _usedCount;
        uint64 _capacityCount;
        uint64 _bytes; ///< 잡은 메모리. 매니저가 모르는 풀(프리팹 풀)은 0
    };

    /** @brief `GameObjectManager::makeTypedHandle` 의 결과입니다. */
    ENUM()
    enum class TypedHandleResult : uint8
    {
        Success,       ///< 무효 핸들이거나 대상의 타입이 맞습니다
        TypeMismatch,  ///< 대상이 있지만 다른 타입입니다
        TargetMissing, ///< 대상이 없습니다(파괴됨, 삭제 대기). 타입을 확인할 수 없어 성공으로 치지 않습니다
    };

    /**
     * @class ObjectRemovalKey
     * @brief 파괴를 맡는 컴포넌트(`IDestroyHandler`)에 묻지 않고 없애는 `GameObjectManager::removeGameObject` 의 열쇠입니다.
     * @details 게임플레이의 파괴는 열쇠 없는 `destroyGameObject` 다. 월드를 내리거나 편집하는 쪽만 만들어 되감기를 우회하는 코드는 컴파일되지 않는다.
     */
    class ObjectRemovalKey : public PassKey
    {
        friend class Scene;                           // 셀 · 하위 레벨 · 씬 내리기
        friend class RewindComponent;                 // 맡아 둔 파괴의 확정 · 되돌림에 열쇠를 빌려 준다
        friend class PassKeyAccess<ObjectRemovalKey>; // 에디터 · 테스트의 접근 형식
        explicit ObjectRemovalKey() = default;
    };

    /**
     * @class ObjectDestructionKey
     * @brief 오브젝트 · 컴포넌트를 그 자리에서 해체하는 함수(`processDeferredDestruction` · `clear` · `destroyComponentsOfModule`)의 열쇠입니다.
     * @details 게임플레이는 삭제를 요청만 하고, 해체는 프레임의 정해진 단계가 한다(언리얼의 표시 뒤 GC). 프레임 밖에서 씬을 통째로 다루는 쪽(상태 복원 · 되돌리기 · 모듈 내림)만 만들어,
     *          틱이 쓰기 가능한 매니저를 쥐어도 즉시 해체는 컴파일되지 않는다. `ObjectRemovalKey` 를 함께 쓰지 않는 까닭: 틱하는 `RewindComponent` 가 그 친구다.
     */
    class ObjectDestructionKey : public PassKey
    {
        friend class GameObjectManager;                   // 프레임의 파괴 단계 · 소멸자
        friend class Scene;                               // 나눠 내리기(`Scene::unload`)
        friend class PassKeyAccess<ObjectDestructionKey>; // 상태 복원 · 되돌리기 · 모듈 내림 · 테스트의 접근 형식
        explicit ObjectDestructionKey() = default;
    };

    /// @brief 씬 하나의 얼굴입니다 — 오브젝트 저장소(만들기 · 이름 · 찾기 · 순회 · 지연 파괴) · 틱 디스패치(`SceneTickScheduler`) · 틱 중 규칙(`StructuralChangeBuffer`) · 레지스트리 · 물리를 소유하고
    ///        `tick` 의 단계를 정합니다. 단위를 공개 getter 로 내주면 같은 일을 하는 전달 함수는 두지 않는다(`getTransformHierarchy().registerRoot`).
    ///        전달 함수는 단위가 공개되지 않았거나, 부르는 쪽이 단위 헤더를 include 하지 않게 하거나(`flushSceneTransforms` · `markTickStagesDirty`), 매니저 인자를 묶거나(`applyTransformBatch`),
    ///        형식으로 고르는 유일한 길일 때(`getSubsystem<T>`, 범위는 부모 범위까지 찾는 선택 조회에만 내준다)만 둔다.
    REFLECT( DevReflect )
    class SW_API GameObjectManager
    {
        friend class GameObject;
        friend class StructuralChangeBuffer;    ///< `flush` 가 틱 뒤 시작 줄(`dispatchTickBeginPlay`)을 돌린다
        friend class ISceneParallelFrameSystem; ///< 게임 스레드에서 도는 병렬 시스템도 같은 잡 컨텍스트(명령 버퍼 = 틱 뒤 큐)로 돈다
        friend class TickContext;               ///< 주 틱의 잡 컨텍스트도 같은 명령 버퍼(틱 뒤 큐)를 문다
        friend class Component;                 ///< 파생 기록은 주인 자신만 적는다(`Component::recordSpawnedChild`)

        /**
         * @brief @p derived 를 @p spawner 가 @p key 로 세운 파생으로 적습니다(`SpawnedChildRegistry::record`). 이미 적힌 것이면 주인과 열쇠를 새로 적습니다(풀에서 다시 꺼냄).
         * @details 남의 컴포넌트를 주인으로 적는 길을 막으려고 비공개로 둔다. 적는 길은 `Component::recordSpawnedChild` · `Component::spawnChild` 다.
         */
        void recordSpawnedChildKey( GameObject& derived, const Component& spawner, SpawnedChildKey key );
        /** @brief 씬 전환을 넘는 오브젝트 @p object 의 컴포넌트가 시작했음을 건 곳(`setPersistentStartHandler`)에 알립니다. 컴포넌트마다 불릴 수 있어 받는 쪽이 겹침을 거릅니다. */
        void notifyPersistentStarted( GameObject& object );

    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 엔진 서비스 묶음 @p services 를 받아 만듭니다(씬이 자기 묶음을 넘깁니다). 오브젝트는 없는 채로 시작합니다.
         * @details 묶음은 이 매니저가 한 번 들고, 씬 서브시스템(`ScenePhysicsSubsystem` · `SceneAudioSubsystem` …)이 만들어질 때 `getSceneEngineSubsystems` 로 자기 칸을 읽습니다.
         *          씬 안의 코드도 에셋 매니저를 전역 조회 대신 그 묶음의 `_pAssetManager` 로 읽습니다. 빈 칸은 그 서비스가 없다는 뜻입니다.
         */
        explicit GameObjectManager( const SceneEngineSubsystems& services );
        /** @brief 바인딩된 서비스 표에서 묶음을 한 번 읽어 만듭니다(`SceneEngineSubsystems::makeFromBoundEngine`). 테스트 · 손수 만든 매니저용입니다. */
        GameObjectManager();
        /** @brief `GameObjectManager( TransientTag )` 의 표지입니다. */
        struct TransientTag
        {
        };
        /**
         * @brief 월드에 들지 않는 씬 밖 매니저를 만듭니다 — 상태를 읽고 쓰기만 하고 컴포넌트 훅(`onRegister` · `onPostLoad`)을 부르지 않습니다.
         * @details 프리팹 원형 · 기준 상태처럼 로드(워커일 수 있다)가 상태 글을 오브젝트로 한 번 읽어 다시 쓰는 자리다. 훅은 공유 에셋(머티리얼) · 엔진 서비스를 만져
         *          게임 스레드에서만 돈다(`beginDeferredRegistration`) — 씬 밖 오브젝트는 게임에 들지 않으므로 훅을 부를 일이 없다.
         *          언리얼 Transient 패키지의 아키타입(월드에 등록하지 않은 컴포넌트) · Godot 트리에 들지 않은 노드(`_enter_tree` 없음) 자리다.
         */
        explicit GameObjectManager( TransientTag );
        /** @brief @p services 를 받는 씬 밖 매니저입니다(`GameObjectManager( TransientTag )` 와 같고 서비스 묶음만 부르는 쪽이 고른다 — 상태 복원의 검증용 매니저가 라이브 씬의 묶음을 받는다). */
        GameObjectManager( const SceneEngineSubsystems& services, TransientTag );
        /** @brief 등록된 오브젝트를 모두 파괴합니다. */
        ~GameObjectManager();

        /** @brief 새 GameObject 를 @p name 으로 만들고 등록합니다. 이름을 정하지 않는 쪽은 `GameObject::kDefaultName` 을 넘긴다. */
        GameObject* createGameObject( const hashed_string& name );

        /**
         * @brief 앞서 발급한 objectID 를 그대로 써서 오브젝트를 다시 만듭니다. 되돌리기 · 플레이 세션 복원 · 핫 리로드가 씁니다.
         * @details 핸들(`GameObjectHandle` · `ComponentHandle`)은 objectID 로 대상을 찾으므로, 복원한 오브젝트가 같은 id 를 받아야
         *          그 너머로도 핸들이 이어집니다. 그 id 로 등록된 오브젝트가 아직 있으면(삭제 대기 포함) 새 id 를 쓰고 경고를 남깁니다.
         *          옛 오브젝트의 지연 파괴가 나중에 id 로 정리하는 항목(슬롯 표 · 에디터 GUID 맵 등)이 새 오브젝트 몫까지 지우지
         *          않게 하기 위해서입니다. 발급 카운터는 그 id 뒤로 밀어 앞으로의 발급과 겹치지 않게 합니다.
         * @return 만든 오브젝트입니다. 실제로 받은 id 는 `getObjectID()` 로 확인합니다.
         */
        GameObject* createGameObjectWithID( const hashed_string& name, uint64 objectID );

        /**
         * @brief 등록된 GameObject 의 이름이 바뀐 것을 이름 맵에 반영합니다.
         * @details GameObject::setName 이 부릅니다.
         */
        void notifyNameChanged( GameObject* pTarget, const hashed_string& oldName, const hashed_string& newName );

        /**
         * @brief 이름으로 GameObject 를 찾습니다.
         * @details 찾기 · 순회는 매니저의 상수성을 따른다. const 매니저(틱의 `TickContext::getManager` · `GameObject::getManager`)에서는 const 포인터만 나오고,
         *          쓰기 가능한 포인터는 쓰기 가능한 매니저(`GameObject::getMutableManager` · 틱 뒤 작업의 인자)에서만 나온다 — 읽기 전용으로 받은 씬에서 남의 오브젝트를
         *          바꾸는 길이 형식으로 없다(언리얼 Mass 의 읽기 전용 조각 접근 · 유니티 Jobs `[ReadOnly]` 자리).
         */
        GameObject*       findGameObjectByName( const hashed_string& name );
        const GameObject* findGameObjectByName( const hashed_string& name ) const;
        /**
         * @brief 밑 이름이 @p baseName 인 살아 있는 오브젝트(`Tree` · `Tree_2` …, 대소문자 무시)를 @p outListGameObject 에 채웁니다(먼저 비운다, 순서는 약속하지 않는다).
         * @details 저장소의 밑 이름 색인을 찾는 좁은 질의라 열쇠(`SceneIterationKey`) 없이 부른다 — 비용은 그 이름의 오브젝트 수다. 상수성은 `findGameObjectByName` 과 같다.
         */
        void collectGameObjectsByBaseName( string_view baseName, vector<GameObject*>& outListGameObject );
        void collectGameObjectsByBaseName( string_view baseName, vector<const GameObject*>& outListGameObject ) const;
        /** @brief @p name 의 밑 이름입니다(`Tree_3` → `Tree`, `Tree_03` · `Tree_` 는 그대로). 오브젝트 저장소가 번호를 붙이는 규칙과 같다. */
        static string_view computeBaseName( string_view name );

        /** @brief 오브젝트 ID 로 GameObject 를 찾습니다. 락이 없습니다(칸이 그 id 를 들고 있으면). 상수성은 `findGameObjectByName` 과 같다. */
        GameObject*       findGameObjectByID( uint64 objectID );
        const GameObject* findGameObjectByID( uint64 objectID ) const;

        /**
         * @brief 살아 있는 오브젝트를 outList 에 채웁니다(부르는 쪽 버퍼 재사용).
         * @details 받은 목록은 잠금 밖에서 돌므로 순회 중에 만들고 지워도 된다. 순회만 하는 곳은 복사하지 않는 forEachGameObject 를 씁니다.
         * @note 씬 전체 순회는 열쇠(`SceneIterationKey`)를 받는다 — 컴포넌트 틱은 열쇠가 없다(찾기는 `getComponentRegistry`, 이름은 `collectGameObjectsByBaseName`).
         */
        void getAllGameObjects( const SceneIterationKey& key, vector<GameObject*>& outListGameObject ) const;

        /**
         * @brief 힙 할당 없이 등록된 모든 유효한 GameObject 를 순회합니다.
         * @note 공유 잠금을 쥔 채 콜백을 부릅니다. 콜백 안에서 오브젝트를 만들거나 지우거나 컴포넌트를 붙이면 안 됩니다(GameObjectManager.cpp 의 `ScopedIteration`) —
         *       그런 일을 하는 순회는 `getAllGameObjects( out )` 로 목록을 받아 잠금 없이 돕니다(`beginPlay` 처럼).
         *       콜백은 쓰기 가능한 매니저에서 `GameObject*`, const 매니저에서 `const GameObject*` 를 받는다(`findGameObjectByName`).
         */
        template <typename Func>
        void forEachGameObject( const SceneIterationKey& key, Func&& func );
        template <typename Func>
        void forEachGameObject( const SceneIterationKey& key, Func&& func ) const;

        /**
         * @brief 힙 할당 없이 씬에서 TComponent 와 그 파생 컴포넌트를 순회합니다. 오브젝트를 훑지 않고 타입별 버킷을 돕니다(`visitComponentsOfType`).
         * @details 비용은 씬의 정확한 타입 수와 맞는 컴포넌트 수의 합입니다. 방문 순서는 약속하지 않습니다 — 순서가 결과에 나오는 곳은 모은 뒤 정렬합니다.
         *          버킷에서 꺼낸 포인터를 `static_cast` 로 바꿉니다. REFLECT 타입은 가상이 아닌 단일 상속만 받으므로(파서 7-b) 보정이 맞습니다.
         * @note 공유 잠금 안에서 콜백을 부릅니다. 콜백 안에서 오브젝트를 만들거나 지우거나 컴포넌트를 붙이면 안 됩니다(`ScopedIteration`).
         *       콜백은 매니저의 상수성대로 `TComponent*` · `const TComponent*` 를 받는다.
         */
        template <typename TComponent, typename Func>
        void forEachComponentOfType( const SceneIterationKey& key, Func&& func );
        template <typename TComponent, typename Func>
        void forEachComponentOfType( const SceneIterationKey& key, Func&& func ) const;

        /**
         * @brief 런타임 타입 @p pToType 이나 그 파생 컴포넌트를 순회합니다. 타입을 템플릿으로 모르는 곳(인스펙터 선택기)이 씁니다.
         * @details 콜백은 매니저의 상수성대로 `Component*` · `const Component*` 를 받는다.
         */
        template <typename Func>
        void forEachComponentOfType( const SceneIterationKey& key, const TypeInfo* pToType, Func&& func );
        template <typename Func>
        void forEachComponentOfType( const SceneIterationKey& key, const TypeInfo* pToType, Func&& func ) const;

        /**
         * @brief 태그 → 오브젝트 색인입니다. 태그로 오브젝트를 찾는 곳은 씬을 훑지 않고 `getTagIndex().findObjectsWithTags( required, 버퍼 )` 를 씁니다.
         * @details 카메라 · 프리미티브 레지스트리와 같은 자리입니다. 오브젝트의 태그를 읽거나 쓸 때마다 칸을 맞춥니다(`registerObjectTags`, TagIndex.h).
         */
        TagIndex& getTagIndex();
        /** @brief 태그 → 오브젝트 색인입니다. */
        const TagIndex& getTagIndex() const;

        /**
         * @brief 오브젝트 구조 세대입니다. 오브젝트 생성 · 파괴 표시 · 이름 · 부모 · 형제 순서 · 컴포넌트 붙이기와 떼기가 바뀔 때마다 오릅니다.
         * @details 계층 창의 행 모델 · HUD 의 오브젝트 수처럼 구조를 매 프레임 다시 모으던 쪽이 마지막 값과 비교해 바뀔 때만 다시 짓습니다.
         *          값은 같은 엔진(번호 공간 `ObjectIDAllocatorSubsystem`)의 매니저끼리 겹치지 않는다 — 시작 값이 매니저마다 한 번 받는 오브젝트 id 를 위 비트에 둔 값이다. 그래서 지운 매니저와 같은 주소에 새 매니저가 생겨도 캐시가 틀리지 않는다.
         *          읽기는 잠금이 없고 어느 스레드에서나 됩니다. 트랜스폼 · 활성 · 태그는 넣지 않습니다(트랜스폼은 `getTransformHierarchy().getGeneration`, 태그는 `TagIndex::getGeneration`).
         */
        uint64 getStructureGeneration() const;
#if defined( SW_DO_CHECKS )
        /** @brief 이 매니저의 오브젝트 · 컴포넌트 메모리 풀 사용량을 더합니다(디버그 통계). 매니저가 모르는 풀(프리팹 풀)은 개발 구현이 듭니다(`IObjectPoolListener`). */
        void collectPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const;
#endif
        /**
         * @brief 구조 세대를 올립니다. 구조를 바꾸는 세터(오브젝트 생성 · 파괴 · `GameObject::setName` · `setSiblingOrder` · 부착과 떼기 · 컴포넌트 붙이기와 떼기)만 부릅니다.
         * @details 편집 명령 쪽에서 부르지 않는다. 세터 한 곳에서 올려야 되돌리기 · 스크립트 · 게임 코드의 같은 변경을 빠뜨리지 않는다.
         */
        void notifyStructureChanged();

        /**
         * @brief 플레이를 시작합니다 — 살아 있는 오브젝트의 컴포넌트마다 onBeginPlay 를 한 번 부르고, 이후 붙는 컴포넌트는 다음 틱 단계에서 시작합니다.
         * @details 보통은 직접 부르지 않고 `SceneSubsystem::setScenePlaying` · 활성 씬 교체가 부릅니다. 두 번 불러도 컴포넌트마다 한 번입니다.
         */
        void beginPlay();
        /**
         * @brief `beginPlay` 를 시작한 @p budget 이 닳을 때까지 나눠 합니다. 다 시작했으면 true, 남았으면 false 이고 다음 프레임에 다시 불러 잇습니다(게임 스레드).
         * @details 시작하는 차례와 결과는 한 번에 한 것과 같다 — 예산이 닳은 컴포넌트에서 멈췄다가 거기서 잇는다. 예산이 닳아도 부를 때마다 하나는 나아간다. `hasBegunPlay` 는 첫 호출부터 true 이고,
         *          남은 동안 이 씬을 틱하지 않는다(먼저 시작한 것이 아직 시작하지 않은 것을 보지 않게). 언리얼 레벨 스트리밍이 `RouteActorInitialize` 를 프레임마다 나누는 자리다.
         */
        [[nodiscard]] bool beginPlay( const FrameTimeBudget& budget );
        /**
         * @brief 곧바로 틱할 월드를 시작합니다 — 컴포넌트는 모두 지금 시작하고, @p pieceBudget 이 닳으면 남은 조각(`Component::continueBeginPlay`)만 다음 틱들이 잇습니다(게임 스레드).
         * @details `beginPlay( budget )` 와 달리 끝날 때까지 틱을 막지 않는다. 화면 뒤에 숨길 수 없는 월드(넷 시뮬레이션의 두 월드)가 쓴다.
         */
        void beginPlayInTicks( const FrameTimeBudget& pieceBudget );
        /** @brief 도는 씬의 게임 스레드가 프레임마다 나눠 하는 일(시작 조각 · 지형 충돌 걸기 · 식생 셀 만들기)의 예산입니다(`SceneEngineSubsystems::makeActivationBudget`, 벽시계). 프레임 시스템이 `needsWholeFrameJobs` 면 무제한입니다. */
        FrameTimeBudget makeStartPieceBudget() const;

        /** @brief 씬 전환을 넘는 오브젝트(`GameObject::isPersistentAcrossScenes`)가 플레이를 시작할 때 받을 곳을 겁니다. 씬을 받아들이는 `SceneSubsystem` 이 겁니다. 없으면 알리지 않습니다. */
        void setPersistentStartHandler( const Delegate<void( GameObject* )>& handler );

        /** @brief 플레이를 끝냅니다 — 시작했던 컴포넌트마다 onEndPlay 를 한 번 부르고, 시작을 기다리던 줄을 비웁니다. */
        void endPlay();
        /**
         * @brief `endPlay` 를 시작한 @p budget 이 닳을 때까지 오브젝트마다 나눠 합니다. 다 끝냈으면 true, 남았으면 false 이고 다음에 불러 잇습니다(게임 스레드).
         * @details 끝내는 차례와 결과는 한 번에 한 것과 같다. `hasBegunPlay` 는 첫 호출부터 false 이고, 남은 동안 이 씬을 틱하지 않는다.
         */
        [[nodiscard]] bool endPlay( const FrameTimeBudget& budget );

        /**
         * @brief 씬 걸음 번호입니다. 한 걸음의 틱 · 틱 뒤 큐가 같은 값을 봅니다(`InteractableComponent` 의 걸음마다 한 번 완료).
         * @details 배속은 한 호스트 프레임에 여러 걸음을 돈다. 프레임 단위 표시는 `getFrameNumber` 입니다.
         */
        uint64 getUpdateCount() const { return _updateCount; }
        /** @brief 호스트 프레임 번호입니다. 배속으로 한 프레임을 여러 걸음에 돌아도 한 번만 오릅니다 — "이번 프레임에 세운 표시"(`CameraComponent::markCut`)가 씁니다. */
        uint64 getFrameNumber() const { return _frameNumber; }
        /** @brief 다음 `update` 가 같은 호스트 프레임의 걸음임을 알립니다(`Engine::advanceGameStep`). */
        void continueFrame() { _bContinueFrame = SW_TRUE; }
        /** @brief `update` 가운데 시간이 흐른 것의 수입니다 — 게임플레이가 프레임 수로 재는 창은 이것을 쓴다. 멈춘 프레임(로딩 화면 · 일시 정지)을 세면 로딩 길이에 따라 결과가 갈린다. */
        uint64 getRunningUpdateCount() const { return _runningUpdateCount; }

        /**
         * @brief 컴포넌트 등록(`onRegister`) · 로드 뒤 처리(`onPostLoad`)를 `endDeferredRegistration` 까지 미룹니다(중첩 가능). 씬을 짓는 배치(`Scene::instantiate`)가 씁니다.
         * @details 언리얼처럼 로딩 쪽은 생성 · 직렬화만 하고 훅은 게임 스레드에서 돈다 — 비동기 로드는 워커에서 지은 씬을 받는 게임 스레드가 끝낸다(`Scene::finishHeldRegistration`).
         *          예전에는 워커가 훅을 불러, 공유 에셋(머티리얼)을 만지는 훅이 게임 스레드의 초기화와 겹쳤다. 동기 로드도 같은 순서(값 읽기 → 등록 → 로드 뒤 처리)다.
         */
        void beginDeferredRegistration();
        /** @brief `beginDeferredRegistration` 의 짝입니다. 바깥 짝이면 미룬 등록을 붙은 순서로, 이어 미룬 로드 뒤 처리를 부릅니다(게임 스레드). */
        void endDeferredRegistration();
        /**
         * @brief 바깥 짝의 미룬 등록을 @p limit 개까지(등록 뒤 로드 뒤 처리, 합쳐서 센다), 그리고 시작한 @p budget 이 닳을 때까지 불러 큰 씬을 받는 프레임을 나눕니다(게임 스레드).
         * @details 언리얼 `LevelStreamingComponentsRegistrationGranularity`(개수) · `s.AsyncLoadingTimeLimit`(시간)과 같은 자리다. 예산이 닳아도 부를 때마다 하나는 부른다(나아감 보장).
         *          다 끝나면 true 이고 미루기가 풀린다(`endDeferredRegistration` 을 부르지 않는다). 남았으면 false 이고 다음 프레임에 다시 부른다 — 그동안 이 매니저는 활성 씬이 아니어야 한다
         *          (`SceneSubsystem` 가 씬을 받기 전에 부른다). 바깥 짝 하나만 쥔 동안만 부른다.
         */
        [[nodiscard]] bool processDeferredRegistration( FrameCountLimit limit, const FrameTimeBudget& budget );
        /**
         * @brief 막 붙은 컴포넌트를 등록합니다(`GameObject::attachCreatedComponent`). 미루는 중이면 줄에 세우고, 씬 밖 매니저(`TransientTag`)면 부르지 않습니다.
         * @details 워커에서 세운 매니저가 워커에서 훅을 부르면 단언한다(감사 A-15) — 씬 로드는 등록을 미루고, 씬 밖 상태 읽기는 `TransientTag` 로 만든다.
         */
        void registerComponent( Component& comp );
        /** @brief 값을 다 읽은 컴포넌트의 `onPostLoad` 를 부릅니다(`ObjectStateBatch`). 미루는 중이면 줄에 세우고, 씬 밖 매니저면 부르지 않습니다. 스레드 규칙은 `registerComponent` 와 같다. */
        void postLoadComponent( Component& comp );
        /**
         * @brief 오브젝트의 지금 태그를 색인에 맞추고 듣는 쪽(`GameObjectEvents::_tagsChanged`)에 알립니다. 태그를 바꾼 쪽(`GameObject`)과 읽은 쪽(`ObjectStateBatch`)만 부릅니다.
         * @details 미루는 중이면 컴포넌트 등록과 같은 줄에 세우고, 씬 밖 매니저면 아무것도 하지 않습니다. 스레드 규칙은 `registerComponent` 와 같다.
         */
        void registerObjectTags( GameObject& object );
        /** @brief 씬 밖 매니저(`TransientTag`)면 true 입니다. 읽은 뒤 검증(`ObjectStateBatch::finish`)이 건너뛴다 — 그 상태를 받는 산 오브젝트가 다시 검증한다. */
        bool isTransient() const { return _bTransient == SW_TRUE; }

        /** @brief 플레이 중(`beginPlay` 뒤, `endPlay` 전)이면 true 입니다. 이때 붙는 컴포넌트는 다음 틱 단계에서 onBeginPlay 를 받습니다. */
        bool hasBegunPlay() const;
        /**
         * @brief `Physics` 단계를 켜거나 끕니다(기본 켬). 끄면 물리 서비스가 진행하지 않습니다 — 틱만 도는 미리보기 씬이 씁니다(`ScenePreviewPolicy::_bPhysics`).
         */
        void setPhysicsStepEnabled( bool bEnabled ) { _bPhysicsStepEnabled = bEnabled; }
        /** @brief `Physics` 단계가 켜져 있으면 true 입니다. */
        bool isPhysicsStepEnabled() const { return _bPhysicsStepEnabled; }

        /**
         * @brief 씬 한 프레임을 진행합니다. `SceneFrameStep` 의 단계를 열거자 순서대로 돕니다.
         * @details 순서와 각 단계가 하는 일은 그 표 하나에 있습니다. 단계마다 `GT.Scene.tick.*` 프로파일 스코프가 있습니다.
         *          세계 시계가 1 배속을 넘으면 델타를 키우지 않고 씬 한 프레임을 1 배속 크기로 여러 번 돕니다(`SceneTimeClocks::computeStepCount`).
         *          두 번째 걸음부터 입력의 눌림 · 뗌은 가립니다.
         */
        void update( GameSeconds deltaTime );
        /**
         * @brief 이 씬의 시계 트리입니다. 세계 시계의 배속은 틱 · 고정 스텝 물리 · 애니메이션 · 씬 서비스를 함께 늦춥니다(언리얼 `AWorldSettings::TimeDilation`).
         * @details 게임 전체 배율(`GameTimeScaleSubsystem`)은 호스트가 `update` 의 델타에 이미 곱해 넘긴다. 배속은 저장하지 않는다 — 거는 쪽(게임 모드 · `TimeClockComponent`)이
         *          자기 상태에서 다시 정하고, 떠날 때 되돌린다.
         */
        SceneTimeClocks& getTimeClocks();
        /** @brief 이 씬의 시계 트리입니다(정의는 `Tick/SceneTimeClocks.h`). */
        const SceneTimeClocks& getTimeClocks() const;

        /**
         * @brief `TSystem::kFrameSystemKey` 로 붙은 시스템입니다. 없으면 nullptr 입니다. 키 하나에는 한 형식만 붙으므로(`getOrCreateFrameSystem`) 찾은 것을 그 형식으로 봅니다.
         * @details 언리얼 `UWorld::GetSubsystem<T>()` · 유니티 `World.GetOrCreateSystem<T>()` 자리다. 키 이름은 형식마다 한 번 만든다(프레임마다 도는 틱 뒤 일 · 조종자 틱이 부른다).
         */
        template <typename TSystem>
        TSystem* findFrameSystem() const
        {
            return static_cast<TSystem*>( findFrameSystemByKey( getFrameSystemKey<TSystem>() ) );
        }
        /** @brief @p TSystem 시스템을 반환합니다. 없으면 기본 생성해 붙입니다(게임 스레드, 틱 밖). 사용자로 세지 않으므로 수명을 쥐는 쪽은 `acquireFrameSystem` 을 쓴다. */
        template <typename TSystem>
        TSystem& getOrCreateFrameSystem()
        {
            TSystem* pSystem = findFrameSystem<TSystem>();
            if ( pSystem != nullptr )
                return *pSystem;
            return static_cast<TSystem&>( attachFrameSystem( getFrameSystemKey<TSystem>(), make_unique<TSystem>() ) );
        }
        /** @brief @p TSystem 시스템을 뗍니다. 붙어 있지 않으면 할 일이 없다. */
        template <typename TSystem>
        void removeFrameSystem()
        {
            removeFrameSystemByKey( getFrameSystemKey<TSystem>() );
        }
        /**
         * @brief `getOrCreateFrameSystem` 에 사용자 하나를 올립니다(게임 스레드, 틱 밖). 사용자는 끝에서 `releaseFrameSystem` 으로 짝을 맞춥니다(몸체는 `GameObjectManager.inl`).
         * @details 컴포넌트는 `onRegister` 에서 올리고 `onUnregister` 에서 내린다. 형식 목록이 아니라 수로 세므로 새 사용자를 더해도 시스템 쪽을 고치지 않는다.
         *          모듈을 내리면 컴포넌트가 먼저 지워지므로 매니저에 그 모듈의 시스템 형식이 남지 않는다(`ISceneFrameSystem` 의 약속).
         */
        template <typename TSystem>
        TSystem& acquireFrameSystem();
        /** @brief 사용자 하나를 내리고 마지막이면 뗍니다. 붙어 있지 않으면 할 일이 없다(매니저를 비울 때는 프레임 시스템이 컴포넌트보다 먼저 떨어진다). */
        template <typename TSystem>
        void releaseFrameSystem();
        /** @brief 프레임 시스템이 다음 프레임으로 미뤄 둔 일을 지금 끝냅니다(게임 스레드, 틱 밖). 미룬 일은 씬 상태에 실리지 않으므로, 물리 상태까지 짝지어 되돌릴 상태를 찍기 전에 부릅니다. */
        void finishFrameSystemJobs();
        /** @brief 지난 갱신이 다음 갱신의 첫 단계에서 마치기로 한 씬 서브시스템의 일을 지금 마칩니다(게임 스레드, 틱 밖). 월드 원점처럼 그 일의 결과가 기대는 것을 갱신 사이에 바꾸기 전에 부릅니다. */
        void completeCarriedJobs();
        /** @brief 씬 서브시스템이 넘긴 일이 모두 끝나길 기다립니다(게임 스레드, 결과는 아직 쓰지 않는다). 갱신 사이에 워커 여럿으로 씬을 읽기 전에 부릅니다. */
        void waitSubsystemJobs();

        /**
         * @brief 트랜스폼 계층입니다(루트 목록 · 더티 세대 · 플러시 알고리즘). 매니저는 소유하고 tick 의 단계만 정합니다.
         * @details `PrimitiveRegistry` 와 같은 자리입니다. 능력은 별도 타입이 갖고, 매니저는 순서만 정합니다. 병렬 시스템을
         *          하나 더하려면 이런 타입 하나와 tick 의 한 줄이면 됩니다. 매니저가 그 알고리즘을 알 필요가 없습니다.
         */
        SceneTransformHierarchy&       getTransformHierarchy();
        const SceneTransformHierarchy& getTransformHierarchy() const;

        /** @brief 더티 루트의 SceneComponent 월드 캐시를 계층 순으로 갱신합니다. `getTransformHierarchy().flush()` 와 같고, 부르는 쪽(게임 · 에디터 · 씬 서비스 20 여 곳)이 계층 헤더를 include 하지 않게 둔다. */
        void flushSceneTransforms();

        /** @brief 플러시를 기다리는 더티 루트가 하나라도 있으면 true 입니다. */
        bool hasDirtySceneTransforms() const;

        /**
         * @brief 트랜스폼 쓰기 여러 건을 한 번에 적용합니다. 건수가 많으면 워커에 나눕니다.
         * @details 세터를 컴포넌트마다 부르는 것과 결과가 같습니다(값이 같으면 건너뛰고, 바뀌면 더티 표시). 다른 것은
         *          (1) 핸들 해석 · 필드 쓰기 · 더티 표시가 워커에서 나란히 돌고 (2) 세대는 배치 끝에 한 번 오른다는 것입니다.
         *          핸들이 씬 컴포넌트가 아니거나 죽었으면 그 건은 건너뜁니다.
         *          틱 중에는 부를 수 없습니다. 워커가 트랜스폼을 읽는 구간이라 쓰면 안 되고, 구조 변경이 미뤄지는 구간이라
         *          부모 사슬이 흔들립니다. 그때는 건마다 세터로 돌립니다(세터가 틱 중 쓰기 길을 탑니다). 알고리즘은
         *          `SceneTransformHierarchy::applyBatch` 에 있습니다.
         * @return 실제로 값이 바뀐 건수입니다.
         */
        uint32 applyTransformBatch( const SceneTransformWrite* pWrite, uint32 count );

        /**
         * @brief 컴포넌트 틱 중이면 true 입니다. 이때 구조 변경(GameObject 생성 · addComponent · attach · detach)은 미뤄지고,
         *        트랜스폼은 읽기 전용이라 세터가 쓰기 큐로 갑니다.
         * @details 구조 동결과 트랜스폼 읽기 전용은 같은 구간이라 플래그 하나가 둘 다 답합니다(`StructuralChangeBuffer::isFrozen`).
         */
        bool isStructuralMutationFrozen() const { return _structuralChangeBuffer.isFrozen(); }
        /** @brief 동결 구간(틱 · 콜백) 안이면 true 입니다. 이때 컴포넌트 제거 · 비우기는 지연 파괴로 갑니다(`StructuralChangeBuffer::isComponentDestroyDeferred`). */
        bool isComponentDestroyDeferred() const { return _structuralChangeBuffer.isComponentDestroyDeferred(); }
        /**
         * @brief 콜백 동결 구간을 엽니다. 날 포인터 목록을 든 채 사용자 콜백(고정 스텝 훅 · 물리 사건 · 애니메이션 알림)을 부르는 자리가 그 동안 쥔다.
         * @details 구간 안의 컴포넌트 제거는 삭제 대기 표시만 하고 파괴 단계에서 해체한다. 트랜스폼 쓰기 · 컴포넌트 추가는 바로 된다(병렬 틱 동결과 다르다).
         */
        [[nodiscard]] ScopedStructuralFreeze freezeComponentDestroy() { return ScopedStructuralFreeze{ _structuralChangeBuffer, ScopedStructuralFreeze::Type::Callback }; }

        using StructuralChangeDelegate = StructuralChangeBuffer::Callback;
        using PostTickDelegate         = StructuralChangeBuffer::Callback;

        /** @brief 돌 때 @p target 을 다시 찾아 살아 있으면 @p func 에 넘기는 구조 변경을 넣습니다(`Component::deferIfStructureFrozen`). */
        void deferStructuralChange( ComponentHandle target, DeferredDelegateQueue::ComponentCallback func ) { _structuralChangeBuffer.deferStructuralChange( *this, target, std::move( func ) ); }
        /** @brief 돌 때 오브젝트 @p objectID 를 다시 찾아 살아 있으면 @p func 에 넘기는 구조 변경을 넣습니다(`GameObject::deferOnSelfStructural`). */
        void deferStructuralChange( uint64 objectID, DeferredDelegateQueue::ObjectCallback func ) { _structuralChangeBuffer.deferStructuralChange( *this, objectID, std::move( func ) ); }
        /**
         * @brief 틱 중의 계층 변경(attach · detach)을 구조 변경 큐에 넣고, 이번 단계에 계층 변경이 미뤄졌다고 적습니다.
         * @details 그 뒤로는 스테이지 경계의 트랜스폼 적용(`SceneTickScheduler`)을 하지 않습니다(`StructuralChangeBuffer::deferHierarchyChange`).
         */
        void deferHierarchyChange( StructuralChangeDelegate func ) { _structuralChangeBuffer.deferHierarchyChange( std::move( func ) ); }
        /** @brief 돌 때 @p target 을 다시 찾아 살아 있으면 @p func 에 넘기는 계층 변경을 넣습니다(`SceneComponent::attachToComponent` · `detachFromComponent`). */
        void deferHierarchyChange( ComponentHandle target, DeferredDelegateQueue::ComponentCallback func ) { _structuralChangeBuffer.deferHierarchyChange( *this, target, std::move( func ) ); }

        /**
         * @brief 병렬 틱 중의 트랜스폼 쓰기 한 건을 슬롯 큐에 올립니다. 세터가 `isStructuralMutationFrozen()` 일 때 부릅니다.
         * @details 큐는 `SceneTransformHierarchy` 의 것이고, 틱 뒤 `SceneTransformHierarchy::applyTickWrites` 가 `applyTransformBatch` 와 같은
         *          병렬 적용을 돕니다. 스크래치 슬롯을 받지 못한 스레드(도우미 칸이 다 찬 드문 경우)만 지연 델리게이트로 갑니다.
         */
        void queueTransformWrite( const SceneTransformWrite& write );

        /**
         * @brief 병렬 틱이 끝난 뒤 메인 스레드에서 실행할 작업을 넣습니다.
         * @details GameObject 생성 · addComponent · 데미지 · 태그 변경 같은 구조 · 공유 상태 변경에 씁니다.
         */
        void deferPostTick( PostTickDelegate func ) { _structuralChangeBuffer.deferPostTick( std::move( func ) ); }
        /**
         * @brief 틱 뒤 큐에 @p TSystem 의 일 @p pass( 시스템, 매니저 ) 를 넣습니다. 큐가 돌 때 시스템을 다시 찾고, 떨어졌으면 부르지 않습니다.
         * @details 시스템을 붙잡지 않는 까닭: 큐가 돌기 전에 마지막 컴포넌트가 떠나 시스템이 떨어졌을 수 있다(`releaseFrameSystem`).
         */
        template <typename TSystem, typename TPass>
        void deferFrameSystemPass( TPass pass )
        {
            GameObjectManager* pManager = this;
            const auto         task     = [pManager, pass]
            {
                TSystem* pSystem = pManager->findFrameSystem<TSystem>();
                if ( pSystem != nullptr )
                    pass( *pSystem, *pManager );
            };
            // 시스템마다 프레임마다 거는 일이다. @p pass 의 캡처가 커서 인라인 버퍼를 넘으면 호출마다 힙을 잡으므로 컴파일에서 막는다.
            static_assert( PostTickDelegate::kStoresInline<std::decay_t<decltype( task )>>, "frame system pass must fit the delegate inline buffer" );
            deferPostTick( task );
        }

        /**
         * @brief 구조 변경이 얼어 있으면 deferPostTick 으로 미루고, 아니면 바로 실행합니다.
         * @details createGameObject + addComponent + 초기화를 한 람다로 묶을 때 씁니다.
         */
        void executeOrDeferPostTick( PostTickDelegate func ) { _structuralChangeBuffer.executeOrDeferPostTick( std::move( func ) ); }

        /**
         * @brief 컴포넌트 @p self 에 대한 일을 executeOrDeferPostTick 으로 넘깁니다. 실행할 때 타입 핸들로 다시 찾고, 사라졌거나 삭제 대기면 부르지 않습니다.
         * @details 틱 중이면 틱 뒤로 미루고 아니면 바로 실행하는 의미는 executeOrDeferPostTick 과 같습니다.
         *          핸들을 받지 않고 컴포넌트를 받습니다. 타입(`TComponent`)은 @p self 에서 추론하고 핸들은 여기서 만들므로, 다른 컴포넌트의 핸들에
         *          이 타입의 일을 거는 실수(핸들과 템플릿 인자가 어긋나는 것)가 형식으로 없습니다. `const` 멤버 함수 안의 `*this` 도 받습니다.
         *          func 는 붙잡은 값이 없는 람다여야 하며(감싼 일이 델리게이트 인라인 버퍼를 넘지 않게 — `makeComponentPostTickTask` 의 static_assert) `func( TComponent& )` 또는
         *          `func( TComponent&, GameObjectManager& )` 로 부릅니다.
         *          const 매니저에서도 부릅니다(명령 버퍼). 일을 거는 것은 씬을 바꾸지 않는다 — 틱 중에는 늘 큐로 가고, 쓰기 가능한 매니저는 틱 밖 · 틱 뒤에
         *          도는 @p func 만 받는다(언리얼 Mass 의 읽기 전용 처리기도 `Defer()` 명령 버퍼는 연다). 그래서 틱에서 부르는 예약 도우미가 쓰기 가능한 매니저를 꺼내지 않는다.
         */
        template <typename TComponent, typename TFunc>
        void executeOrDeferPostTickOnComponent( const TComponent& self, TFunc func ) const;

        /**
         * @brief `executeOrDeferPostTickOnComponent` 와 같되 늘 틱 뒤(게임 스레드의 씬 프레임)로 미룹니다 - 바로 실행하지 않는다.
         * @details 비동기 씬 로드의 워커에서 불리는 `onPostLoad` 처럼 게임 스레드가 아닌 곳에서 공유 자원(머티리얼 · 프리미티브 레지스트리)을 만질 일을 넘길 때 쓴다.
         *          구조 변경 버퍼는 씬 프레임마다 비워지므로 편집 모드(플레이 전)에서도 돈다 - `onBeginPlay` 로 넘기면 편집 모드에서는 오지 않는다.
         */
        template <typename TComponent, typename TFunc>
        void deferPostTickOnComponent( const TComponent& self, TFunc func ) const;

        /**
         * @brief 씬 일 하나를 `executeOrDeferPostTick` 으로 넘깁니다 — @p func 는 `func( GameObjectManager& )` 로 쓰기 가능한 매니저를 받고, 붙잡은 값(핸들 · 값)을 가질 수 있다.
         * @details const 매니저에서도 부르는 명령 버퍼다(`executeOrDeferPostTickOnComponent` 와 같은 까닭). 핸들은 돌 때 다시 찾는다.
         *          매니저는 항목 칸이 들고 @p func 에는 캡처하지 않는다 — 감싸는 람다가 매니저와 @p func 를 함께 캡처하면 인라인 버퍼(40 B)를 넘었다.
         */
        void executeOrDeferPostTickOnScene( DeferredDelegateQueue::SceneCallback func ) const
        {
            // 명령 버퍼 — 쓰기 가능한 매니저는 일이 도는 때(틱 밖 · 틱 뒤)에만 @p func 로 나간다
            _structuralChangeBuffer.executeOrDeferPostTick( *const_cast<GameObjectManager*>( this ), std::move( func ) );
        }

    private:
        /** @brief 타입 핸들 열쇠(`ComponentHandleCastKey`)를 내는 접근 형식입니다. `makeTypedHandle` 만 쓴다(정의는 `GameObjectManagerResolve.inl`). */
        struct ComponentHandleCastAccess;

        /** @brief 컴포넌트 일을 핸들로 다시 찾아 부르는 틱 뒤 작업입니다(위 두 함수가 함께 쓴다). 사라졌거나 삭제 대기면 부르지 않는다. */
        template <typename TComponent, typename TFunc>
        PostTickDelegate makeComponentPostTickTask( const TComponent& self, TFunc func ) const;

        /** @brief 이름 붙은 프레임 시스템(`ISceneFrameSystem`)입니다. 없으면 nullptr 입니다. */
        FUNCTION( TestCallable )
        ISceneFrameSystem* findFrameSystemByKey( const hashed_string& key ) const;
        /**
         * @brief 프레임 시스템을 붙이고(소유) 붙은 시스템을 돌려줍니다. 붙인 순서가 `FrameSystems` 단계의 실행 순서이고, 단계가 도는 중에 붙인 것은 다음 프레임부터 돕니다.
         * @details 거절되면(`SceneFrameSystemList::add` — 같은 이름, 붙인 순서와 모순인 접근 선언) 모든 구성에서 멈춘다(`FatalFormat::reportFatalError`). 없으면 만드는 자리(`getOrCreateFrameSystem`)가 쓴다.
         */
        FUNCTION( TestCallable )
        ISceneFrameSystem& attachFrameSystem( const hashed_string& key, unique_ptr<ISceneFrameSystem>&& pSystem );
        /** @brief 프레임 시스템을 떼어 놓습니다(없으면 할 일이 없다). 단계가 도는 중이면 그 단계가 끝난 뒤 놓습니다 — 도는 시스템이 자신을 떼어도 된다. */
        FUNCTION( TestCallable )
        void removeFrameSystemByKey( const hashed_string& key );

    public:
        /**
         * @brief 그릴 수 있는 컴포넌트의 레지스트리입니다.
         * @details `PrimitiveRegistry` 와 같은 자리입니다. 능력은 별도 타입으로 두고 매니저는 그것을 소유만
         *          합니다. 컴포넌트는 등록 시점에 이것을 받아 들고 있으므로, 매니저 전체를 알 필요가 없습니다.
         */
        PrimitiveRegistry& getPrimitiveRegistry();
        /** @brief 움직인 씬 컴포넌트를 구독자마다 모으는 곳입니다. 구독은 `SceneMoveListener` 로 합니다. */
        SceneMoveQueue& getMoveQueue();
        /** @brief 그릴 수 있는 컴포넌트의 레지스트리입니다. */
        const PrimitiveRegistry& getPrimitiveRegistry() const;

        /**
         * @brief 타입별 컴포넌트 레지스트리입니다(빛 · 2D 그림자 가림막 · 상호작용 대상 · 환경 질의 대상 …).
         * @details 프리미티브와 같은 이유로 있습니다. 매 프레임 씬을 뒤져 찾지 않고, 컴포넌트가 붙을 때 등록받습니다 —
         *          `forEachComponentOfType` 은 타입별 버킷을 돌지만 공유 잠금을 잡고 순서를 약속하지 않으므로, 등록 순서 · 채널 · 잠금 없는 읽기가 필요한
         *          프레임 경로는 이 레지스트리를 씁니다. 자세한 사연은 ComponentRegistry.h 에 있습니다.
         */
        ComponentRegistry& getComponentRegistry();
        /** @brief 타입별 컴포넌트 레지스트리입니다. */
        const ComponentRegistry& getComponentRegistry() const;

        /**
         * @brief 카메라 컴포넌트의 레지스트리입니다. 역할 · 우선순위로 고르는 규칙(`selectCamera`)도 여기 하나입니다.
         * @details 빛과 같은 이유로 있습니다 — 게임 · 에디터 카메라 선택이 씬 전체를 훑지 않습니다. 자세한 사연은 CameraRegistry.h 에 있습니다.
         */
        CameraRegistry& getCameraRegistry();
        /** @brief 카메라 컴포넌트의 레지스트리입니다. */
        const CameraRegistry& getCameraRegistry() const;

        /**
         * @brief 틱에 참여하는 오브젝트의 레지스트리입니다(언리얼 `FTickTaskManager` 의 자리). 자세한 사연은 TickRegistry.h 에 있습니다.
         * @details 틱 디스패치(`SceneTickScheduler`)가 소유합니다. 컴포넌트가 틱을 켜고 끄면 소유 오브젝트가 여기에 표시하고, 디스패치 전에
         *          표시된 오브젝트만 다시 훑습니다.
         */
        TickRegistry& getTickRegistry();
        /**
         * @brief 고정 스텝 그룹 @p group 을 돕니다(`SceneTickScheduler::tickFixedStepGroup`) — 물리 프레임(`ScenePhysicsSubsystem::step`)이 게임 스레드에서 `freezeComponentDestroy` 구간 안에서 부른다.
         * @return 부른 구성원 수입니다.
         */
        uint32 tickFixedStepGroup( FixedStepGroup group, const FixedStepContext& context, const ScopedStructuralFreeze& freeze );
        /** @brief 고정 스텝 그룹의 구성원 · 구간입니다(`SceneTickScheduler::getFixedStepTickList` — 컴포넌트가 등록 동안 넣고 해제에서 뺀다). 게임 스레드에서만. */
        FixedStepTickList& getFixedStepTickList();

        /**
         * @brief 핸들이 가리키는 컴포넌트를 찾습니다. 삭제 예정이면 nullptr 입니다. 타입을 아는 곳은 타입 핸들(`TComponentHandle<T>`)의 찾기를 씁니다.
         * @details 상수성은 `findGameObjectByName` 과 같다 — const 매니저에서는 const 포인터다.
         */
        Component*       resolveComponent( ComponentHandle handle );
        const Component* resolveComponent( ComponentHandle handle ) const;

        /**
         * @brief 풀지 못하고 남긴 컴포넌트 참조의 키 글을 기억합니다(`ObjectStateBatch::resolveComponentReference`).
         * @details 남긴 핸들은 키의 해시만 들어, 이것이 없으면 다음 글 저장이 `#<16진>` 대신 숫자를 적는다. 해시와 글의 짝은 바뀌지 않아 비우지 않는다.
         *          바이트(세이브 · 스냅샷 · 쿠킹본)는 핸들마다 키의 지역 id 를 함께 싣는다 — 다른 실행이 읽어도 이 표가 다시 찬다.
         */
        void rememberComponentKey( uint64 keyHash, string_view key );
        /** @brief `rememberComponentKey` 로 기억한 키 글입니다. 없으면 빈 글입니다. */
        string_view findComponentKey( uint64 keyHash ) const;

        /**
         * @brief 컴포넌트 레지스트리에 타입 T 로 오른 것 중 켜진 것(`Component::isActiveInHierarchy`, 삭제 대기 아님)마다 @p func( T& ) 를 등록 순서로 부릅니다.
         * @details 틱 대신 씬 서브시스템 · 프레임 시스템이 자기 타입을 한 곳에서 한 번에 도는 길이다(언리얼 WorldSubsystem 이 등록받은 목록을 돌고 Mass 처리기가 한 종류를 한 번에 도는 자리 —
         *          매 틱 자기 일을 통째로 틱 뒤 큐로 미루던 컴포넌트가 여기로 온다, `Gameplay.md`). 핸들 사본(@p inoutListScratch, 부르는 쪽의 재사용 버퍼)을 돌고 하나씩 다시 찾으므로
         *          @p func 가 구조를 바꿔도(만들기 · 지우기 · 등록) 된다. 게임 스레드, 틱 밖에서 부른다.
         */
        template <typename T, typename TFunc>
        void forEachActiveRegistered( vector<ComponentHandle>& inoutListScratch, TFunc&& func )
        {
            forEachRegisteredByActivity<T>( inoutListScratch, true, std::forward<TFunc>( func ) );
        }
        /** @brief `forEachActiveRegistered` 의 짝 — 꺼진 것(삭제 대기 아님)마다 @p func( T& ) 를 부릅니다. 꺼진 지역 볼륨이 든 대상을 내보내는 자리(`ZoneSystem`)가 쓴다. */
        template <typename T, typename TFunc>
        void forEachInactiveRegistered( vector<ComponentHandle>& inoutListScratch, TFunc&& func )
        {
            forEachRegisteredByActivity<T>( inoutListScratch, false, std::forward<TFunc>( func ) );
        }

        /**
         * @brief 타입 핸들이 가리키는 컴포넌트를 `T*` 로 찾습니다. 삭제 예정이면 nullptr 입니다.
         * @details 타입 없는 찾기 뒤에 `static_cast` 합니다(REFLECT 타입은 가상이 아닌 단일 상속뿐이라 보정이 맞습니다).
         *          Shipping 이 아닌 모든 구성에서 대상의 타입을 확인합니다. 핸들은 id 만 담으므로, id 를 다른 타입이 받으면(핫 리로드, 되돌리기의 id 복원)
         *          캐스트가 다른 타입의 칸을 읽습니다. 어긋나면 오류 로그와 Debug 단언을 남기고 nullptr 을 반환합니다. 그런 길이 없는 Shipping 만 확인을 뺍니다.
         *          상수성은 `findGameObjectByName` 과 같다 — const 매니저에서는 `const T*` 다.
         */
        template <typename T>
        T* resolveComponent( TComponentHandle<T> handle );
        template <typename T>
        const T* resolveComponent( TComponentHandle<T> handle ) const;

        /**
         * @brief 타입 없는 핸들 @p handle 에서 타입 핸들을 만듭니다. 대상의 타입을 확인하는 유일한 길입니다(다운캐스트도 `untyped()` 로 여기를 지납니다).
         * @details | 입력 | 결과 | @p outHandle |
         *          | 무효 핸들 | `Success` | 무효 타입 핸들 |
         *          | 대상이 `T` 이거나 그 파생 | `Success` | 타입 핸들 |
         *          | 대상의 타입이 다름 | `TypeMismatch`, 오류 로그 | 바꾸지 않음 |
         *          | 대상이 없음(파괴됨, 삭제 대기) | `TargetMissing`, 오류 로그 | 바꾸지 않음 |
         *          실패를 빈 핸들로 바꾸지 않습니다. 빈 핸들은 "대상 없음"이라는 정상 값과 구분되지 않아, 타입이 틀린 핸들이 조용히 사라지기 때문입니다.
         *          대상 없음을 정상으로 보는 쪽은 그 결과를 직접 처리합니다.
         */
        template <typename T>
        [[nodiscard]] TypedHandleResult makeTypedHandle( ComponentHandle handle, TComponentHandle<T>& outHandle ) const;

        /** @brief 핸들이 가리키는 오브젝트를 찾습니다. 파괴됐거나 삭제 대기면 nullptr 입니다. 락을 잡지 않습니다(`findGameObjectByID`). 상수성은 `findGameObjectByName` 과 같다. */
        GameObject*       resolveGameObject( GameObjectHandle handle );
        const GameObject* resolveGameObject( GameObjectHandle handle ) const;

        /** @brief 생성자로 받은 엔진 서비스 묶음입니다(빌린 포인터들). 씬 서브시스템이 만들어질 때 자기 칸을 읽습니다. */
        const SceneEngineSubsystems& getSceneEngineSubsystems() const { return _services; }
        /** @brief 오브젝트 · 컴포넌트 id 를 내는 번호 공간입니다(엔진 범위 — 엔진 없는 매니저는 자기 것). 워커에서도 부른다(원자값). */
        ObjectIDAllocatorSubsystem& getObjectIDAllocator() const { return *_pObjectIDAllocator; }
        /**
         * @brief 이 씬의 범위입니다 — 씬 서브시스템을 소유하고, 부모가 엔진 범위라 엔진 서비스도 타입으로 찾는다(`ISubsystemLocator::findSubsystemFrom<T>( &scope )`).
         * @details 언리얼 `UWorld` 의 서브시스템 컬렉션과 같은 자리입니다.
         */
        const SubsystemCollection& getSceneScope() const;
        /**
         * @brief 이 씬의 서비스 @p TService 입니다(`ISceneSubsystem.h`). 레지스트리의 서비스는 매니저마다 하나씩 늘 있습니다.
         * @details 언리얼 `UWorld::GetSubsystem<T>()` 와 같은 자리입니다. 코어는 서비스 타입을 모르고, 부르는 쪽이 그 타입의 헤더를 듭니다
         *          (`manager.getSubsystem<sw::ScenePhysicsSubsystem>()` · `getSubsystem<sw::SceneAudioSubsystem>()` · `getSubsystem<SceneNavigationSubsystem>()` · `getSubsystem<AnimationSubsystem>()`).
         */
        template <typename TService>
        TService& getSubsystem()
        {
            return getSceneScope().get<TService>();
        }
        /** @brief 이 씬의 서비스 @p TService 입니다. */
        template <typename TService>
        const TService& getSubsystem() const
        {
            return getSceneScope().get<TService>();
        }
        /** @brief 이번 프레임의 화면 뷰 · 곧 볼 카메라 · 틱 전에 떠 둔 시점입니다(정의는 `SceneViewSet.h`). */
        SceneViewSet& getViews();
        /** @brief 이번 프레임의 화면 뷰 · 곧 볼 카메라 · 틱 전에 떠 둔 시점입니다. */
        const SceneViewSet& getViews() const;
        /** @brief 모든 씬 서브시스템에 씬 원본 경로를 알립니다(`ISceneSubsystem::onSceneLoading`, 노드를 짓기 전에 씬이 부른다). */
        void notifySceneLoading( string_view sourcePath );
        /** @brief 이 매니저의 오브젝트 자리가 기준한 월드 원점입니다(절대 = 로컬 + 원점, 처음은 0). 바꾸는 것은 씬이다(`Scene::shiftWorldOrigin` · 복원). 틱 워커가 읽어도 된다 — 원점은 틱 밖에서만 바뀐다. */
        const WorldOrigin& getWorldOrigin() const;
        /** @brief 월드 원점을 적습니다 — 오브젝트는 옮기지 않는다(씬이 옮기거나, 복원된 자리가 이미 그 원점 기준이다). */
        void setWorldOrigin( const double3& origin );
        /** @brief 모든 씬 서브시스템과 컴포넌트에 월드 원점이 @p delta 만큼 옮겨졌다고 알립니다(`ISceneSubsystem::onWorldOriginShifted` · `Component::onWorldOriginShifted`, 씬이 루트를 옮긴 뒤 부른다). */
        void notifyWorldOriginShifted( const float3& delta );
        /**
         * @brief @p traveler 를 링크 @p link 로 넘깁니다 — 루트를 순간이동(`TeleportType::TeleportPhysics`)하고 돌린 뒤 모든 컴포넌트에 알립니다(`Component::onLinkTraversed`). 게임 스레드, 틱 밖.
         * @details 속도 · 시선 · 경로처럼 트랜스폼 밖의 운동은 그것을 든 컴포넌트가 옮긴다. 물리의 지난 자리 보간은 순간이동이라 잇지 않는다.
         */
        void traverseLink( GameObject& traveler, const SceneLinkTransform& link );
        /** @brief 모든 씬 서브시스템에 미리보기 정책을 적용합니다(`ISceneSubsystem::applyPreviewPolicy`). */
        void applyPreviewPolicy( const ScenePreviewPolicy& policy );
        /** @brief 모든 씬 서브시스템이 라이트 목록 맨 뒤에 원소를 붙입니다(`ISceneSubsystem::contributeLights`). */
        void collectSubsystemLights( vector<GPULight>& inoutList ) const;
        /** @brief 모든 씬 서브시스템이 입자 그리기를 냅니다(`ISceneSubsystem::contributeParticles`). */
        void collectServiceParticles( ISceneParticleSink& sink ) const;
        /** @brief 씬 서브시스템을 씬 서브시스템 차례로 @p outListSubsystem 에 채웁니다(`SubsystemSimulationChunks::write` 가 걷고, 선언은 각자의 `getSimulationState` 다). */
        void collectSimulationStateEntries( vector<Subsystem*>& outListSubsystem ) const;
        /** @brief 씬 서브시스템만의 키 덩이를 @p outBytes 에 씁니다(`SubsystemSimulationChunks::write`). 게임 스레드, 틱 밖. */
        [[nodiscard]] bool writeSimulationState( vector<uint8>& outBytes ) const;
        /** @brief `writeSimulationState` 의 바이트로 씬 서브시스템을 되돌립니다(`SubsystemSimulationChunks::restore`). 씬 스냅숏 복원 뒤에 부릅니다. */
        [[nodiscard]] bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context );

        /**
         * @brief 게임플레이의 파괴입니다. GameObject 를 자식과 함께 지연 삭제 큐에 넣습니다(언리얼 `DestroyActor` 가 붙은 액터를 함께 없애는 것과 같다).
         * @details 대상의 `IDestroyHandler` 컴포넌트(되감기의 파괴 취소)가 맡으면 지우지 않습니다. 핸들 · 목록 판도 여기를 지납니다. 오브젝트 쪽에는 지우는 함수를 두지 않는다 — 병렬 틱이 받는 매니저는 const 라
         *          제 오브젝트를 지우는 호출도 컴파일되지 않고, 틱 뒤 작업 · 게임 스레드 서브틱이 받는 쓰기 가능한 매니저로 지운다. 멤버 · 캡처로 든 매니저로 병렬 틱에서 부르면 요청만 기록되고
         *          표시는 틱 뒤 큐가 (디스패치, 쓴 오브젝트, 부른 순서) 순으로 세운다(`StructuralChangeBuffer::isInParallelTick`). 그때 호출 직후의 `isPendingDestroy` 는 아직 false 다. 아래 파괴 함수도 같다. 부모가 사라져도 남길 자식은 그 자식이 표시한다(`GameObject::setKeptWhenParentDestroyed`) — 부르는 쪽 깃발로 자식 전부를 남기는 길은 두지 않는다.
         * @param pTarget 삭제할 게임 오브젝트
         */
        void destroyGameObject( GameObject* pTarget );
        /**
         * @brief 오브젝트의 내용(아이템 · 생물 기록 · 새 몸)을 다른 곳에 넘긴 뒤의 파괴입니다. 넘긴 쪽은 `destroyGameObject` 대신 이것을 부릅니다.
         * @details 파괴를 맡는 컴포넌트가 있으면 @p undo 를 쥐었다가 되살리기 직전에 부른다. 없으면 그대로 지우고 @p undo 는 버린다.
         *          `destroyGameObject` 로 지우면 되감기가 넘긴 것은 둔 채 오브젝트만 되살려 내용이 둘이 된다.
         */
        void destroyGameObjectAfterTransfer( GameObject* pTarget, DestroyUndo undo );
        /**
         * @brief 새 몸으로 바꾼 파괴(진화 · `object.replace`)의 되돌림입니다. @p replacement 를 없애고 옛 오브젝트를 되살립니다.
         * @details 새 몸이 이미 사라졌으면(보관했다 · 죽었다) 거절해 옛 오브젝트를 되살리지 않는다.
         */
        [[nodiscard]] static DestroyUndo makeReplacementUndo( const GameObjectHandle& replacement );
        /** @brief 핸들이 가리키는 오브젝트를 지웁니다. 빈 핸들, 이미 지운 대상, 다른 생을 가리키는 핸들이면 아무것도 하지 않습니다(유니티 `Object.Destroy` 가 파괴된 대상을 받을 때와 같다). */
        void destroyGameObject( GameObjectHandle handle );
        /** @brief @p inoutListHandle 이 가리키는 오브젝트를 모두 지우고 목록을 비웁니다. 지운 핸들을 쥔 채 남지 않게 한다. */
        void destroyGameObjects( vector<GameObjectHandle>& inoutListHandle );
        /** @brief 파괴를 맡는 컴포넌트에 묻지 않고 지연 삭제 큐에 넣습니다. 자식 규칙은 `destroyGameObject` 와 같습니다. */
        void removeGameObject( GameObject* pTarget, const ObjectRemovalKey& key );

        /** @brief Component 를 지연 삭제 큐에 넣습니다. 처리 때 핸들로 다시 찾으므로, 그 사이 다른 경로가 먼저 해제해도 안전합니다. */
        void destroyComponent( Component* pComp );

        /** @brief 지연 삭제 큐의 오브젝트 · 컴포넌트를 실제로 해제하고, 놓은 오브젝트 id 를 씬 서비스에 알립니다(`ISceneSubsystem::onObjectsDestroyed`). */
        void processDeferredDestruction( const ObjectDestructionKey& key );

        /** @brief `clear` 가 다시 거두는 횟수의 상한입니다. 해체가 만든 오브젝트의 해체가 또 만드는 사슬은 이보다 짧아야 한다. */
        static constexpr uint32 kMaxClearRounds = 16;
        /**
         * @brief 오브젝트 · 대기 목록 · 시작 대기열을 모두 비우고 풀을 해제합니다. 계층 · 프레임 시스템 · 씬 서브시스템이 든 것도 비웁니다.
         * @details `kMaxClearRounds` 번 거둔 뒤에도 해체 콜백이 만든 오브젝트가 남으면 멈춥니다(`FatalFormat::reportFatalError`). 풀은 소멸자 없이 메모리만 놓으므로 남긴 채 비우면 포인터가 매달린다.
         */
        void clear( const ObjectDestructionKey& key );
        /**
         * @brief `clear` 를 시작한 @p budget 이 닳을 때까지 오브젝트마다 나눠 합니다. 다 비웠으면 true, 남았으면 false 이고 다음 `clear` 가 잇습니다(소멸자도 잇는다).
         * @details 해체하는 차례와 결과는 한 번에 한 것과 같다. 첫 호출에 모든 오브젝트가 목록 · 이름 · id 표에서 빠져 찾히지 않는다. 남은 동안 이 씬을 틱하거나 그리지 않는다.
         */
        [[nodiscard]] bool clear( const ObjectDestructionKey& key, const FrameTimeBudget& budget );

        /** @brief 이번 프레임에 추가된 GameObject 를 활성 목록에 합칩니다. */
        void mergePendingAdds();
        /**
         * @brief 플레이 중에 붙어 줄을 선 컴포넌트의 onBeginPlay 를 부릅니다(게임 스레드, 틱 밖). 도는 중에 선 것은 다음 번에 돕니다.
         * @details 씬 프레임의 시작 단계가 부르고, 상태 복원도 다시 세운 오브젝트를 그 자리에서 시작하려고 부른다(`GameStateSnapshot`).
         *          머리에서 주인이 다시 세운 파생 몸에 읽은 상태를 입힌다(`restoreDerivedStates`). 하나라도 입혔거나 시작했으면 true 다.
         *          그 몸의 시작이 입힌 칸을 바꾸면 시작 뒤에 그 컴포넌트 기록만 다시 입힌다(`ComponentStateCodec::restoreChangedEntries`). 스폰 초기화가 읽은 상태를 덮지 못한다.
         *          상태 복원은 시작이 또 세운 파생까지 시작하고 입히려고 false 가 될 때까지 부른다.
         */
        bool dispatchPendingBeginPlay();
        /**
         * @brief `dispatchPendingBeginPlay` 를 시작한 @p budget 이 닳을 때까지 나눠 합니다. 한 번 돌 것을 다 했으면 true, 남았으면 false 이고 다음에 불러 잇습니다.
         * @details 차례와 결과는 한 번에 한 것과 같다. 예산이 닳아도 컴포넌트 하나는 나아간다. 남은 동안 이 씬을 틱하지 않는다.
         * @param outStarted 하나라도 입혔거나 시작했으면 true 로 바꿉니다(false 로 되돌리지 않는다 — 나눠 부르는 쪽이 들고 있다).
         */
        [[nodiscard]] bool dispatchPendingBeginPlay( const FrameTimeBudget& budget, bool& outStarted );
        /**
         * @brief 씬 틱의 시작 단계입니다. `dispatchPendingBeginPlay` 처럼 줄을 선 컴포넌트를 모두 시작하되, @p pieceBudget 이 닳으면 남은 조각은 `continueTickBeginPlay` 에 맡깁니다.
         * @details 틱하는 월드는 시작한 컴포넌트를 프레임 사이에 멈출 수 없어(다른 것이 이미 돈다) 조각만 나눈다.
         */
        void dispatchTickBeginPlay( const FrameTimeBudget& pieceBudget );
        /** @brief 앞선 틱이 남긴 시작 조각을 시작한 순서로 @p pieceBudget 이 닳을 때까지 잇습니다. 닳아도 하나는 나아갑니다. */
        void continueTickBeginPlay( const FrameTimeBudget& pieceBudget );

        /** @brief 주인 컴포넌트가 세운 파생 오브젝트의 장부입니다(정의는 `SpawnedChildRegistry.h`). 읽기만 내준다 — 적는 길은 `Component::recordSpawnedChild` 와 `restoreDerivedStates` 다. */
        const SpawnedChildRegistry& getSpawnedChildren() const;
        /**
         * @brief 상태 복원이 읽은 @p spawner 의 파생 몸 상태를 둡니다(앞에 둔 그 주인의 것은 버린다). `ComponentStateCodec::restoreObject` 가 주인의 상태보다 먼저 부른다.
         * @details 주인이 같은 열쇠로 다시 세우면(`Component::recordSpawnedChild`) 그 몸에 짝짓고, 다음 시작 단계(`dispatchPendingBeginPlay`) 머리에서 입힌다.
         *          그 사이에 주인이 몸을 꾸며도(자리 · 프리셋 · 바라보는 쪽) 입힌 값이 이긴다. 감독마다 입히는 때를 손으로 맞추지 않게 한 자리다.
         *          짝짓지 못한 상태는 주인이 시작한 뒤 처음 오는 시작 단계에서 버린다(주인이 그 열쇠를 다시 세우지 않았다).
         */
        void restoreDerivedStates( const Component& spawner, vector<SpawnedChildState>&& listState );

        /**
         * @brief 아직 병합되지 않은 오브젝트를 대기 목록에서 빼 드러나지 않게 두고 컴포넌트에 `isStaged` 를 켭니다. 스트리밍 셀을 여러 프레임에 나눠 지을 때 다 짓기 전의 오브젝트입니다(언리얼 레벨 스트리밍의 AddToWorld 중인 액터).
         * @details 병합 · 순회 · 틱 · 시작 · 타입별 순회에 들지 않고 id 로만 찾힌다(셀의 배치가 잇는다). 지우면 파괴가 이 목록에서도 빼고, 비우기(`clear`)는 함께 해체한다.
         *          대기 목록에 없는 id(이미 병합됨 · 없음)는 건너뛴다. 등록(onRegister)은 지은 쪽이 미뤄 들고 있다가 드러낼 때 부른다(`swapDeferredRegistration`).
         */
        void stageGameObjects( span<const uint64> listObjectID );
        /** @brief `stageGameObjects` 로 둔 오브젝트를 대기 목록으로 되돌리고 틱 항목을 다시 만들게 합니다(다음 병합에서 드러난다). */
        void releaseStagedGameObjects( span<const uint64> listObjectID );
        /**
         * @brief 미룬 등록 · 로드 뒤 처리 줄을 @p inoutListRegister · @p inoutListPostLoad 와 맞바꿉니다. 미루는 중에만 부릅니다.
         * @details 셀을 나눠 지을 때 그 셀의 줄만 따로 모은다 — 짓는 동안 맞바꿔 넣고 끝에 다시 맞바꿔 빼면, 바깥 미루기가 쥔 줄은 그대로이고 셀의 줄은 셀이 든다.
         */
        void swapDeferredRegistration( vector<ComponentHandle>& inoutListRegister, vector<ComponentHandle>& inoutListPostLoad );
        /** @brief 따로 모은 줄(`swapDeferredRegistration`)을 미룬 줄 뒤에 붙입니다. 미루는 중에만 부릅니다 — 바깥 짝이 끝날 때 붙은 순서로 부른다. */
        void appendDeferredRegistration( const vector<ComponentHandle>& listRegister, const vector<ComponentHandle>& listPostLoad );

        /**
         * @brief 모듈이 내려가기 전에, 그 모듈이 정의한 컴포넌트 타입의 살아 있는 인스턴스를 모두 지웁니다.
         * @details 팩토리 · 타입 · 전역 변수는 등록 해제되지만 씬은 엔진이 소유해 모듈보다 오래 삽니다. 인스턴스가 남으면
         *          vtable 이 사라진 객체가 씬에 남아 다음 틱 · 소멸에서 없는 코드로 뛰어듭니다. 지연 파괴 목록에 남은 것도
         *          그 소멸이 모듈 코드이므로 먼저 지금 처리합니다. 틱 밖에서만 부릅니다(구조 변경이 얼려 있으면 미뤄질 뿐입니다).
         *          틱 밖에서 `deferPostTick` 으로 넣어 둔 일(구조 변경 · 틱 뒤 큐)도 모듈 코드의 람다일 수 있으므로, 모듈 코드가 아직 있을 때
         *          먼저 비웁니다(다음 프레임 끝에 돌 일을 앞당겨 돌린다 — 버리면 게임 쪽 일이 조용히 사라진다). 비우는 중에 다시 미룬 일도 빌 때까지 비웁니다(`flushUntilEmpty`).
         * @return 지운 컴포넌트 수입니다.
         */
        uint32 destroyComponentsOfModule( string_view moduleName, const ObjectDestructionKey& key );

        /**
         * @brief 타입 이름(짧은 이름 · 정규 이름 · 옛 이름 별칭, `이름#번호` 꼬리는 무시)으로 컴포넌트를 만들어 붙입니다. 에디터 · 직렬화 전용이고, 게임은 addComponent<T> 를 씁니다.
         * @details 생성 함수는 리플렉션 표 하나에서 찾습니다(`TypeRegistry::findType` → `TypeInfo::_addComponent`). 매니저가 따로 든 팩토리 표는 없으므로
         *          모듈이 올라오거나 내려가면 모든 매니저가 그 즉시 같은 답을 냅니다.
         */
        Component* addComponentByName( GameObject* pGameObject, const hashed_string& typeName, bool bLogWarning = true );

        /** @brief 모든 오브젝트의 틱 항목을 다음 틱 전에 다시 짓게 합니다(타입 재바인딩 · 씬 초기화). */
        void markTickStagesDirty();

        /** @brief 이름으로 만들 수 있는 컴포넌트 타입(리플렉션 표에서 `_addComponent` 가 있는 타입)의 짧은 이름 목록입니다. 에디터의 "Add Component" 가 씁니다. */
        static vector<hashed_string> getRegisteredComponentTypeNames();

    private:
        /**
         * @brief 목록에서 이미 뺀 컴포넌트를 해체합니다: `onUnregister`(정확히 한 번) → `onDestroy` → 소유자 끊기 → 소멸 → 풀 · 힙 반납. 컴포넌트를 목록에서 뺀 `GameObject` 만 부릅니다.
         * @details 컴포넌트 해체는 이 함수 하나를 지납니다. 목록에서 빼는 일은 `GameObject::removeComponent` · `clearComponents` 가 합니다.
         */
        void destroyComponentInstance( Component* pComp );
        /** @brief @p component 의 타입이 @p pToType 이거나 그 파생이면 true 입니다. 타입 정보가 없으면(모듈이 내려감) false 입니다. */
        static bool isComponentOfType( const Component& component, const TypeInfo* pToType );
        /** @brief `makeTypedHandle` 의 확인입니다(템플릿 밖에서 찾고 로그를 남깁니다). */
        [[nodiscard]] TypedHandleResult resolveTypedHandleResult( ComponentHandle handle, const TypeInfo* pToType ) const;
        /** @brief `resolveComponent<T>` 가 다른 타입의 칸을 찾았을 때 오류 로그와 Debug 단언을 남깁니다. */
        void reportTypedResolveMismatch( ComponentHandle handle, const Component& found, const TypeInfo* pToType ) const;
        /** @brief `resolveComponent<T>` 두 상수성의 공통 확인입니다 — @p pComponent 가 없거나 `T` 이면 true, 다른 타입이면 로그를 남기고 false 입니다(Shipping 은 늘 true). */
        template <typename T>
        bool isResolvedAs( ComponentHandle handle, const Component* pComponent ) const;
        /** @brief `forEachActiveRegistered` · `forEachInactiveRegistered` 의 몸체입니다 — 삭제 대기가 아니고 켜짐이 @p bActive 와 같은 것만 부른다. */
        template <typename T, typename TFunc>
        void forEachRegisteredByActivity( vector<ComponentHandle>& inoutListScratch, bool bActive, TFunc&& func );

        /** @brief 삭제 대기가 아닌 오브젝트의 삭제 대기가 아닌 컴포넌트를 모두 @p outListComponent 끝에 더합니다(원점 이동 · 링크 넘기의 알림). */
        void collectLiveComponents( vector<Component*>& outListComponent ) const;
        /** @brief 플레이 중에 붙은 컴포넌트를 시작 줄에 세웁니다(`GameObject::attachCreatedComponent`). 핸들로 들어 그새 해체돼도 안전합니다. */
        void queueBeginPlay( ComponentHandle handle );
        /** @brief 타입별 컴포넌트 항목(풀과 버킷)을 얻거나 만듭니다(`ComponentPoolTable::getOrCreate`). 타입이 없거나 정규 이름이 비었으면 nullptr 입니다. */
        ComponentPoolEntry* getOrCreateComponentPoolEntry( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment );
        /**
         * @brief 막 붙인 컴포넌트를 자기 항목의 버킷에 넣습니다(`GameObject::attachCreatedComponent`, 오브젝트 목록에 넣는 바로 그 시점).
         * @details 항목이 없는 컴포넌트(타입 정보가 없어 힙에서 잡은 것)는 버킷에 들어가지 않는다. 타입이 없으면 순회의 `isDerivedFrom` 도 맞추지 못한다.
         */
        void registerTypedComponent( Component* pComp );

        /**
         * @brief 삭제 대기가 아닌 모든 GameObject 를 병합 여부와 무관하게 방문합니다. `GameObjectManager.inl` 의 순회 몸체입니다.
         * @details .inl 이 저장소의 형식(풀 할당자 · 잠금 · 칸 표)을 읽지 않게 매니저의 .cpp 를 한 번 지난다. 원소마다의 비용은 함수 포인터 호출 하나다.
         *          공유 잠금을 쥔 채 콜백을 부르고, 콜백이 남긴 로그는 잠금을 놓은 뒤에 쓴다(잎 잠금).
         */
        void visitGameObjects( void ( *pVisit )( void* pContext, GameObject* pTarget ), void* pContext ) const;
        /**
         * @brief @p pToType 이나 그 파생 타입의 컴포넌트를 모두 방문합니다. 오브젝트를 훑지 않고 타입별 버킷(`ComponentPoolEntry`)을 돕니다. @p pToType 이 nullptr 이면 아무것도 방문하지 않습니다.
         * @details 비용은 씬에 있는 정확한 타입 수 K 와 맞는 컴포넌트 수의 합이다. 삭제 대기 컴포넌트와 삭제 대기 오브젝트의 컴포넌트는 건너뛴다(오브젝트 순회와 같은 결과).
         *          컴포넌트의 표시 하나만 본다. 삭제 대기 오브젝트의 컴포넌트는 항상 삭제 대기라서(`GameObject::isPendingDestroy` 의 불변식) 소유 오브젝트를
         *          읽지 않는다. 그 읽기는 컴포넌트 풀과 다른 메모리를 건드려, 빼기 전에는 오브젝트 10만 · 말단 질의가 2.8 배 느렸다(8.3 → 3.0 µs).
         *          병렬 틱 동안에는 표시가 서지 않아(`StructuralChangeBuffer::isInParallelTick`) 틱 안의 순회는 실행 순서와 무관하게 같은 답을 받는다.
         *          해체는 게임 스레드의 지연 파괴에서 배타 잠금으로 하므로 방문한 포인터는 콜백 동안 유효하다.
         *          순서는 약속하지 않는다. 버킷은 타입이 처음 나온 순서, 버킷 안은 추가 순서지만 제거가 마지막 원소를 빈 자리로 옮긴다.
         */
        void visitComponentsOfType( const TypeInfo* pToType, void ( *pVisit )( void* pContext, Component* pComp ), void* pContext ) const;

        /** @brief @p TSystem 의 프레임 시스템 키 이름입니다(형식마다 한 번 만든다). */
        template <typename TSystem>
        static const hashed_string& getFrameSystemKey()
        {
            static const hashed_string kKey{ TSystem::kFrameSystemKey };
            return kKey;
        }

        /** @brief 프레임 단계 @p step 의 본문입니다. `update` 가 열거자 순서대로 부른다. 열거자를 더하면 switch 가 그 칸을 요구한다(-Wswitch). */
        void runFrameStep( SceneFrameStep step, GameSeconds deltaTime );
        /** @brief 시계를 진행한 뒤 씬 한 걸음(`SceneFrameStep` 전부)을 돕니다. */
        void runUpdateStep();

    private:
        /** @brief 줄에 선 등록 · 로드 뒤 처리를 @p limit 개까지, @p budget 이 닳을 때까지(하나는 부른다) 부릅니다. 다 불렀으면 true 입니다. */
        [[nodiscard]] bool processQueuedRegistration( FrameCountLimit limit, const FrameTimeBudget& budget );
        /** @brief 색인을 맞추고 알리는 `registerObjectTags` 의 몸통입니다. */
        void applyObjectTags( GameObject& object );

    private:
        // 단위들은 소유만 한다. 선언 순서가 생성 순서다 — 뒤 단위가 앞 단위를 참조로 받는다(틱 디스패치 → 계층 · 레지스트리 · 틱 중 규칙,
        // 저장소 → 틱 레지스트리 · 틱 중 규칙 · 번호 공간). 오브젝트는 소멸자의 `clear` 가 먼저 지우므로 단위가 사라지는 순서에 기대지 않는다.

        /** @brief 엔진 없이 만든 매니저(서비스 묶음에 번호 공간이 없다 — 테스트)만 드는 자기 번호 공간입니다. 엔진 아래면 비어 있다. */
        unique_ptr<ObjectIDAllocatorSubsystem> _pOwnedObjectIDAllocator;
        /** @brief 오브젝트 · 컴포넌트 id 를 내는 번호 공간입니다(`getObjectIDAllocator` — 엔진 범위 `SceneEngineSubsystems::_pObjectIDAllocator` 또는 위의 자기 것). */
        ObjectIDAllocatorSubsystem* _pObjectIDAllocator;

        /**
         * @brief 틱 중 규칙(동결 플래그 · 구조 변경 큐 · 틱 뒤 큐 · 비우는 순서)입니다. 게임이 부르는 API 는 위의 전달 함수입니다.
         * @details 명령 버퍼라 mutable 이다 — const 매니저도 일을 건다(`executeOrDeferPostTickOnComponent`). 큐는 스레드 안전하다.
         */
        mutable StructuralChangeBuffer _structuralChangeBuffer;
        /**
         * @brief 씬 부품(트랜스폼 계층 · 프리미티브 · 카메라 · 컴포넌트 레지스트리 · 태그 색인 · 틱 스케줄러 · 오브젝트 저장소 · 씬 서브시스템 목록 · 화면 뷰 · 미룬 등록 줄)입니다 — .cpp 에만 형식이 보인다(W-S4 허브 해체).
         * @details 매니저 헤더를 포함하는 TU 400 여 개가 이 부품의 헤더를 다시 컴파일하지 않게 한다(언리얼 `UWorld` 가 서브시스템을 앞 선언 포인터로 드는 자리).
         *          템플릿이 부품을 보는 곳은 `GameObjectManager.inl` 이고 형식 지운 순회(`visitGameObjects` · `visitComponentsOfType`)와 접근자(`getComponentRegistry` · `getSceneScope`)를 지난다.
         *          프리미티브 · 카메라 레지스트리는 2026-10-21 판정(레지스트리 헤더가 Core 만 포함해 빼도 이득이 없다)과 달리 여기로 옮겼다 — 카메라 쪽이 흔들림 채널 · 구독 ·
         *          등록 목록을 끌어와 포함 TU 마다 다시 읽혔고, 접근은 패스마다 참조 한 번이라 간접 참조 비용이 프레임 경로에 없다. 찾기(`findGameObjectByID` ·
         *          `resolveComponent`)의 몸체도 .cpp 에 있다 — 언리얼 `UWorld` 의 찾기와 같다.
         *          소멸은 선언의 역순이라 씬 범위(서비스) → 저장소 → 레지스트리 → 틱 스케줄러 순서가 옮기기 전과 같다.
         */
        struct State;
        unique_ptr<State> _pState;
        /** @brief 생성자로 받은 엔진 서비스 묶음(빌린 포인터들)입니다(`getSceneEngineSubsystems`). */
        SceneEngineSubsystems _services;
        /** @brief false 면 `Physics` 단계를 건너뜁니다(`setPhysicsStepEnabled`). */
        uint8 _bPhysicsStepEnabled : 1;
        /** @brief 씬 밖 매니저입니다(`TransientTag`) — 컴포넌트 훅을 부르지 않습니다. */
        uint8 _bTransient : 1;
        /** @brief 작업 풀의 워커에서 세웠습니다 — 워커에서 훅을 부르면 단언합니다(`registerComponent`). */
        uint8 _bBuiltOnWorker : 1;
        /** @brief 다음 `update` 는 같은 호스트 프레임의 걸음이라 프레임 번호를 올리지 않는다(`continueFrame`). */
        uint8  _bContinueFrame : 1;
        uint64 _frameNumber; ///< 호스트 프레임 번호(`getFrameNumber`)
        /** @brief `update` 를 시작한 횟수입니다(`getUpdateCount`). */
        uint64 _updateCount;
        uint64 _runningUpdateCount; ///< 시간이 흐른 `update` 의 수(`getRunningUpdateCount`)
    };
} // namespace sw
