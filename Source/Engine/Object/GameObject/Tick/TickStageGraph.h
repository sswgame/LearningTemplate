/**
 * @file TickStageGraph.h
 * @brief 선행 조건을 가진 틱 항목의 스테이지 그래프입니다(전체 재구축, 말단 오브젝트의 증분 편집, 스테이지 일괄 목록). `TickRegistry` 가 소유합니다.
 * @details 레지스트리(평소 길: 파도 · 오브젝트 칸)와의 계약은 넷이다. 오브젝트 항목을 다시 지은 뒤 `refreshObject`, 파괴 전에 `unregisterObject`,
 *          레지스트리 `refresh` 끝에 `refresh`, 스테이지 자리 키가 바뀌면 `markAllDirty`. 그래프는 오브젝트의 공개 항목(`GameObject::getTickItems`)만 읽고
 *          레지스트리를 모르며, 타입 일괄 함수는 레지스트리가 넘긴 `TickTypeDispatchCache` 로 찾는다. 언리얼이 선행 조건을 `FTickFunction::Prerequisites` 와
 *          `FTickTaskSequencer` 에 두고 `FTickTaskManager` 는 켜진 틱 목록만 들게 나눈 것, 유니티 ECS 가 시스템 정렬(`ComponentSystemSorter`)을 그룹 갱신 밖에 둔 것과 같은 경계다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/set.h"
#include "Core/Container/vector.h"

#include "Engine/Object/GameObject/Tick/TickRegistry.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class TickStageGraph
     * @brief 선행 조건을 가진 항목의 스테이지 목록을 짓고 보관합니다. 선행 조건에 걸린 오브젝트(가진 쪽 · 가리켜진 쪽)가 바뀔 때만 다시 짓습니다.
     * @details 아무도 기다리지 않는 오브젝트(말단)의 바뀐 항목은 전체 재구축 없이 레벨 0 스테이지에서 빼고 끼운다(`applyStageDelta`). 편집은 요청으로 쌓았다가
     *          `refresh` 가 한 번에 적용한다(`flushStageEdits`). 게임 스레드에서 틱 밖에만 부른다.
     */
    class SW_API TickStageGraph
    {
    public:
        /** @brief 빈 그래프를 만듭니다. 첫 `refresh` 가 다시 짓습니다. */
        TickStageGraph();
        ~TickStageGraph() = default;

        TickStageGraph( const TickStageGraph& )            = delete;
        TickStageGraph& operator=( const TickStageGraph& ) = delete;

        /**
         * @brief 오브젝트의 틱 항목이 다시 지어졌다고 알립니다(`TickRegistry::refreshObject` 끝).
         * @details 가리켜진 오브젝트면 전체 재구축을 세우고, 선행 조건을 가졌거나 가졌던 말단 오브젝트면 그 항목만 빼고 끼우는 요청을 쌓는다.
         *          의존 집합을 먼저 고친 뒤 끼움을 고른다. 그래서 자기 자신을 가리키는 오브젝트는 말단이 아니다.
         * @param bTypeOrder 스테이지 자리 키에 타입 키 · 서브틱 id 를 넣을지(일괄 경로, `TickRegistry::isBatchPathEnabled`)
         */
        void refreshObject( GameObjectManager& manager, const GameObject& object, bool bTypeOrder );
        /** @brief 파괴되는 오브젝트를 뺍니다. 가리켜진 오브젝트면 전체 재구축을, 말단이면 그 항목의 제거 요청을 쌓습니다. 여러 번 불러도 안전합니다. */
        void unregisterObject( uint64 objectID );
        /** @brief 다음 `refresh` 가 스테이지를 처음부터 다시 짓게 합니다(일괄 경로를 켜고 끄면 자리 키가 바뀐다). */
        void markAllDirty() { ++_stageGeneration; }
        /** @brief 스테이지와 집합 · 대기 편집을 비우고 다음 `refresh` 가 다시 짓게 합니다(레지스트리의 clear). */
        void clear();
        /**
         * @brief 다시 지을 일이 있으면 짓고, 아니면 쌓인 편집을 적용합니다. 스테이지가 바뀌었거나 @p bDispatchChanged 면 일괄 목록을 다시 짓습니다.
         * @param bDispatchChanged 타입 일괄 함수가 바뀌었을 수 있다(레지스트리가 모두 다시 훑었다). 내려간 모듈의 함수를 들고 있지 않게 목록을 다시 짓는다
         */
        void refresh( GameObjectManager& manager, bool bDispatchChanged, bool bTypeOrder, TickTypeDispatchCache& dispatchCache );

        /** @brief 스테이지 목록(그룹 순)입니다. `refresh` 직후에만 맞습니다(`TickRegistry::getStages`). */
        const vector<TickStage>& getStages() const { return _listStage; }
        /** @brief 스테이지가 처리하는 항목 수입니다. */
        uint32 getStageItemCount() const { return _stageItemCount; }

    private:
        /** @brief 스테이지에서 한 오브젝트의 항목을 빼 달라는 대기 요청입니다. */
        struct StageRemoval
        {
            uint64 _objectID{ 0 };
            uint64 _order{ 0 }; ///< `_stageEditOrder` 순번
        };
        /** @brief 레벨 0 스테이지에 끼울 대기 항목입니다. 어느 스테이지인지는 (그룹, 오브젝트 안의 순번)으로 적용할 때 정합니다. */
        struct StageInsertion
        {
            TickItem       _item{};
            TickStageOrder _stageOrder{};                 ///< 스테이지 안 자리 키(오브젝트 id 를 든다)
            uint64         _order{ 0 };                   ///< `_stageEditOrder` 순번
            uint32         _slot{ 0 };                    ///< 같은 오브젝트의 같은 그룹 안에서 몇 번째 항목인가(레벨 0 의 몇 번째 스테이지인가)
            uint8          _bMarkApplyBefore{ SW_FALSE }; ///< 이 그룹의 오브젝트 항목이 끝났고 기다리는 항목이 있었다 — 그룹 레벨 0 의 첫 스테이지에 적용 먼저를 켠다
        };

        /**
         * @brief 선행 조건을 가진 항목으로 스테이지 목록을 만듭니다. 그룹 순서대로 만들고, 스테이지 안은 병렬로 처리합니다.
         * @details 먼저 선행 조건이 뒤쪽 그룹에 있는 항목을 그 그룹으로 옮긴다(체인을 따라가며, 언리얼의 `ActualStartTickGroup` 에 해당한다). 기본 경로에서 도는
         *          선행 조건은 핸들의 오브젝트 id 로 그 오브젝트의 항목만 찾아 그룹을 본다. 그다음 그룹마다 후보 사이의 선행 조건 DAG 를 Kahn 알고리즘으로
         *          레벨별 스테이지로 나누고(레벨은 쓰기를 보는 간선 `ReadsWrites` 만 올리고 순서만 간선은 같은 레벨에 남긴다) 레벨 하나를 다시
         *          오브젝트별 스테이지로 나눈다. 같은 오브젝트의 항목이 한 스테이지에서 나란히 실행되지 않게 하려는 것이다. 칸은 레벨 안 위상 순으로 고르고
         *          순서만 간선의 뒤쪽이 앞쪽보다 앞 칸에 들지 않게 해서, 같은 칸의 간선은 스테이지의 태스크 간선(`_listEdge`)이 되고 앞 칸의 간선은 장벽이 지킨다.
         *          쓰기를 기다리는 레벨의 첫 스테이지에 `TickStage::_bApplyBefore` 를 켠다.
         *          순환은 남은 항목을 순서 키 순으로 마지막 스테이지에 붙여 방어한다.
         */
        void rebuildStages( GameObjectManager& manager, bool bTypeOrder );
        /**
         * @brief 아무도 기다리지 않는 오브젝트의 선행 조건 항목만 스테이지에 다시 끼웁니다(스폰 · 파괴가 잦은 팔로워가 매번 전체 재구축을 부르지 않게).
         * @details 말단의 조건은 새 항목의 선행 조건이 모두 의존 오브젝트 밖(보통 길)을 가리키는 것이다. 그러면 후보 사이의 간선이 없어 레벨 0 에 들고,
         *          뒤에 오는 항목의 순서는 달라지지 않는다. 오브젝트 id 로 이전 항목을 빼고(아무도 기다리지 않으니 늘 안전하다) 새 항목을 그룹의 레벨 0 스테이지에
         *          순서 키 자리로 넣는다. 말단이 아니면 false 를 돌려, 부른 쪽이 전체 재구축을 세운다.
         *          스테이지는 바로 고치지 않고 제거와 끼움을 요청으로 쌓는다(`flushStageEdits`가 `refresh` 에서 한 번에 적용한다).
         */
        [[nodiscard]] bool applyStageDelta( GameObjectManager& manager, const GameObject& object, bool bTypeOrder );
        /**
         * @brief 스테이지에서 이 오브젝트의 항목을 모두 빼 달라고 기록만 합니다(O(1)). 실제로 빼는 일은 `flushStageEdits` 가 모아서 한 번에 합니다.
         * @details 오브젝트마다 스테이지를 훑어 지우면 K 개를 지우는 데 O(K · S)(S 는 스테이지의 항목 수)가 든다. 요청을 순번과 함께 쌓아 두고 스테이지를 한 번만 훑는다.
         */
        void queueStageRemoval( uint64 objectID );
        /**
         * @brief 쌓인 스테이지 편집(제거 요청, 끼움 요청)을 요청 순서대로 한 번에 적용합니다. 스테이지 안 항목의 순서는 하나씩 적용했을 때와 같습니다.
         * @details 제거는 스테이지마다 한 번 훑으며 요청된 오브젝트의 항목을 걷어 내고(남은 항목의 순서는 그대로), 그다음 끼움 요청을 쌓인 순서대로
         *          `insertIntoStage` 로 넣는다. 끼움 요청 뒤에 같은 오브젝트의 제거 요청이 또 있었으면(낡은 요청) 건너뛴다. `refresh` 가 부르고
         *          `rebuildStages` 는 쌓인 편집을 버린다.
         */
        void flushStageEdits();
        /**
         * @brief 스테이지마다 항목에서 일괄 목록을 다시 짓습니다(스테이지가 다시 지어지거나 편집된 `refresh` 끝). 이웃한 같은 (타입 함수, 서브틱 id) 항목이 한 목록이다.
         *        간선이 있는 스테이지는 항목마다 목록 하나다(태스크 하나가 항목 하나를 돈다).
         * @details 자리 키가 같은 타입 · 서브틱을 붙여 두므로 목록은 대개 (순서 키, 타입) 마다 하나다. 원소의 오브젝트는 이때의 주인이다(틱 중 구조 변경은 미뤄진다).
         */
        void refreshStageBatches( TickBatchRegistrySubsystem* pBatchRegistry, TickTypeDispatchCache& dispatchCache );
        /** @brief 항목의 스테이지 자리 키입니다. @p bTypeOrder 가 꺼진 기준 길은 타입 키 · 서브틱 id 를 0 으로 둔다(옛 순서 — `TickStageOrder`). */
        static TickStageOrder makeStageOrder( const TickItem& item, uint64 objectID, bool bTypeOrder );

    private:
        uint32                 _stageItemCount;           ///< 스테이지가 도는 항목 수
        uint64                 _stageEditOrder;           ///< 스테이지 편집 요청마다 오르는 순번이다(제거와 끼움의 선후를 가린다)
        vector<StageRemoval>   _listStageRemoval;         ///< 스테이지에서 빼 달라는 대기 요청이다. `flushStageEdits` 가 적용한다
        vector<StageInsertion> _listStageInsertion;       ///< 레벨 0 스테이지에 끼울 대기 항목이다(요청 순서)
        uint64                 _stageGeneration;          ///< 선행 조건에 걸린 오브젝트가 바뀔 때마다 오른다
        uint64                 _builtStageGeneration;     ///< `_listStage` 를 만든 세대
        set<uint64>            _uniqueDependentObjectID;  ///< 선행 조건을 가진 항목이 있는 오브젝트 id(id 순 — 스테이지가 늘 같은 순서로 지어진다)
        set<uint64>            _uniqueReferencedObjectID; ///< 지난 스테이지 빌드에서 선행 조건이 가리킨 오브젝트 id 다. 바뀌면 다시 만든다
        vector<TickStage>      _listStage;                ///< 선행 조건을 가진 항목의 스테이지(그룹 순)
    };
} // namespace sw
