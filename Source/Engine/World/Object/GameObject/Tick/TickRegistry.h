/**
 * @file TickRegistry.h
 * @brief 틱에 참여하는 오브젝트의 레지스트리입니다(언리얼의 `FTickTaskManager` 에 해당). 틱 멤버십이 바뀐 오브젝트만 다시 훑습니다.
 *
 * [왜 별도 클래스인가]
 * 틱 스테이지를 씬 전체를 훑어 만들면 컴포넌트 8000 개에 한 번 0.5~1 ms 가 듭니다. 게다가 틱하는 컴포넌트가 하나라도 생기거나 없어질
 * 때마다(총알처럼 스폰이 잦은 게임은 매 프레임) 그것을 통째로 다시 만들어야 합니다.
 *
 * 그래서 오브젝트가 자기 틱 항목을 보관하고(주 틱과 서브틱을 (그룹, 순서 키) 순으로), 레지스트리는 그룹마다 "틱할 것이 있는 오브젝트"
 * 목록을 가집니다. 멤버십이 바뀐 오브젝트만 표시되어 다음 틱 전에 자기 항목을 다시 만들고(컴포넌트 몇 개를 훑는 비용입니다), 디스패치는
 * 그룹마다 오브젝트 목록을 한 번의 포크-조인으로 나눕니다. 한 오브젝트의 항목은 한 워커가 순서대로 처리합니다(같은 오브젝트의
 * 컴포넌트 둘이 동시에 돌지 않는다는 규칙은 그대로입니다).
 *
 * 그룹 목록의 항목은 틱에 필요한 것을 직접 가집니다(`TickObjectEntry`: 오브젝트, 그룹 항목의 위치와 수). 언리얼의
 * `FTickTaskManager` 가 그룹마다 틱 함수 포인터의 납작한 배열을 돌고, 유니티의 `BehaviourManager` 가 콜백마다 동작 컴포넌트의 납작한
 * 목록을 도는 것과 같은 구조입니다. 두 엔진 모두 매 틱 액터나 게임 오브젝트를 거치지 않고, 꺼진 것은 목록에서 뺍니다. 여기서도
 * 계층에서 꺼진 오브젝트는 목록에 없습니다(`GameObject::refreshActiveInHierarchy` 가 바뀔 때 표시합니다). 틱 중의 `setActive` 는
 * 틱 뒤로 미뤄지고 파괴는 컴포넌트마다 삭제 표시를 세우므로, 틱 도중에 목록이
 * 낡을 일은 컴포넌트의 표시로 다 가려집니다.
 *
 * 선행 조건(`Component::addTickPrerequisite`, 주 틱 · 서브틱 모두)을 가진 항목만 스테이지로 갑니다. 그런 항목은 오브젝트 항목 목록에서 그룹의 끝에 모이고 목록 항목은 그 앞까지만
 * 가리키므로, 나머지 항목과 선행 조건이 없는 오브젝트는 모두 기본 경로(오브젝트 단위 포크-조인)로 처리합니다. 매니저는 그룹마다 기본 경로를 먼저, 그 그룹의
 * 스테이지를 뒤에 실행합니다. 그래서 선행 조건이 기본 경로의 항목(다른 오브젝트의 주 틱이나 서브틱)이어도 순서가 맞습니다. 스테이지는 이 레지스트리가 소유한
 * 스테이지 그래프(`TickStageGraph`)가 만들고 보관합니다. 선행 조건을 가진 오브젝트와 그것이 가리키는 오브젝트가 바뀔 때만 다시 만듭니다. 체인 밖 오브젝트의 스폰과
 * 파괴는 스테이지를 건드리지 않습니다. 언리얼이 선행 조건 없는 틱 함수를 그룹 안에서 바로 실행하고 선행 조건이 있는 것만 기다리게 하는 것과 같습니다.
 * 스테이지 안은 자리 키(`TickStageItem` — 순서 키, 타입, 서브틱, 오브젝트)로 같은 타입 · 서브틱의 이웃을 붙여 두고 파도와 같은 일괄 목록(`TickStage::_listBatch`)으로
 * 돕니다(1b). 간선은 종류(`TickPrerequisiteType`)로 갈립니다 — 틱 중 트랜스폼 쓰기는 대기 칸에 쌓였다가 게임 스레드가 적용하므로(`_bApplyBefore`), 선행이 쓴 자리를
 * 읽는 간선(`ReadsWrites`)만 레벨 장벽을 넘고, 순서만인 간선(`OrderOnly`)은 같은 레벨 · 같은 스테이지 안의 태스크 간선(`TickStage::_listEdge` →
 * `TaskHandle::runAfter`)이 됩니다(언리얼은 쓰기가 즉시라 간선 하나로 됩니다).
 *
 * 모드는 타입이 선언한 성격(`TickMode`)으로 가릅니다(5-3 1c — 상용 엔진처럼 측정한 비용이 아니라 선언). 그룹마다 오브젝트는 셋 중 한 모드에 듭니다.
 * - Batch(기본) — 파도: 항목마다 파도 키(순서 키, 같은 키끼리의 오브젝트 안 순번)의 파도(`TickRegistry::Wave`)에 들고, 파도 안에서는 (정확한 타입, 서브틱 id)
 *   별 연속 목록(`TickBatchList`)을 그 타입의 함수 하나에 넘깁니다(가상 호출 없음). 파도 사이는 장벽이라 오브젝트 안 순서가 스레드 대신 파도로 지켜지고,
 *   한 오브젝트의 두 항목은 다른 파도에만 들어 형제 컴포넌트를 잠금 없이 만지는 규칙이 그대로입니다. 서브틱 · 여러 항목 오브젝트도 이 길을 탑니다(1b).
 *   유니티 DOTS(시스템 순서 = 장벽, 시스템 안 = 청크 병렬) · 언리얼 Mass 프로세서의 자리입니다.
 * - Task — 오브젝트 칸: 그 오브젝트의 항목을 한 태스크가 순서대로 돕니다(`_arrListEntry`). 파도 장벽에 묶이지 않습니다(언리얼 TickFunction · Godot
 *   `process_thread_group`). 일괄 경로를 끈 레지스트리(`setBatchPathEnabled( false )` — 동등성 테스트의 기준 길)는 모든 오브젝트가 여기로 갑니다.
 * - Main(메인 칸): 게임 스레드에서 차례로 돕니다(`_arrListMainEntry`, 입력 · UI · 렌더 큐를 만지는 틱. 언리얼 기본 틱 · 유니티 `Update`).
 * 오브젝트의 그룹 항목 중 하나라도 Main 이면 Main, Task 면 Task 입니다(오브젝트 안 순서를 한 스레드가 지키게). 칸 목록의 위치는 `GameObject::TickState::_arrEntryIndex` 가 듭니다.
 *
 * 파도의 일괄 목록은 (타입 등록 번호, 컴포넌트 풀 블록 번호) 순입니다 — 워커가 컴포넌트 메모리를 앞으로만 읽고, 빠졌다 다시 드는 오브젝트가 끝으로 가지 않습니다.
 * 항목은 위치 대신 이 키(`_batchKey`)를 들고, `refresh` 안의 빼기는 자리만 비우고 더하기는 따로 모았다가 끝에 목록마다 한 번 병합합니다.
 * 주소가 아니라 블록 번호라 같은 순서로 만들고 지운 씬은 실행마다 같은 순서입니다.
 *
 * `PrimitiveRegistry`, `SceneTransformHierarchy` 와 같은 구조입니다. 기능은 별도 타입이 가지고, 매니저는 순서만 정합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"
#include "Engine/World/Object/GameObject/Tick/TickItem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TickBatchCall;
    struct TickThreadState;
    struct TypeInfo;

    class Component;
    class GameObject;
    class GameObjectManager;
    class TickBatchRegistrySubsystem;
    class TickStageGraph;

    /**
     * @enum TickMode
     * @brief 타입이 선언한 틱의 모드입니다(리플렉션 메타데이터 `REFLECT( TickMode = Batch|Task|Main )` — 생성기가 `TickBatchOf::makeTickEntry` 줄로 등록한다).
     * @details 순서가 곧 우선입니다 — 한 오브젝트의 그룹 항목 중 가장 큰 값이 그 오브젝트의 모드입니다. 선언과 실제 일의 어긋남은 5-3 2 단계(잡 컨텍스트 형식)가 막는다.
     */
    ENUM()
    enum class TickMode : uint8
    {
#define REGISTER_TICK_MODE( Name ) Name,
#include "Core/ReflectionSchema/PredefinedTickMode.xxx" // 열거자마다의 뜻은 표에 있다
#undef REGISTER_TICK_MODE
    };

    /**
     * @struct TickBatchElement
     * @brief 일괄 틱 목록의 원소 하나입니다 — 틱할 컴포넌트와 그 오브젝트(틱 주인)입니다(`TickBatchRegistrySubsystem`).
     */
    struct TickBatchElement
    {
        /** @brief @p object 의 시계를 읽어 담습니다. 디스패치는 오브젝트의 부모 사슬을 걷지 않습니다(`GameObject::markTimeClockDirty` 가 다시 짓게 한다). */
        [[nodiscard]] SW_API static TickBatchElement make( Component& component, GameObject& object );

        Component*  _pComponent{ nullptr };
        GameObject* _pObject{ nullptr };
        uint16      _clock{ constant::InvalidIndex::kUint16 }; ///< `SceneTimeClocks` 번호. 범위 밖이면 세계 시간(`TickBatchCall::computeSchedule`)
    };

    /**
     * @brief 같은 타입의 원소 [0, @p count) 를 차례로 틱하는 함수입니다.
     * @details 원소마다 @p threadState 의 틱 주인을 그 오브젝트로 둡니다(`TickBatchOf`). 한 목록은 (함수, 서브틱 id, 주기) 하나라 그 값은 원소가 아니라 목록이 듭니다.
     */
    using TickBatchFunction = void ( * )( TickThreadState& threadState, const TickBatchElement* pElement, uint32 count, const TickBatchCall& call );

    /** @struct TickTypeDispatch @brief 컴포넌트 타입 하나의 모드과 일괄 함수입니다(`TickBatchRegistrySubsystem::findDispatch`). 함수가 비면 그 타입의 등록이 없다(Batch 모드는 가상 호출 함수로 돈다). */
    struct TickTypeDispatch
    {
        TickBatchFunction _pFunction{ nullptr };
        TickMode          _mode{ TickMode::Batch };
    };

    /**
     * @class TickTypeDispatchCache
     * @brief 컴포넌트 타입의 모드 · 일괄 함수를 타입마다 한 번 표(`TickBatchRegistrySubsystem::findDispatch`)에 묻고 기억합니다. 파도와 스테이지 일괄 목록이 함께 씁니다.
     * @details 표 세대가 바뀌면 `TickRegistry::refresh` 가 비운다(내려간 모듈의 함수를 들고 있지 않게).
     */
    class SW_API TickTypeDispatchCache
    {
    public:
        /** @brief @p pComp 타입의 모드 · 일괄 함수입니다. 표가 없는 매니저(엔진 없는 테스트)이거나 함수 등록이 없으면 가상 호출 함수(`TickBatchUtil::tickVirtual`)입니다. */
        TickTypeDispatch resolve( TickBatchRegistrySubsystem* pBatchRegistry, const Component* pComp );
        /** @brief 항목 @p item 을 도는 일괄 함수입니다 — 게임 스레드 서브틱이면 틱 뒤 큐에 넣는 함수(`TickBatchUtil::tickOnGameThread`), 아니면 그 타입의 함수(`resolve`)입니다. */
        TickBatchFunction resolveFunction( TickBatchRegistrySubsystem* pBatchRegistry, const TickItem& item );
        /** @brief 기억을 비웁니다. */
        void clear() { _mapTypeDispatch.clear(); }

    private:
        unordered_map<const TypeInfo*, TickTypeDispatch> _mapTypeDispatch; ///< 타입 → 모드 · 함수
    };

    /**
     * @struct TickObjectEntry
     * @brief 그룹 목록의 항목 하나입니다. 오브젝트 하나의 그 그룹 항목을 가리키며, 디스패치는 항목 버퍼와 컴포넌트만 읽습니다.
     * @details 항목은 오브젝트의 항목 버퍼에서 읽는다(복사본을 두지 않는다 — 대부분의 오브젝트는 파도로 가고 칸은 Task · Main 모드뿐이다).
     *          그 버퍼는 레지스트리만 다시 만들고, 다시 만들 때 이 칸도 함께 고친다.
     */
    struct TickObjectEntry
    {
        GameObject*     _pObject{ nullptr };                       ///< 이 항목의 오브젝트다. 틱 중에는 "지금 이 스레드가 틱하는 오브젝트"로 기록된다
        const TickItem* _pItem{ nullptr };                         ///< 이 그룹 항목들의 시작(오브젝트의 항목 버퍼 안)
        uint32          _itemCount{ 0 };                           ///< 이 그룹 항목 수(1 이상)
        uint16          _clock{ constant::InvalidIndex::kUint16 }; ///< 오브젝트의 시계(`TickBatchElement::_clock` 과 같다)
    };

    /**
     * @struct TickBatchList
     * @brief 한 파도에서 같은 (타입 함수, 서브틱 id, 주기) 의 일괄 틱 원소 목록입니다(`TickBatchRegistrySubsystem`). 디스패치는 구간 하나를 그 함수에 넘깁니다.
     */
    struct TickBatchList
    {
        /** @struct PendingElement @brief 이번 `refresh` 가 파도 목록에 더하려고 모은 원소와 그 정렬 키입니다. */
        struct PendingElement
        {
            uint64           _sortKey{ 0 };
            TickBatchElement _element{};
        };

        TickBatchFunction        _pFunction{ nullptr }; ///< 이 목록 타입의 일괄 틱 함수(목록 키의 첫 칸)
        Duration                 _interval{};           ///< 목록 키의 셋째 칸 — 주기, 0 은 매 프레임
        vector<TickBatchElement> _listElement;          ///< 계층에서 켜진 Batch 모드 오브젝트의 그 항목
        ProfileScopeID           _scopeID{};            ///< 구간 `GT.Scene.tick.type.<타입>`(파도 목록을 만들 때 받는다). 스테이지 목록은 비어 있어 재지 않는다

        // 아래 셋은 파도 목록만 쓴다(파일 머리말). 스테이지 목록은 자리 키 순이라 비어 있다.
        // 정렬 벡터로 두는 까닭(`sw::set` 으로 옮기지 않는다): 틱마다 `_listElement` 를 자리 순으로 이어 훑고, 키는 같은 자리의 나란한 배열이며, 뺀 원소는 키를 남긴 빈 자리로 둔다 — 집합은 자리 · 빈 자리 · 겹친 키를 못 든다.
        vector<uint64>         _listSortKey;       ///< `_listElement` 와 같은 자리의 정렬 키(오름차순)
        vector<PendingElement> _listPending;       ///< `refresh` 끝의 병합을 기다리는 원소
        uint32                 _subTickID{ 0 };    ///< 목록 키의 둘째 칸 — 0 은 주 틱
        uint32                 _removedCount{ 0 }; ///< 자리만 비운(컴포넌트 nullptr) 원소 수

        /** @brief @p item 을 함수 @p pFunction 으로 돌 때의 키가 이 목록의 키와 같으면 true 입니다. 파도와 스테이지가 같은 키를 씁니다. */
        bool isKeyOf( TickBatchFunction pFunction, const TickItem& item ) const { return _pFunction == pFunction && _subTickID == item._subTickID && _interval == item._interval; }
        /** @brief 새 목록의 키를 @p item 과 그 함수로 정합니다. */
        void setKey( TickBatchFunction pFunction, const TickItem& item )
        {
            _pFunction = pFunction;
            _subTickID = item._subTickID;
            _interval  = item._interval;
        }
    };

    /**
     * @struct TickStageItem
     * @brief 스테이지의 항목 하나와 그 자리 키입니다. 자리 키는 (`_item._orderKey`, `_typeSortKey`, `_objectID`) 순입니다 — 같은 타입 · 같은 서브틱의 이웃이 붙어 일괄 목록 하나로 묶인다.
     * @details 전체 재구축(정렬)과 증분 끼움(`flushStageEdits`)이 이 키와 한 비교 함수만 쓰므로 두 길의 순서가 어긋날 수 없다. 타입 등록 번호
     *          (`TypeInfo::_typeID`)는 포인터 주소와 달리 같은 빌드의 실행마다 순서가 같다. 한 스테이지 안은 병렬이라(같은 오브젝트의 항목은 한 스테이지에
     *          하나) 자리를 바꿔도 결과가 같다 — 남의 오브젝트 쓰기 · 미룬 일은 (디스패치, 쓴 오브젝트, 순번) 키로 합쳐져 자리와 무관하다.
     *          일괄 경로를 끈 기준 길은 `_typeSortKey` 를 0 으로 둬 옛 순서(순서 키, 오브젝트 id)로 짓는다 — 동등성 테스트가 두 순서를 맞댄다.
     */
    struct TickStageItem
    {
        TickItem _item{};
        uint64   _objectID{ 0 };    ///< 증분 갱신이 이 id 로 항목을 빼고, 자리 키의 마지막 칸이다
        uint64   _typeSortKey{ 0 }; ///< (타입 등록 번호 << 32) | 서브틱 id. 기준 길은 0
    };

    /**
     * @struct TickStage
     * @brief 선행 조건 경로의 스테이지 하나입니다. 같은 오브젝트의 항목이 한 스테이지에 둘 이상 오지 않으며, 스테이지 안은 병렬로 처리합니다.
     * @details `_bApplyBefore` 가 켜져 있으면 매니저가 이 스테이지를 실행하기 전에 그때까지 쌓인 틱 중 트랜스폼 쓰기를 적용한다
     *          (`SceneTickScheduler`). 앞에서 실행된 선행 조건이 옮긴 위치를 이 스테이지가 같은 프레임에 읽게 하려는 것이다.
     *          기다리는 항목이 없는 스테이지(레벨 0, 같은 레벨을 오브젝트별로 나눈 둘째 이후)에는 켜지 않는다.
     *          항목(`_listItem`)이 편집의 정본이고, 디스패치는 `refresh` 끝이 거기서 지은 일괄 목록(`_listBatch`)만 읽는다 — 파도와 같은
     *          모양이라 같은 잡이 돈다. 간선(`_listEdge`)이 있으면 일괄 목록이 항목마다 하나(`_listBatch[i]` = `_listItem[i]`)이고, 디스패치는 항목마다 태스크를
     *          띄워 간선을 `runAfter` 로 건다 — 같은 레벨의 순서만 간선이 장벽 없이 지켜진다.
     */
    struct TickStage
    {
        /** @struct Edge @brief 스테이지 안의 순서만 간선 하나입니다 — `_listItem` 의 @c _source 항목이 끝난 뒤 @c _target 항목이 돈다(태스크 간선). */
        struct Edge
        {
            uint32 _source{ 0 };
            uint32 _target{ 0 };
        };

        vector<TickStageItem> _listItem;                 ///< 자리 키(`TickStageItem`) 순의 항목이다
        vector<Edge>          _listEdge;                 ///< 이 스테이지 항목 사이의 순서만 간선이다(비면 항목 사이에 기다림이 없다 — 일괄 포크-조인)
        vector<TickBatchList> _listBatch;                ///< 이웃한 같은 (타입 함수, 서브틱 id) 항목의 일괄 목록이다(`refresh` 끝이 `_listItem` 에서 짓는다)
        vector<uint32>        _listRunOrder;             ///< 간선이 있으면 항목 번호의 위상 순서다(`refresh` 끝이 짓는다 — 디스패치 순번이 이 순서로 오른다). 없으면 비어 있다
        uint32                _level{ 0 };               ///< 이 스테이지가 속한 선행 조건 레벨이다(0 = 후보 사이에 기다릴 것이 없는 레벨, 순환의 남은 항목은 최댓값)
        uint8                 _group{ 0 };               ///< 이 스테이지 항목의 그룹이다(한 스테이지는 한 그룹)
        uint8                 _bApplyBefore{ SW_FALSE }; ///< 실행하기 전에 틱 중 트랜스폼 쓰기를 적용할지 나타낸다
    };

    /**
     * @class TickRegistry
     * @brief 그룹마다의 "틱할 것이 있는 오브젝트" 목록, 멤버십 더티 표시, 오브젝트 항목 재구축을 맡고, 선행 조건 스테이지는 `TickStageGraph` 에 맡깁니다.
     * @details 스테이지 그래프는 이 클래스만 들고 다른 TU 에 보이지 않는다(`TickStageGraph.h` 를 읽는 TU 를 늘리지 않게 소유 포인터로 든다).
     * @note 락 순서: 이 클래스의 락(`_dirtyLock`)은 가장 안쪽입니다. `markObjectDirty` 는 워커에서 불려도 됩니다(원자 플래그와 짧은 잠금을 씁니다).
     */
    REFLECT( DevReflect )
    class SW_API TickRegistry
    {
    public:
        /**
         * @struct Wave
         * @brief 한 그룹의 파도 하나입니다 — 파도 키(순서 키, 오브젝트 안 순번)가 같은 Batch 항목의 일괄 목록들입니다. 그룹 안에서 키 순으로 놓이고 사이가 장벽입니다.
         */
        struct Wave
        {
            uint8                 _orderKey{ 0 }; ///< `TickPhase` + 우선순위
            uint8                 _ordinal{ 0 };  ///< 같은 순서 키끼리의 오브젝트 안 순번
            vector<TickBatchList> _listBatch;     ///< 이 파도의 (함수, 서브틱 id) 별 목록 — 한 오브젝트의 원소는 파도마다 하나뿐이다
        };

        REFLECT_BODY( DevReflect );
        /** @brief `TickGroup` 의 수입니다. */
        static constexpr uint32 kGroupCount = 4;
        /** @brief 목록에 없다는 표시입니다. */
        static constexpr uint32 kNotInList = constant::InvalidIndex::kUint32;

        /** @brief 빈 레지스트리를 만듭니다. 첫 `refresh` 가 씬 전체를 한 번 훑습니다. */
        TickRegistry();
        /** @brief 목록을 해제합니다. 오브젝트의 수명은 매니저가 관리합니다. */
        ~TickRegistry();

        TickRegistry( const TickRegistry& )            = delete;
        TickRegistry& operator=( const TickRegistry& ) = delete;

        /**
         * @brief 오브젝트의 틱 멤버십이 바뀌었다고 표시합니다. 다음 `refresh` 가 그 항목을 다시 만듭니다. 아무 스레드에서나 불러도 됩니다.
         * @details 이미 표시된 오브젝트는 다시 올리지 않는다(원자 플래그). 오브젝트 id 를 보관하므로 그 사이에 사라져도 안전하다.
         */
        void markObjectDirty( GameObject* pObject );
        /** @brief 모든 오브젝트를 다시 훑게 합니다(타입 재바인딩, 씬 초기화). */
        void markAllDirty();

        /**
         * @brief 표시된 오브젝트의 항목을 다시 만들고 그룹 목록을 맞춥니다. 게임 스레드에서 틱 밖에 부릅니다.
         * @details 이어서 스테이지 그래프가 다시 짓거나 쌓인 편집을 적용한다(`TickStageGraph::refresh`).
         * @return 하나라도 다시 만들었으면 true 입니다.
         */
        bool refresh( GameObjectManager& manager );

        /** @brief 오브젝트를 레지스트리에서 완전히 제거합니다. 파괴 직전에 부릅니다. 여러 번 불러도 안전합니다. */
        void unregisterObject( GameObject* pObject );
        /** @brief 목록과 더티 표시를 비웁니다(매니저의 clear). */
        void clear();

        /** @brief 이 그룹의 Task 모드 오브젝트 칸입니다(일괄 경로를 끄면 모든 오브젝트). 칸마다 태스크 하나가 그 오브젝트의 항목을 순서대로 돕니다. */
        const vector<TickObjectEntry>& getEntries( uint32 group ) const { return _arrListEntry[group]; }
        /**
         * @brief 이 그룹의 Main 모드 오브젝트 칸입니다. 게임 스레드가 오브젝트 id 순으로 차례로 돕니다(`refresh` 뒤에 맞다).
         * @details Main 틱은 남을 읽고 그 자리에서 파괴할 수 있어 앞뒤가 결과에 든다. 넣고 뺀 이력으로 순서가 정해지면, 같은 오브젝트를 가진 두 씬(상태 복원 · 되감기 뒤와 계속 돈 씬,
         *          리플레이)이 다르게 갈린다. 그래서 순서를 지금 있는 오브젝트만으로 정한다. Godot 은 트리 순서로 이렇게 하고, 언리얼(틱 그룹 안)과 유니티(같은 스크립트의 `Update`)는 순서를
         *          약속하지 않는다. 결정성이 필요한 리플레이 · 되감기가 있어 Godot 쪽을 고른다. 정렬은 목록이 바뀐 프레임에만 한다.
         *          뜻 있는 앞뒤를 id 에 기대지 않는다 — 그것은 틱 선행 조건(`addTickPrerequisite`)으로 건다.
         */
        const vector<TickObjectEntry>& getMainEntries( uint32 group ) const { return _arrListMainEntry[group]; }
        /** @brief 이 그룹의 파도(Batch 모드)입니다. 파도 키 순이며, 디스패치는 파도마다 한 번의 포크-조인(사이가 장벽)으로 돕니다. 빈 파도 · 목록은 `refresh` 가 걷는다. */
        const vector<Wave>& getWaves( uint32 group ) const { return _arrListWave[group]; }
        /** @brief 일괄 경로가 켜져 있으면 true 입니다(기본). */
        bool isBatchPathEnabled() const { return _bBatchPathEnabled == SW_TRUE; }
        /**
         * @brief 선행 조건을 가진 항목의 스테이지 목록입니다(그룹 순). 매니저가 그룹마다 기본 경로 뒤에 그 그룹의 스테이지를 실행합니다.
         * @note `refresh` 가 끝난 뒤에만 맞습니다. `unregisterObject` 와 `refresh` 사이에는 파괴된 오브젝트의 항목이 남아 있을 수 있어(`getStageItemCount` 도 같다)
         *       틱 디스패치처럼 `refresh` 직후에만 읽습니다.
         */
        const vector<TickStage>& getStages() const;

    private:
        /** @brief 오브젝트 하나의 항목을 컴포넌트에서 다시 만들고 그룹 멤버십을 맞춘 뒤 스테이지 그래프에 알립니다. */
        void refreshObject( GameObjectManager& manager, GameObject* pObject );
        /** @brief 오브젝트를 모든 그룹의 모드(파도 원소 · 칸)에서 뺍니다. 지금 항목 버퍼(`GameObject::TickState::_listItem`)의 위치로 찾으므로 버퍼를 다시 짓기 전에 부릅니다. */
        void removeMembership( GameObject* pObject );
        /** @brief 오브젝트의 이 그룹 항목 [@p begin, @p end) 를 그 모드(파도 · Task 칸 · Main 칸)에 넣습니다. 계층에서 켜진 오브젝트만 부릅니다. */
        void addMembership( TickBatchRegistrySubsystem* pBatchRegistry, GameObject* pObject, uint32 group, uint32 begin, uint32 end );
        /** @brief 칸 목록에서 오브젝트 칸을 뺍니다(끝 칸을 그 자리로 옮기고 옮긴 오브젝트의 위치를 고친다). */
        static void removeEntry( vector<TickObjectEntry>& listEntry, uint32 group, uint32 index );
        /** @brief 바뀐 Main 칸 목록을 오브젝트 id 순으로 정렬하고 오브젝트가 든 위치를 고칩니다(`getMainEntries`). */
        void sortMainEntries();
        /** @brief 파도 원소 하나를 뺍니다(자리만 비운다 — `commitBatchLists` 가 메운다). */
        void removeWaveElement( GameObject* pObject, TickItem& item );
        /** @brief 빈 자리를 순서를 지켜 메우고 모은 원소를 키 순으로 병합합니다. 디스패치는 이 뒤의 목록만 봅니다. */
        void commitBatchLists();
        /** @brief 이 그룹의 파도 키 (@p orderKey, @p ordinal) 파도입니다. 없으면 키 순 자리에 만듭니다. */
        Wave& getOrCreateWave( uint32 group, uint8 orderKey, uint8 ordinal );
        /** @brief 빈 일괄 목록 · 빈 파도를 걷습니다(모듈이 내려간 타입의 함수를 들고 있지 않게). 목록 안의 위치는 바뀌지 않는다. */
        void removeEmptyBatchLists();
        /**
         * @brief 일괄 경로(파도 · 모드)를 켜고 끕니다. 끄면 모든 오브젝트가 오브젝트 칸(한 오브젝트 = 한 스레드)으로 갑니다 — 동등성 테스트의 기준 길입니다.
         * @details 바뀌면 다음 `refresh` 가 모두 다시 훑고 스테이지도 다시 짓는다(자리 키가 바뀐다 — `TickStageItem`). 게임 코드는 부르지 않는다(측정 · 테스트).
         */
        FUNCTION( TestCallable )
        void setBatchPathEnabled( bool bEnabled );
        /** @brief 스테이지가 처리하는 항목 수입니다(선행 조건을 가진 켜진 항목). 나머지는 모두 기본 경로입니다. */
        FUNCTION( TestCallable )
        uint32 getStageItemCount() const;

    private:
        vector<TickObjectEntry>           _arrListEntry[kGroupCount];     ///< 그룹마다 Task 모드 오브젝트 칸이다(일괄 경로를 끄면 모든 오브젝트). 오브젝트를 소유하지 않는다
        vector<TickObjectEntry>           _arrListMainEntry[kGroupCount]; ///< 그룹마다 Main 모드 오브젝트 칸이다
        vector<Wave>                      _arrListWave[kGroupCount];      ///< 그룹마다 Batch 모드의 파도다(키 순 정렬 벡터 — 틱마다 차례로 훑고 `getWaves` 가 벡터째 내준다). 오브젝트는 그룹마다 세 모드 중 한 곳에만 있다
        TickTypeDispatchCache             _typeDispatchCache;             ///< 타입 → 모드 · 함수 기억(파도 · 스테이지 일괄 목록이 함께 쓴다)
        uint8                             _bBatchPathEnabled;             ///< 일괄 경로를 쓰는지(`setBatchPathEnabled`)
        atomic<uint8>                     _bAllDirty;                     ///< 전부 다시 훑을지 여부
        uint8                             _bBatchListDirty;               ///< 빈 자리나 병합을 기다리는 원소가 있다
        uint8                             _bMainEntryDirty;               ///< Main 칸을 넣거나 빼서 id 순이 깨졌을 수 있다
        uint32                            _batchGeneration;               ///< 마지막으로 본 `TickBatchRegistrySubsystem::getGeneration`(표가 없으면 0) — 바뀌면 모두 다시 훑는다
        vector<uint64> _listDirtyObjectID SW_GUARDED_BY( _dirtyLock );    ///< 다시 훑을 오브젝트 id 다. 사라졌으면 해석 결과가 비어 건너뛴다
        vector<uint64>                    _listProcessingObjectID;        ///< `refresh` 가 위 목록과 바꿔 쓰는 버퍼(할당 재사용)
        spin_lock                         _dirtyLock;                     ///< `_listDirtyObjectID` 의 잠금이다. 워커에서 표시할 수 있다 — 넣기 하나뿐이라 스핀(`SceneNavigationSubsystem::DirtyAreaSet::_areaLock` 과 같은 모양)
        PROPERTY( NoSave )
        uint32                     _prerequisiteCount; ///< 등록된 틱(주 틱 · 서브틱) 선행 조건의 총수
        unique_ptr<TickStageGraph> _pStageGraph;       ///< 선행 조건을 가진 항목의 스테이지(늘 있다 — 생성자가 만든다)
    };
} // namespace sw
